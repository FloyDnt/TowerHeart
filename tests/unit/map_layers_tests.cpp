// The layers of a map file: the spawn groups of main list item 100, the
// cameras of item 102 and the cutscenes of item 103. The synthetic cases
// build a map by hand; the [game] ones pin the counts of the installation.

#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/map/map.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

Bytes u32Bytes(u32 value)
{
    ByteWriter w;
    w.u32v(value);
    return w.take();
}

Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

Bytes vec3Bytes(f32 x, f32 y, f32 z)
{
    ByteWriter w;
    w.f32v(x);
    w.f32v(y);
    w.f32v(z);
    return w.take();
}

/// A record: four class bytes and a list.
Bytes record(u8 a, u8 b, const ListBuilder& fields)
{
    ByteWriter w;
    w.u8v(a);
    w.u8v(b);
    w.u8v(70);
    w.u8v(0);
    w.bytes(fields.build());
    return w.take();
}

/// The `list { 1 -> list of records }` wrapper every block of the main list
/// puts around its records.
Bytes wrapped(const std::vector<Bytes>& records)
{
    ListBuilder inner;
    for (u32 i = 0; i < records.size(); ++i) {
        inner.add(i, records[i]);
    }
    return ListBuilder().add(1, inner.build()).build();
}

/// A reference field: `list { 10 -> id }`.
Bytes ref(u32 id)
{
    return ListBuilder().add(10, u32Bytes(id)).build();
}

/// A map file with the blocks the caller fills in. The header sits at the
/// fixed offset the format puts it at and the main list follows it, which is
/// where parseMap() picks it up.
Bytes mapFileOf(const ListBuilder& main)
{
    ByteWriter w;
    w.bytes(ByteSpan(reinterpret_cast<const u8*>("OMP\0"), 4));
    w.i32v(0x24);
    w.i32v(0);
    w.i32v(20);
    w.u8v(3);
    w.u8v(0);
    w.u8v(70);
    w.u8v(0);
    while (w.buffer().size() < 0x2B) {
        w.u8v(0);
    }
    w.bytes(ListBuilder().add(20, u32Bytes(8)).add(21, u32Bytes(8)).add(30, std::string_view("Test Map")).build());
    w.bytes(main.build());
    return w.take();
}

/// Terrain block big enough that the main list needs the wide header the file
/// format uses, which is what parseMap() scans for.
Bytes terrainBlock()
{
    Bytes grid(8 * 8 * 4, 0);
    return ListBuilder().add(30, u32Bytes(8)).add(31, u32Bytes(8)).add(33, grid).build();
}

/// The start camera of the file, items 22 to 24. Every map carries it, and
/// the main list is found by its first entries, so a synthetic map keeps it.
void addStartCamera(ListBuilder& main)
{
    main.add(22, vec3Bytes(1.0f, 2.0f, 3.0f));
    main.add(23, vec3Bytes(0.0f, 0.0f, 1.0f));
    main.add(24, vec3Bytes(0.0f, 1.0f, 0.0f));
}

/// One entity of a group.
Bytes entityRecord(u8 kind, u32 id, const Vec3& position, u32 linkId)
{
    ListBuilder fields;
    fields.add(10, u32Bytes(id));
    fields.add(11, u32Bytes(0xFFFFFFFFu));
    fields.add(20, vec3Bytes(position.x, position.y, position.z));
    if (linkId != 0) {
        fields.add(70, ref(linkId));
    }
    return record(60, kind, fields);
}

/// A point light entity of class (4,33,70,0): the light block of field 3080
/// the way the maps store it, one field of the eight left out so that the
/// default of the struct shows.
Bytes lightRecord(u32 id, const Vec3& position, u32 color, f32 radius, bool quadratic, i32 effect)
{
    ListBuilder block;
    block.add(3020, u32Bytes(static_cast<u32>(effect)));
    block.add(3021, f32Bytes(0.5f));
    block.add(3023, u32Bytes(quadratic ? 1u : 0u));
    block.add(3024, u32Bytes(color));
    block.add(3025, vec3Bytes(0.0f, 2.5f, 0.0f));
    block.add(3026, Bytes{32});
    block.add(3027, f32Bytes(radius));
    ListBuilder fields;
    fields.add(10, u32Bytes(id));
    fields.add(11, u32Bytes(0xFFFFFFFFu));
    fields.add(20, vec3Bytes(position.x, position.y, position.z));
    fields.add(3080, block.build());
    return record(4, 33, fields);
}

Bytes groupsBlock(const std::vector<std::pair<std::string, std::vector<Bytes>>>& groups)
{
    std::vector<Bytes> records;
    records.reserve(groups.size());
    for (const auto& [name, entities] : groups) {
        ListBuilder fields;
        fields.add(31, std::string_view(name));
        fields.add(32, wrapped(entities));
        records.push_back(record(9, 0, fields));
    }
    ListBuilder inner;
    for (u32 i = 0; i < records.size(); ++i) {
        inner.add(i, records[i]);
    }
    return ListBuilder().add(20, ListBuilder().add(1, inner.build()).build()).build();
}

const map::SpawnGroup* spawnGroupNamed(const map::Map& m, const std::string& name)
{
    for (const map::SpawnGroup& group : m.spawnGroups) {
        if (group.name == name) {
            return &group;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("a spawn group takes its places from the entities that name it", "[map]")
{
    // item 100 carries the group and its units; the group record holds no
    // position at all, which is why the entities are walked for them
    ListBuilder group;
    group.add(10, u32Bytes(4001));
    group.add(11, u32Bytes(0xFFFFFFFFu));
    group.add(12, std::string_view("A_SPWN_BACKUP"));
    group.add(21, wrapped({record(98, 0, ListBuilder().add(20, std::string_view("Halfling Sword"))),
                           record(98, 0, ListBuilder().add(20, std::string_view("Halfling Regular")))}));
    ListBuilder lonely;
    lonely.add(10, u32Bytes(4002));
    lonely.add(12, std::string_view("NOBODY_SPAWNS_HERE"));

    ListBuilder main;
    main.add(20, terrainBlock());
    main.add(21, groupsBlock({{"BASE",
                               {entityRecord(70, 11, Vec3{10.0f, 1.0f, 20.0f}, 4001),
                                entityRecord(70, 12, Vec3{30.0f, 2.0f, 40.0f}, 4001),
                                entityRecord(70, 13, Vec3{50.0f, 3.0f, 60.0f}, 0),
                                // a link to an id no spawn group carries is a
                                // link to another entity, not a spawn point
                                entityRecord(70, 14, Vec3{70.0f, 4.0f, 80.0f}, 13)}},
                              {"CS1_ON", {entityRecord(70, 15, Vec3{90.0f, 5.0f, 100.0f}, 4001)}}}));
    addStartCamera(main);
    main.add(100, wrapped({record(100, 0, group), record(100, 0, lonely)}));
    const Bytes file = mapFileOf(main);

    const Result<map::Map> m = map::parseMap(file);
    REQUIRE(m);
    REQUIRE(m->spawnGroups.size() == 2);
    const map::SpawnGroup* backup = spawnGroupNamed(*m, "A_SPWN_BACKUP");
    REQUIRE(backup != nullptr);
    CHECK(backup->id == 4001);
    REQUIRE(backup->units.size() == 2);
    CHECK(backup->units[0].name == "Halfling Sword");
    CHECK(backup->units[1].name == "Halfling Regular");
    CHECK(backup->units[0].templateId == 0xFFFFFFFFu); // the synthetic unit names no template
    REQUIRE(backup->points.size() == 3);
    CHECK(backup->points[0].entityId == 11);
    CHECK(backup->points[0].position.x == Approx(10.0f));
    CHECK(backup->points[0].group == 0);
    CHECK(backup->points[0].entity == 0);
    // the group of a point is the object group its entity sits in, not the
    // spawn group
    CHECK(backup->points[2].group == 1);
    CHECK(backup->points[2].entityId == 15);
    // a group nothing names is data, not a fault
    CHECK(spawnGroupNamed(*m, "NOBODY_SPAWNS_HERE")->points.empty());

    const map::Entity& linked = m->groups[0].entities[3];
    CHECK(linked.linkId == 13); // read whatever it names
}

TEST_CASE("cameras and cutscenes come out of items 102 and 103", "[map]")
{
    ListBuilder first;
    first.add(10, u32Bytes(65607));
    first.add(12, std::string_view("C_CAM_TROLL2"));
    first.add(20, vec3Bytes(245.69f, 20.965f, 245.317f));
    first.add(21, vec3Bytes(-0.375f, -0.311f, 0.873f));
    first.add(22, vec3Bytes(-0.123f, 0.950f, 0.286f));
    ListBuilder second;
    second.add(10, u32Bytes(65627));
    second.add(12, std::string_view("C_CAM_TROLL1"));
    // a camera of the game may carry a name and nothing else
    ListBuilder scene;
    scene.add(10, u32Bytes(700));
    scene.add(12, std::string_view("C_TROLL_INTRO"));
    scene.add(
        20,
        wrapped(
            {record(
                 53, 7,
                 ListBuilder().add(50, ref(65627)).add(51, ref(65607)).add(52, f32Bytes(4.0f)).add(53, f32Bytes(0.1f))),
             record(53, 7, ListBuilder().add(50, ref(65607)).add(52, f32Bytes(1.0f)))}));
    ListBuilder rail;
    rail.add(10, u32Bytes(701));
    rail.add(12, std::string_view("C_RAILCAM1"));
    rail.add(20, wrapped({record(60, 7, ListBuilder().add(50, ref(65607)))}));
    rail.add(50, f32Bytes(8.0f));

    ListBuilder main;
    main.add(20, terrainBlock());
    main.add(21, groupsBlock({{"BASE", {}}}));
    addStartCamera(main);
    main.add(102, wrapped({record(115, 0, first), record(115, 0, second)}));
    main.add(103, wrapped({record(49, 7, scene), record(59, 7, rail)}));

    const Result<map::Map> m = map::parseMap(mapFileOf(main));
    REQUIRE(m);
    REQUIRE(m->cameras.size() == 2);
    CHECK(m->cameras[0].id == 65607);
    CHECK(m->cameras[0].name == "C_CAM_TROLL2");
    CHECK(m->cameras[0].hasTransform);
    CHECK(m->cameras[0].position.z == Approx(245.317f));
    CHECK(m->cameras[0].forward.x == Approx(-0.375f));
    CHECK(m->cameras[0].up.y == Approx(0.950f));
    CHECK_FALSE(m->cameras[1].hasTransform);
    CHECK(m->cameras[1].name == "C_CAM_TROLL1");

    REQUIRE(m->cutscenes.size() == 2);
    CHECK_FALSE(m->cutscenes[0].rail);
    CHECK(m->cutscenes[0].name == "C_TROLL_INTRO");
    REQUIRE(m->cutscenes[0].shots.size() == 2);
    CHECK(m->cutscenes[0].shots[0].fromCamera == 65627);
    CHECK(m->cutscenes[0].shots[0].toCamera == 65607);
    CHECK(m->cutscenes[0].shots[0].duration == Approx(4.0f));
    CHECK(m->cutscenes[0].shots[1].toCamera == 0); // a shot that holds one camera
    CHECK(m->cutscenes[1].rail);
    CHECK(m->cutscenes[1].duration == Approx(8.0f));
    REQUIRE(m->cutscenes[1].shots.size() == 1);
    CHECK(m->cutscenes[1].shots[0].fromCamera == 65607);
}

TEST_CASE("a map without the layer blocks parses and carries none", "[map]")
{
    ListBuilder main;
    main.add(20, terrainBlock());
    main.add(21, groupsBlock({{"BASE", {entityRecord(70, 1, Vec3{1.0f, 2.0f, 3.0f}, 0)}}}));
    addStartCamera(main);
    const Result<map::Map> m = map::parseMap(mapFileOf(main));
    REQUIRE(m);
    CHECK(m->spawnGroups.empty());
    CHECK(m->cameras.empty());
    CHECK(m->cutscenes.empty());
    CHECK(m->groups.size() == 1);
    CHECK(m->groups[0].isBase());
}

TEST_CASE("every map of the installation carries the same layer counts", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t maps = 0;
    size_t groups = 0;
    size_t placedGroups = 0;
    size_t points = 0;
    size_t cameras = 0;
    size_t placedCameras = 0;
    size_t namedCameras = 0;
    size_t cutscenes = 0;
    size_t rails = 0;
    size_t shots = 0;
    size_t shotRefs = 0;
    size_t resolvedRefs = 0;
    size_t baseGroups = 0;
    size_t baseFirst = 0;
    size_t navPairs = 0;
    size_t navFloored = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        ++maps;
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                // the navigation cell of a placed entity is its position
                // doubled and rounded down, x then z
                if (!entity.hasTransform || (entity.navX == 0 && entity.navZ == 0)) {
                    continue;
                }
                ++navPairs;
                navFloored += entity.navX == static_cast<i32>(entity.position.x * 2.0f) &&
                                      entity.navZ == static_cast<i32>(entity.position.z * 2.0f)
                                  ? 1
                                  : 0;
            }
        }
        std::unordered_set<u32> cameraIds;
        for (const map::MapCamera& camera : m->cameras) {
            cameraIds.insert(camera.id);
            placedCameras += camera.hasTransform ? 1 : 0;
            namedCameras += camera.name.empty() ? 0 : 1;
        }
        cameras += m->cameras.size();
        groups += m->spawnGroups.size();
        for (const map::SpawnGroup& group : m->spawnGroups) {
            points += group.points.size();
            placedGroups += group.points.empty() ? 0 : 1;
        }
        for (const map::Cutscene& scene : m->cutscenes) {
            ++cutscenes;
            rails += scene.rail ? 1 : 0;
            shots += scene.shots.size();
            for (const map::CutsceneShot& shot : scene.shots) {
                for (const u32 id : {shot.fromCamera, shot.toCamera}) {
                    if (id == 0) {
                        continue;
                    }
                    ++shotRefs;
                    resolvedRefs += cameraIds.count(id);
                }
            }
        }
        size_t base = 0;
        for (const map::EntityGroup& group : m->groups) {
            base += group.isBase() ? 1 : 0;
        }
        baseGroups += base;
        baseFirst += !m->groups.empty() && m->groups.front().isBase() ? 1 : 0;
    }
    CHECK(maps == 37);

    // spawn groups: 402 records, 299 of them placed by 1 506 spawn points
    // (record class 60, template id 19). PlayerMap, the developer map, is the
    // one map of the game whose item 100 is empty.
    CHECK(groups == 402);
    CHECK(placedGroups == 299);
    CHECK(points == 1506);

    // cameras: all but two are named and all but seventeen stand somewhere
    CHECK(cameras == 1692);
    CHECK(placedCameras == 1675);
    CHECK(namedCameras == 1690);

    // fields 22 and 23: twice the position rounded down on all but the few
    // entities that were moved after the pair was written; 52 of the pairs
    // are half pairs, entities carrying one of the two fields
    CHECK(navPairs == 55198);
    CHECK(navFloored == 55009);

    // cutscenes of item 103: 146 cut lists and 69 camera rails
    CHECK(cutscenes == 215);
    CHECK(rails == 69);
    CHECK(shots == 597);
    // a shot names cameras of its own map; the ones that do not resolve name
    // cameras that were cut from the file
    CHECK(shotRefs == 784);
    CHECK(resolvedRefs == 726);

    // BASE is the one group that is never switched off, and every map has
    // exactly one, as its first
    CHECK(baseGroups == 37);
    CHECK(baseFirst == 37);
}

TEST_CASE("field 42 of a spawner names another entity of the same map", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // The note used to read field 42 as an "enabled" flag. Over the whole
    // installation its one byte form is 1 on every entity that carries it, so
    // nothing of the game is switched off; the four byte form belongs to the
    // spawners alone and is a link to the entity they belong to.
    size_t targets = 0;
    size_t resolved = 0;
    size_t spawnerTargets = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        std::unordered_set<u32> ids;
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                ids.insert(entity.id);
            }
        }
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                if (entity.targetId == 0) {
                    continue;
                }
                ++targets;
                resolved += ids.count(entity.targetId);
                spawnerTargets += entity.family() == map::EntityFamily::Spawner ? 1 : 0;
            }
        }
    }
    CHECK(targets == 3478);
    CHECK(resolved == 3478);
    CHECK(spawnerTargets == 3478);
}

TEST_CASE("the layers of SlaveCamp and Heaven's Peak read as the files hold them", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    struct Expected
    {
        const char* file;
        size_t groups;
        size_t points;
        size_t cameras;
        size_t placedCameras;
        size_t cutscenes;
    };
    const Expected wanted[] = {{"SlaveCamp.omp", 4, 3, 19, 19, 6}, {"PaladinMain.omp", 26, 91, 119, 118, 1}};
    size_t seen = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        for (const Expected& e : wanted) {
            if (f.path.filename() != e.file) {
                continue;
            }
            const Result<map::Map> m = map::loadMap(f.path);
            INFO(e.file);
            REQUIRE(m);
            ++seen;
            CHECK(m->spawnGroups.size() == e.groups);
            size_t points = 0;
            for (const map::SpawnGroup& group : m->spawnGroups) {
                points += group.points.size();
            }
            CHECK(points == e.points);
            CHECK(m->cameras.size() == e.cameras);
            CHECK(m->cutscenes.size() == e.cutscenes);
            size_t placed = 0;
            for (const map::MapCamera& camera : m->cameras) {
                placed += camera.hasTransform ? 1 : 0;
                CHECK_FALSE(camera.name.empty());
            }
            // one camera of Heaven's Peak carries a name and nothing else
            CHECK(placed == e.placedCameras);
        }
    }
    CHECK(seen == 2);
}

TEST_CASE("a point light entity carries its block and the others carry none", "[map]")
{
    ListBuilder main;
    main.add(20, terrainBlock());
    main.add(21, groupsBlock({{"BASE",
                               {lightRecord(31, Vec3{10.0f, 1.0f, 20.0f}, 0x0080FF, 7.0f, true, 1),
                                lightRecord(32, Vec3{30.0f, 2.0f, 40.0f}, 0xFFFFFF, 12.0f, false, 2),
                                entityRecord(70, 33, Vec3{50.0f, 3.0f, 60.0f}, 0)}}}));
    addStartCamera(main);
    const Bytes file = mapFileOf(main);

    const Result<map::Map> m = map::parseMap(file);
    REQUIRE(m);
    REQUIRE(m->groups.size() == 1);
    REQUIRE(m->groups[0].entities.size() == 3);
    CHECK(m->lightCount() == 2);

    const map::Entity& lantern = m->groups[0].entities[0];
    REQUIRE(lantern.hasLight);
    CHECK(lantern.entityClass() == map::kPointLightClass);
    CHECK(lantern.family() == map::EntityFamily::LightOrZone);
    CHECK(lantern.light.effect == map::LightEffect::Flicker);
    CHECK(lantern.light.effectSpeed == Approx(0.5f));
    CHECK(lantern.light.effectValue == Approx(0.5f)); // the field left out keeps the default
    CHECK(lantern.light.quadratic);
    CHECK(lantern.light.color == 0x0080FFu);
    CHECK(lantern.light.red() == Approx(1.0f));
    CHECK(lantern.light.green() == Approx(128.0f / 255.0f));
    CHECK(lantern.light.blue() == Approx(0.0f));
    CHECK(lantern.light.offset.y == Approx(2.5f));
    CHECK(lantern.light.radius == Approx(7.0f));
    CHECK(lantern.lightPosition().y == Approx(3.5f));
    CHECK(lantern.lightPosition().x == Approx(10.0f));

    const map::Entity& white = m->groups[0].entities[1];
    REQUIRE(white.hasLight);
    CHECK(white.light.effect == map::LightEffect::Fade);
    CHECK_FALSE(white.light.quadratic);
    CHECK(white.light.radius == Approx(12.0f));

    CHECK_FALSE(m->groups[0].entities[2].hasLight);
}

TEST_CASE("the point lights of SlaveCamp read as the file holds them", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<map::Map> m = map::loadMap(root / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp");
    REQUIRE(m);
    // every light of the map is an entity of class (4,33,70,0), and every
    // entity of that class carries the block; the lanterns are orange
    // (ff8000) and the environment lights grey, radius 4 to 20, one to six
    // units above their entity
    size_t lights = 0;
    size_t quadratic = 0;
    size_t lanterns = 0;
    size_t flicker = 0;
    f32 radiusMin = 1000.0f;
    f32 radiusMax = 0.0f;
    for (const map::EntityGroup& group : m->groups) {
        for (const map::Entity& entity : group.entities) {
            const bool lightClass =
                entity.entityClass() == map::kPointLightClass && entity.family() == map::EntityFamily::LightOrZone;
            CHECK(entity.hasLight == lightClass);
            if (!entity.hasLight) {
                continue;
            }
            ++lights;
            CHECK(entity.hasTransform);
            CHECK(entity.light.offset.x == Approx(0.0f));
            CHECK(entity.light.offset.y >= 1.0f);
            CHECK(entity.light.offset.y <= 6.0f);
            CHECK(entity.light.offset.z == Approx(0.0f));
            quadratic += entity.light.quadratic ? 1 : 0;
            lanterns += entity.light.color == 0x0080FFu ? 1 : 0;
            flicker += entity.light.effect == map::LightEffect::Flicker ? 1 : 0;
            radiusMin = std::min(radiusMin, entity.light.radius);
            radiusMax = std::max(radiusMax, entity.light.radius);
        }
    }
    CHECK(lights == 62);
    CHECK(m->lightCount() == 62);
    CHECK(quadratic == 44);
    CHECK(lanterns == 23);
    CHECK(flicker == 24);
    CHECK(radiusMin == Approx(4.0f));
    CHECK(radiusMax == Approx(20.0f));
}

TEST_CASE("an entity keeps the script hooks of the field its class puts them in", "[map]")
{
    // a hook record: the class bytes (156,0,0,4) and one field, 10, the id
    // of a script of item 25
    const auto hook = [](u32 scriptId) {
        ByteWriter w;
        w.u8v(156);
        w.u8v(0);
        w.u8v(0);
        w.u8v(4);
        w.bytes(ListBuilder().add(10, u32Bytes(scriptId)).build());
        return w.take();
    };
    // a slot list: slot -> {10 -> {1 -> hook records}}
    const auto slots = [&hook](const std::vector<std::pair<u32, std::vector<u32>>>& filled) {
        ListBuilder list;
        for (const auto& [slot, ids] : filled) {
            std::vector<Bytes> records;
            for (const u32 id : ids) {
                records.push_back(hook(id));
            }
            list.add(slot, ListBuilder().add(10, wrapped(records)).build());
        }
        return list.build();
    };
    // a trigger keeps its slots right in field 71, a spawner of family 64
    // one list down in 48/60; a vector in a field is no slot list
    ListBuilder trigger;
    trigger.add(10, u32Bytes(21));
    trigger.add(11, u32Bytes(0xFFFFFFFFu));
    trigger.add(20, vec3Bytes(1.0f, 2.0f, 3.0f));
    trigger.add(71, slots({{30, {500}}, {31, {501, 502}}}));
    ListBuilder spawner;
    spawner.add(10, u32Bytes(22));
    spawner.add(11, u32Bytes(0xFFFFFFFFu));
    spawner.add(20, vec3Bytes(4.0f, 5.0f, 6.0f));
    spawner.add(48, ListBuilder().add(60, slots({{30, {503}}})).build());
    ListBuilder plain;
    plain.add(10, u32Bytes(23));
    plain.add(20, vec3Bytes(7.0f, 8.0f, 9.0f));
    plain.add(30, vec3Bytes(1.0f, 0.0f, 0.0f));

    ListBuilder main;
    main.add(20, terrainBlock());
    main.add(21, groupsBlock({{"BASE", {record(38, 70, trigger), record(22, 64, spawner), record(60, 70, plain)}}}));
    addStartCamera(main);
    const Result<map::Map> m = map::parseMap(mapFileOf(main));
    REQUIRE(m.ok());
    REQUIRE(m->groups.size() == 1);
    REQUIRE(m->groups[0].entities.size() == 3);
    const map::Entity& t = m->groups[0].entities[0];
    REQUIRE(t.hooks.size() == 3);
    CHECK(t.hooks[0].slot == 30);
    CHECK(t.hooks[0].scriptId == 500);
    CHECK(t.hooks[0].field == 71);
    CHECK(t.hooks[1].slot == 31);
    CHECK(t.hooks[1].scriptId == 501);
    CHECK(t.hooks[2].scriptId == 502);
    CHECK(t.hooks[2].field == 71);
    const map::Entity& s = m->groups[0].entities[1];
    REQUIRE(s.hooks.size() == 1);
    CHECK(s.hooks[0].field == 48);
    CHECK(s.hooks[0].slot == 30);
    CHECK(s.hooks[0].scriptId == 503);
    CHECK(m->groups[0].entities[2].hooks.empty());
}
