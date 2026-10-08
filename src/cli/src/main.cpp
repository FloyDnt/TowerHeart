#include "commands.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_WIN32)
// clang-format off
#include <windows.h>
#include <shellapi.h>
// clang-format on
#endif

namespace {

#if defined(_WIN32)
std::string wideToUtf8(const wchar_t* text)
{
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(size > 0 ? static_cast<size_t>(size - 1) : 0, '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    }
    return out;
}

/// argv is delivered in the process ANSI codepage on Windows, which mangles
/// non-ASCII paths; re-read the raw command line as UTF-16 instead.
std::vector<std::string> utf8CommandLineArgs()
{
    int wideArgc = 0;
    LPWSTR* wideArgv = CommandLineToArgvW(GetCommandLineW(), &wideArgc);
    std::vector<std::string> args;
    if (!wideArgv) {
        return args;
    }
    args.reserve(static_cast<size_t>(wideArgc));
    for (int i = 0; i < wideArgc; ++i) {
        args.push_back(wideToUtf8(wideArgv[i]));
    }
    LocalFree(wideArgv);
    return args;
}
#endif

} // namespace

int main(int argc, char** argv)
{
    using namespace th::cli;
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> owned = utf8CommandLineArgs();
    if (owned.empty()) {
        owned.assign(argv, argv + argc);
    }
    std::vector<char*> pointers;
    pointers.reserve(owned.size());
    for (std::string& a : owned) {
        pointers.push_back(a.data());
    }
    const Args args = parseArgs(static_cast<int>(pointers.size()), pointers.data());
#else
    const Args args = parseArgs(argc, argv);
#endif
    if (args.exitCode >= 0) {
        return args.exitCode;
    }
    if (args.has("verbose")) {
        th::log::setMinimumLevel(th::log::Level::Debug);
    } else if (args.has("quiet")) {
        th::log::setMinimumLevel(th::log::Level::Error);
    }
    if (args.has("log")) {
        const std::filesystem::path path = th::file::fromUtf8(args.get("log"));
        (void)th::log::addFileSink(path.parent_path().empty() ? std::filesystem::path(".") : path.parent_path(),
                                   th::file::toUtf8(path.stem()));
        th::log::info("cli", "thcli {}", args.command.empty() ? "help" : args.command);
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
    if (args.command == "cutscene") {
        return runCutscene(args);
    }
    if (args.command == "catalog") {
        return runCatalog(args);
    }
    if (args.command == "extract") {
        return runExtract(args);
    }
    if (args.command == "export") {
        return runExport(args);
    }
    if (args.command == "model") {
        return runModel(args);
    }
    if (args.command == "texture") {
        return runTexture(args);
    }
    if (args.command == "sound") {
        return runSound(args);
    }
    if (args.command == "video") {
        return runVideo(args);
    }
    if (args.command == "script") {
        return runScript(args);
    }
    if (args.command == "text") {
        return runText(args);
    }
    if (args.command == "quests") {
        return runQuests(args);
    }
    if (args.command == "shader") {
        return runShader(args);
    }
    if (args.command == "effect") {
        return runEffect(args);
    }
    if (args.command == "action") {
        return runAction(args);
    }
    if (args.command == "layout") {
        return runLayout(args);
    }
    if (args.command == "lab") {
        return runLab(args);
    }
    if (args.command == "mod") {
        return runMod(args);
    }
    std::fprintf(stderr, "unknown command: %s\n", args.command.c_str());
    runHelp(args);
    return 2;
}
