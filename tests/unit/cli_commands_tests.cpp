// The commands of thcli run on files in a scratch folder: the output and the
// refusals of the paths a single run takes, the streams caught as main() would
// print them.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "effect_builders.hpp"
#include "test_env.hpp"

#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/text/quests.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <string_view>

using namespace th;
using namespace th::test;
using th::test::cli::ran;
using th::test::cli::Ran;

TEST_CASE("map --stage names the states a stage gives the pieces of the Tower", "[cli][stage][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::string tower = file::toUtf8(root / "Maps" / "Tower" / "Tower.omp");
    const std::string game = file::toUtf8(root);
    const Ran listed = ran(th::cli::runMap, {"map", tower, "--root", game, "--entities", "--json", "--stage",
                                             "_S03_Fixed, _S03_M01_Lvl1"});
    REQUIRE(listed.code == 0);
    const Result<json::Value> document = json::parse(listed.out);
    REQUIRE(document);
    const json::Value& stage = document->get("stage");
    CHECK(stage.get("pieces").asInt() == 50);
    REQUIRE(stage.get("scripts").asArray().size() == 2);
    CHECK(stage.get("unfolded").asArray().empty());
    CHECK(stage.get("missing").asArray().empty());
    const json::Value* throne = nullptr;
    for (const json::Value& group : document->get("groups").asArray()) {
        for (const json::Value& entity : group.get("entities").asArray()) {
            throne = entity.get("id").asInt() == 33'554'446 ? &entity : throne;
        }
    }
    REQUIRE(throne != nullptr);
    CHECK(throne->get("stage").get("state").asInt() == 2);
    CHECK(throne->get("stage").get("script").asString() == "_S03_M01_Lvl1");
    CHECK(throne->get("drawnModel").asString() == throne->get("states").asArray()[2].get("model").asString());

    // the text and the CSV follow the same stage
    const Ran text = ran(th::cli::runMap, {"map", tower, "--entities", "--stage", "_S03_Fixed"});
    REQUIRE(text.code == 0);
    CHECK(text.out.find("stage      : _S03_Fixed: 50 entities set, 0 sites read at run time") != std::string::npos);
    CHECK(text.out.find("BLOCK_025 state 1 by _S03_Fixed") != std::string::npos);
    const std::filesystem::path dir = scratchFolder("th_cli_map_stage");
    const std::string csv = file::toUtf8(dir / "tower.csv");
    REQUIRE(ran(th::cli::runMap, {"map", tower, "--csv", csv, "--root", game, "--stage", "_S03_Fixed"}).code == 0);
    const Result<Bytes> written = file::readAll(dir / "tower.csv");
    REQUIRE(written);
    CHECK(std::string(asText(*written)).find("[OVERLORDTOWER_STATES_OPTIMIZED]OBJ\\141\n") != std::string::npos);

    // refused by its name: a script the map lacks, one that chooses at run time
    const Ran lacking = ran(th::cli::runMap, {"map", tower, "--stage", "_S03_Fixed,nowhere"});
    CHECK(lacking.code == 1);
    CHECK(lacking.error.find("the map holds no script \"nowhere\"") != std::string::npos);
    const Ran vault = ran(th::cli::runMap, {"map", tower, "--stage", "Vault - In Tower Update"});
    CHECK(vault.code == 1);
    CHECK(vault.error.find("sets VAULT to 8 numbers") != std::string::npos);
}

TEST_CASE("map lists the scripts a stage can be made of, in the order a stage is laid in", "[cli][stage][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::string tower = file::toUtf8(root / "Maps" / "Tower" / "Tower.omp");
    const Ran listed = ran(th::cli::runMap, {"map", tower, "--json"});
    REQUIRE(listed.code == 0);
    const Result<json::Value> document = json::parse(listed.out);
    REQUIRE(document);
    const json::Value::Array& scripts = document->get("stageScripts").asArray();
    REQUIRE(scripts.size() == 15);
    std::string names;
    for (const json::Value& script : scripts) {
        names += (names.empty() ? "" : ",") + script.get("name").asString();
    }
    CHECK(names == "_S02_Scaff,_S04_Jewel,_S00_Broken,_S01_Heart,_S03_Fixed,_PQ_M01_Static,_S03_M02_Lvl2,"
                   "_PQ_M02_Static,_PQ_M02_Bought,_S03_M01_Lvl1,_S03_M01_Lvl2,_S03_M02_Lvl1,_S03_All_Upgrades,"
                   "_PQ_M01_Bought,CS Jewel - OnEnd - D5_CAPTUREJEWEL2");
    CHECK(scripts[0].get("pieces").asInt() == 53);
    CHECK(scripts[0].get("sites").asInt() == 53);
    CHECK(scripts[0].get("unfolded").asInt() == 0);
    CHECK(scripts[5].get("sites").asInt() == 29); // _PQ_M01_Static sets 28 pieces at 29 sites

    // the text: one line per script, in the same order; a name of it goes
    // back to --stage as it is
    const Ran text = ran(th::cli::runMap, {"map", tower});
    REQUIRE(text.code == 0);
    const size_t block = text.out.find("stage scripts: 15, in the order a stage is laid in");
    REQUIRE(block != std::string::npos);
    const size_t fixed = text.out.find("  _S03_Fixed: pieces 50, sites 50, read at run time 0\n");
    REQUIRE(fixed != std::string::npos);
    CHECK(fixed > block);
    CHECK(text.out.find("  _S00_Broken: pieces 50") < fixed);
    CHECK(ran(th::cli::runMap, {"map", tower, "--stage", "CS Jewel - OnEnd - D5_CAPTUREJEWEL2"}).code == 0);

    // a map whose scripts set no state lists none
    const std::string plunder = file::toUtf8(root / "Maps" / "mpmaps" / "2P_Plunder.omp");
    const Ran none = ran(th::cli::runMap, {"map", plunder, "--json"});
    REQUIRE(none.code == 0);
    const Result<json::Value> empty = json::parse(none.out);
    REQUIRE(empty);
    CHECK(empty->get("stageScripts").asArray().empty());
    CHECK(ran(th::cli::runMap, {"map", plunder}).out.find("stage scripts: none\n") != std::string::npos);
}

TEST_CASE("action --slots --priorities --json prints one object of the two documents", "[cli]")
{
    const std::filesystem::path dir = scratchFolder("th_cli_action");
    const std::filesystem::path pack = dir / "System.psp";
    REQUIRE(file::writeAll(pack, fx::systemPack({fx::sendMinionVoice()})));
    const std::string path = file::toUtf8(pack);

    const Ran priorities = ran(th::cli::runAction, {"action", path, "--priorities", "--json"});
    const Ran slots = ran(th::cli::runAction, {"action", path, "--slots", "--json"});
    const Ran both = ran(th::cli::runAction, {"action", path, "--slots", "--priorities", "--json"});
    REQUIRE(priorities.code == 0);
    REQUIRE(slots.code == 0);
    REQUIRE(both.code == 0);
    // one table alone prints its own document
    Result<json::Value> one = json::parse(priorities.out);
    Result<json::Value> two = json::parse(slots.out);
    REQUIRE(one);
    REQUIRE(two);
    CHECK(one->get("nextSetId").asInt() == 11);
    CHECK(two->get("version").asInt() == 5121);
    // both: one object holding the two documents
    Result<json::Value> whole = json::parse(both.out);
    REQUIRE(whole);
    REQUIRE(whole->isObject());
    const json::Value::Object& members = whole->asObject();
    REQUIRE(members.size() == 2);
    CHECK(members[0].first == "priorities");
    CHECK(json::stringify(members[0].second) == json::stringify(*one));
    CHECK(members[1].first == "slots");
    CHECK(json::stringify(members[1].second) == json::stringify(*two));
    std::filesystem::remove_all(dir);
}

#if defined(_WIN32)
namespace {

/// mod recipe of a file of `root` the file system refuses to resolve, the root
/// given as `root` spells it.
Ran recipeOfHeldFile(const std::filesystem::path& root, const std::filesystem::path& out)
{
    const DeletePending held(root / "Resources" / "held.prp");
    return ran(th::cli::runMod, {"mod", "recipe", "Resources/held.prp", "--game", file::toUtf8(root), "--set",
                                 "walk=19 1", "--out", file::toUtf8(out)});
}

} // namespace

TEST_CASE("mod recipe names the path of the file it cannot resolve", "[cli]")
{
    const std::filesystem::path root = std::filesystem::canonical(scratchInstallation("th_cli_mod_root"));
    const std::filesystem::path out = scratchFolder("th_cli_mod_out");
    // the root in its long spelling, and by its short names as the temporary
    // folder of a CI runner is spelled
    for (const std::filesystem::path& spelling : {root, shortSpelling(root)}) {
        const Ran refused = recipeOfHeldFile(spelling, out / "mod");
        INFO(file::toUtf8(spelling));
        CHECK(refused.code == 1);
        CHECK(refused.out.empty());
        INFO(refused.error);
        CHECK(refused.error.rfind("error: cannot resolve ", 0) == 0);
        CHECK(refused.error.find("held.prp: ") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(out / "mod"));
    }
    std::filesystem::remove_all(root);
    std::filesystem::remove_all(out);
}

TEST_CASE("mod recipe refuses an --out the short spelling of a game folder places inside it", "[cli]")
{
    const std::filesystem::path root = std::filesystem::canonical(scratchInstallation("th_cli_mod_short_out"));
    // Resources exists and has a short name; the folder below it does not exist yet
    const std::filesystem::path out = shortSpelling(root / "Resources") / "new_mod";
    REQUIRE(file::writeAll(root / "Resources" / "a.prp", Bytes{'R', 'P', 'K', 0}));
    const Ran refused = ran(th::cli::runMod, {"mod", "recipe", "Resources/a.prp", "--game", file::toUtf8(root), "--set",
                                              "walk=19 1", "--out", file::toUtf8(out)});
    INFO(file::toUtf8(out));
    INFO(refused.error);
    CHECK(refused.code == 1);
    CHECK(refused.out.empty());
    CHECK(refused.error.rfind("error: --out lies inside the game folder ", 0) == 0);
    CHECK_FALSE(std::filesystem::exists(out));
    std::filesystem::remove_all(root);
}
#endif

TEST_CASE("quests prints the text of a key field it names by its id, as the JSON does", "[cli]")
{
    const std::filesystem::path root = scratchInstallation("th_cli_quests");
    ListBuilder fields;
    fields.add(1, i32Bytes(9));
    fields.add(2, std::string_view("D1_WORLDSTONE"));
    fields.add(51, i32Bytes(1));
    fields.add(53, ListBuilder().add(20, std::string_view("SYSTEM_QUESTS_RPK@D1_WORLDSTONE@OTHER")).build());
    ByteWriter record;
    for (const u8 byte : quest::kQuestRecordFlag) {
        record.u8v(byte);
    }
    record.bytes(fields.build());
    ListBuilder array;
    array.add(0, record.buffer());
    REQUIRE(file::writeAll(root / "Resources" / "System_Quests.spf",
                           ListBuilder().add(10, i32Bytes(99)).addList(1, array).build()));

    const Ran text = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--lang", "english"});
    REQUIRE(text.code == 0);
    INFO(text.out);
    CHECK(text.out.find("     field 51 1, field 53 SYSTEM_QUESTS_RPK@D1_WORLDSTONE@OTHER\n") != std::string::npos);
    const Ran asJson = ran(th::cli::runQuests, {"quests", file::toUtf8(root), "--lang", "english", "--json"});
    REQUIRE(asJson.code == 0);
    Result<json::Value> document = json::parse(asJson.out);
    REQUIRE(document);
    const json::Value::Array& quests = document->get("quests").asArray();
    REQUIRE(quests.size() == 1);
    const json::Value::Array& shown = quests[0].get("fields").asArray();
    REQUIRE(shown.size() == 4);
    CHECK(shown[3].get("text").asString() == "SYSTEM_QUESTS_RPK@D1_WORLDSTONE@OTHER");
    std::filesystem::remove_all(root);
}

TEST_CASE("info refuses a file whose size cannot be read", "[cli]")
{
    // a device opens and reads like a file, and has no size
#if defined(_WIN32)
    const std::string device = "NUL";
#else
    const std::string device = "/dev/null";
#endif
    const Ran refused = ran(th::cli::runInfo, {"info", device});
    CHECK(refused.code == 1);
    CHECK(refused.out.empty());
    INFO(refused.error);
    CHECK(refused.error.rfind("error: cannot stat " + device + ": ", 0) == 0);
}
