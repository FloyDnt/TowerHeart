// A line of thcli checked before its command runs: the options read the way
// the descriptions declare them, a wrong call refused with exit code 2 and
// the usage of the command on stderr, and an option a command asks for that
// its description does not list caught as a fault of the tool.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using th::test::scratchFolder;
using th::test::cli::argsOf;
using th::test::cli::captured;
using th::test::cli::dispatched;
using th::test::cli::Ran;

namespace {

/// The lines parsed alone, for a line the parser refuses.
cli::Args parsed(std::vector<std::string> words)
{
    words.insert(words.begin(), "thcli");
    std::vector<char*> argv;
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    return cli::parseArgs(static_cast<int>(argv.size()), argv.data());
}

/// A file of a scratch folder the refusals are tried on.
std::string scratchFile(const std::string& folder)
{
    const std::filesystem::path path = scratchFolder(folder) / "file.bin";
    REQUIRE(file::writeAll(path, Bytes{1, 2, 3, 4}));
    return file::toUtf8(path);
}

bool needsAnArgument(const cli::Command& command)
{
    for (const cli::Form* form : cli::formsOf(command)) {
        if (form->arguments.empty() || !form->arguments.front().required) {
            return false;
        }
    }
    return true;
}

void checkRefusedWithUsage(const Ran& run, const cli::Command& command)
{
    INFO(run.error);
    CHECK(run.code == 2);
    CHECK(run.out.empty());
    CHECK(run.error.rfind("error: ", 0) == 0);
    CHECK(run.error.find(cli::usageText(command)) != std::string::npos);
}

} // namespace

TEST_CASE("a command that needs an argument, given none, is refused with the usage of its forms", "[cli]")
{
    size_t tried = 0;
    for (const cli::Command& command : cli::commandTable()) {
        if (command.description->subcommands.empty()) {
            if (needsAnArgument(command)) {
                INFO(command.name);
                checkRefusedWithUsage(dispatched({std::string(command.name)}), command);
                ++tried;
            }
            continue;
        }
        for (const cli::Command& subcommand : command.description->subcommands) {
            if (needsAnArgument(subcommand)) {
                INFO(command.name << " " << subcommand.name);
                checkRefusedWithUsage(dispatched({std::string(command.name), std::string(subcommand.name)}),
                                      subcommand);
                ++tried;
            }
        }
    }
    CHECK(tried == 35);
}

TEST_CASE("an option of another command is refused by name, the help of the command named", "[cli]")
{
    const std::string path = scratchFile("th_cli_call_option");
    const Ran run = dispatched({"info", path, "--depth", "3"});
    checkRefusedWithUsage(run, *cli::findCommand("info"));
    CHECK(run.error.rfind("error: info takes no option --depth; thcli help info lists what it takes\n", 0) == 0);
    // an option no description knows is refused the same way
    const Ran unknown = dispatched({"info", path, "--nonsense"});
    checkRefusedWithUsage(unknown, *cli::findCommand("info"));
    CHECK(unknown.error.find("info takes no option --nonsense") != std::string::npos);
}

TEST_CASE("an option of another command with --json is refused with the error document", "[cli]")
{
    const std::string path = scratchFile("th_cli_call_json");
    const Ran run = dispatched({"info", path, "--depth", "3", "--json"});
    INFO(run.error);
    CHECK(run.code == 2);
    CHECK(run.error.rfind("error: info takes no option --depth; thcli help info lists what it takes\n", 0) == 0);
    CHECK(run.error.find(cli::usageText(*cli::findCommand("info"))) != std::string::npos);
    Result<json::Value> document = json::parse(run.out);
    REQUIRE(document);
    const json::Value& error = document->get("error");
    CHECK(error.get("kind").asString() == "usage");
    CHECK(error.get("message").asString() == "info takes no option --depth; thcli help info lists what it takes");
    CHECK(error.get("form").asString() == "info");
    REQUIRE(error.get("usage").asArray().size() == 1);
    CHECK(error.get("usage").asArray()[0].asString() == "thcli info <file> [--json]");
}

TEST_CASE("more arguments than any form takes are refused", "[cli]")
{
    const std::string path = scratchFile("th_cli_call_count");
    const Ran run = dispatched({"info", path, "extra"});
    checkRefusedWithUsage(run, *cli::findCommand("info"));
    CHECK(run.error.rfind("error: info takes at most 1 argument, 2 given\n", 0) == 0);
    const Ran schema = dispatched({"lab", "schema", "extra"});
    checkRefusedWithUsage(schema, *cli::findSubcommand(*cli::findCommand("lab"), "schema"));
    CHECK(schema.error.rfind("error: lab schema takes no argument, 1 given\n", 0) == 0);
}

TEST_CASE("a value of the kind number that is not a whole number is refused", "[cli]")
{
    const std::string path = scratchFile("th_cli_call_number");
    for (const std::string value : {"abc", "12abc", "", "0x", "0x1g", "1.5", " 12", "99999999999999999999"}) {
        INFO(value);
        const Ran run = dispatched({"dump", path, "--depth", value});
        checkRefusedWithUsage(run, *cli::findCommand("dump"));
        CHECK(run.error.rfind("error: --depth takes a number, not \"" + value + "\"\n", 0) == 0);
    }
    for (const std::string value : {"0x2", "08", "010"}) {
        cli::Args line = argsOf({"dump", path, "--depth", value});
        CHECK(cli::checkCall(line) == -1);
    }
}

TEST_CASE("a number is decimal, or hexadecimal behind 0x, and a leading zero makes no octal", "[cli]")
{
    CHECK(cli::readNumber("12") == 12);
    CHECK(cli::readNumber("010") == 10);
    CHECK(cli::readNumber("08") == 8);
    CHECK(cli::readNumber("0") == 0);
    CHECK(cli::readNumber("0x10") == 16);
    CHECK(cli::readNumber("0X1f") == 31);
    CHECK(cli::readNumber("-3") == -3);
    CHECK(cli::readNumber("+7") == 7);
    CHECK(cli::readNumber("-0x10") == -16);
    CHECK(cli::readNumber("9223372036854775807") == 9223372036854775807LL);
    CHECK(cli::readNumber("-9223372036854775808") == -9223372036854775807LL - 1);
    for (const std::string_view refused :
         {"", "-", "+", "0x", "1.5", "1e3", "--3", "+-3", "0x-5", " 12", "12 ", "0b101", "9223372036854775808"}) {
        INFO(refused);
        CHECK_FALSE(cli::readNumber(refused));
    }
}

TEST_CASE("lab and mod without a subcommand or with an unknown one are refused", "[cli]")
{
    for (const std::string command : {"lab", "mod"}) {
        INFO(command);
        const cli::Command* row = cli::findCommand(command);
        REQUIRE(row != nullptr);
        const Ran alone = dispatched({command});
        checkRefusedWithUsage(alone, *row);
        CHECK(alone.error.rfind("error: " + command + " needs a subcommand: ", 0) == 0);
        const Ran bogus = dispatched({command, "bogus"});
        checkRefusedWithUsage(bogus, *row);
        CHECK(bogus.error.rfind("error: unknown subcommand: " + command + " bogus\n", 0) == 0);
    }
}

TEST_CASE("the parser reads an option the way the command of the line declares it", "[cli]")
{
    const std::string path = scratchFile("th_cli_call_parse");
    // --text carries a string for lab and nothing for export
    const cli::Args find = argsOf({"lab", "find", path, "--text", "green"});
    CHECK(find.positional == std::vector<std::string>{"find", path});
    CHECK(find.get("text") == "green");
    const cli::Args exported = argsOf({"export", "root", "--text", "--out", "dir"});
    CHECK(exported.positional == std::vector<std::string>{"root"});
    CHECK(exported.get("text") == "true");
    CHECK(exported.get("out") == "dir");
    // the last value of an option given twice counts
    CHECK(argsOf({"dump", path, "--depth", "2", "--depth", "3"}).get("depth") == "3");
    // a repeatable option keeps every value whole, commas and all
    const cli::Args recipe =
        argsOf({"mod", "recipe", "f", "--set", "walk=60/44 1,2", "--set=walk=19 1", "--game", "g", "--out", "o"});
    CHECK(recipe.getAll("set") == std::vector<std::string>{"walk=60/44 1,2", "walk=19 1"});
    // the row the line follows
    CHECK(recipe.described == cli::findSubcommand(*cli::findCommand("mod"), "recipe"));
    CHECK(argsOf({"info", path}).described == cli::findCommand("info"));
    CHECK(argsOf({}).described == cli::findCommand("help"));
}

TEST_CASE("the parser refuses a value an option lacks with the usage of the command", "[cli]")
{
    for (const std::vector<std::string>& words :
         std::vector<std::vector<std::string>>{{"dump", "f", "--depth"}, {"mod", "recipe", "f", "--set"}}) {
        cli::Args args;
        const std::string error = captured(stderr, "parse_error.txt", [&] { args = parsed(words); });
        CHECK(args.exitCode == 2);
        CHECK(error.find("is missing an argument") != std::string::npos);
        CHECK(error.find("usage: thcli " + words[0]) != std::string::npos);
    }
}

TEST_CASE("a value that starts with two dashes is refused with the spelling that carries it", "[cli]")
{
    // guide --search "--calls": the token is never the value; the reason names --search=<text>
    cli::Args args;
    const std::string error =
        captured(stderr, "parse_error.txt", [&] { args = parsed({"guide", "--search", "--calls"}); });
    CHECK(args.exitCode == 2);
    CHECK(error.find("Option 'search' is missing an argument; a token that starts with two dashes is never its "
                     "value: a value that starts so goes as --search=<text>") != std::string::npos);
    const cli::Args spelled = argsOf({"guide", "--search=--calls"});
    CHECK(spelled.exitCode == -1);
    CHECK(spelled.get("search") == "--calls");
    // a value missing at the end of the line keeps the short reason
    const std::string bare = captured(stderr, "parse_error.txt", [&] { args = parsed({"guide", "--search"}); });
    CHECK(bare.find("Option 'search' is missing an argument\n") != std::string::npos);
}

TEST_CASE("an option a command asks for that its description does not list is a fault of the tool", "[cli]")
{
    const std::string path = scratchFile("th_cli_call_drift");
    const cli::Args args = argsOf({"info", path});
    CHECK_FALSE(args.has("json"));
    CHECK_FALSE(args.has("verbose"));
    CHECK(args.undeclared->empty());
    CHECK_FALSE(args.has("depth"));
    CHECK(args.getInt("depth", 6) == 6);
    // a copy shares what was asked, as info shares it with the map it runs
    cli::Args copy = args;
    copy.described = cli::findCommand("map");
    CHECK_FALSE(copy.has("entities"));
    CHECK(*args.undeclared == std::vector<std::string>{"depth", "depth"});
    int code = 0;
    const std::string error = captured(stderr, "drift_error.txt", [&] { code = cli::reportUndeclared(args, 0); });
    CHECK(code == 1);
    CHECK(error == "error: internal: thcli info asked for --depth, which its description does not list\n");
    CHECK(captured(stderr, "drift_failed.txt", [&] { code = cli::reportUndeclared(args, 2); }) == error);
    CHECK(code == 2);
}

TEST_CASE("a value behind = may hold a line break, and the last value of an option given twice counts", "[cli]")
{
    const std::string lf(1, static_cast<char>(10));
    const std::string cr(1, static_cast<char>(13));
    const std::string tab(1, static_cast<char>(9));
    const std::string text = "a" + lf + "b" + cr + "c" + tab + "d";
    const cli::Args set = argsOf({"lab", "set", "f.psp", "--walk=1" + lf + "2", "--value=" + text, "--out", "o"});
    CHECK(set.get("walk") == "1" + lf + "2");
    CHECK(set.get("value") == text);
    CHECK(argsOf({"lab", "set", "f.psp", "--walk", "1", "--value=--x" + lf, "--out", "o"}).get("value") == "--x" + lf);
    CHECK(argsOf({"lab", "schema", "--class=a" + lf, "--class", "b"}).get("class") == "b");
    CHECK(argsOf({"lab", "schema", "--class", "b", "--class=a" + lf}).get("class") == "a" + lf);
    // a repeatable option keeps each value in order
    CHECK(argsOf({"mod", "recipe", "f", "--game", "g", "--set=x" + cr + lf + "y", "--set", "z", "--out", "o"})
              .getAll("set") == std::vector<std::string>{"x" + cr + lf + "y", "z"});
    // an argument holds one as it is
    CHECK(argsOf({"sound", "p.prp", "a" + lf + "b"}).positional.back() == "a" + lf + "b");
}
