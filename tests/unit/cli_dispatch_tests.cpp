#include "commands.hpp"
#include "test_env.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#define TH_DUP _dup
#define TH_DUP2 _dup2
#define TH_CLOSE _close
#define TH_FILENO _fileno
#else
#include <unistd.h>
#define TH_DUP dup
#define TH_DUP2 dup2
#define TH_CLOSE close
#define TH_FILENO fileno
#endif

namespace {

/// What `run` writes to `stream` (stdout or stderr), caught in a file of the
/// scratch folder: the commands print through the C streams.
std::string captured(std::FILE* stream, const std::string& name, const std::function<void()>& run)
{
    const std::filesystem::path path = th::test::scratchFolder("cli_dispatch") / name;
    std::FILE* sink = std::fopen(path.string().c_str(), "wb");
    REQUIRE(sink != nullptr);
    std::fflush(stream);
    const int saved = TH_DUP(TH_FILENO(stream));
    TH_DUP2(TH_FILENO(sink), TH_FILENO(stream));
    run();
    std::fflush(stream);
    TH_DUP2(saved, TH_FILENO(stream));
    TH_CLOSE(saved);
    std::fclose(sink);
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    // the C streams of a console write a line end as CR LF
    std::string out = text.str();
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return out;
}

/// The command words of the help, in the order they first appear: the word
/// behind `thcli ` at the start of a line.
std::vector<std::string> helpCommands(const std::string& help)
{
    std::vector<std::string> names;
    std::istringstream lines(help);
    const std::string lead = "  thcli ";
    for (std::string row; std::getline(lines, row);) {
        if (row.rfind(lead, 0) != 0) {
            continue;
        }
        const std::string rest = row.substr(lead.size());
        const std::string name = rest.substr(0, rest.find(' '));
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    }
    return names;
}

} // namespace

TEST_CASE("every command the help names maps to a run function, in the order of the help", "[cli]")
{
    const std::string help = captured(stdout, "help.txt", [] { CHECK(th::cli::runHelp({}) == 0); });
    const std::vector<std::string> named = helpCommands(help);
    REQUIRE(named.size() == 21);
    std::vector<std::string> table;
    for (const th::cli::Command& command : th::cli::commandTable()) {
        table.emplace_back(command.name);
        CHECK(command.run != nullptr);
        CHECK(command.help != nullptr);
    }
    CHECK(table == named);
    for (const std::string& name : named) {
        INFO(name);
        const th::cli::Command* command = th::cli::findCommand(name);
        REQUIRE(command != nullptr);
        CHECK(command->name == name);
    }
}

TEST_CASE("an unknown command is refused with its message and the help", "[cli]")
{
    CHECK(th::cli::findCommand("frobnicate") == nullptr);
    CHECK(th::cli::findCommand("") == nullptr);
    th::cli::Args args;
    args.command = "frobnicate";
    int code = 0;
    std::string help;
    const std::string error = captured(stderr, "unknown_error.txt", [&] {
        help = captured(stdout, "unknown_help.txt", [&] { code = th::cli::dispatch(args); });
    });
    CHECK(code == 2);
    CHECK(error == "unknown command: frobnicate\n");
    CHECK(error == th::cli::unknownCommandMessage("frobnicate"));
    CHECK(help == captured(stdout, "help_again.txt", [] { th::cli::runHelp({}); }));
}
