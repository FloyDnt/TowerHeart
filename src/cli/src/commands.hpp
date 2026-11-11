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
/// The row whose description a line follows: the command (the help for
/// none), or for lab and mod the subcommand when `subcommand` names one.
[[nodiscard]] const Command* findDescribed(std::string_view command, std::string_view subcommand);
/// What stderr says of a command no row names.
[[nodiscard]] std::string unknownCommandMessage(std::string_view name);
/// Refuses a name no command or subcommand has: its message alone on stderr,
/// exit code 2.
int refuseUnknownCommand(std::string_view name);
/// A wrong call: `error: <message>` and the usage of every form of the
/// command on stderr, nothing on stdout; exit code 2.
int refuse(const Command& command, const std::string& message);
/// A call its command finds wrong, refused with the usage of the command the
/// line names.
int refuseCall(const Args& args, const std::string& message);
/// `<words> needs ...`: what the form of that id needs and the line does not
/// give, its required arguments and options and a group none of whose options
/// is given.
[[nodiscard]] std::string missingFrom(const Args& args, std::string_view formId);
/// The checks of a line before its command runs: a command and, for lab and
/// mod, a subcommand that exist; no option the forms of the command do not
/// take; no more arguments than a form takes; a number where an option takes
/// one. The exit code of the refusal, which is printed; -1 when it may run.
int checkCall(const Args& args);
/// An option the command asked for that its description does not list is a
/// fault of the tool: each is named on stderr and a run that went well ends
/// with exit code 1; otherwise `code`.
int reportUndeclared(const Args& args, int code);
/// Runs the subcommand of lab or mod the first argument names.
int runSubcommand(const Command& command, const Args& args);
/// Runs the command the line names: the help for none, the part of the help
/// of a command with `--help`, a wrong call refused with exit code 2.
int dispatch(const Args& args);

// --- the help, from the descriptions (help.cpp) ---

/// The whole help: the head, then every form of every command.
void printHelp();
/// One command or subcommand alone: its forms, then each argument and option
/// of each form with its meaning. `words` is how the line names it.
void printCommandHelp(const Command& command, std::string_view words);
/// The usage of every form of the command, one per line, `usage: ` before
/// the first.
[[nodiscard]] std::string usageText(const Command& command);

// --- the manifest, from the descriptions (manifest.cpp) ---

/// What `thcli help --json` prints: the tool, its version and contract, the
/// exit codes, the kinds, the common options and every command.
[[nodiscard]] json::Value manifestJson();
/// One command or subcommand as the manifest holds it.
[[nodiscard]] json::Value commandJson(const Command& command);

} // namespace th::cli
