#include "commands.hpp"

#include <th/core/log.hpp>

#include <cstdio>

int main(int argc, char** argv)
{
    using namespace th::cli;
    const Args args = parseArgs(argc, argv);
    if (args.has("verbose")) {
        th::log::setMinimumLevel(th::log::Level::Debug);
    }
    if (args.command.empty() || args.command == "help" || args.has("help")) {
        return runHelp(args);
    }
    if (args.command == "scan") {
        return runScan(args);
    }
    if (args.command == "info") {
        return runInfo(args);
    }
    if (args.command == "dump") {
        return runDump(args);
    }
    if (args.command == "map") {
        return runMap(args);
    }
    if (args.command == "catalog") {
        return runCatalog(args);
    }
    std::fprintf(stderr, "unknown command: %s\n", args.command.c_str());
    runHelp(args);
    return 2;
}
