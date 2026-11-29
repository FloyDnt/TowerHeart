#pragma once

#include "cli_common.hpp"
#include "description.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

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
int runMaterial(const Args& args);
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
int runGuide(const Args& args);
int runServe(const Args& args);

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
extern const Description kMaterialDescription;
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
extern const Description kGuideDescription;
extern const Description kServeDescription;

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
/// command on stderr, nothing on stdout; exit code 2. `form` is the id of the
/// form nearest the line, empty for none.
int refuse(const Command& command, const std::string& message, std::string_view form = {});
/// The checks of a line before its command runs: a command and, for lab and
/// mod, a subcommand that exist; no option the forms of the command do not
/// take; no more arguments than a form takes; a number where an option takes
/// one; then a form of the command the line fits, whose id goes into
/// `args.forms`. The exit code of the refusal, which is printed; -1 when it
/// may run.
int checkCall(Args& args);

// --- the forms a line fits (forms.cpp) ---

/// What the forms of a command make of a line: the ids of those it fits, or
/// when it fits none the ids of the nearest and the reason it is refused.
struct FormFit
{
    std::vector<std::string_view> fitting;
    std::vector<std::string_view> nearest;
    std::string reason;
};

/// The line against every form of `running` (`given` arguments behind the
/// words that name it). A line fits a form when the count of its arguments
/// lies between the required ones and all of them, it gives no option the
/// form does not list (the common ones aside), every required option and of
/// every group exactly one. The nearest form of a line that fits none is the
/// one that leaves the fewest things the line gives untaken, then the one
/// that misses the fewest things it needs; forms that tie are all named.
[[nodiscard]] FormFit fitForms(const Command& running, std::string_view words, const Args& args, size_t given);
/// Whether the line gives the option: a flag or a text when it names it, a
/// value of another kind when that is not empty.
[[nodiscard]] bool isGiven(const Args& args, const Option& option);
/// "takes at most 2 arguments, 3 given", "takes no argument, 1 given".
[[nodiscard]] std::string argumentCountText(size_t most, size_t given);
/// An option the command asked for that its description does not list is a
/// fault of the tool: each is named on stderr and a run that went well ends
/// with exit code 1; otherwise `code`.
int reportUndeclared(const Args& args, int code);
/// Runs the subcommand of lab or mod the first argument names.
int runSubcommand(const Command& command, const Args& args);
/// Runs the command the line names: the help for none, the part of the help
/// of a command with `--help`, a wrong call refused with exit code 2. A line
/// that holds --json gets one JSON document on stdout whatever the outcome
/// (JsonReply).
int dispatch(const Args& args);

// --- the help, from the descriptions (help.cpp) ---

/// The width of a line of the help; only a word longer than it by itself
/// stands past it.
inline constexpr size_t kHelpWidth = 118;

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
