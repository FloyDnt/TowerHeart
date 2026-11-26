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

/// The folder a path value is relative to and what follows it: `game:` and
/// `work:` name theirs, a bare relative path is relative to the game root when
/// read, the work folder when written; an absolute path to nothing.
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
        base = access == Access::Read ? folders.gameRoot : *folders.work;
    }
    return *base / path;
}

/// The folders a path of that use may lie under.
std::vector<std::filesystem::path> allowedFolders(Access access, const ServeFolders& folders)
{
    std::vector<std::filesystem::path> allowed;
    if (folders.work) {
        allowed.push_back(*folders.work);
    }
    if (access == Access::Read) {
        allowed.push_back(folders.gameRoot);
        allowed.insert(allowed.end(), folders.reads.begin(), folders.reads.end());
    }
    return allowed;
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

Result<std::string> choiceText(const std::string& name, const json::Value& value,
                               std::span<const std::string_view> choices)
{
    if (!value.isString()) {
        return wrongType(name, "a string", value);
    }
    if (std::find(choices.begin(), choices.end(), value.asString()) == choices.end()) {
        std::string listed;
        for (const std::string_view choice : choices) {
            listed += (listed.empty() ? "" : ", ") + std::string(choice);
        }
        return refusal(CallFault::Arguments, name + " takes one of " + listed + ", not \"" + value.asString() + "\"");
    }
    return value.asString();
}

/// What a value is: its kind and, for a choice, the values it takes.
struct ValueKind
{
    Kind kind = Kind::Text;
    std::span<const std::string_view> choices = {};
};

/// One value of the kind as a word of the line: a number, a choice, a text or
/// a path resolved and held to the folders.
Result<std::string> valueText(const std::string& name, const json::Value& value, ValueKind what,
                              const ServeFolders& folders)
{
    const Kind kind = what.kind;
    if (kind == Kind::Number) {
        return numberText(name, value);
    }
    if (kind == Kind::Choice) {
        return choiceText(name, value, what.choices);
    }
    if (!value.isString()) {
        return wrongType(name, "a string", value);
    }
    if (value.asString().find('\0') != std::string::npos) {
        return refusal(CallFault::Arguments, name + " holds a NUL character, which no line carries");
    }
    if (kind == Kind::Text) {
        return value.asString();
    }
    const Access access = kind == Kind::OutFile || kind == Kind::OutFolder ? Access::Write : Access::Read;
    Result<std::filesystem::path> path = resolvedPath(value.asString(), access, folders);
    if (!path) {
        return Error(name + ": " + path.error().message, path.error().code);
    }
    return file::toUtf8(*path);
}

/// The words of the line being made: the arguments and the options apart, so
/// that the arguments may follow `--`; the folders their paths are held to.
struct LineWords
{
    const ServeFolders& folders;
    std::vector<std::string> arguments;
    std::vector<std::string> options;
};

Status addArguments(const Form& form, const json::Value& given, LineWords& line)
{
    const ServeFolders& folders = line.folders;
    std::string skipped;
    for (const Argument& argument : form.arguments) {
        const std::optional<std::string> name = propertyOf(argument);
        if (!name || (argument.kind == Kind::FileOrRoot && !given.has(*name))) {
            line.arguments.push_back(file::toUtf8(folders.gameRoot));
            continue;
        }
        if (!given.has(*name)) {
            if (argument.required) {
                return refusal(CallFault::Arguments, "the call needs " + *name);
            }
            skipped = skipped.empty() ? *name : skipped;
            continue;
        }
        if (!skipped.empty()) {
            return refusal(CallFault::Arguments, *name + " is given and " + skipped + " in front of it is not");
        }
        Result<std::string> word = valueText(*name, given.get(*name), {argument.kind}, folders);
        if (!word) {
            return word.error();
        }
        line.arguments.push_back(std::move(*word));
    }
    return {};
}

/// A flag, or an option the server gives when its property is true.
Status addSwitch(const Option& option, const std::string& name, const json::Value& value, LineWords& line)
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
        line.options.push_back(dashed + "=" + file::toUtf8(folders.gameRoot));
    } else if (!folders.work) {
        return refusal(CallFault::Path, name + " keeps its index below the work folder, and the server has none");
    } else {
        line.options.push_back(dashed + "=" + file::toUtf8(*folders.work / kCacheFolder));
    }
    return {};
}

Status addValues(const Option& option, const std::string& name, const json::Value& value, LineWords& line)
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
        Result<std::string> word = valueText(name, item, {option.kind, option.choices}, line.folders);
        if (!word) {
            return word.error();
        }
        line.options.push_back("--" + std::string(option.name) + "=" + *word);
    }
    return {};
}

Status addOptions(const Form& form, const json::Value& given, LineWords& line)
{
    const ServeFolders& folders = line.folders;
    for (const Option& option : form.options) {
        const std::optional<std::string> name = propertyOf(form, option);
        if (!name) {
            if (option.kind == Kind::GameRoot) {
                line.options.push_back("--" + std::string(option.name) + "=" + file::toUtf8(folders.gameRoot));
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
        const Status added = switched ? addSwitch(option, *name, value, line) : addValues(option, *name, value, line);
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
    return folders;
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
    const std::filesystem::path resolved = followed(*full);
    for (const std::filesystem::path& folder : allowedFolders(access, folders)) {
        if (file::liesUnder(resolved, folder)) {
            return resolved;
        }
    }
    const std::string_view where = access == Access::Read
                                       ? "a path read lies under the game root, the work folder or a folder to read"
                                       : "a path written lies under the work folder";
    return refusal(CallFault::Path, str::format("{} is refused: {}", value, where));
}

Result<std::vector<std::string>> lineOfCall(const Tool& tool, const json::Value& arguments, const ServeFolders& folders)
{
    const json::Value given = arguments.isObject() ? arguments : json::Value::object();
    if (const Status known = checkProperties(*tool.form, given); !known) {
        return known.error();
    }
    LineWords line{folders, {}, {}};
    if (const Status added = addArguments(*tool.form, given, line); !added) {
        return added.error();
    }
    if (const Status added = addOptions(*tool.form, given, line); !added) {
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
