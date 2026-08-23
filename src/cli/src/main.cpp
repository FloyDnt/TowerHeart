#include "commands.hpp"

#include <th/core/log.hpp>

#include <cstdio>
#include <filesystem>

int main(int argc, char** argv)
{
    using namespace th::cli;
    const Args args = parseArgs(argc, argv);
    if (args.has("verbose")) {
        th::log::setMinimumLevel(th::log::Level::Debug);
    } else if (args.has("quiet")) {
        th::log::setMinimumLevel(th::log::Level::Error);
    }
    if (args.has("log")) {
        const std::filesystem::path path = args.get("log");
        (void)th::log::addFileSink(path.parent_path().empty() ? std::filesystem::path(".") : path.parent_path(),
                                   path.stem().string());
    }
    th::log::info("cli", "thcli {}", args.command.empty() ? "help" : args.command);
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
