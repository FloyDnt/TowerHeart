#include "commands.hpp"

#include <algorithm>
#include <cstdio>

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

std::string unknownCommandMessage(std::string_view name)
{
    return "unknown command: " + std::string(name) + "\n";
}

int refuseUnknownCommand(std::string_view name)
{
    std::fputs(unknownCommandMessage(name).c_str(), stderr);
    printHelp();
    return 2;
}

int runSubcommand(const Command& command, const Args& args)
{
    const Command* subcommand = args.positional.empty() ? nullptr : findSubcommand(command, args.positional[0]);
    if (subcommand == nullptr) {
        std::string names;
        for (const Command& row : command.description->subcommands) {
            names += (names.empty() ? "" : "|") + std::string(row.name);
        }
        return fail("usage: thcli " + std::string(command.name) + " " + names +
                    " ...  (thcli help lists the arguments)");
    }
    return subcommand->run(args);
}

int dispatch(const Args& args)
{
    if (args.command.empty()) {
        return runHelp(args);
    }
    const Command* command = findCommand(args.command);
    if (command == nullptr) {
        return refuseUnknownCommand(args.command);
    }
    if (args.has("help")) {
        if (command->description->subcommands.empty() || args.positional.empty()) {
            printCommandHelp(*command, command->name);
            return 0;
        }
        const Command* subcommand = findSubcommand(*command, args.positional[0]);
        const std::string words = std::string(command->name) + " " + args.positional[0];
        if (subcommand == nullptr) {
            return refuseUnknownCommand(words);
        }
        printCommandHelp(*subcommand, words);
        return 0;
    }
    return command->run(args);
}

} // namespace th::cli
