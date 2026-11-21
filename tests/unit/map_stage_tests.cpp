// A stage of the story read off the scripts of a map: the states SetState
// gives the pieces, on built maps and on the Tower, and the census of the
// scripts that set states over the maps of the installation.

#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <set>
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

TEST_CASE("a stage is listed by name and laid by the pieces its scripts set", "[map][stage]")
{
    map::Map m;
    map::EntityGroup group;
    group.name = "BASE";
    group.entities = {pieceNamed(1, "A"), pieceNamed(2, "B"), pieceNamed(3, "C")};
    m.groups.push_back(group);
    m.scripts.push_back(scriptOf("zeta", "SetState(\"A\", 2)\nSetState(\"B\", 2)\n"));
    m.scripts.push_back(scriptOf("Upper", "SetState(\"C\", 3)\n"));
    m.scripts.push_back(scriptOf("alpha", "SetState(\"A\", 1)\nSetState(\"C\", 1)\n"));
    m.scripts.push_back(scriptOf("big", "SetState(\"A\", 0)\nSetState(\"B\", 0)\nSetState(\"C\", 0)\n"));

    // laid: more pieces first, by name between two that set as many
    std::vector<std::string> laidOrder;
    for (const map::ScriptStates& script : map::stageScripts(m)) {
        laidOrder.push_back(script.name);
    }
    CHECK(laidOrder == std::vector<std::string>{"big", "alpha", "zeta", "Upper"});
    // shown: the order of the bytes of the name, capitals first
    CHECK(map::stageNamesByName(map::stageScripts(m)) == std::vector<std::string>{"Upper", "alpha", "big", "zeta"});
    // the checks of the list in the order laid, a name the map lacks last
    const std::vector<std::string> laid = map::layStage(map::stageScripts(m), {"zeta", "nope", "Upper", "alpha"});
    CHECK(laid == std::vector<std::string>{"alpha", "zeta", "Upper", "nope"});
    // applied in that order: zeta wins A over alpha, Upper wins C
    const Result<map::StageStates> stage = map::stageStates(m, {"alpha", "zeta", "Upper"});
    REQUIRE(stage.ok());
    CHECK(stage->stateOf(1, -1) == 2);
    CHECK(stage->stateOf(2, -1) == 2);
    CHECK(stage->stateOf(3, -1) == 3);
    // --map-stage and the command line keep the order they are given
    const Result<map::StageStates> given = map::stageStates(m, {"zeta", "alpha"});
    REQUIRE(given.ok());
    CHECK(given->stateOf(1, -1) == 1);
}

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
    CHECK(names == std::vector<std::string>{"_S02_Scaff", "_S04_Jewel", "_S00_Broken", "_S01_Heart", "_S03_Fixed",
                                            "_PQ_M01_Static", "_S03_M02_Lvl2", "_PQ_M02_Static", "_PQ_M02_Bought",
                                            "_S03_M01_Lvl1", "_S03_M01_Lvl2", "_S03_M02_Lvl1", "_S03_All_Upgrades",
                                            "_PQ_M01_Bought", "CS Jewel - OnEnd - D5_CAPTUREJEWEL2"});
    // the Stage list shows them by name: the story reads top to bottom
    CHECK(map::stageNamesByName(map::stageScripts(*tower)) ==
          std::vector<std::string>{"CS Jewel - OnEnd - D5_CAPTUREJEWEL2", "_PQ_M01_Bought", "_PQ_M01_Static",
                                   "_PQ_M02_Bought", "_PQ_M02_Static", "_S00_Broken", "_S01_Heart", "_S02_Scaff",
                                   "_S03_All_Upgrades", "_S03_Fixed", "_S03_M01_Lvl1", "_S03_M01_Lvl2", "_S03_M02_Lvl1",
                                   "_S03_M02_Lvl2", "_S04_Jewel"});
    // a level checked above the fixed tower in the list is laid over it
    const std::vector<std::string> laid = map::layStage(map::stageScripts(*tower), {"_S03_M01_Lvl1", "_S03_Fixed"});
    CHECK(laid == std::vector<std::string>{"_S03_Fixed", "_S03_M01_Lvl1"});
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

namespace {

/// What the census counts over the scripts of the installation.
struct StateCensus
{
    size_t maps = 0;         // maps with a script of item 25 that calls SetState
    size_t scripts = 0;      // such scripts
    size_t sites = 0;        // their SetState calls
    size_t literal = 0;      // the number a literal of the call
    size_t folded = 0;       // the number a global the chunk set to a literal
    size_t unfolded = 0;     // the piece or the number read at run time
    size_t pieces = 0;       // pieces the constant sites set, per script
    size_t named = 0;        // of them, carried by an entity of the map
    size_t structures = 0;   // carried by a structure piece
    size_t withStates = 0;   // carried by an entity whose template lists states
    size_t stages = 0;       // scripts a stage can be made of
    size_t leftOut = 0;      // scripts that set a piece to several numbers
    size_t stageMaps = 0;    // maps with a stage script
    size_t multiPiece = 0;   // stage scripts that set more than one piece
    size_t overlaps = 0;     // pairs of stage scripts of one map that set a piece to different numbers
    size_t eventScripts = 0; // cutscene script events that call SetState
    size_t eventSites = 0;
    std::set<std::string> namedAfterStates; // map: script, for a script named _<map state>
    std::set<std::string> leftOutNames;     // map: script
    /// Pieces a stage script sets past state 0 to an entry that links no
    /// chunk, so the view draws field 50: map: piece.
    std::set<std::string> pastZeroNoLink;
    std::string text;
};

using Carriers = std::map<std::string, std::vector<const map::Entity*>>;

Carriers carriersOf(const map::Map& m)
{
    Carriers out;
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            if (!entity.scriptName.empty()) {
                out[entity.scriptName].push_back(&entity);
            }
        }
    }
    return out;
}

/// The literals and the folded globals among the numbers of a script.
void countNumbers(const map::ScriptEntry& entry, StateCensus& census)
{
    const Result<script::LuaChunk> chunk = script::parseChunk(entry.bytecode);
    REQUIRE(chunk.ok());
    for (const script::CallSite& site : script::callSites(*chunk)) {
        if (site.function == map::kSetState && site.arguments.size() >= 2 &&
            site.arguments[1].kind == script::ArgKind::Number) {
            (site.arguments[1].origin.empty() ? census.literal : census.folded) += 1;
        }
    }
}

/// One map of the census: its name, the entities by script name, the templates.
struct CensusMap
{
    std::string name;
    Carriers carriers;
    const map::TemplateIndex& index;
};

/// A piece a stage script sets past state 0 to an entry that links no chunk.
bool pastZeroWithoutLink(const map::ObjectTemplate& tpl, const std::set<int>& numbers)
{
    for (const int n : numbers) {
        if (n > 0 && n < 8 && tpl.states[static_cast<size_t>(n)].chunk.empty()) {
            return true;
        }
    }
    return false;
}

void countPieces(const CensusMap& at, const map::ScriptStates& states, StateCensus& census)
{
    for (const auto& [piece, numbers] : states.pieces) {
        ++census.pieces;
        const auto found = at.carriers.find(piece);
        if (found == at.carriers.end()) {
            continue;
        }
        ++census.named;
        bool structure = false;
        bool listed = false;
        for (const map::Entity* entity : found->second) {
            structure = structure || entity->family() == map::EntityFamily::Structure;
            const map::ObjectTemplate* tpl = at.index.find(entity->templateId);
            // the structure pieces: the props read their lists since structures-3
            if (tpl == nullptr || !tpl->hasStates() || entity->family() != map::EntityFamily::Structure) {
                continue;
            }
            listed = true;
            if (states.stage() && at.name != "Tower.omp" && pastZeroWithoutLink(*tpl, numbers)) {
                census.pastZeroNoLink.insert(at.name + ": " + piece);
            }
        }
        census.structures += structure ? 1 : 0;
        census.withStates += listed ? 1 : 0;
    }
}

/// Pairs of stage scripts that set one piece to different numbers.
size_t overlapsOf(const std::vector<map::ScriptStates>& stages)
{
    size_t out = 0;
    for (size_t a = 0; a < stages.size(); ++a) {
        for (size_t b = a + 1; b < stages.size(); ++b) {
            bool differ = false;
            for (const auto& [piece, numbers] : stages[a].pieces) {
                const auto other = stages[b].pieces.find(piece);
                differ = differ || (other != stages[b].pieces.end() && other->second != numbers);
            }
            out += differ ? 1 : 0;
        }
    }
    return out;
}

void countEventScripts(const map::Map& m, StateCensus& census)
{
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        for (const map::CutsceneTrack& track : body.tracks) {
            for (const map::CutsceneEvent& event : track.events) {
                if (event.recordClass != map::cutsceneEvent::kScript || event.script.bytecode.empty()) {
                    continue;
                }
                const Result<script::LuaChunk> chunk = script::parseChunk(event.script.bytecode);
                size_t sites = 0;
                for (const script::CallSite& site :
                     chunk ? script::callSites(*chunk) : std::vector<script::CallSite>{}) {
                    sites += site.function == map::kSetState ? 1 : 0;
                }
                census.eventScripts += sites != 0 ? 1 : 0;
                census.eventSites += sites;
            }
        }
    }
}

void countMap(const std::string& mapName, const map::Map& m, const map::TemplateIndex& index, StateCensus& census)
{
    const CensusMap at{mapName, carriersOf(m), index};
    countEventScripts(m, census);
    const std::vector<map::ScriptStates> all = map::scriptStates(m);
    if (all.empty()) {
        return;
    }
    ++census.maps;
    std::set<std::string> stateNames;
    for (const map::MapState& state : m.states) {
        stateNames.insert("_" + state.name);
    }
    for (const map::ScriptStates& states : all) {
        ++census.scripts;
        census.sites += states.sites;
        census.unfolded += states.unfolded;
        countNumbers(m.scripts[states.script], census);
        countPieces(at, states, census);
        if (!states.stage()) {
            census.leftOut += states.pieces.empty() ? 0 : 1;
            if (!states.pieces.empty()) {
                census.leftOutNames.insert(mapName + ": " + states.name);
            }
            continue;
        }
        ++census.stages;
        census.multiPiece += states.pieces.size() > 1 ? 1 : 0;
        if (stateNames.count(states.name) != 0) {
            census.namedAfterStates.insert(mapName + ": " + states.name);
        }
    }
    const std::vector<map::ScriptStates> stages = map::stageScripts(m);
    census.stageMaps += stages.empty() ? 0 : 1;
    census.overlaps += overlapsOf(stages);
}

/// The 16 scripts that set a piece to several numbers: switches of fire and
/// beer, a bridge toggled, the vault and the bought things of the Tower.
void checkLeftOut(const std::set<std::string>& names)
{
    CHECK(names == std::set<std::string>{"2P_Deathtrap.omp: ToggleFire", "2P_RockyRace.omp: BridgeToggle",
                                         "ArcaniumMine.omp: b_switch_fire", "ArcaniumMine.omp: d_switch_fire1_2",
                                         "ArcaniumMine.omp: d_switch_fire3_4", "ArcaniumMine.omp: f_fire_wheel",
                                         "HomeyHalls1of2.omp: BEERFOUNTAIN", "HomeyHalls1of2.omp: BEERSWITCH_01_MINION",
                                         "HomeyHalls1of2.omp: BEERSWITCH_02_MINION",
                                         "HomeyHalls1of2.omp: BEERSWITCH_03_MINION",
                                         "HomeyHalls1of2.omp: BEERSWITCH_E_MINION", "HomeyHalls2of2.omp: BEERFOUNTAIN",
                                         "HomeyHalls2of2.omp: L2_ITSAMINION_2", "HomeyHalls2of2.omp: L2_ITSAMINION_4",
                                         "Tower.omp: CS Buyable - OnEnd CS", "Tower.omp: Vault - In Tower Update"});
}

} // namespace

TEST_CASE("census of the scripts that set states", "[map][stage][game][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const TemplateFixture& templates = TemplateFixture::instance();
    INFO(templates.failure());
    REQUIRE(templates.index() != nullptr);
    StateCensus census;
    size_t mapFiles = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        ++mapFiles;
        const Result<map::Map> m = map::loadMap(f.path);
        REQUIRE(m);
        countMap(file::toUtf8(f.relative.filename()), *m, *templates.index(), census);
    }
    CHECK(mapFiles == 37);
    // 350 scripts of item 25 on 31 maps call SetState 1 135 times: the number
    // a literal at 840, a folded global at 248 (all on the Tower), read at run
    // time or with a piece read at run time at 143
    CHECK(census.maps == 31);
    CHECK(census.scripts == 350);
    CHECK(census.sites == 1135);
    CHECK(census.literal == 840);
    CHECK(census.folded == 248);
    CHECK(census.unfolded == 143);
    // 928 pieces set by the constant sites, script by script: 829 carried by
    // an entity of the map, 760 by a structure piece, 754 by an entity whose
    // template lists states
    CHECK(census.pieces == 928);
    CHECK(census.named == 829);
    CHECK(census.structures == 760);
    CHECK(census.withStates == 754);
    // 329 scripts on 29 maps a stage can be made of, 83 of them setting more
    // than one piece; 16 set a piece to several numbers and are left out
    CHECK(census.stages == 329);
    CHECK(census.stageMaps == 29);
    CHECK(census.multiPiece == 83);
    CHECK(census.leftOut == 16);
    checkLeftOut(census.leftOutNames);
    // two stage scripts of one map that set a piece to different numbers:
    // the order of a stage matters
    CHECK(census.overlaps == 228);
    // only the Tower names stage scripts after its map states
    CHECK(census.namedAfterStates == std::set<std::string>{"Tower.omp: _S00_Broken", "Tower.omp: _S01_Heart",
                                                           "Tower.omp: _S02_Scaff", "Tower.omp: _S03_Fixed"});
    // outside the Tower 54 pieces go past state 0 to an entry that links no
    // chunk (one way bridges, doors, gates, the tree of the elf main domain)
    CHECK(census.pastZeroNoLink.size() == 54);
    CHECK(census.pastZeroNoLink.count("Tower_Spawnpit.omp: ONEWAY_LAVA_A") == 1);
    // the script events of the cutscenes call SetState too, outside item 25
    CHECK(census.eventScripts == 151);
    CHECK(census.eventSites == 287);
}

TEST_CASE("the scripts of a stage are one argument of a command line", "[map][stage]")
{
    CHECK(map::splitStageNames("_S03_Fixed") == std::vector<std::string>{"_S03_Fixed"});
    CHECK(map::splitStageNames(" _S03_Fixed , _S03_M01_Lvl1 ") ==
          std::vector<std::string>{"_S03_Fixed", "_S03_M01_Lvl1"});
    // a name keeps its inner spaces; an empty one is left out
    CHECK(map::splitStageNames("CS Jewel - OnEnd - D5_CAPTUREJEWEL2,,") ==
          std::vector<std::string>{"CS Jewel - OnEnd - D5_CAPTUREJEWEL2"});
    CHECK(map::splitStageNames("").empty());
    CHECK(map::splitStageNames(" , ").empty());
}
