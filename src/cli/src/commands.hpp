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

    [[nodiscard]] bool has(const std::string& key) const;
    [[nodiscard]] std::string get(const std::string& key, const std::string& fallback = {}) const;
    [[nodiscard]] long long getInt(const std::string& key, long long fallback) const;
};

[[nodiscard]] Args parseArgs(int argc, char** argv);

int runScan(const Args& args);    // scan <game root>
int runInfo(const Args& args);    // info <file>
int runDump(const Args& args);    // dump <file> [--offset N] [--end N] [--depth N] [--children N]
int runMap(const Args& args);     // map <file.omp> [--entities]
int runCatalog(const Args& args); // catalog <game root> [--unknown] [--kind name]
int runHelp(const Args& args);

} // namespace th::cli
