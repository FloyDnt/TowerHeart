// The manifest of thcli, `thcli help --json`: one document a script or a
// program that drives the tool reads the commands from, made of the
// descriptions alone, and the part of one command equal to its place in it.

#include "cli_builders.hpp"
#include "commands.hpp"

#include <th/core/json.hpp>
#include <th/core/version.hpp>

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

using namespace th;
using th::test::cli::argsOf;
using th::test::cli::captured;

namespace {

/// What a line of the help command prints, parsed.
json::Value printed(const std::vector<std::string>& words)
{
    int code = -1;
    const std::string out = captured(stdout, "manifest.txt", [&] { code = cli::dispatch(argsOf(words)); });
    REQUIRE(code == 0);
    Result<json::Value> document = json::parse(out);
    REQUIRE(document);
    return *document;
}

std::vector<std::string> names(const json::Value& array, std::string_view member)
{
    std::vector<std::string> found;
    for (const json::Value& item : array.asArray()) {
        found.push_back(item.get(member).asString());
    }
    return found;
}

std::vector<std::string> formIds(const cli::Command& command)
{
    std::vector<std::string> ids;
    for (const cli::Form& form : command.description->forms) {
        ids.emplace_back(form.id);
    }
    return ids;
}

/// Every form of the manifest, those of the subcommands too.
std::vector<const json::Value*> formsOf(const json::Value& manifest)
{
    std::vector<const json::Value*> forms;
    for (const json::Value& command : manifest.get("commands").asArray()) {
        for (const json::Value& form : command.get("forms").asArray()) {
            forms.push_back(&form);
        }
        for (const json::Value& subcommand : command.get("subcommands").asArray()) {
            for (const json::Value& form : subcommand.get("forms").asArray()) {
                forms.push_back(&form);
            }
        }
    }
    return forms;
}

bool isOutput(const json::Value& term)
{
    return term.get("kind").asString() == "out-file" || term.get("kind").asString() == "out-folder";
}

} // namespace

TEST_CASE("a form that writes always writes: what it writes is required, but where a default stands in", "[cli]")
{
    const json::Value manifest = printed({"help", "--json"});
    std::vector<std::string> optional;
    for (const json::Value* form : formsOf(manifest)) {
        const std::string id = form->get("id").asString();
        INFO(id);
        bool names = false;
        for (const json::Value& argument : form->get("arguments").asArray()) {
            names = names || isOutput(argument);
            if (isOutput(argument) && !argument.get("required").asBool()) {
                optional.push_back(id + " " + argument.get("spelling").asString());
            }
        }
        for (const json::Value& option : form->get("options").asArray()) {
            names = names || isOutput(option);
            if (isOutput(option) && !option.get("required").asBool()) {
                optional.push_back(id + " --" + option.get("name").asString());
            }
        }
        CHECK(form->get("writes").asBool() == names);
    }
    // extract writes the record under its chunk in the current folder when <out> is left out
    CHECK(optional == std::vector<std::string>{"extract.one <out>"});
}

TEST_CASE("the manifest names the tool, its contract and every command of the table", "[cli]")
{
    const json::Value manifest = printed({"help", "--json"});
    REQUIRE(manifest.isObject());
    CHECK(manifest.get("tool").asString() == "thcli");
    CHECK(manifest.get("version").asString() == kVersionString);
    CHECK(manifest.get("contract").asInt() == cli::kContract);
    CHECK(manifest.get("contract").asInt() == 19);
    std::vector<long long> codes;
    for (const json::Value& code : manifest.get("exitCodes").asArray()) {
        codes.push_back(code.get("code").asInt());
        CHECK_FALSE(code.get("meaning").asString().empty());
    }
    CHECK(codes == std::vector<long long>{0, 1, 2});
    CHECK(names(manifest.get("kinds"), "name") == std::vector<std::string>{"flag", "game-root", "file", "file-or-root",
                                                                           "folder", "file-chunk", "cache", "out-file",
                                                                           "out-folder", "number", "text", "choice"});
    CHECK(names(manifest.get("commonOptions"), "name") == std::vector<std::string>{"verbose", "quiet", "log", "help"});

    const json::Value::Array& commands = manifest.get("commands").asArray();
    REQUIRE(commands.size() == cli::commandTable().size());
    for (size_t i = 0; i < commands.size(); ++i) {
        const cli::Command& command = cli::commandTable()[i];
        INFO(command.name);
        CHECK(commands[i].get("name").asString() == command.name);
        CHECK(commands[i].get("summary").asString() == command.description->summary);
        CHECK(names(commands[i].get("forms"), "id") == formIds(command));
        const json::Value::Array& subcommands = commands[i].get("subcommands").asArray();
        REQUIRE(subcommands.size() == command.description->subcommands.size());
        for (size_t j = 0; j < subcommands.size(); ++j) {
            const cli::Command& subcommand = command.description->subcommands[j];
            CHECK(subcommands[j].get("name").asString() == subcommand.name);
            CHECK(names(subcommands[j].get("forms"), "id") == formIds(subcommand));
            CHECK(subcommands[j].get("subcommands").asArray().empty());
        }
    }
}

TEST_CASE("json is true for exactly the forms whose options hold it, writes for those that name what they write",
          "[cli]")
{
    const json::Value manifest = printed({"help", "--json"});
    size_t forms = 0;
    size_t withJson = 0;
    const auto checkForm = [&](const json::Value& form) {
        INFO(form.get("id").asString());
        bool holdsJson = false;
        for (const json::Value& option : form.get("options").asArray()) {
            holdsJson = holdsJson || option.get("name").asString() == "json";
            CHECK((option.get("kind").asString() == "flag") == option.get("placeholder").asString().empty());
            CHECK((option.get("kind").asString() == "choice") == !option.get("choices").asArray().empty());
        }
        CHECK(form.get("json").asBool() == holdsJson);
        CHECK(form.get("writes").asBool() == !form.get("written").asArray().empty());
        for (const json::Value& argument : form.get("arguments").asArray()) {
            CHECK_FALSE(argument.get("spelling").asString().empty());
        }
        ++forms;
        withJson += holdsJson ? 1 : 0;
    };
    for (const json::Value& command : manifest.get("commands").asArray()) {
        for (const json::Value& form : command.get("forms").asArray()) {
            checkForm(form);
        }
        for (const json::Value& subcommand : command.get("subcommands").asArray()) {
            for (const json::Value& form : subcommand.get("forms").asArray()) {
                checkForm(form);
            }
        }
    }
    CHECK(forms == 66);
    // every form takes --json but the two of serve, whose stdout carries the messages of the protocol
    CHECK(withJson == forms - 2);
}

TEST_CASE("the manifest of one command or subcommand equals its part of the whole", "[cli]")
{
    const json::Value manifest = printed({"help", "--json"});
    const json::Value::Array& commands = manifest.get("commands").asArray();
    for (size_t i = 0; i < commands.size(); ++i) {
        const std::string name = commands[i].get("name").asString();
        INFO(name);
        const std::string whole = json::stringify(commands[i]);
        CHECK(json::stringify(printed({"help", name, "--json"})) == whole);
        CHECK(json::stringify(printed({name, "--help", "--json"})) == whole);
        for (const json::Value& subcommand : commands[i].get("subcommands").asArray()) {
            const std::string sub = subcommand.get("name").asString();
            INFO(sub);
            CHECK(json::stringify(printed({"help", name, sub, "--json"})) == json::stringify(subcommand));
            CHECK(json::stringify(printed({name, sub, "--help", "--json"})) == json::stringify(subcommand));
        }
    }
}
