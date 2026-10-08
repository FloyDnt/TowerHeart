#pragma once

#include <string>
#include <vector>

namespace th::cli {

/// Parsed command line: `thcli <command> [positional...] [--key value] [--flag]`.
struct Args
{
    std::string command;
    std::vector<std::string> positional;
    std::vector<std::pair<std::string, std::string>> options;

    /// Set by parseArgs() when the command line itself is invalid (unknown option,
    /// missing value); the error is already printed to stderr and main() should
    /// return this code without running any command. -1 means "parsed fine".
    int exitCode = -1;

    [[nodiscard]] bool has(const std::string& key) const;
    [[nodiscard]] std::string get(const std::string& key, const std::string& fallback = {}) const;
    /// Every value of an option given more than once (--set), in order.
    [[nodiscard]] std::vector<std::string> getAll(const std::string& key) const;
    [[nodiscard]] long long getInt(const std::string& key, long long fallback) const;
};

[[nodiscard]] Args parseArgs(int argc, char** argv);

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

} // namespace th::cli
