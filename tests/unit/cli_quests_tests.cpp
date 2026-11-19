// thcli quests --links: the sites that tie the quests of a built installation
// and of the game, as text and as one document, and the lines the two forms
// of the command take.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "test_env.hpp"
#include "text_builders.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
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
