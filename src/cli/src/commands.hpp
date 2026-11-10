#pragma once

#include "cli_common.hpp"

#include <span>
#include <string>
#include <string_view>

namespace th::cli {

int runScan(const Args& args);     // scan <game root>
int runInfo(const Args& args);     // info <file>
int runDump(const Args& args);     // dump <file> [--offset N] [--end N] [--depth N] [--children N]
int runMap(const Args& args);      // map <file.omp> [--entities] [--json] [--root <gameRoot>] [--csv <out.csv>]
int runCutscene(const Args& args); // cutscene <file.omp> [<body>] [--root <gameRoot>] [--lang l] [--source] [--json]
int runCatalog(const Args& args);  // catalog <game root> [--unknown] [--kind name]
int runExtract(const Args& args);  // extract <pack> <chunk> [<out>] | extract <pack> --all <outDir>
int runExport(const Args& args);   // export <game root> --out <dir> [--kind n] [--search t] [--layout mirror|flat]
                                   //        [--no-overwrite] [--dry-run] [--json]
int runModel(const Args& args);    // model <pack> <chunk> [--root <gameRoot>] [--json]
int runTexture(const Args& args);  // texture <pack> <chunk> [<out.tga>] [--face N] [--mip N] [--json]
int runSound(const Args& args);    // sound <pack> <chunk|name> [--json] | sound <file.mp3> [--json]
int runVideo(const Args& args);    // video <file.bik> [--json] | video <file.bik> --frame N <out.tga>
int runScript(const Args& args);   // script <file> [<name|chunk|index>] [--json]
int runText(const Args& args);     // text <gameRoot> [--table tag] [--key k] [--search t] [--lang l] [--json]
int runQuests(const Args& args);   // quests <gameRoot> [--lang language] [--json]
int runShader(const Args& args);   // shader <gameRoot|System.psp> [<name|chunk>] [--source] [--json]
int runEffect(const Args& args);   // effect <pack|gameRoot> [<name|chunk>] [--root <gameRoot>] [--json]
int runAction(
    const Args& args); // action <pack|gameRoot> [<name|chunk>] [--root <gameRoot>] [--slots] [--priorities] [--json]
int runLayout(const Args& args); // layout <pack|gameRoot> [<window>] [--root <gameRoot>] [--json]
int runLab(const Args& args);    // lab tree|hex|stats|diff|find - the format research bench
int runMod(const Args& args);    // mod apply|recipe - edited files and their recipes in a mod folder
int runHelp(const Args& args);

// the lines each command adds to `thcli help`, in the file of the command
void helpScan();
void helpInfo();
void helpDump();
void helpMap();
void helpCutscene();
void helpCatalog();
void helpExtract();
void helpExport();
void helpModel();
void helpTexture();
void helpSound();
void helpVideo();
void helpScript();
void helpText();
void helpQuests();
void helpShader();
void helpEffect();
void helpAction();
void helpLayout();
void helpLab();
void helpMod();

/// One top level command: the word that names it, what runs it and its lines
/// of the help.
struct Command
{
    std::string_view name;
    int (*run)(const Args& args) = nullptr;
    void (*help)() = nullptr;
};

/// Every command in the order the help lists them.
[[nodiscard]] std::span<const Command> commandTable();
/// The command of that name; null for a name no command has.
[[nodiscard]] const Command* findCommand(std::string_view name);
/// What stderr says of a command no row names, before the help is printed.
[[nodiscard]] std::string unknownCommandMessage(std::string_view name);
/// Runs the command the line names: the help for none, `help` or `--help`,
/// an unknown name refused with the help and exit code 2.
int dispatch(const Args& args);

} // namespace th::cli
