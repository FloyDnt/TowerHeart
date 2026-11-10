#pragma once

#include "cli_common.hpp"
#include "description.hpp"

#include <span>
#include <string>
#include <string_view>

namespace th::cli {

int runHelp(const Args& args);
int runScan(const Args& args);
int runInfo(const Args& args);
int runDump(const Args& args);
int runMap(const Args& args);
int runCutscene(const Args& args);
int runCatalog(const Args& args);
int runExtract(const Args& args);
int runExport(const Args& args);
int runModel(const Args& args);
int runTexture(const Args& args);
int runSound(const Args& args);
int runVideo(const Args& args);
int runScript(const Args& args);
int runText(const Args& args);
int runQuests(const Args& args);
int runShader(const Args& args);
int runEffect(const Args& args);
int runAction(const Args& args);
int runLayout(const Args& args);
int runLab(const Args& args);
int runMod(const Args& args);

// what the help and the manifest say of each command, in the file of the command
extern const Description kHelpDescription;
extern const Description kScanDescription;
extern const Description kInfoDescription;
extern const Description kDumpDescription;
extern const Description kMapDescription;
extern const Description kCutsceneDescription;
extern const Description kCatalogDescription;
extern const Description kExtractDescription;
extern const Description kExportDescription;
extern const Description kModelDescription;
extern const Description kTextureDescription;
extern const Description kSoundDescription;
extern const Description kVideoDescription;
extern const Description kScriptDescription;
extern const Description kTextDescription;
extern const Description kQuestsDescription;
extern const Description kShaderDescription;
extern const Description kEffectDescription;
extern const Description kActionDescription;
extern const Description kLayoutDescription;
extern const Description kLabDescription;
extern const Description kModDescription;

/// Every command in the order the help lists them.
[[nodiscard]] std::span<const Command> commandTable();
/// The command of that name; null for a name no command has.
[[nodiscard]] const Command* findCommand(std::string_view name);
/// What stderr says of a command no row names.
[[nodiscard]] std::string unknownCommandMessage(std::string_view name);
/// Refuses a name no command or subcommand has, as the line of an unknown
/// command is refused; the exit code.
int refuseUnknownCommand(std::string_view name);
/// Runs the subcommand of lab or mod the first argument names.
int runSubcommand(const Command& command, const Args& args);
/// Runs the command the line names: the help for none, `help` or `--help`,
/// an unknown name refused with exit code 2.
int dispatch(const Args& args);

// --- the help, from the descriptions (help.cpp) ---

/// The whole help: the head, then every form of every command.
void printHelp();
/// One command or subcommand alone: its forms, then each argument and option
/// of each form with its meaning. `words` is how the line names it.
void printCommandHelp(const Command& command, std::string_view words);

} // namespace th::cli
