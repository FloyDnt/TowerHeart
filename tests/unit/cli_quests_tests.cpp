// thcli quests --links: the sites that tie the quests of a built installation
// and of the game, as text and as one document, and the lines the two forms
// of the command take.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "map_builders.hpp"
#include "test_env.hpp"
#include "text_builders.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/map/map.hpp>
#include <th/script/compile.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>

using namespace th;
using namespace th::test;
using th::test::cli::dispatched;
using th::test::cli::ran;
using th::test::cli::Ran;

namespace {

/// An installation of one quest file: A, whose OnCompleted chunk enables B
/// and activates a title, and B, which nothing else names.
std::filesystem::path linkedRoot(const std::filesystem::path& name)
{
    const std::filesystem::path root = scratchInstallation(name);
    const script::Compiled code =
        script::compile("ActivateCorruptionTitle(\"PLAYER1\", \"A_EVIL\")\nSetQuestEnabled(\"B\")\n");
    REQUIRE(code);
    texts::QuestSpec a{.id = 10, .name = "A"};
    a.chunk = *code;
    REQUIRE(file::writeAll(root / "Resources" / "System_Quests.spf", texts::questFileOf({a, {.id = 11, .name = "B"}})));
    return root;
}

} // namespace

TEST_CASE("quests --links prints the sites of each quest, the calls of its chunk and the totals", "[cli][quest]")
{
    const std::filesystem::path root = linkedRoot("th_cli_quest_links");
    const Ran text = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--links"});
    REQUIRE(text.code == 0);
    INFO(text.out);
    CHECK(text.out.find("10   A                        no domain\n") == 0);
    CHECK(text.out.find("     on completion line 1  ActivateCorruptionTitle(\"PLAYER1\", \"A_EVIL\")\n") !=
          std::string::npos);
    CHECK(text.out.find("     on completion line 2  SetQuestEnabled(\"B\")\n") != std::string::npos);
    CHECK(text.out.find("     enabled by    SetQuestEnabled          Resources/System_Quests.spf  quest A  line 2\n") !=
          std::string::npos);
    CHECK(text.out.find("2 quests, 1 call sites of the quest functions in 1 chunks, 1 chunks read\n") !=
          std::string::npos);
    CHECK(text.out.find("edges         : 1 sites of an OnCompleted chunk set another quest\n") != std::string::npos);
    CHECK(text.out.find("not enabled   : A\n") != std::string::npos);
    CHECK(text.out.find("not completed : A, B\n") != std::string::npos);
}

TEST_CASE("quests --links --json gives the quests, the chunks, the sites, the edges and the totals", "[cli][quest]")
{
    const std::filesystem::path root = linkedRoot("th_cli_quest_links_json");
    const Ran asJson = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--links", "--json"});
    REQUIRE(asJson.code == 0);
    const Result<json::Value> document = json::parse(asJson.out);
    REQUIRE(document);
    const json::Value::Array& quests = document->get("quests").asArray();
    REQUIRE(quests.size() == 2);
    CHECK(quests[0].get("domain").isNull());
    CHECK(quests[0].get("chunk").asInt() == 0);
    REQUIRE(quests[0].get("completion").asArray().size() == 2);
    CHECK(quests[0].get("completion").asArray()[0].get("site").isNull());
    CHECK(quests[0].get("completion").asArray()[1].get("site").asInt() == 0);
    REQUIRE(quests[1].get("enabledBy").asArray().size() == 1);
    CHECK(quests[1].get("chunk").isNull());
    const json::Value& chunk = document->get("chunks").asArray().at(0);
    CHECK(chunk.get("kind").asString() == "quest");
    CHECK(chunk.get("file").asString() == "Resources/System_Quests.spf");
    CHECK(chunk.get("selector").asString() == "0");
    CHECK(chunk.get("named").asBool());
    const json::Value& site = document->get("sites").asArray().at(0);
    CHECK(site.get("function").asString() == "SetQuestEnabled");
    CHECK(site.get("tie").asString() == "enables");
    CHECK(site.get("quest").asString() == "B");
    CHECK(site.get("record").asInt() == 11);
    CHECK(site.get("line").asInt() == 2);
    const json::Value& edge = document->get("edges").asArray().at(0);
    CHECK(edge.get("from").asString() == "A");
    CHECK(edge.get("to").asString() == "B");
    const json::Value& totals = document->get("totals");
    CHECK(totals.get("sites").asInt() == 1);
    CHECK(totals.get("edges").asInt() == 1);
    CHECK(totals.get("byFunction").get("SetQuestEnabled").asInt() == 1);
    CHECK(totals.get("byKind").get("quest").asInt() == 1);
}

TEST_CASE("quests takes --links alone or --lang alone, and prints the records as before without the flag",
          "[cli][quest]")
{
    const std::filesystem::path root = linkedRoot("th_cli_quest_forms");
    const Ran both = dispatched({"quests", file::toUtf8(root), "--links", "--lang", "french"});
    CHECK(both.code == 2);
    CHECK(both.out.empty());
    CHECK(both.error.find("thcli quests <game root> --links [--json]") != std::string::npos);
    const Ran plain = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--lang", "english"});
    REQUIRE(plain.code == 0);
    CHECK(plain.out.find("     Script OnCompleted ") != std::string::npos);
    CHECK(plain.out.find("2 quests, strings in ENGLISH\n") != std::string::npos);
}

TEST_CASE("quests --links of the installation: 840 sites, 19 of no record, no edge", "[cli][quest][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Ran asJson = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--links", "--json"});
    REQUIRE(asJson.code == 0);
    const Result<json::Value> document = json::parse(asJson.out);
    REQUIRE(document);
    const json::Value& totals = document->get("totals");
    CHECK(totals.get("chunksRead").asInt() == 7867);
    CHECK(totals.get("sites").asInt() == 840);
    CHECK(totals.get("noRecord").asInt() == 19);
    CHECK(totals.get("notConstant").asInt() == 0);
    CHECK(totals.get("edges").asInt() == 0);
    CHECK(totals.get("byKind").get("map script").asInt() == 436);
    CHECK(document->get("quests").asArray().size() == 82);
    CHECK(document->get("sites").asArray().size() == 840);
    // the first quest of the file lies in the first domain; a sub map is named by its place
    const json::Value::Array& quests = document->get("quests").asArray();
    CHECK(quests[0].get("name").asString() == "D1_WORLDSTONE");
    CHECK(quests[0].get("domainName").asString() == "Mellow Hills");
    CHECK(quests[11].get("subMapName").asString() == "CastleSpreeDungeon - Halfling");

    const Ran text = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--links"});
    REQUIRE(text.code == 0);
    CHECK(text.out.find("82 quests, 840 call sites of the quest functions in 435 chunks, 7867 chunks read\n") !=
          std::string::npos);
    CHECK(text.out.find("not completed : D1S2_WHEELSPOKES, D2S3_KEYS, D4_FREE_ELVES, D4S1_MINECARTS, D4S3_SPOKES, "
                        "TOWER_MINIONS\n") != std::string::npos);
}

namespace {

/// A map of one spawner, GUARD, with four lines: one with no condition, one
/// whose condition reads quest B, one that reads a quest of no record, and
/// one whose text is no Lua.
Bytes mapWithConditions()
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock(
                     {{"BASE",
                       {maps::spawnerRecord(0x02000010u, "GUARD",
                                            {{"T@1@10", ""},
                                             {"T@1@20", "local X=GetQuestCompleted(\"B\")\nif X==false then\nreturn "
                                                        "true\nelse\nreturn false\nend"},
                                             {"T@1@30", "return GetQuestCompletedEvil(\"GONE\")"},
                                             {"T@1@40", "localX==GetGlobalInt(\"Cage\")"}})}}}));
    maps::addStartCamera(main);
    return maps::mapFileOf(main);
}

} // namespace

TEST_CASE("the map reader reads the lines of a spawner: the key, the number, the condition as its source", "[map]")
{
    const Bytes file = mapWithConditions();
    Result<map::Map> parsed = map::parseMap(file);
    REQUIRE(parsed);
    REQUIRE(parsed->groups.size() == 1);
    REQUIRE(parsed->groups[0].entities.size() == 1);
    const map::Entity& guard = parsed->groups[0].entities[0];
    CHECK(guard.scriptName == "GUARD");
    REQUIRE(guard.lines.size() == 4);
    CHECK(guard.lines[0].key == "T@1@10");
    CHECK(guard.lines[0].number == 100);
    CHECK(guard.lines[0].condition.empty());
    CHECK(guard.lines[1].condition ==
          "local X=GetQuestCompleted(\"B\")\nif X==false then\nreturn true\nelse\nreturn false\nend");
    CHECK(guard.lines[3].number == 103);
}

TEST_CASE("quests --links reads the conditions of a map: the site, its entity, and a text that is no Lua",
          "[cli][quest]")
{
    const std::filesystem::path root = linkedRoot("th_cli_quest_conditions");
    std::filesystem::create_directories(root / "Maps" / "Test");
    REQUIRE(file::writeAll(root / "Maps" / "Test" / "Built.omp", mapWithConditions()));
    const Ran text = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--links"});
    REQUIRE(text.code == 0);
    INFO(text.out);
    CHECK(text.out.find(
              "     read by       GetQuestCompleted        Maps/Test/Built.omp  entity condition GUARD / line 1  "
              "line 1\n") != std::string::npos);
    CHECK(text.out.find("2 quests, 3 call sites of the quest functions in 3 chunks, 4 chunks read\n") !=
          std::string::npos);
    CHECK(text.out.find("no record     : 1 sites name no quest record (GONE 1)\n") != std::string::npos);
    CHECK(
        text.out.find("not compiled  : 1 chunks kept as source are no Lua (Maps/Test/Built.omp entity condition GUARD "
                      "/ line 3: line 1: `=' expected near `==')\n") != std::string::npos);
    CHECK(text.out.find("not read      : A\n") != std::string::npos);

    const Ran asJson = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--links", "--json"});
    REQUIRE(asJson.code == 0);
    const Result<json::Value> document = json::parse(asJson.out);
    REQUIRE(document);
    // the chunks stand in the order of the files: the map, then the quest file
    const json::Value& chunk = document->get("chunks").asArray().at(0);
    CHECK(chunk.get("kind").asString() == "entity condition");
    CHECK(chunk.get("name").asString() == "GUARD / line 1");
    CHECK(chunk.get("selector").asString() == "21/20/#'BASE'/32/#'GUARD'/49/#@1/20/25");
    CHECK(chunk.get("named").asBool());
    CHECK(chunk.get("entity").asInt() == 0x02000010);
    CHECK(document->get("chunks").asArray().at(2).get("entity").isNull());
    const json::Value& totals = document->get("totals");
    CHECK(totals.get("byKind").get("entity condition").asInt() == 2);
    REQUIRE(totals.get("notCompiled").asArray().size() == 1);
    CHECK(totals.get("notCompiled").asArray()[0].get("name").asString() == "GUARD / line 3");
    CHECK(totals.get("notCompiled").asArray()[0].get("message").asString() == "line 1: `=' expected near `=='");
}
