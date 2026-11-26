// The tools of the protocol server made from the descriptions of the forms:
// which forms are tools with and without a work folder, their names, and the
// input schema of each: a property per argument and option, none for what the
// server gives itself.

#include "serve_tools.hpp"

#include <th/core/json.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

using namespace th;
using cli::Kind;

namespace {

cli::ServeFolders readingOnly()
{
    return {"C:/game", std::nullopt, {}};
}

cli::ServeFolders withWork()
{
    return {"C:/game", std::filesystem::path("C:/work"), {}};
}

const cli::Tool& toolNamed(const std::vector<cli::Tool>& tools, std::string_view name)
{
    const auto found =
        std::find_if(tools.begin(), tools.end(), [name](const cli::Tool& tool) { return tool.name == name; });
    REQUIRE(found != tools.end());
    return *found;
}

std::vector<std::string> keysOf(const json::Value& object)
{
    std::vector<std::string> keys;
    for (const auto& [key, value] : object.asObject()) {
        keys.push_back(key);
    }
    return keys;
}

std::vector<std::string> stringsOf(const json::Value& array)
{
    std::vector<std::string> out;
    for (const json::Value& item : array.asArray()) {
        out.push_back(item.asString());
    }
    return out;
}

json::Value propertiesOf(const cli::Tool& tool)
{
    return cli::toolJson(tool).get("inputSchema").get("properties");
}

} // namespace

TEST_CASE("every form but those of help and serve is a tool, a form that writes only with a work folder", "[cli]")
{
    const std::vector<cli::Tool> reading = cli::toolsFor(readingOnly());
    const std::vector<cli::Tool> all = cli::toolsFor(withWork());
    CHECK(reading.size() == 35);
    CHECK(all.size() == 59);
    CHECK(std::none_of(reading.begin(), reading.end(), [](const cli::Tool& tool) { return tool.form->writes; }));
    CHECK(std::count_if(all.begin(), all.end(), [](const cli::Tool& tool) { return tool.form->writes; }) == 24);
    for (const cli::Tool& tool : all) {
        CHECK(tool.words.front() != "help");
        CHECK(tool.words.front() != "serve");
    }
}

TEST_CASE("the names of the tools are their form ids in the characters of the protocol, distinct and short", "[cli]")
{
    const std::vector<cli::Tool> tools = cli::toolsFor(withWork());
    const std::regex allowed("[A-Za-z0-9_-]{1,64}");
    std::set<std::string> names;
    for (const cli::Tool& tool : tools) {
        INFO(tool.form->id);
        CHECK(std::regex_match(tool.name, allowed));
        CHECK(names.insert(tool.name).second);
        CHECK(tool.name == cli::protocolName(tool.form->id));
    }
    CHECK(cli::protocolName("lab.set.walk") == "lab_set_walk");
    CHECK(cli::protocolName("pack|file.8ld") == "pack_file_8ld");
    CHECK(cli::protocolName("key A") == "key_A");
    // three Cyrillic letters, two bytes each
    CHECK(cli::protocolName("\xd0\x9a\xd0\xbe\xd1\x82") == "______");
}

TEST_CASE("a tool has a property per argument and option, none for the game root and --json", "[cli]")
{
    size_t rootArguments = 0;
    size_t rootNeeded = 0;
    size_t rootSwitches = 0;
    size_t caches = 0;
    for (const cli::Tool& tool : cli::toolsFor(withWork())) {
        const cli::Form& form = *tool.form;
        INFO(form.id);
        const json::Value schema = cli::toolJson(tool).get("inputSchema");
        CHECK(schema.get("type").asString() == "object");
        CHECK(schema.get("additionalProperties").isBool());
        CHECK_FALSE(schema.get("additionalProperties").asBool());
        std::vector<std::string> expected;
        std::vector<std::string> needed;
        for (const cli::Argument& argument : form.arguments) {
            if (argument.kind == Kind::GameRoot) {
                ++rootArguments;
                CHECK_FALSE(cli::propertyOf(argument));
                continue;
            }
            expected.push_back(*cli::propertyOf(argument));
            if (cli::requiredInTool(argument)) {
                needed.push_back(expected.back());
            }
        }
        for (const cli::Option& option : form.options) {
            const std::optional<std::string> name = cli::propertyOf(form, option);
            if (option.name == "json" || (option.kind == Kind::GameRoot && option.required)) {
                rootNeeded += option.kind == Kind::GameRoot ? 1 : 0;
                CHECK_FALSE(name);
                continue;
            }
            REQUIRE(name);
            expected.push_back(*name);
            needed.insert(needed.end(), option.required ? 1 : 0, *name);
            const json::Value& property = schema.get("properties").get(*name);
            if (option.kind == Kind::GameRoot || option.kind == Kind::Cache || option.kind == Kind::Flag) {
                CHECK(property.get("type").asString() == "boolean");
                rootSwitches += option.kind == Kind::GameRoot ? 1 : 0;
                caches += option.kind == Kind::Cache ? 1 : 0;
            }
            CHECK_FALSE(property.get("description").asString().empty());
        }
        CHECK(keysOf(schema.get("properties")) == expected);
        CHECK(std::set<std::string>(expected.begin(), expected.end()).size() == expected.size());
        CHECK(stringsOf(schema.get("required")) == needed);
    }
    // a path written is never left to a default of the form
    CHECK(stringsOf(
              cli::toolJson(toolNamed(cli::toolsFor(withWork()), "extract_one")).get("inputSchema").get("required")) ==
          std::vector<std::string>{"pack", "chunk", "out"});
    CHECK(rootArguments == 19);
    CHECK(rootNeeded == 3);
    CHECK(rootSwitches == 6);
    CHECK(caches == 4);
}

TEST_CASE("the schema of a property follows the kind of its argument or option", "[cli]")
{
    const std::vector<cli::Tool> tools = cli::toolsFor(withWork());
    // an argument and an option of one name: the option takes _option behind it
    const json::Value add = propertiesOf(toolNamed(tools, "texture_add"));
    CHECK(keysOf(add) == std::vector<std::string>{"pack", "chunk", "add", "chunk_option", "picture", "from",
                                                  "picture-size", "format", "levels", "turn-normal", "out"});
    CHECK(cli::toolJson(toolNamed(tools, "texture_add"))
              .get("description")
              .asString()
              .find("Exactly one of picture or from is given.") != std::string::npos);
    // a repeatable option is an array, a number an integer or a string, a choice its values
    const json::Value faces = propertiesOf(toolNamed(tools, "texture_faces")).get("cube-face");
    CHECK(faces.get("type").asString() == "array");
    CHECK(faces.get("items").get("type").asString() == "string");
    const json::Value offset = propertiesOf(toolNamed(tools, "dump")).get("offset");
    CHECK(stringsOf(offset.get("type")) == std::vector<std::string>{"integer", "string"});
    const json::Value lang = propertiesOf(toolNamed(tools, "quests")).get("lang");
    CHECK(stringsOf(lang.get("enum")).size() == 5);
    // a flag the form needs has to be true; the names of arguments turned
    const json::Value links = propertiesOf(toolNamed(tools, "quests_links")).get("links");
    REQUIRE(links.get("enum").size() == 1);
    CHECK(links.get("enum").asArray().front().asBool());
    CHECK(keysOf(propertiesOf(toolNamed(tools, "text_file"))).front() == "pack_file_8ld");
    CHECK(keysOf(propertiesOf(toolNamed(tools, "lab_diff"))) == std::vector<std::string>{"key_A", "key_B"});
    // a file or the root that may be left out; the root of a form given by a switch
    CHECK(keysOf(propertiesOf(toolNamed(tools, "effect"))) ==
          std::vector<std::string>{"pack_game_root", "name_chunk", "root"});
    const json::Value effect = cli::toolJson(toolNamed(tools, "effect"));
    CHECK_FALSE(effect.get("inputSchema").has("required"));
    CHECK(effect.get("annotations").get("readOnlyHint").asBool());
    CHECK_FALSE(cli::toolJson(toolNamed(tools, "lab_set_walk")).get("annotations").get("readOnlyHint").asBool());
    CHECK(keysOf(propertiesOf(toolNamed(tools, "catalog"))) ==
          std::vector<std::string>{"unknown", "kind", "search", "expansion", "cache"});
}
