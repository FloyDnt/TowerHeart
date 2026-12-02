// With --json a line of thcli gets exactly one JSON document on stdout,
// printed once the outcome is known: the document of its command, or the error
// document of a wrong call (exit 2), a failure (exit 1) or a fault of the tool
// (exit 1); stderr keeps its text.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "edit_builders.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace th;
using th::test::scratchFolder;
using th::test::cli::argsOf;
using th::test::cli::captured;
using th::test::cli::dispatched;
using th::test::cli::everyForm;
using th::test::cli::NamedForm;
using th::test::cli::Ran;

namespace {

/// The one document of a run: the whole of stdout parses as one JSON value.
json::Value documentOf(const std::string& out)
{
    INFO(out);
    Result<json::Value> document = json::parse(out);
    REQUIRE(document);
    return std::move(*document);
}

/// The first line of stderr that says `error: `, the text behind it; the first
/// line when none does. A progress counter may stand in front of it.
std::string errorLine(const std::string& error)
{
    const size_t at = error.find("error: ");
    const size_t start = at == std::string::npos ? 0 : at + 7;
    return error.substr(start, error.find('\n', start) - start);
}

/// The text up to its first byte outside ASCII: a message of the system comes
/// in the code page of the console on stderr and as UTF-8 in the document.
std::string asciiPart(const std::string& text)
{
    return text.substr(0, static_cast<size_t>(std::find_if(text.begin(), text.end(),
                                                           [](char c) { return static_cast<unsigned char>(c) > 127; }) -
                                              text.begin()));
}

std::vector<std::string> stringsOf(const json::Value& array)
{
    std::vector<std::string> out;
    for (const json::Value& item : array.asArray()) {
        out.push_back(item.asString());
    }
    return out;
}

/// The command or subcommand the form belongs to.
const cli::Command& commandOf(const NamedForm& named)
{
    const cli::Command* command = cli::findCommand(named.words.front());
    if (named.words.size() > 1) {
        command = cli::findSubcommand(*command, named.words[1]);
    }
    REQUIRE(command != nullptr);
    return *command;
}

/// The usage of each form of the command the form belongs to.
std::vector<std::string> usagesOf(const NamedForm& named)
{
    std::vector<std::string> usages;
    for (const cli::Form* form : cli::formsOf(commandOf(named))) {
        usages.emplace_back(form->usage);
    }
    return usages;
}

/// A line of the command that fits none of its forms: no argument, or more
/// than any form takes where a form needs none.
std::vector<std::string> wrongLine(const NamedForm& named)
{
    std::vector<std::string> line = named.words;
    const std::vector<const cli::Form*> forms = cli::formsOf(commandOf(named));
    if (std::any_of(forms.begin(), forms.end(), [](const cli::Form* form) {
            return form->arguments.empty() || !form->arguments.front().required;
        })) {
        line.insert(line.end(), cli::mostArguments(commandOf(named)) + 1, "x");
    }
    line.push_back("--json");
    return line;
}

bool takesJson(const cli::Form& form)
{
    return std::any_of(form.options.begin(), form.options.end(),
                       [](const cli::Option& option) { return option.name == cli::kJsonOption.name; });
}

/// A value of the kind for a line that reads nothing that is there: a path of
/// the scratch folder that does not exist, a number, a choice, a text.
std::string missingValue(cli::Kind kind, const std::filesystem::path& scratch, size_t at)
{
    switch (kind) {
    case cli::Kind::Number: return "1";
    case cli::Kind::Text: return "x";
    default: return file::toUtf8(scratch / ("missing_" + std::to_string(at)));
    }
}

/// The shortest line of the form with every value pointing at nothing: its
/// required arguments, its required options and the first option of each
/// group.
std::vector<std::string> missingFileLine(const NamedForm& named, const std::filesystem::path& scratch)
{
    std::vector<std::string> line = named.words;
    for (const cli::Argument& argument : named.form->arguments) {
        if (argument.required) {
            line.push_back(missingValue(argument.kind, scratch, line.size()));
        }
    }
    std::vector<std::string_view> groups;
    for (const cli::Option& option : named.form->options) {
        const bool first =
            !option.group.empty() && std::find(groups.begin(), groups.end(), option.group) == groups.end();
        if (!option.required && !first) {
            continue;
        }
        groups.push_back(option.group);
        line.push_back("--" + std::string(option.name));
        if (option.kind == cli::Kind::Choice) {
            line.emplace_back(option.choices.front());
        } else if (option.kind != cli::Kind::Flag) {
            line.push_back(missingValue(option.kind, scratch, line.size()));
        }
    }
    return line;
}

/// One run with a reply open, as the dispatch opens one for a line with
/// --json: what it printed and the exit code it ended with.
Ran replied(const std::function<int()>& run)
{
    Ran out;
    out.error = captured(stderr, "replied_error.txt", [&] {
        out.out = captured(stdout, "replied_out.txt", [&] {
            cli::JsonReply reply(true);
            out.code = reply.finish(run());
        });
    });
    return out;
}

} // namespace

TEST_CASE("a wrong line with --json answers with the error document of the refusal and its usage", "[cli]")
{
    for (const NamedForm& named : everyForm()) {
        INFO(named.form->id);
        const Ran run = dispatched(wrongLine(named));
        INFO(run.error);
        CHECK(run.code == 2);
        const json::Value error = documentOf(run.out).get("error");
        CHECK(error.get("kind").asString() == "usage");
        CHECK(error.get("message").asString() == errorLine(run.error));
        CHECK(error.get("form").isString());
        CHECK(stringsOf(error.get("usage")) == usagesOf(named));
    }
}

TEST_CASE("a line with --json that fails answers with the error document of the failure", "[cli]")
{
    const std::filesystem::path scratch = scratchFolder("th_cli_json_failed");
    // the help, the list and the search of the guide read no file; lab schema reads none either and fails on a
    // class it does not know, guide <page> on a page it does not have
    const std::map<std::string_view, std::vector<std::string>> added{{"lab.schema", {"--class", "nosuch"}}};
    size_t tried = 0;
    for (const NamedForm& named : everyForm()) {
        if (!takesJson(*named.form) || named.words.front() == "help" || named.form->id == "guide" ||
            named.form->id == "guide.search") {
            continue;
        }
        INFO(named.form->id);
        std::vector<std::string> line = missingFileLine(named, scratch);
        if (const auto extra = added.find(named.form->id); extra != added.end()) {
            line.insert(line.end(), extra->second.begin(), extra->second.end());
        }
        line.push_back("--json");
        const Ran run = dispatched(line);
        INFO(run.error);
        CHECK(run.code == 1);
        const json::Value document = documentOf(run.out);
        const json::Value& error = document.get("error");
        CHECK(error.get("kind").asString() == "failed");
        CHECK(asciiPart(error.get("message").asString()) == asciiPart(errorLine(run.error)));
        // no form hands over a document of its own before it fails on a file that is not there
        CHECK(document.size() == 1);
        ++tried;
    }
    CHECK(tried > 0);
    CHECK(std::filesystem::is_empty(scratch));
}

TEST_CASE("an unknown command and a refusal of the parser answer with the error document", "[cli]")
{
    const Ran unknown = dispatched({"frobnicate", "--json"});
    CHECK(unknown.code == 2);
    CHECK(unknown.error == "unknown command: frobnicate\n");
    const json::Value error = documentOf(unknown.out).get("error");
    CHECK(error.get("kind").asString() == "usage");
    CHECK(error.get("message").asString() == "unknown command: frobnicate");
    CHECK(error.get("form").isNull());
    CHECK(error.get("usage").asArray().empty());

    std::vector<std::string> words{"thcli", "dump", "--json", "file", "--depth"};
    std::vector<char*> argv;
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    cli::Args args;
    std::string out;
    const std::string stderrText = captured(stderr, "parse_json_error.txt", [&] {
        out = captured(stdout, "parse_json_out.txt",
                       [&] { args = cli::parseArgs(static_cast<int>(argv.size()), argv.data()); });
    });
    CHECK(args.exitCode == 2);
    const json::Value parsed = documentOf(out).get("error");
    CHECK(parsed.get("kind").asString() == "usage");
    CHECK(parsed.get("message").asString() == errorLine(stderrText));
    CHECK(parsed.get("form").isNull());
    CHECK(stringsOf(parsed.get("usage")) == usagesOf({{"dump"}, nullptr}));
}

TEST_CASE("an option a command asks for and does not list answers with the error document of kind internal", "[cli]")
{
    const cli::Args args = argsOf({"info", "x", "--json"});
    CHECK_FALSE(args.has("depth"));
    const Ran run = replied([&] { return cli::reportUndeclared(args, 0); });
    CHECK(run.code == 1);
    CHECK(run.error == "error: internal: thcli info asked for --depth, which its description does not list\n");
    const json::Value error = documentOf(run.out).get("error");
    CHECK(error.get("kind").asString() == "internal");
    CHECK(error.get("message").asString() == errorLine(run.error));
}

TEST_CASE("a reply prints one document: text beside it, two or none are faults, a failure joins it", "[cli]")
{
    json::Value document = json::Value::object();
    document.set("answer", 42);
    const Ran beside = replied([&] {
        cli::print("text\n");
        cli::printJson(document);
        return 0;
    });
    CHECK(beside.code == 1);
    CHECK(documentOf(beside.out).get("error").get("message").asString() ==
          "internal: text printed on stdout beside the JSON document: text");
    const Ran twice = replied([&] {
        cli::printJson(document);
        cli::printJson(document);
        return 0;
    });
    CHECK(twice.code == 1);
    CHECK(documentOf(twice.out).get("error").get("message").asString() ==
          "internal: 2 JSON documents printed for one line");
    const Ran none = replied([] { return 0; });
    CHECK(none.code == 1);
    CHECK(documentOf(none.out).get("error").get("kind").asString() == "internal");
    // a result and a failure: one document, `error` and the members of the result
    const Ran late = replied([&] {
        cli::printJson(document);
        return cli::fail("late");
    });
    CHECK(late.code == 1);
    CHECK(late.error == "error: late\n");
    const json::Value joined = documentOf(late.out);
    REQUIRE(joined.size() == 2);
    CHECK(joined.asObject().front().first == "error");
    CHECK(joined.get("error").get("kind").asString() == "failed");
    CHECK(joined.get("error").get("message").asString() == "late");
    CHECK(joined.get("answer").asInt() == 42);
    // a code other than 0 with no error said is a fault of the tool
    const Ran silent = replied([&] {
        cli::printJson(document);
        return 1;
    });
    CHECK(silent.code == 1);
    CHECK(documentOf(silent.out).get("error").get("message").asString() ==
          "internal: the run ended with 1 and gave no error");
}

TEST_CASE("lab rewrite of a copy that differs ends with 1, its members beside error", "[cli]")
{
    // four bytes behind the tail of a pack: the writer puts the payload size the reader saw
    Bytes data = th::test::packBytes(th::test::RuleList().add(19, Bytes{2, 0, 0, 0}), "Long Pack");
    data.insert(data.end(), {0, 0, 0, 0});
    const std::filesystem::path dir = scratchFolder("th_cli_json_rewrite");
    REQUIRE(file::writeAll(dir / "long.prp", data));
    const std::string source = file::toUtf8(dir / "long.prp");
    const Ran text = dispatched({"lab", "rewrite", source, "--out", file::toUtf8(dir / "text.prp")});
    CHECK(text.code == 1);
    CHECK(text.out.find("differs from the original at byte ") != std::string::npos);
    const Ran json = dispatched({"lab", "rewrite", source, "--out", file::toUtf8(dir / "json.prp"), "--json"});
    CHECK(json.code == 1);
    CHECK(json.error == text.error);
    REQUIRE(json.error.rfind("error: the copy differs from the original at byte ", 0) == 0);
    const json::Value document = documentOf(json.out);
    CHECK(document.get("error").get("kind").asString() == "failed");
    CHECK(document.get("error").get("message").asString() == errorLine(json.error));
    CHECK_FALSE(document.get("identical").asBool(true));
    CHECK(document.get("differsAt").isNumber());
    CHECK(document.get("written").asArray().size() == 1);
    std::filesystem::remove_all(dir);
}

namespace {

/// What parseArgs makes of a line: the arguments and what it printed.
struct Parsed
{
    cli::Args args;
    std::string out;
    std::string error;
};

Parsed parsedLine(std::vector<std::string> words)
{
    words.insert(words.begin(), "thcli");
    std::vector<char*> argv;
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    Parsed parsed;
    parsed.error = captured(stderr, "parsed_error.txt", [&] {
        parsed.out = captured(stdout, "parsed_out.txt",
                              [&] { parsed.args = cli::parseArgs(static_cast<int>(argv.size()), argv.data()); });
    });
    return parsed;
}

} // namespace

TEST_CASE("a token that starts with two dashes is never the value of the option in front of it", "[cli]")
{
    for (const std::vector<std::string>& line :
         std::vector<std::vector<std::string>>{{"dump", "f", "--depth", "--children", "3"},
                                               {"dump", "f", "--depth", "--nonsense"},
                                               {"map", "m.omp", "--root", "--json"},
                                               {"dump", "f", "--depth", "--json"},
                                               {"mod", "recipe", "f", "--game", "g", "--set", "--json", "--out", "o"},
                                               {"lab", "find", "f", "--text", "--json"}}) {
        const Parsed parsed = parsedLine(line);
        INFO(parsed.error);
        CHECK(parsed.args.exitCode == 2);
        // the token of two dashes behind the option is named as no value, with the spelling of one
        CHECK(parsed.error.find("' is missing an argument; a token that starts with two dashes is never its value: "
                                "a value that starts so goes as --") != std::string::npos);
        CHECK(parsed.error.find("\nusage: thcli " + line.front()) != std::string::npos);
        const bool asJson = std::find(line.begin(), line.end(), "--json") != line.end();
        CHECK(parsed.out.empty() != asJson);
        if (asJson) {
            const json::Value error = documentOf(parsed.out).get("error");
            CHECK(error.get("kind").asString() == "usage");
            CHECK(error.get("message").asString() == errorLine(parsed.error));
            CHECK_FALSE(error.get("usage").asArray().empty());
        }
    }
    // a value that starts with two dashes goes with =, one that starts with one dash stands alone
    const Parsed equals = parsedLine({"lab", "set", "f", "--walk", "1", "--value=--json", "--out", "o"});
    CHECK(equals.args.exitCode == -1);
    CHECK(equals.args.get("value") == "--json");
    const Parsed negative = parsedLine({"lab", "set", "f", "--walk", "1", "--value", "-1", "--out", "o"});
    CHECK(negative.args.exitCode == -1);
    CHECK(negative.args.get("value") == "-1");
    const Parsed i32 = parsedLine({"lab", "find", "f", "--i32", "-5"});
    CHECK(i32.args.exitCode == -1);
    CHECK(i32.args.get("i32") == "-5");
    CHECK(equals.out.empty());
}
