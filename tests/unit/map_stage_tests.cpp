// A stage of the story read off the scripts of a map: the states SetState
// gives the pieces, on built maps and on the Tower.

#include "test_env.hpp"

#include <th/map/map.hpp>
#include <th/map/stage.hpp>
#include <th/script/compile.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

map::Entity pieceNamed(u32 id, const std::string& name)
{
    map::Entity entity;
    entity.id = id;
    entity.scriptName = name;
    entity.flag = {19, 80, 70, 0};
    return entity;
}

map::ScriptEntry scriptOf(const std::string& name, const char* source)
{
    const script::Compiled bytes = script::compile(source);
    REQUIRE(bool(bytes));
    map::ScriptEntry entry;
    entry.name = name;
    entry.bytecode = *bytes;
    return entry;
}

/// Pieces A (1) and B (2 and 3, a name two entities carry), a base stage,
/// one laid over it, one that chooses at run time and one that sets nothing.
map::Map builtMap()
{
    map::Map m;
    map::EntityGroup group;
    group.name = "BASE";
    group.entities = {pieceNamed(1, "A"), pieceNamed(2, "B"), pieceNamed(3, "B"), pieceNamed(4, "C")};
    m.groups.push_back(group);
    m.scripts.push_back(scriptOf("Print", "Print(\"no state\")\n"));
    m.scripts.push_back(scriptOf("over", "SetState(\"B\", 2)\n"
                                         "SetState(\"GONE\", 1)\n"
                                         "SetState(\"A\", GetMetaInt(\"Buy_A\"))\n"));
    m.scripts.push_back(scriptOf("_base", "c = 0\n"
                                          "SetState(\"A\", c)\n"
                                          "SetState(\"B\", c)\n"
                                          "SetState(\"C\", 1)\n"));
    m.scripts.push_back(scriptOf("choosy", "if GetMetaInt(\"Gold\") > 1 then SetState(\"A\", 1) else "
                                           "SetState(\"A\", 2) end\n"));
    return m;
}

/// How many pieces a stage gives each state: "0:45 1:8".
std::string statesOf(const map::StageStates& stage)
{
    std::map<int, size_t> counts;
    for (const auto& [id, piece] : stage.pieces) {
        ++counts[piece.state];
    }
    std::string out;
    for (const auto& [state, count] : counts) {
        out += (out.empty() ? "" : " ") + std::to_string(state) + ":" + std::to_string(count);
    }
    return out;
}

} // namespace

TEST_CASE("a stage gives its pieces the states its scripts set, the later script winning", "[map][stage]")
{
    const map::Map m = builtMap();
    const std::vector<map::ScriptStates> all = map::scriptStates(m);
    REQUIRE(all.size() == 3);
    CHECK(all[0].name == "over");
    CHECK(all[0].sites == 3);
    CHECK(all[0].unfolded == 1);
    CHECK(all[0].stage());
    CHECK_FALSE(all[2].stage()); // choosy sets A to 1 and 2
    // a base before what is laid over it: three pieces before two
    const std::vector<map::ScriptStates> stages = map::stageScripts(m);
    REQUIRE(stages.size() == 2);
    CHECK(stages[0].name == "_base");
    CHECK(stages[1].name == "over");

    const Result<map::StageStates> stage = map::stageStates(m, {"_base", "over"});
    REQUIRE(stage.ok());
    CHECK(stage->scripts == std::vector<std::string>{"_base", "over"});
    CHECK(stage->pieces.size() == 4);
    REQUIRE(stage->find(1) != nullptr);
    CHECK(*stage->find(1) == map::PieceState{0, 0}); // the run time number of over sets nothing
    CHECK(*stage->find(2) == map::PieceState{2, 1});
    CHECK(*stage->find(3) == map::PieceState{2, 1});
    CHECK(*stage->find(4) == map::PieceState{1, 0});
    CHECK(stage->find(5) == nullptr);
    REQUIRE(stage->unfolded.size() == 1);
    CHECK(stage->unfolded[0].script == "over");
    CHECK(stage->unfolded[0].line == 3);
    CHECK(stage->unfolded[0].call == "SetState(\"A\", ?, ...)");
    CHECK(stage->missing == std::vector<std::string>{"GONE"});

    // the other order: the base wins B back
    const Result<map::StageStates> reversed = map::stageStates(m, {"over", "_base"});
    REQUIRE(reversed.ok());
    CHECK(*reversed->find(2) == map::PieceState{0, 1});

    // refused by name
    const Result<map::StageStates> unknown = map::stageStates(m, {"_base", "nowhere"});
    REQUIRE_FALSE(unknown.ok());
    CHECK(unknown.error().message == "the map holds no script \"nowhere\"");
    const Result<map::StageStates> choosy = map::stageStates(m, {"choosy"});
    REQUIRE_FALSE(choosy.ok());
    CHECK(choosy.error().message == "script \"choosy\" sets A to 2 numbers: it chooses at run time and is no stage");
    const Result<map::StageStates> none = map::stageStates(m, {"Print"});
    REQUIRE_FALSE(none.ok());
    CHECK(none.error().message == "script \"Print\" sets no piece to a constant state");
    // no script: nothing set
    const Result<map::StageStates> empty = map::stageStates(m, {});
    REQUIRE(empty.ok());
    CHECK(empty->pieces.empty());
}

namespace {

Result<map::Map> towerMap()
{
    return map::loadMap(gameRootOrSkip() / "Maps" / "Tower" / "Tower.omp");
}

} // namespace

TEST_CASE("the stage scripts of the Tower, a base before what is laid over it", "[map][stage][game]")
{
    const Result<map::Map> tower = towerMap();
    REQUIRE(tower.ok());
    std::vector<std::string> names;
    std::map<std::string, size_t> pieces; // by name, as the table counts them
    for (const map::ScriptStates& states : map::stageScripts(*tower)) {
        names.push_back(states.name);
        pieces[states.name] = states.pieces.size();
    }
    // the base stages first, then what is laid over them; the vault and the
    // bought things choose at run time and are none
    CHECK(names == std::vector<std::string>{"_S02_Scaff", "_S04_Jewel", "_S01_Heart", "_S00_Broken", "_S03_Fixed",
                                            "_PQ_M01_Static", "_S03_M02_Lvl2", "_PQ_M02_Static", "_PQ_M02_Bought",
                                            "_S03_M01_Lvl1", "_S03_M01_Lvl2", "_S03_M02_Lvl1", "_S03_All_Upgrades",
                                            "_PQ_M01_Bought", "CS Jewel - OnEnd - D5_CAPTUREJEWEL2"});
    CHECK(pieces == std::map<std::string, size_t>{{"_S00_Broken", 50},
                                                  {"_S01_Heart", 50},
                                                  {"_S02_Scaff", 53},
                                                  {"_S03_Fixed", 50},
                                                  {"_S04_Jewel", 51},
                                                  {"_S03_M01_Lvl1", 11},
                                                  {"_S03_M01_Lvl2", 11},
                                                  {"_S03_M02_Lvl1", 11},
                                                  {"_S03_M02_Lvl2", 23},
                                                  {"_S03_All_Upgrades", 7},
                                                  {"_PQ_M01_Static", 28},
                                                  {"_PQ_M01_Bought", 6},
                                                  {"_PQ_M02_Static", 21},
                                                  {"_PQ_M02_Bought", 19},
                                                  {"CS Jewel - OnEnd - D5_CAPTUREJEWEL2", 1}});
}

TEST_CASE("each stage script of the Tower sets the pieces of the table of its scripts", "[map][stage][game]")
{
    const Result<map::Map> tower = towerMap();
    REQUIRE(tower.ok());
    const auto statesBy = [&](const std::vector<std::string>& scripts) {
        INFO(scripts.front());
        const Result<map::StageStates> stage = map::stageStates(*tower, scripts);
        REQUIRE(stage.ok());
        CHECK(stage->unfolded.empty());
        CHECK(stage->missing.empty());
        return statesOf(*stage);
    };
    CHECK(statesBy({"_S00_Broken"}) == "0:50");
    CHECK(statesBy({"_S01_Heart"}) == "0:50");
    CHECK(statesBy({"_S02_Scaff"}) == "0:45 1:8");
    CHECK(statesBy({"_S03_Fixed"}) == "0:4 1:45 2:1");
    CHECK(statesBy({"_S04_Jewel"}) == "0:4 1:46 2:1");
    CHECK(statesBy({"_S03_M01_Lvl1"}) == "2:11");
    CHECK(statesBy({"_S03_M01_Lvl2"}) == "2:2 4:9");
    CHECK(statesBy({"_S03_M02_Lvl1"}) == "3:11");
    CHECK(statesBy({"_S03_M02_Lvl2"}) == "3:2 5:21");
    CHECK(statesBy({"_S03_All_Upgrades"}) == "2:4 5:3");
    CHECK(statesBy({"_PQ_M01_Static"}) == "0:28");
    // the bought private quarters set 6 and 19 names, which 11 and 30
    // entities carry
    CHECK(statesBy({"_PQ_M01_Bought"}) == "0:11");
    CHECK(statesBy({"_PQ_M02_Static"}) == "0:21");
    CHECK(statesBy({"_PQ_M02_Bought"}) == "0:30");
}

TEST_CASE("a mistress level laid over the fixed Tower wins its pieces", "[map][stage][game]")
{
    const Result<map::Map> tower = towerMap();
    REQUIRE(tower.ok());
    // a mistress level laid over the fixed tower: its eleven pieces take its
    // number, the other 39 keep the ones of the base
    const Result<map::StageStates> laid = map::stageStates(*tower, {"_S03_Fixed", "_S03_M01_Lvl1"});
    REQUIRE(laid.ok());
    CHECK(statesOf(*laid) == "0:4 1:34 2:12");
    size_t byLevel = 0;
    for (const auto& [id, piece] : laid->pieces) {
        byLevel += piece.script == 1 ? 1 : 0;
    }
    CHECK(byLevel == 11);
    // the throne, BLOCK_025: fixed, then the first level of the first mistress
    CHECK(*laid->find(33'554'446) == map::PieceState{2, 1});
    REQUIRE(map::stageStates(*tower, {"_S03_Fixed"}).ok());
    CHECK(*map::stageStates(*tower, {"_S03_Fixed"})->find(33'554'446) == map::PieceState{1, 0});
    // the vault chooses by the gold
    const Result<map::StageStates> vault = map::stageStates(*tower, {"_S03_Fixed", "Vault - In Tower Update"});
    REQUIRE_FALSE(vault.ok());
    CHECK(vault.error().message ==
          "script \"Vault - In Tower Update\" sets VAULT to 8 numbers: it chooses at run time and is no stage");
}
