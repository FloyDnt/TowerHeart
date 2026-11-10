#include "cli_builders.hpp"
#include "commands.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <sstream>
#include <string>
#include <vector>

using th::test::cli::captured;

namespace {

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
    REQUIRE(named.size() == 22);
    std::vector<std::string> table;
    for (const th::cli::Command& command : th::cli::commandTable()) {
        table.emplace_back(command.name);
        CHECK(command.run != nullptr);
        CHECK(command.description != nullptr);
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
