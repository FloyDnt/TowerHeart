#include "commands.hpp"

#include <th/core/version.hpp>

#include <algorithm>
#include <cstdio>

namespace th::cli {
namespace {

/// The order of the help; a name of the command line is looked up here.
constexpr Command kCommands[] = {
    {"scan", runScan, helpScan},
    {"info", runInfo, helpInfo},
    {"dump", runDump, helpDump},
    {"map", runMap, helpMap},
    {"cutscene", runCutscene, helpCutscene},
    {"catalog", runCatalog, helpCatalog},
    {"extract", runExtract, helpExtract},
    {"export", runExport, helpExport},
    {"model", runModel, helpModel},
    {"texture", runTexture, helpTexture},
    {"sound", runSound, helpSound},
    {"video", runVideo, helpVideo},
    {"script", runScript, helpScript},
    {"text", runText, helpText},
    {"quests", runQuests, helpQuests},
    {"shader", runShader, helpShader},
    {"effect", runEffect, helpEffect},
    {"action", runAction, helpAction},
    {"layout", runLayout, helpLayout},
    {"lab", runLab, helpLab},
    {"mod", runMod, helpMod},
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

int runHelp(const Args&)
{
    line("{} {} - command line tool", kProductName, kVersionString);
    line("");
    line("  common options: --verbose  --quiet  --log <file>");
    line("");
    for (const Command& command : commandTable()) {
        command.help();
    }
    return 0;
}

int dispatch(const Args& args)
{
    if (args.command.empty() || args.command == "help" || args.has("help")) {
        return runHelp(args);
    }
    if (const Command* command = findCommand(args.command)) {
        return command->run(args);
    }
    std::fputs(unknownCommandMessage(args.command).c_str(), stderr);
    runHelp(args);
    return 2;
}

} // namespace th::cli
