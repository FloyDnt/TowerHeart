#include "commands.hpp"

#include <th/core/strings.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace th::cli {
namespace {

/// The order of the help; a name of the command line is looked up here.
constexpr Command kCommands[] = {
    {"help", runHelp, &kHelpDescription},
    {"scan", runScan, &kScanDescription},
    {"info", runInfo, &kInfoDescription},
    {"dump", runDump, &kDumpDescription},
    {"map", runMap, &kMapDescription},
    {"cutscene", runCutscene, &kCutsceneDescription},
    {"catalog", runCatalog, &kCatalogDescription},
    {"extract", runExtract, &kExtractDescription},
    {"export", runExport, &kExportDescription},
    {"model", runModel, &kModelDescription},
    {"texture", runTexture, &kTextureDescription},
    {"sound", runSound, &kSoundDescription},
    {"video", runVideo, &kVideoDescription},
    {"script", runScript, &kScriptDescription},
    {"text", runText, &kTextDescription},
    {"quests", runQuests, &kQuestsDescription},
    {"shader", runShader, &kShaderDescription},
    {"effect", runEffect, &kEffectDescription},
    {"action", runAction, &kActionDescription},
    {"layout", runLayout, &kLayoutDescription},
    {"lab", runLab, &kLabDescription},
    {"mod", runMod, &kModDescription},
};

} // namespace

std::span<const Command> commandTable()
{
    return kCommands;
}

const Command* findCommand(std::string_view name)
{
    const auto found =
        std::find_if(std::begin(kCommands), std::end(kCommands), [name](const Command& c) { return c.name == name; });
    return found == std::end(kCommands) ? nullptr : &*found;
}

const Command* findDescribed(std::string_view command, std::string_view subcommand)
{
    const Command* row = findCommand(command.empty() ? "help" : command);
    if (row == nullptr || row->description->subcommands.empty()) {
        return row;
    }
    const Command* named = findSubcommand(*row, subcommand);
    return named != nullptr ? named : row;
}

std::string unknownCommandMessage(std::string_view name)
{
    return "unknown command: " + std::string(name) + "\n";
}

int refuseUnknownCommand(std::string_view name)
{
    std::fputs(unknownCommandMessage(name).c_str(), stderr);
    return 2;
}

int refuse(const Command& command, const std::string& message)
{
    std::fprintf(stderr, "error: %s\n", message.c_str());
    std::fputs(usageText(command).c_str(), stderr);
    return 2;
}

int refuseCall(const Args& args, const std::string& message)
{
    const Command* command = args.described != nullptr ? args.described : findCommand(args.command);
    if (command == nullptr) {
        std::fprintf(stderr, "error: %s\n", message.c_str());
        return 2;
    }
    return refuse(*command, message);
}

namespace {

/// The words of the line that name its command: `lab set` for a subcommand.
std::string commandWords(const Args& args)
{
    const Command* command = findCommand(args.command);
    if (command == nullptr || command->description->subcommands.empty() || args.positional.empty()) {
        return args.command;
    }
    return args.command + " " + args.positional[0];
}

/// The arguments of the line behind the words of its command.
size_t argumentCount(const Args& args)
{
    const Command* command = findCommand(args.command);
    const bool subcommand = command != nullptr && !command->description->subcommands.empty();
    return args.positional.size() - (subcommand && !args.positional.empty() ? 1 : 0);
}

const Form* findForm(std::string_view id)
{
    for (const Command& command : commandTable()) {
        for (const Form* form : formsOf(command)) {
            if (form->id == id) {
                return form;
            }
        }
    }
    return nullptr;
}

/// Whether the line gives the option: a flag, or a value that is not empty.
bool isGiven(const Args& args, const Option& option)
{
    return std::any_of(args.options.begin(), args.options.end(), [&option](const auto& given) {
        return given.first == option.name && (option.kind == Kind::Flag || !given.second.empty());
    });
}

/// The options of one group of the form, `--a or --b`, when the line gives
/// none of them; empty when it gives one.
std::string missingGroup(const Form& form, std::string_view group, const Args& args)
{
    std::string names;
    for (const Option& option : form.options) {
        if (option.group != group) {
            continue;
        }
        if (isGiven(args, option)) {
            return {};
        }
        names += (names.empty() ? "" : " or ") + ("--" + std::string(option.name));
    }
    return names;
}

/// What the form needs that the line does not give: the required arguments
/// behind the `given` ones, the required options, a group none of whose
/// options is given.
std::vector<std::string> missingParts(const Form& form, const Args& args, size_t given)
{
    std::vector<std::string> parts;
    for (size_t i = given; i < form.arguments.size(); ++i) {
        if (form.arguments[i].required) {
            parts.push_back(spellingOf(form.arguments[i]));
        }
    }
    std::vector<std::string_view> groups;
    for (const Option& option : form.options) {
        if (option.required && !isGiven(args, option)) {
            parts.push_back("--" + std::string(option.name));
        }
        if (!option.group.empty() && std::find(groups.begin(), groups.end(), option.group) == groups.end()) {
            groups.push_back(option.group);
        }
    }
    for (const std::string_view group : groups) {
        if (std::string names = missingGroup(form, group, args); !names.empty()) {
            parts.push_back(std::move(names));
        }
    }
    return parts;
}

/// The names of the subcommands of lab or mod.
std::string subcommandNames(const Command& command)
{
    std::string names;
    for (const Command& row : command.description->subcommands) {
        names += (names.empty() ? "" : ", ") + std::string(row.name);
    }
    return names;
}

/// An option of the line no form of the running command takes.
int checkOptions(const Command& running, const std::string& words, const Args& args)
{
    for (const auto& [name, value] : args.options) {
        if (!isCommonOption(name) && findOption(running, name) == nullptr) {
            return refuse(
                running, str::format("{} takes no option --{}; thcli help {} lists what it takes", words, name, words));
        }
    }
    return -1;
}

/// More arguments than any form of the running command takes.
int checkArgumentCount(const Command& running, const std::string& words, size_t given)
{
    const size_t most = mostArguments(running);
    if (given <= most) {
        return -1;
    }
    const std::string takes = most == 0 ? std::string("no argument") : str::format("at most {} argument", most);
    return refuse(running, str::format("{} takes {}{}, {} given", words, takes, most > 1 ? "s" : "", given));
}

/// A value of the kind number that is not a whole number.
int checkNumbers(const Command& running, const Args& args)
{
    for (const auto& [name, value] : args.options) {
        const Option* option = findOption(running, name);
        if (option != nullptr && option->kind == Kind::Number && !readNumber(value)) {
            return refuse(running, str::format("--{} takes a number, not \"{}\"", name, value));
        }
    }
    return -1;
}

/// The part of the help of one row, as text, or with --json as the part of
/// the manifest; --json is looked for in the line, not asked of the command.
int printPart(const Command& row, std::string_view words, const Args& args)
{
    const bool asJson = std::any_of(args.options.begin(), args.options.end(),
                                    [](const auto& option) { return option.first == kJsonOption.name; });
    if (asJson) {
        printJson(commandJson(row));
    } else {
        printCommandHelp(row, words);
    }
    return 0;
}

/// `<command> ... --help`: the part of the command, or of the subcommand of
/// lab and mod the line names.
int printHelpOf(const Args& args)
{
    const Command* command = findCommand(args.command);
    if (command == nullptr) {
        return refuseUnknownCommand(args.command);
    }
    if (command->description->subcommands.empty() || args.positional.empty()) {
        return printPart(*command, command->name, args);
    }
    const std::string words = std::string(command->name) + " " + args.positional[0];
    const Command* subcommand = findSubcommand(*command, args.positional[0]);
    if (subcommand == nullptr) {
        return refuseUnknownCommand(words);
    }
    return printPart(*subcommand, words, args);
}

} // namespace

std::string missingFrom(const Args& args, std::string_view formId)
{
    const Form* form = findForm(formId);
    const std::string words = commandWords(args);
    const std::vector<std::string> parts =
        form != nullptr ? missingParts(*form, args, argumentCount(args)) : std::vector<std::string>();
    if (parts.empty()) {
        return words + " cannot run with what the line gives";
    }
    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        joined += (i == 0 ? "" : i + 1 == parts.size() ? " and " : ", ") + parts[i];
    }
    return words + " needs " + joined;
}

int checkCall(const Args& args)
{
    const Command* command = findCommand(args.command.empty() ? "help" : args.command);
    if (command == nullptr) {
        return refuseUnknownCommand(args.command);
    }
    std::string words(command->name);
    const Command* running = command;
    if (!command->description->subcommands.empty()) {
        if (args.positional.empty()) {
            return refuse(*command, words + " needs a subcommand: " + subcommandNames(*command));
        }
        running = findSubcommand(*command, args.positional[0]);
        if (running == nullptr) {
            return refuse(*command, "unknown subcommand: " + words + " " + args.positional[0]);
        }
        words += " " + args.positional[0];
    }
    if (const int refused = checkOptions(*running, words, args); refused >= 0) {
        return refused;
    }
    if (const int refused = checkArgumentCount(*running, words, argumentCount(args)); refused >= 0) {
        return refused;
    }
    return checkNumbers(*running, args);
}

int reportUndeclared(const Args& args, int code)
{
    if (!args.undeclared || args.undeclared->empty()) {
        return code;
    }
    std::vector<std::string> named;
    for (const std::string& name : *args.undeclared) {
        if (std::find(named.begin(), named.end(), name) == named.end()) {
            named.push_back(name);
        }
    }
    const std::string words = commandWords(args);
    for (const std::string& name : named) {
        std::fprintf(stderr, "error: internal: thcli %s asked for --%s, which its description does not list\n",
                     words.c_str(), name.c_str());
    }
    return code == 0 ? 1 : code;
}

int runSubcommand(const Command& command, const Args& args)
{
    const Command* subcommand = args.positional.empty() ? nullptr : findSubcommand(command, args.positional[0]);
    if (subcommand == nullptr) {
        return checkCall(args);
    }
    return subcommand->run(args);
}

int dispatch(const Args& args)
{
    if (!args.command.empty() && args.has("help")) {
        return printHelpOf(args);
    }
    if (const int refused = checkCall(args); refused >= 0) {
        return refused;
    }
    const Command* command = findCommand(args.command.empty() ? "help" : args.command);
    return reportUndeclared(args, command->run(args));
}

} // namespace th::cli
