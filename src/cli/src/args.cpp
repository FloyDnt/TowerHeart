#include "cli_common.hpp"
#include "commands.hpp"

#include <th/core/version.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cxxopts.hpp>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace th::cli {

std::optional<long long> readNumber(std::string_view text)
{
    const bool negative = text.starts_with('-');
    if (negative || text.starts_with('+')) {
        text.remove_prefix(1);
    }
    // 0x opens hexadecimal digits; a leading zero alone is a decimal digit
    int base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text.remove_prefix(2);
    }
    unsigned long long magnitude = 0;
    const char* end = text.data() + text.size();
    const std::from_chars_result read = std::from_chars(text.data(), end, magnitude, base);
    const unsigned long long most = negative ? 1ULL << 63 : (1ULL << 63) - 1;
    if (text.empty() || read.ec != std::errc() || read.ptr != end || magnitude > most) {
        return std::nullopt;
    }
    return negative ? static_cast<long long>(0 - magnitude) : static_cast<long long>(magnitude);
}

void Args::noteAsked(const std::string& key) const
{
    if (described != nullptr && undeclared && !isCommonOption(key) && findOption(*described, key) == nullptr) {
        undeclared->push_back(key);
    }
}

bool Args::fits(std::string_view form) const
{
    return std::find(forms.begin(), forms.end(), form) != forms.end();
}

bool Args::has(const std::string& key) const
{
    noteAsked(key);
    return std::any_of(options.begin(), options.end(), [&key](const auto& option) { return option.first == key; });
}

std::vector<std::string> Args::getAll(const std::string& key) const
{
    noteAsked(key);
    std::vector<std::string> out;
    for (const auto& [k, v] : options) {
        if (k == key) {
            out.push_back(v);
        }
    }
    return out;
}

std::string Args::get(const std::string& key, const std::string& fallback) const
{
    noteAsked(key);
    for (const auto& [k, v] : options) {
        if (k == key) {
            return v;
        }
    }
    return fallback;
}

long long Args::getInt(const std::string& key, long long fallback) const
{
    const std::string text = get(key);
    if (text.empty()) {
        return fallback;
    }
    return readNumber(text).value_or(fallback);
}

namespace {

/// Every option the descriptions know: the common ones, then those of every
/// form of every command.
std::vector<const Option*> describedOptions()
{
    std::vector<const Option*> options;
    for (const Option& option : commonOptions()) {
        options.push_back(&option);
    }
    for (const Command& command : commandTable()) {
        for (const Form* form : formsOf(command)) {
            for (const Option& option : form->options) {
                options.push_back(&option);
            }
        }
    }
    return options;
}

/// An option a description lets be given more than once; it is taken out of
/// the line before cxxopts reads it, which would split a value at its commas.
bool isRepeatable(std::string_view name)
{
    const std::vector<const Option*> options = describedOptions();
    return std::any_of(options.begin(), options.end(),
                       [name](const Option* option) { return option->name == name && option->repeatable; });
}

/// Whether every description that lists the option gives it a value; the
/// option of two kinds and a name no description has take none.
bool takesValueEverywhere(std::string_view name)
{
    bool listed = false;
    for (const Option* option : describedOptions()) {
        if (option->name == name) {
            if (option->kind == Kind::Flag) {
                return false;
            }
            listed = true;
        }
    }
    return listed;
}

/// A name cxxopts takes for a long option: a letter or a digit, then letters,
/// digits, dashes, underscores and dots, two characters at least.
bool isOptionName(std::string_view name)
{
    const auto allowed = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.';
    };
    return name.size() > 1 && std::isalnum(static_cast<unsigned char>(name.front())) &&
           std::all_of(name.begin(), name.end(), allowed) && name != "command" && name != "positional";
}

/// What the line holds before cxxopts reads it: its first two words that are
/// neither an option nor the value of one (the command, and the subcommand of
/// lab and mod), and the names of the options it gives.
struct LineShape
{
    std::vector<std::string> words;
    std::set<std::string> names;
};

LineShape lineShape(int argc, char** argv)
{
    LineShape shape;
    bool optionsEnded = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (optionsEnded || !arg.starts_with("--")) {
            if (shape.words.size() < 2 && (optionsEnded || !arg.starts_with("-") || arg == "-")) {
                shape.words.emplace_back(arg);
            }
            continue;
        }
        if (arg == "--") {
            optionsEnded = true;
            continue;
        }
        const size_t equals = arg.find('=');
        const std::string name(arg.substr(2, equals == std::string_view::npos ? std::string_view::npos : equals - 2));
        shape.names.insert(name);
        // a token that starts with two dashes is never the value of the option in front of it
        if (equals == std::string_view::npos && takesValueEverywhere(name) && i + 1 < argc &&
            !std::string_view(argv[i + 1]).starts_with("--")) {
            ++i;
        }
    }
    return shape;
}

/// Whether the line holds --json, read off its tokens in front of `--`:
/// `--json` or `--json=...`.
bool holdsJsonToken(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--") {
            return false;
        }
        if (arg == "--json" || arg.starts_with("--json=")) {
            return true;
        }
    }
    return false;
}

/// The row of an option for the running command: a common option, or one of
/// the forms of the command; null when the command does not take it.
const Option* takenOption(const Command* running, std::string_view name)
{
    for (const Option& option : commonOptions()) {
        if (option.name == name) {
            return &option;
        }
    }
    return running != nullptr ? findOption(*running, name) : nullptr;
}

/// Whether the option takes a value the way the running command takes it, or
/// the descriptions read it where the command does not.
bool takesValueOn(const Command* running, std::string_view name)
{
    const Option* taken = takenOption(running, name);
    return taken != nullptr ? taken->kind != Kind::Flag : takesValueEverywhere(name);
}

/// Why an option of the line lacks its value; a token of two dashes behind it
/// names the spelling that carries such a value, --<name>=<placeholder>.
std::string missingValueReason(const Command* running, std::string_view name, bool dashesBehind)
{
    std::string reason = "Option '" + std::string(name) + "' is missing an argument";
    if (dashesBehind) {
        const Option* taken = takenOption(running, name);
        const std::string_view placeholder =
            taken != nullptr && !taken->placeholder.empty() ? taken->placeholder : std::string_view("<value>");
        reason += str::format("; a token that starts with two dashes is never its value: a value that starts so "
                              "goes as --{}={}",
                              name, placeholder);
    }
    return reason;
}

/// The reason for the first option of the line that takes a value and is
/// followed by a token that starts with two dashes, or by nothing: such a token
/// is never a value (a value that starts with two dashes goes as --value=--x;
/// one dash, -1, is a value). Nothing when every value is there.
std::optional<std::string> missingValue(int argc, char** argv, const Command* running)
{
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--") {
            break;
        }
        if (!arg.starts_with("--") || arg.find('=') != std::string_view::npos ||
            !takesValueOn(running, arg.substr(2))) {
            continue;
        }
        if (i + 1 >= argc) {
            return missingValueReason(running, arg.substr(2), false);
        }
        if (std::string_view(argv[i + 1]).starts_with("--")) {
            return missingValueReason(running, arg.substr(2), true);
        }
        ++i;
    }
    return std::nullopt;
}

/// Every option the descriptions or the line name, declared the way the
/// running command takes it: a flag or a value. An option it does not take is
/// read as the descriptions read it, and one they do not agree on or do not
/// know as a value that may stand alone; the check before the command runs
/// refuses either by name.
void declareOptions(cxxopts::Options& opts, const Command* running, const std::set<std::string>& seen)
{
    std::set<std::string> names;
    for (const std::string& name : seen) {
        if (isOptionName(name)) {
            names.insert(name);
        }
    }
    for (const Option* option : describedOptions()) {
        names.emplace(option->name);
    }
    for (const std::string& name : names) {
        if (isRepeatable(name)) {
            continue;
        }
        const Option* taken = takenOption(running, name);
        const bool value = takesValueOn(running, name);
        if (taken == nullptr && !value) {
            opts.add_options()(name, "", cxxopts::value<std::string>()->implicit_value(""));
        } else if (!value) {
            opts.add_options()(name, "");
        } else {
            opts.add_options()(name, "", cxxopts::value<std::string>());
        }
    }
    opts.add_options()("command", "", cxxopts::value<std::string>())("positional", "",
                                                                     cxxopts::value<std::vector<std::string>>());
    opts.parse_positional({"command", "positional"});
}

/// What the parse knows of the line it refuses: the row of its command and
/// whether it holds --json.
struct Refused
{
    const Command* running = nullptr;
    bool asJson = false;
};

/// The parse refused: the reason and the usage of the running command on
/// stderr, with --json the error document on stdout; exit code 2.
void refuseLine(Args& args, const Refused& line, const std::string& reason)
{
    std::fprintf(stderr, "error: %s\n", reason.c_str());
    if (line.running != nullptr) {
        std::fputs(usageText(*line.running).c_str(), stderr);
    }
    if (line.asJson) {
        printJson(refusalJson(reason, line.running, {}));
    }
    args.exitCode = 2;
}

/// The repeatable options taken out of the line before cxxopts sees it, their
/// values into `args` in order; what is left of the line.
std::vector<char*> takeRepeated(int argc, char** argv, Args& args, const Refused& refused)
{
    std::vector<char*> rest;
    rest.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        const size_t equals = arg.find('=');
        const std::string name(
            arg.starts_with("--")
                ? arg.substr(2, equals == std::string_view::npos ? std::string_view::npos : equals - 2)
                : std::string_view());
        if (i == 0 || name.empty() || !isRepeatable(name)) {
            rest.push_back(argv[i]);
        } else if (equals != std::string_view::npos) {
            args.options.emplace_back(name, std::string(arg.substr(equals + 1)));
        } else if (i + 1 < argc) {
            args.options.emplace_back(name, argv[++i]);
        } else {
            refuseLine(args, refused, "Option '" + name + "' is missing an argument");
        }
    }
    return rest;
}

/// The command, its arguments and the options cxxopts read in the order of
/// the line, a flag as "true"; the last value of an option given twice counts.
void fillArgs(const cxxopts::ParseResult& result, const Command* running, Args& args)
{
    if (result.count("command")) {
        args.command = result["command"].as<std::string>();
    }
    if (result.count("positional")) {
        args.positional = result["positional"].as<std::vector<std::string>>();
    }
    for (const cxxopts::KeyValue& given : result.arguments()) {
        if (given.key() == "command" || given.key() == "positional") {
            continue;
        }
        const Option* taken = takenOption(running, given.key());
        const std::string value = taken != nullptr && taken->kind == Kind::Flag ? "true" : given.value();
        const auto found = std::find_if(args.options.begin(), args.options.end(),
                                        [&given](const auto& option) { return option.first == given.key(); });
        if (found != args.options.end()) {
            found->second = value;
        } else {
            args.options.emplace_back(given.key(), value);
        }
    }
}

/// The line with every value behind `--name=` that holds a line break held
/// aside: the reader of cxxopts takes no line break there, as two words it
/// does. The token keeps its place with a mark and the number of the value,
/// so the order of the options and the last value of one given twice stand.
struct HeldValues
{
    std::vector<std::string> words;
    std::vector<char*> argv;
    std::vector<std::string> held;
};

constexpr std::string_view kHeldMark = "\x1F";

HeldValues holdLineBreaks(int argc, char** argv)
{
    HeldValues line;
    for (int i = 0; i < argc; ++i) {
        std::string word(argv[i]);
        const size_t equals = word.find('=');
        if (i > 0 && word.starts_with("--") && equals != std::string::npos &&
            word.find_first_of("\r\n", equals) != std::string::npos) {
            line.held.push_back(word.substr(equals + 1));
            word = word.substr(0, equals + 1) + std::string(kHeldMark) + std::to_string(line.held.size() - 1);
        }
        line.words.push_back(std::move(word));
    }
    for (std::string& word : line.words) {
        line.argv.push_back(word.data());
    }
    return line;
}

void restoreHeld(Args& args, const std::vector<std::string>& held)
{
    for (auto& [name, value] : args.options) {
        if (value.starts_with(kHeldMark)) {
            const std::optional<long long> index = readNumber(std::string_view(value).substr(kHeldMark.size()));
            value = index && *index >= 0 && static_cast<size_t>(*index) < held.size() ? held[*index] : value;
        }
    }
}

} // namespace

Args parseArgs(int argc, char** argv)
{
    HeldValues held = holdLineBreaks(argc, argv);
    argc = static_cast<int>(held.argv.size());
    argv = held.argv.data();
    const LineShape shape = lineShape(argc, argv);
    const Command* running = findDescribed(shape.words.empty() ? std::string() : shape.words[0],
                                           shape.words.size() > 1 ? shape.words[1] : std::string());
    cxxopts::Options opts("thcli", kProductName);
    declareOptions(opts, running, shape.names);

    Args args;
    const Refused refused{running, holdsJsonToken(argc, argv)};
    if (const std::optional<std::string> reason = missingValue(argc, argv, running)) {
        refuseLine(args, refused, *reason);
        return args;
    }
    std::vector<char*> rest = takeRepeated(argc, argv, args, refused);
    if (args.exitCode >= 0) {
        return args;
    }
    restoreHeld(args, held.held); // the repeatable ones taken out already
    cxxopts::ParseResult result;
    try {
        result = opts.parse(static_cast<int>(rest.size()), rest.data());
    } catch (const std::exception& e) {
        refuseLine(args, refused, e.what());
        return args;
    }
    fillArgs(result, running, args);
    restoreHeld(args, held.held);
    args.described = running;
    return args;
}

} // namespace th::cli
