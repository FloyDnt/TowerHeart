// The calls of the scripts of a map resolved against its entities: which
// argument names who and where, the arrows a spatial call draws, and where a
// call without a placed source starts (the entity its script hangs on). The
// synthetic map carries one case of every outcome; the [game] cases pin the
// numbers of SlaveCamp and, hidden behind [.sweep], of every map.

#include "lua_oracle.hpp"

#include <th/core/content_root.hpp>
#include <th/map/map.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

map::Entity placedEntity(u32 id, const std::string& scriptName, const Vec3& position)
{
    map::Entity entity;
    entity.id = id;
    entity.scriptName = scriptName;
    entity.hasTransform = true;
    entity.position = position;
    return entity;
}

map::Entity logicEntity(u32 id, const std::string& displayName)
{
    map::Entity entity;
    entity.id = id;
    entity.displayName = displayName;
    return entity;
}

map::ScriptEntry scriptOf(u32 id, const std::string& name, const std::string& source)
{
    const Result<Bytes> bytes = oracle::compileLua50(source);
    REQUIRE(bytes.ok());
    map::ScriptEntry entry;
    entry.id = id;
    entry.name = name;
    entry.bytecode = *bytes;
    return entry;
}

/// A trigger hooking a script that moves, teleports, spawns and clones; a
/// script nothing hooks; a spawn unit hooking a script; a cutscene body
/// hooking one around its centre entity.
map::Map callingMap()
{
    map::Map file;
    file.groups.resize(1);
    map::EntityGroup& base = file.groups[0];
    base.name = "BASE";
    map::Entity trigger = placedEntity(1, "T_TRIGGER", Vec3{10.0f, 1.0f, 10.0f});
    trigger.hooks.push_back(map::ScriptHook{30, 10, 71});
    base.entities.push_back(trigger);
    base.entities.push_back(placedEntity(2, "WP", Vec3{40.0f, 1.0f, 10.0f}));
    base.entities.push_back(placedEntity(3, "CH", Vec3{30.0f, 1.0f, 20.0f}));
    base.entities.push_back(logicEntity(4, "SQUAD"));
    map::Entity point = placedEntity(5, "SP", Vec3{50.0f, 2.0f, 50.0f});
    point.linkId = 100;
    base.entities.push_back(point);
    base.entities.push_back(placedEntity(6, "GATE", Vec3{60.0f, 1.0f, 10.0f}));

    map::SpawnGroup group;
    group.id = 100;
    group.name = "BACKUP";
    map::SpawnUnit unit;
    unit.name = "Halfling Sword";
    unit.hooks.push_back(map::ScriptHook{30, 12, 26});
    group.units.push_back(unit);
    group.points.push_back(map::SpawnPoint{5, 0, 4, Vec3{50.0f, 2.0f, 50.0f}});
    file.spawnGroups.push_back(group);

    map::CutsceneBody body;
    body.name = "CS_END";
    body.centerEntity = "GATE";
    body.hooks.push_back(map::ScriptHook{32, 14, 0});
    file.cutsceneBodies.push_back(body);

    file.scripts.push_back(scriptOf(10, "t_move",
                                    "MoveCharacterToTarget(\"CH\", \"WP\", 0, 0)\n"
                                    "MoveGroupToTarget(\"SQUAD\", \"WP\", 0, 0)\n"
                                    "TeleportCharacterToEntity(GetTargetAlias(), \"GATE\")\n"
                                    "MoveCharacterToTarget(\"NOBODY\", \"WP\", 0, 0)\n"
                                    "MoveCharacterToTarget(\"CH\", \"GHOST\", 0, 0)\n"
                                    "SpawnCharacterSet(\"SP\")\n"
                                    "CloneEntity(\"GATE\")\n"));
    file.scripts.push_back(scriptOf(11, "lonely", "SpawnCharacterSet(\"SP\")\n"));
    file.scripts.push_back(scriptOf(12, "unit_spawned",
                                    "MoveCharacterToTarget(GetTargetAlias(), \"WP\", 0, 0)\n"
                                    "SpawnCharacterSet(\"SP\")\n"));
    file.scripts.push_back(scriptOf(13, "idle", "Print(\"x\")\n"));
    file.scripts.push_back(scriptOf(14, "cs_end", "TeleportCharacterToEntity(\"CH\", \"WP\")\n"));
    return file;
}

size_t arrowsBetween(const map::MapScriptCalls& calls, u32 from, u32 to, map::CallFamily family)
{
    size_t count = 0;
    for (const map::ScriptArrow& arrow : calls.arrows) {
        count += arrow.fromId == from && arrow.toId == to && arrow.family == family ? 1 : 0;
    }
    return count;
}

} // namespace

TEST_CASE("the shapes of the spatial calls name who and where", "[map][calls]")
{
    const map::CallShape move = map::callShape("MoveCharacterToTarget");
    CHECK(move.family == map::CallFamily::Move);
    CHECK(move.who == 0);
    CHECK(move.where == 1);
    CHECK(map::callShape("TeleportCharacterToEntity").family == map::CallFamily::Teleport);
    const map::CallShape spawn = map::callShape("SpawnCharacterSet");
    CHECK(spawn.family == map::CallFamily::Spawn);
    CHECK(spawn.who == -1);
    CHECK(spawn.where == 0);
    CHECK(map::callShape("CloneEntity").family == map::CallFamily::Spawn);
    CHECK(map::callShape("SetOpenWayPointIndex").family == map::CallFamily::Waypoint);
    const map::CallShape link = map::callShape("SetWayPointLink");
    CHECK(link.where == 2);
    CHECK(map::callShape("Print").family == map::CallFamily::Other);
    CHECK(map::callShape("Print").where == -1);
    CHECK(map::callFamilyName(map::CallFamily::Spawn) == "spawn");
    CHECK(map::callEndKindName(map::CallEndKind::Unmatched) == "unmatched");
}

TEST_CASE("a spatial call draws an arrow from who stands somewhere to where", "[map][calls]")
{
    const map::Map file = callingMap();
    const map::MapScriptIndex index = map::MapScriptIndex::build(file);
    const map::MapScriptCalls calls = map::buildScriptCalls(file, index);

    // eight calls of the trigger script, one of the lonely one, three of the
    // unit's, one of the idle one and one of the cutscene's
    REQUIRE(calls.calls.size() == 14);
    CHECK(calls.scriptsWithCalls == 5);
    CHECK(calls.notGlobal == 0);
    REQUIRE(calls.anchors.size() == 5);
    REQUIRE(calls.anchors[0].size() == 1);
    CHECK(calls.anchors[0][0].entityId == 1);
    CHECK(calls.anchors[1].empty());
    REQUIRE(calls.anchors[2].size() == 1);
    CHECK(calls.anchors[2][0].entityId == 5); // the spawn point of the unit's group
    REQUIRE(calls.anchors[4].size() == 1);
    CHECK(calls.anchors[4][0].entityId == 6); // the centre of the cutscene

    // the ends of the first call: a placed character and a placed waypoint
    const map::ScriptCall& first = calls.calls[0];
    CHECK(first.site.function == "MoveCharacterToTarget");
    REQUIRE(first.ends.size() == 4);
    CHECK(first.ends[0].kind == map::CallEndKind::Placed);
    CHECK(first.ends[0].entityIds == std::vector<u32>{3});
    CHECK(first.ends[1].kind == map::CallEndKind::Placed);
    CHECK(first.ends[2].kind == map::CallEndKind::Number);
    CHECK(calls.calls[1].ends[0].kind == map::CallEndKind::Logic);
    CHECK(calls.calls[1].ends[0].entityIds == std::vector<u32>{4});
    CHECK(calls.calls[3].ends[0].kind == map::CallEndKind::Dynamic);
    CHECK(calls.calls[4].ends[0].kind == map::CallEndKind::Unmatched);

    // who stands somewhere starts the arrow; a squad, a result and a dead
    // name hand it to the trigger the script hangs on; a dead target draws
    // nothing; a spawn and a clone start at the trigger too
    REQUIRE(calls.arrows.size() == 8);
    CHECK(arrowsBetween(calls, 3, 2, map::CallFamily::Move) == 1);
    CHECK(arrowsBetween(calls, 1, 2, map::CallFamily::Move) == 2);
    CHECK(arrowsBetween(calls, 1, 6, map::CallFamily::Teleport) == 1);
    CHECK(arrowsBetween(calls, 1, 5, map::CallFamily::Spawn) == 1);
    CHECK(arrowsBetween(calls, 1, 6, map::CallFamily::Spawn) == 1);
    // the unit's script starts at the spawn point of its group
    CHECK(arrowsBetween(calls, 5, 2, map::CallFamily::Move) == 1);
    // the cutscene's names a placed character, so its centre is not needed
    CHECK(arrowsBetween(calls, 3, 2, map::CallFamily::Teleport) == 1);
    CHECK(calls.arrowsOf(map::CallFamily::Move) == 4);
    CHECK(calls.arrowsOf(map::CallFamily::Teleport) == 2);
    CHECK(calls.arrowsOf(map::CallFamily::Spawn) == 2);
    CHECK(calls.arrowsOf(map::CallFamily::Waypoint) == 0);
    CHECK_FALSE(calls.arrows[0].fromAnchor);
    CHECK(calls.arrows[1].fromAnchor);
    CHECK(calls.arrows[0].from.x == Approx(30.0f));
    CHECK(calls.arrows[0].to.x == Approx(40.0f));
    CHECK(calls.arrows[0].group == 0);
    CHECK(calls.arrows[0].entity == 2);
    CHECK(calls.arrows[0].call == 0);

    // the squad, two results, two dead names, the lonely spawn and the spawn
    // point spawning itself
    CHECK(calls.placelessEnds == 1);
    CHECK(calls.dynamicEnds == 2);
    CHECK(calls.deadNames == 2);
    CHECK(calls.unanchored == 1);
    CHECK(calls.selfArrows == 1);

    // the census: the most called function first, every position summed
    const std::vector<map::CallCensusRow> census = map::callCensus(calls);
    REQUIRE(census.size() == 7);
    CHECK(census[0].function == "MoveCharacterToTarget");
    CHECK(census[0].calls == 4);
    CHECK(census[0].arity.at(4) == 4);
    REQUIRE(census[0].positions.size() == 4);
    CHECK(census[0].positions[0].at(map::CallEndKind::Placed) == 2);
    CHECK(census[0].positions[0].at(map::CallEndKind::Unmatched) == 1);
    CHECK(census[0].positions[0].at(map::CallEndKind::Dynamic) == 1);
    CHECK(census[0].positions[1].at(map::CallEndKind::Placed) == 3);
    CHECK(census[0].positions[1].at(map::CallEndKind::Unmatched) == 1);
    CHECK(census[0].positions[2].at(map::CallEndKind::Number) == 4);
    CHECK(census[1].function == "SpawnCharacterSet");
    CHECK(census[1].calls == 3);
    CHECK(census[2].function == "GetTargetAlias");
    CHECK(census[3].function == "TeleportCharacterToEntity");
    CHECK(census[4].function == "CloneEntity");

    // the calls of an entity: the ones naming it, and the ones starting at
    // it because the script hangs there
    CHECK(map::callsOf(calls, 2) == std::vector<size_t>{0, 1, 4, 10, 13});
    CHECK(map::callsOf(calls, 1) == std::vector<size_t>{1, 3, 4, 6, 7});
    CHECK(map::callsOf(calls, 3) == std::vector<size_t>{0, 5, 13});
    CHECK(map::callsOf(calls, 99).empty());
}

TEST_CASE("the script hooks of the entities of a synthetic record are read", "[map][calls]")
{
    // the hooks of an entity sit in a field its class picks; the parser
    // tries every list valued field for the slot shape, which the class
    // bytes of the hook records make unmistakable
    const map::Map file = callingMap();
    CHECK(file.groups[0].entities[0].hooks.size() == 1);
    CHECK(file.groups[0].entities[0].hooks[0].field == 71);
    CHECK(file.groups[0].entities[0].hooks[0].scriptId == 10);
}

namespace {

/// The placed entity of the map carrying `name`, by the index; fails when
/// none or several do.
u32 placedIdOf(const map::Map& file, const map::MapScriptIndex& index, const std::string& name)
{
    const std::vector<u32>* ids = index.entities(name);
    REQUIRE(ids != nullptr);
    std::vector<u32> placed;
    for (const map::EntityGroup& group : file.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.hasTransform && std::find(ids->begin(), ids->end(), entity.id) != ids->end()) {
                placed.push_back(entity.id);
            }
        }
    }
    REQUIRE(placed.size() == 1);
    return placed[0];
}

size_t arrowsFrom(const map::MapScriptCalls& calls, u32 id)
{
    size_t count = 0;
    for (const map::ScriptArrow& arrow : calls.arrows) {
        count += arrow.fromId == id ? 1 : 0;
    }
    return count;
}

size_t arrowsTo(const map::MapScriptCalls& calls, u32 id)
{
    size_t count = 0;
    for (const map::ScriptArrow& arrow : calls.arrows) {
        count += arrow.toId == id ? 1 : 0;
    }
    return count;
}

const map::CallCensusRow* rowOf(const std::vector<map::CallCensusRow>& census, const std::string& function)
{
    for (const map::CallCensusRow& row : census) {
        if (row.function == function) {
            return &row;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("the calls of SlaveCamp draw the arrows of the camp", "[map][calls][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const Result<map::Map> loaded = map::loadMap(root / "Maps" / "domain_01" / "Sub 01 - Slave Camp" / "SlaveCamp.omp");
    REQUIRE(loaded.ok());
    const map::MapScriptIndex index = map::MapScriptIndex::build(*loaded);
    const map::MapScriptCalls calls = map::buildScriptCalls(*loaded, index);

    // 253 calls in 108 of the 117 scripts, one of them through a table field
    CHECK(calls.calls.size() == 253);
    CHECK(calls.scriptsWithCalls == 108);
    CHECK(calls.notGlobal == 1);

    // the seven spatial functions of the task, position by position
    const std::vector<map::CallCensusRow> census = map::callCensus(calls);
    const map::CallCensusRow* group = rowOf(census, "MoveGroupToTarget");
    REQUIRE(group != nullptr);
    CHECK(group->calls == 28);
    CHECK(group->positions[0].at(map::CallEndKind::Logic) == 28);
    CHECK(group->positions[1].at(map::CallEndKind::Placed) == 26);
    CHECK(group->positions[1].at(map::CallEndKind::Unmatched) == 2);
    const map::CallCensusRow* character = rowOf(census, "MoveCharacterToTarget");
    REQUIRE(character != nullptr);
    CHECK(character->calls == 9);
    CHECK(character->positions[0].at(map::CallEndKind::Placed) == 1);
    CHECK(character->positions[0].at(map::CallEndKind::Logic) == 2);
    CHECK(character->positions[0].at(map::CallEndKind::Dynamic) == 6);
    CHECK(character->positions[1].at(map::CallEndKind::Placed) == 3);
    CHECK(character->positions[1].at(map::CallEndKind::Unmatched) == 6);
    const map::CallCensusRow* spawn = rowOf(census, "SpawnCharacterSet");
    REQUIRE(spawn != nullptr);
    CHECK(spawn->calls == 3);
    CHECK(spawn->positions[0].at(map::CallEndKind::Placed) == 3);
    const map::CallCensusRow* teleport = rowOf(census, "TeleportCharacterToEntity");
    REQUIRE(teleport != nullptr);
    CHECK(teleport->calls == 2);
    CHECK(teleport->positions[0].at(map::CallEndKind::Placed) == 2);
    CHECK(teleport->positions[1].at(map::CallEndKind::Placed) == 2);
    const map::CallCensusRow* open = rowOf(census, "SetOpenWayPointIndex");
    REQUIRE(open != nullptr);
    CHECK(open->calls == 1);
    CHECK(open->positions[0].at(map::CallEndKind::Placed) == 1);
    CHECK(open->positions[1].at(map::CallEndKind::Number) == 1);
    const map::CallCensusRow* patrol = rowOf(census, "PatrolCharacterToTarget");
    REQUIRE(patrol != nullptr);
    CHECK(patrol->calls == 1);
    CHECK(patrol->positions[0].at(map::CallEndKind::Dynamic) == 1);
    CHECK(patrol->positions[1].at(map::CallEndKind::Unmatched) == 1);
    CHECK(rowOf(census, "CloneEntity") == nullptr);

    // 28 arrows: two teleports and a move of the troll scene with both ends
    // named, three spawns and twenty two moves of squads hanging on their
    // triggers; the squads stand nowhere, twelve names are carried by
    // nothing, thirteen calls hang on nothing placed
    REQUIRE(calls.arrows.size() == 28);
    CHECK(calls.arrowsOf(map::CallFamily::Teleport) == 2);
    CHECK(calls.arrowsOf(map::CallFamily::Move) == 23);
    CHECK(calls.arrowsOf(map::CallFamily::Spawn) == 3);
    CHECK(calls.arrowsOf(map::CallFamily::Waypoint) == 0);
    CHECK(calls.placelessEnds == 34);
    CHECK(calls.dynamicEnds == 0);
    CHECK(calls.deadNames == 12);
    CHECK(calls.unanchored == 13);
    CHECK(calls.selfArrows == 0);
    // 62 hooks on 41 entities hang 52 of the 117 scripts on something placed
    CHECK(calls.entityHooks == 62);
    CHECK(calls.hookedEntities == 41);
    CHECK(calls.anchoredScripts == 52);

    // the gate wheel of the cell block hangs six moves to the fight; the
    // troll moves and teleports to its waypoint and sends two squads on
    const u32 wheel = placedIdOf(*loaded, index, "B_WHEEL");
    CHECK(arrowsFrom(calls, wheel) == 6);
    const u32 troll = placedIdOf(*loaded, index, "C_TROLL");
    const u32 trollWay = placedIdOf(*loaded, index, "C_TROLL_WAY");
    CHECK(arrowsFrom(calls, troll) == 4);
    CHECK(arrowsTo(calls, trollWay) == 2);
    size_t trollNamed = 0;
    for (const map::ScriptArrow& arrow : calls.arrows) {
        if (arrow.fromId == troll && !arrow.fromAnchor) {
            ++trollNamed;
        }
    }
    CHECK(trollNamed == 2);

    // the wheel of the gate names no spatial call, but c_open_gate reads it
    const u32 gateWheel = placedIdOf(*loaded, index, "C_WHEEL1");
    const std::vector<size_t> wheelCalls = map::callsOf(calls, gateWheel);
    REQUIRE_FALSE(wheelCalls.empty());
    bool readsTheWheel = false;
    for (const size_t call : wheelCalls) {
        const map::ScriptCall& site = calls.calls[call];
        if (loaded->scripts[site.script].name == "c_open_gate" &&
            script::callText(site.site) == "GetWheelTurnRatio(\"C_WHEEL1\")") {
            readsTheWheel = true;
        }
    }
    CHECK(readsTheWheel);
    CHECK(arrowsFrom(calls, gateWheel) == 0);
}

TEST_CASE("the arrows of the installation", "[map][calls][.sweep]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    size_t maps = 0;
    size_t sites = 0;
    size_t scripts = 0;
    size_t notGlobal = 0;
    size_t arrows = 0;
    std::map<map::CallFamily, size_t> families;
    size_t placeless = 0;
    size_t dynamic = 0;
    size_t dead = 0;
    size_t unanchored = 0;
    size_t self = 0;
    size_t entityHooks = 0;
    size_t hookedEntities = 0;
    size_t anchoredScripts = 0;
    std::map<std::string, size_t> perMap;
    std::map<std::string, size_t> perFunction;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m.ok());
        const map::MapScriptIndex index = map::MapScriptIndex::build(*m);
        const map::MapScriptCalls calls = map::buildScriptCalls(*m, index);
        ++maps;
        sites += calls.calls.size();
        scripts += calls.scriptsWithCalls;
        notGlobal += calls.notGlobal;
        arrows += calls.arrows.size();
        for (const map::ScriptArrow& arrow : calls.arrows) {
            ++families[arrow.family];
        }
        placeless += calls.placelessEnds;
        dynamic += calls.dynamicEnds;
        dead += calls.deadNames;
        unanchored += calls.unanchored;
        self += calls.selfArrows;
        entityHooks += calls.entityHooks;
        hookedEntities += calls.hookedEntities;
        anchoredScripts += calls.anchoredScripts;
        perMap[f.path.stem().string()] = calls.arrows.size();
        for (const map::ScriptCall& call : calls.calls) {
            if (call.site.global()) {
                ++perFunction[call.site.function];
            }
        }
    }
    CHECK(maps == 37);
    // the 4 890 scripts with byte code make 19 662 calls, 4 788 of them
    // calling something; 132 go through a table field
    CHECK(sites == 19662);
    CHECK(scripts == 4788);
    CHECK(notGlobal == 132);
    // the seven functions of the task, as many calls as the GETGLOBAL
    // references of their names in the records of item 25
    CHECK(perFunction["SpawnCharacterSet"] == 581);
    CHECK(perFunction["MoveCharacterToTarget"] == 488);
    CHECK(perFunction["MoveGroupToTarget"] == 287);
    CHECK(perFunction["TeleportCharacterToEntity"] == 238);
    CHECK(perFunction["SetOpenWayPointIndex"] == 156);
    CHECK(perFunction["PatrolCharacterToTarget"] == 133);
    CHECK(perFunction["CloneEntity"] == 115);
    CHECK(arrows == 1989);
    CHECK(families[map::CallFamily::Teleport] == 216);
    CHECK(families[map::CallFamily::Move] == 1205);
    CHECK(families[map::CallFamily::Spawn] == 382);
    CHECK(families[map::CallFamily::Waypoint] == 186);
    CHECK(placeless == 356);
    CHECK(dynamic == 276);
    CHECK(dead == 382);
    CHECK(unanchored == 590);
    CHECK(self == 3);
    CHECK(entityHooks == 4563);
    CHECK(hookedEntities == 3358);
    CHECK(anchoredScripts == 2508);
    CHECK(perMap["PaladinMain"] == 214);
    CHECK(perMap["HalflingMain"] == 160);
    CHECK(perMap["SlaveCamp"] == 28);
    CHECK(perMap["PlayerMap"] == 0);
}
