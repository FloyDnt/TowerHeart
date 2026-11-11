#include "commands.hpp"

#include <th/core/strings.hpp>

#include <algorithm>
#include <cstdio>
#include <exception>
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
    const std::string message = unknownCommandMessage(name);
    std::fputs(message.c_str(), stderr);
    noteRefusal(message.substr(0, message.size() - 1), nullptr, {});
    return 2;
}

int refuse(const Command& command, const std::string& message, std::string_view form)
{
    std::fprintf(stderr, "error: %s\n", message.c_str());
    std::fputs(usageText(command).c_str(), stderr);
    noteRefusal(message, &command, form);
    return 2;
}

int refuseCall(const Args& args, const std::string& message)
{
    const Command* command = args.described != nullptr ? args.described : findCommand(args.command);
    if (command == nullptr) {
        std::fprintf(stderr, "error: %s\n", message.c_str());
        noteRefusal(message, nullptr, {});
        return 2;
    }
    return refuse(*command, message, args.forms.empty() ? std::string_view() : args.forms.front());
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

/// The names of the subcommands of lab or mod.
std::string subcommandNames(const Command& command)
{
    std::string names;
    for (const Command& row : command.description->subcommands) {
        names += (names.empty() ? "" : ", ") + std::string(row.name);
    }
    return names;
}

/// An option of the line no form of the running command takes; `form` is the
/// form nearest the line.
int checkOptions(const Command& running, const std::string& words, const Args& args, std::string_view form)
{
    for (const auto& [name, value] : args.options) {
        if (!isCommonOption(name) && findOption(running, name) == nullptr) {
            return refuse(running,
                          str::format("{} takes no option --{}; thcli help {} lists what it takes", words, name, words),
                          form);
        }
    }
    return -1;
}

/// More arguments than any form of the running command takes.
int checkArgumentCount(const Command& running, const std::string& words, size_t given, std::string_view form)
{
    const size_t most = mostArguments(running);
    if (given <= most) {
        return -1;
    }
    return refuse(running, words + " " + argumentCountText(most, given), form);
}

/// A value of the kind number that is not a whole number.
int checkNumbers(const Command& running, const Args& args, std::string_view form)
{
    for (const auto& [name, value] : args.options) {
        const Option* option = findOption(running, name);
        if (option != nullptr && option->kind == Kind::Number && !readNumber(value)) {
            return refuse(running, str::format("--{} takes a number, not \"{}\"", name, value), form);
        }
    }
    return -1;
}

/// The checks of the forms of the running command: an option none of them
/// takes, more arguments than any takes and a number that is none, each
/// refused for the command as a whole; then a form the line fits, or the
/// reason of the nearest.
int checkForms(const Command& running, const std::string& words, Args& args)
{
    const size_t given = argumentCount(args);
    const FormFit fit = fitForms(running, words, args, given);
    const std::string_view form = fit.fitting.empty() ? fit.nearest.front() : fit.fitting.front();
    if (const int refused = checkOptions(running, words, args, form); refused >= 0) {
        return refused;
    }
    if (const int refused = checkArgumentCount(running, words, given, form); refused >= 0) {
        return refused;
    }
    if (const int refused = checkNumbers(running, args, form); refused >= 0) {
        return refused;
    }
    if (fit.fitting.empty()) {
        return refuse(running, fit.reason, form);
    }
    args.forms = fit.fitting;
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

int checkCall(Args& args)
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
    return checkForms(*running, words, args);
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
        faultOfTool(str::format("thcli {} asked for --{}, which its description does not list", words, name));
    }
    return code == 0 ? 1 : code;
}

int runSubcommand(const Command& command, const Args& args)
{
    const Command* subcommand = args.positional.empty() ? nullptr : findSubcommand(command, args.positional[0]);
    if (subcommand == nullptr) {
        Args line = args;
        return checkCall(line);
    }
    return subcommand->run(args);
}

namespace {

/// The line run: its help, a refusal, or its command; an exception that
/// leaves a command is a fault of the tool.
int runLine(const Args& args)
{
    if (!args.command.empty() && args.has("help")) {
        return printHelpOf(args);
    }
    Args line = args;
    if (const int refused = checkCall(line); refused >= 0) {
        return refused;
    }
    const Command* command = findCommand(line.command.empty() ? "help" : line.command);
    int code = 1;
    try {
        code = command->run(line);
    } catch (const std::exception& e) {
        code = faultOfTool(str::format("thcli {} stopped: {}", commandWords(line), e.what()));
    }
    return reportUndeclared(line, code);
}

} // namespace

int dispatch(const Args& args)
{
    JsonReply reply(holdsJson(args));
    return reply.finish(runLine(args));
}

} // namespace th::cli
