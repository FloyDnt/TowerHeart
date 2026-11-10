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
