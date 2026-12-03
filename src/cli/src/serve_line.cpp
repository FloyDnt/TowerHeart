#include "serve_line.hpp"

#include "cli_common.hpp"

#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <span>
#include <system_error>
#include <utility>

namespace th::cli {

namespace {

Error refusal(CallFault fault, const std::string& message)
{
    return Error(message, static_cast<int>(fault));
}

/// The names Windows opens as a device in any folder, with any extension.
constexpr std::string_view kDeviceNames[] = {
    "CON",  "PRN",  "AUX",         "NUL",         "CONIN$",      "CONOUT$",     "COM0",        "COM1",
    "COM2", "COM3", "COM4",        "COM5",        "COM6",        "COM7",        "COM8",        "COM9",
    "LPT0", "LPT1", "LPT2",        "LPT3",        "LPT4",        "LPT5",        "LPT6",        "LPT7",
    "LPT8", "LPT9", "COM\xc2\xb9", "COM\xc2\xb2", "COM\xc2\xb3", "LPT\xc2\xb9", "LPT\xc2\xb2", "LPT\xc2\xb3"};

/// Whether a name of a path is a device: the part before its first dot, its
/// blanks at the end aside, case aside.
bool isDeviceName(std::string_view name)
{
    std::string stem(name.substr(0, name.find('.')));
    while (!stem.empty() && stem.back() == ' ') {
        stem.pop_back();
    }
    std::transform(stem.begin(), stem.end(), stem.begin(),
                   [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
    return std::find(std::begin(kDeviceNames), std::end(kDeviceNames), stem) != std::end(kDeviceNames);
}

/// What a path may not hold: the device namespace, a device name, a colon
/// past the drive (a stream), a wildcard or another character no file name
/// takes.
Status checkNames(const std::string& value, const std::filesystem::path& full)
{
    for (const std::string_view prefix : {"\\\\?\\", "\\\\.\\", "//?/", "//./", "\\??\\"}) {
        if (value.starts_with(prefix)) {
            return refusal(CallFault::Path, "a path of the device namespace is refused: " + value);
        }
    }
    for (const std::filesystem::path& part : full.relative_path()) {
        const std::string name = file::toUtf8(part);
        if (isDeviceName(name)) {
            return refusal(CallFault::Path, "a device name is refused: " + name + " in " + value);
        }
        if (name.find_first_of(":*?\"<>|") != std::string::npos) {
            return refusal(CallFault::Path, "a stream, a wildcard or a character no file name takes is refused: " +
                                                name + " in " + value);
        }
    }
    return {};
}

/// The folder a bare relative path read is relative to: the game root, or the
/// work folder when the game root holds no such file and the work folder does
/// (a file a call of the server wrote before).
std::filesystem::path readBase(const std::filesystem::path& path, const ServeFolders& folders)
{
    std::error_code error;
    if (folders.work && !std::filesystem::exists(folders.gameRoot / path, error) &&
        std::filesystem::exists(*folders.work / path, error)) {
        return *folders.work;
    }
    return folders.gameRoot;
}

/// The folder a path value is relative to and what follows it: `game:` and
/// `work:` name theirs, a bare relative path is relative to the game root when
/// read (the work folder for a file only it holds), the work folder when
/// written; an absolute path to nothing.
Result<std::filesystem::path> fullPath(std::string_view value, Access access, const ServeFolders& folders)
{
    std::optional<std::filesystem::path> base;
    const bool game = value.starts_with("game:");
    const bool work = value.starts_with("work:");
    if (game || work) {
        value.remove_prefix(5);
        if (work && !folders.work) {
            return refusal(CallFault::Path, "work: names no folder: the server has no work folder");
        }
        base = game ? folders.gameRoot : *folders.work;
    }
    const std::filesystem::path path = file::fromUtf8(value);
    if (!base && path.is_absolute()) {
        return path;
    }
    if (path.has_root_name() || path.has_root_directory()) {
        return refusal(CallFault::Path,
                       "a path relative to a drive or to the root of a drive is refused: " + std::string(value));
    }
    if (!base) {
        if (access == Access::Write && !folders.work) {
            return refusal(CallFault::Path, "a path written needs a work folder, and the server has none");
        }
        base = access == Access::Read ? readBase(path, folders) : *folders.work;
    }
    return *base / path;
}

/// The path made absolute and its links followed as far as it exists.
std::filesystem::path followed(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::path resolved = std::filesystem::weakly_canonical(path, error);
    return error ? path.lexically_normal() : resolved;
}

std::string typeName(const json::Value& value)
{
    switch (value.type()) {
    case json::Value::Type::Null: return "null";
    case json::Value::Type::Bool: return "a boolean";
    case json::Value::Type::Number: return "a number";
    case json::Value::Type::String: return "a string";
    case json::Value::Type::Array: return "an array";
    case json::Value::Type::Object: return "an object";
    }
    return "a value";
}

Error wrongType(const std::string& name, std::string_view wanted, const json::Value& value)
{
    return refusal(CallFault::Arguments, str::format("{} takes {}, not {}", name, wanted, typeName(value)));
}

Result<std::string> numberText(const std::string& name, const json::Value& value)
{
    constexpr double kMost = 9.2e18; // within a long long either way
    if (value.isNumber()) {
        const double number = value.asNumber();
        if (std::floor(number) == number && std::fabs(number) < kMost) {
            return std::to_string(static_cast<long long>(number));
        }
    } else if (value.isString() && readNumber(value.asString())) {
        return value.asString();
    }
    return refusal(CallFault::Arguments,
                   str::format("{} takes a whole number or a string the command line reads as one, not {}", name,
                               value.isString() ? "\"" + value.asString() + "\"" : typeName(value)));
}

/// A path as a word of the line: UTF-8 in the spelling of the system, as a
/// command prints back a path it was given.
std::string lineText(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}
/// A file and a chunk behind a bar: the file part resolved as a path read (no
/// file name holds a bar, so the first one ends it); a chunk alone as given.
Result<std::string> fileChunkText(const std::string& name, const std::string& value, const ServeFolders& folders)
{
    const size_t bar = value.find('|');
    if (bar == std::string::npos) {
        return value;
    }
    Result<std::filesystem::path> path = resolvedPath(std::string_view(value).substr(0, bar), Access::Read, folders);
    if (!path) {
        return Error(name + ": " + path.error().message, path.error().code);
    }
    return lineText(*path) + value.substr(bar);
}

/// One value of the kind as a word of the line: a number, a text or a choice
/// (which the command line reads as it reads any), or a path resolved and held
/// to the folders.
Result<std::string> valueText(const std::string& name, const json::Value& value, Kind kind, const ServeFolders& folders)
{
    if (kind == Kind::Number) {
        return numberText(name, value);
    }
    if (!value.isString()) {
        return wrongType(name, "a string", value);
    }
    if (value.asString().find('\0') != std::string::npos) {
        return refusal(CallFault::Arguments, name + " holds a NUL character, which no line carries");
    }
    if (kind == Kind::FileChunk) {
        return fileChunkText(name, value.asString(), folders);
    }
    if (kind == Kind::Text || kind == Kind::Choice) {
        return value.asString();
    }
    const Access access = kind == Kind::OutFile || kind == Kind::OutFolder ? Access::Write : Access::Read;
    Result<std::filesystem::path> path = resolvedPath(value.asString(), access, folders);
    if (!path) {
        return Error(name + ": " + path.error().message, path.error().code);
    }
    // the folder of a file written is made below the work folder, as a form
    // that writes a folder makes it itself
    if (kind == Kind::OutFile) {
        if (Status made = file::ensureDirectory(path->parent_path()); !made) {
            return refusal(CallFault::Path, name + ": " + made.error().message);
        }
    }
    return lineText(*path);
}

/// The words of the line being made: the arguments and the options apart, so
/// that the arguments may follow `--`; the folders their paths are held to.
struct LineWords
{
    const ServeFolders& folders;
    std::vector<std::string> arguments;
    std::vector<std::string> options;
};

Status addArgumentWords(const Form& form, const json::Value& given, LineWords& line)
{
    const ServeFolders& folders = line.folders;
    std::string skipped;
    for (const Argument& argument : form.arguments) {
        const std::optional<std::string> name = propertyOf(argument);
        if (!name || (argument.kind == Kind::FileOrRoot && !given.has(*name))) {
            line.arguments.push_back(lineText(folders.gameRoot));
            continue;
        }
        if (!given.has(*name)) {
            if (requiredInTool(argument)) {
                return refusal(CallFault::Arguments, "the call needs " + *name);
            }
            skipped = skipped.empty() ? *name : skipped;
            continue;
        }
        if (!skipped.empty()) {
            return refusal(CallFault::Arguments, *name + " is given and " + skipped + " in front of it is not");
        }
        Result<std::string> word = valueText(*name, given.get(*name), argument.kind, folders);
        if (!word) {
            return word.error();
        }
        line.arguments.push_back(std::move(*word));
    }
    return {};
}

/// A flag, or an option the server gives when its property is true.
Status addSwitchWords(const Option& option, const std::string& name, const json::Value& value, LineWords& line)
{
    const ServeFolders& folders = line.folders;
    if (!value.isBool()) {
        return wrongType(name, "a boolean", value);
    }
    if (!value.asBool()) {
        return option.required ? refusal(CallFault::Arguments, name + " has to be true") : Status();
    }
    const std::string dashed = "--" + std::string(option.name);
    if (option.kind == Kind::Flag) {
        line.options.push_back(dashed);
    } else if (option.kind == Kind::GameRoot) {
        line.options.push_back(dashed + "=" + lineText(folders.gameRoot));
    } else if (!folders.work) {
        return refusal(CallFault::Path, name + " keeps its index below the work folder, and the server has none");
    } else {
        line.options.push_back(dashed + "=" + lineText(*folders.work / kCacheFolder));
    }
    return {};
}

Status addValueWords(const Option& option, const std::string& name, const json::Value& value, LineWords& line)
{
    std::vector<json::Value> items{value};
    if (option.repeatable) {
        if (!value.isArray() || value.size() == 0) {
            return value.isArray() ? refusal(CallFault::Arguments, name + " takes one item at least")
                                   : wrongType(name, "an array", value);
        }
        items = value.asArray();
    }
    for (const json::Value& item : items) {
        Result<std::string> word = valueText(name, item, option.kind, line.folders);
        if (!word) {
            return word.error();
        }
        line.options.push_back("--" + std::string(option.name) + "=" + *word);
    }
    return {};
}

Status addOptionWords(const Form& form, const json::Value& given, LineWords& line)
{
    const ServeFolders& folders = line.folders;
    for (const Option& option : form.options) {
        const std::optional<std::string> name = propertyOf(form, option);
        if (!name) {
            if (option.kind == Kind::GameRoot) {
                line.options.push_back("--" + std::string(option.name) + "=" + lineText(folders.gameRoot));
            }
            continue;
        }
        if (!given.has(*name)) {
            if (option.required) {
                return refusal(CallFault::Arguments, "the call needs " + *name);
            }
            continue;
        }
        const json::Value& value = given.get(*name);
        const bool switched = option.kind == Kind::Flag || option.kind == Kind::GameRoot || option.kind == Kind::Cache;
        const Status added =
            switched ? addSwitchWords(option, *name, value, line) : addValueWords(option, *name, value, line);
        if (!added) {
            return added;
        }
    }
    return {};
}

/// A property the form does not have, named with those it has.
Status checkProperties(const Form& form, const json::Value& given)
{
    std::vector<std::string> known;
    for (const Argument& argument : form.arguments) {
        if (const std::optional<std::string> name = propertyOf(argument)) {
            known.push_back(*name);
        }
    }
    for (const Option& option : form.options) {
        if (const std::optional<std::string> name = propertyOf(form, option)) {
            known.push_back(*name);
        }
    }
    for (const auto& [key, value] : given.asObject()) {
        if (std::find(known.begin(), known.end(), key) == known.end()) {
            std::string listed;
            for (const std::string& name : known) {
                listed += (listed.empty() ? "" : ", ") + name;
            }
            return refusal(CallFault::Arguments, "the tool has no property " + key + "; it takes " +
                                                     (listed.empty() ? std::string("none") : listed));
        }
    }
    return {};
}

/// The folders as the fence of the line of a call: to read the game root, the
/// work folder and each folder to read, to write the work folder; each as given
/// and as resolved. A folder whose path holds `;` cannot be told to a line.
Result<ServeFolders> fencedFolders(ServeFolders folders, const std::filesystem::path& gameRoot,
                                   const std::optional<std::filesystem::path>& work,
                                   const std::vector<std::filesystem::path>& reads)
{
    std::vector<std::filesystem::path> given{gameRoot};
    if (work) {
        given.push_back(*work);
    }
    given.insert(given.end(), reads.begin(), reads.end());
    for (const std::filesystem::path& folder : given) {
        if (folder.wstring().find(L';') != std::wstring::npos) {
            return Error("a folder whose path holds ; cannot be named to the line of a call: " + file::toUtf8(folder));
        }
        folders.fence.reads.push_back(file::fencedFolder(folder));
    }
    if (work) {
        folders.fence.writes.push_back(file::fencedFolder(*work));
    }
    return folders;
}

} // namespace

std::string_view callFaultName(CallFault fault)
{
    return fault == CallFault::Path ? "path" : "arguments";
}

Result<ServeFolders> serveFolders(const std::filesystem::path& gameRoot,
                                  const std::optional<std::filesystem::path>& work,
                                  const std::vector<std::filesystem::path>& reads)
{
    std::error_code error;
    if (!std::filesystem::is_directory(gameRoot / "Resources", error)) {
        return Error("the game root holds no folder Resources: " + file::toUtf8(gameRoot));
    }
    ServeFolders folders{followed(std::filesystem::absolute(gameRoot, error)), std::nullopt, {}};
    if (work) {
        if (!std::filesystem::is_directory(*work, error)) {
            return Error("the work folder is no folder: " + file::toUtf8(*work));
        }
        folders.work = followed(std::filesystem::absolute(*work, error));
        if (file::liesUnder(*folders.work, folders.gameRoot) || file::liesUnder(folders.gameRoot, *folders.work)) {
            return Error("the work folder lies in the game root or holds it: the tool never writes into the game");
        }
    }
    for (const std::filesystem::path& read : reads) {
        if (!std::filesystem::is_directory(read, error)) {
            return Error("a folder to read is no folder: " + file::toUtf8(read));
        }
        folders.reads.push_back(followed(std::filesystem::absolute(read, error)));
    }
    return fencedFolders(std::move(folders), gameRoot, work, reads);
}

Result<std::filesystem::path> resolvedPath(std::string_view value, Access access, const ServeFolders& folders)
{
    if (value.empty()) {
        return refusal(CallFault::Path, "an empty path is refused");
    }
    Result<std::filesystem::path> full = fullPath(value, access, folders);
    if (!full) {
        return full;
    }
    if (const Status named = checkNames(std::string(value), full->lexically_normal()); !named) {
        return named.error();
    }
    // by its spelling first: a path of another machine or drive is refused
    // before the file system or the network is asked for it
    const std::vector<file::FencedFolder>& allowed =
        access == Access::Read ? folders.fence.reads : folders.fence.writes;
    if (file::spelledWithin(*full, allowed)) {
        const std::filesystem::path resolved = followed(*full);
        if (file::liesWithin(resolved, allowed)) {
            return resolved;
        }
    }
    const std::string_view where = access == Access::Read
                                       ? "a path read lies under the game root, the work folder or a folder to read"
                                       : "a path written lies under the work folder";
    return refusal(CallFault::Path, str::format("{} is refused, outside the folders: {}", value, where));
}

Result<std::vector<std::string>> lineOfCall(const Tool& tool, const json::Value& arguments, const ServeFolders& folders)
{
    const json::Value given = arguments.isObject() ? arguments : json::Value::object();
    if (const Status known = checkProperties(*tool.form, given); !known) {
        return known.error();
    }
    LineWords line{folders, {}, {}};
    if (const Status added = addArgumentWords(*tool.form, given, line); !added) {
        return added.error();
    }
    if (const Status added = addOptionWords(*tool.form, given, line); !added) {
        return added.error();
    }
    std::vector<std::string> words = tool.words;
    const bool dashed = std::any_of(line.arguments.begin(), line.arguments.end(),
                                    [](const std::string& word) { return word.starts_with("-"); });
    if (!dashed) {
        words.insert(words.end(), line.arguments.begin(), line.arguments.end());
    }
    words.insert(words.end(), line.options.begin(), line.options.end());
    words.push_back("--json");
    if (dashed) {
        // a word behind -- is an argument however it starts
        words.push_back("--");
        words.insert(words.end(), line.arguments.begin(), line.arguments.end());
    }
    return words;
}

} // namespace th::cli
