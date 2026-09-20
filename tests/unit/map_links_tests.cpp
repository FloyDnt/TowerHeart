// The links between the entities of a map, the target of a spawner and the
// following point of a waypoint path, as the lines of the links layer: a line
// batch built from the file without an OpenGL context.

#include "map_fixture.hpp"

#include <th/core/content_root.hpp>
#include <th/map/map.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_links.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <string>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

map::Entity entityAt(u32 id, map::EntityFamily family, const Vec3& position)
{
    map::Entity entity;
    entity.id = id;
    entity.flag[1] = static_cast<u8>(family);
    entity.hasTransform = true;
    entity.position = position;
    return entity;
}

map::Entity logicEntity(u32 id, const std::string& name)
{
    map::Entity entity;
    entity.id = id;
    entity.displayName = name;
    return entity;
}

/// A map with the links of the game in miniature: a spawner belonging to a
/// placed entity and one belonging to a squad, a waypoint path of three
/// points, a spawn point of a group and a link to an id no record carries.
map::Map linkedMap()
{
    map::Map file;
    file.groups.resize(2);
    file.groups[0].name = "BASE";
    file.groups[1].name = "CS1_ON";
    map::EntityGroup& base = file.groups[0];

    map::Entity spawner = entityAt(1, map::EntityFamily::Spawner, Vec3{10.0f, 1.0f, 10.0f});
    spawner.targetId = 2;
    base.entities.push_back(spawner);
    base.entities.push_back(entityAt(2, map::EntityFamily::Object, Vec3{20.0f, 1.0f, 10.0f}));
    map::Entity squadSpawner = entityAt(3, map::EntityFamily::Spawner, Vec3{30.0f, 1.0f, 10.0f});
    squadSpawner.targetId = 4;
    base.entities.push_back(squadSpawner);
    base.entities.push_back(logicEntity(4, "Slaves"));

    map::Entity first = entityAt(11, map::EntityFamily::Object, Vec3{0.0f, 2.0f, 50.0f});
    first.linkId = 12;
    map::Entity second = entityAt(12, map::EntityFamily::Object, Vec3{10.0f, 2.0f, 50.0f});
    second.linkId = 13;
    map::Entity third = entityAt(13, map::EntityFamily::Object, Vec3{20.0f, 2.0f, 50.0f});
    base.entities.push_back(first);
    base.entities.push_back(second);
    // the last point of the path sits in a story layer of its own
    file.groups[1].entities.push_back(third);

    map::Entity point = entityAt(21, map::EntityFamily::Object, Vec3{40.0f, 3.0f, 40.0f});
    point.linkId = 4001;
    base.entities.push_back(point);
    map::Entity dead = entityAt(22, map::EntityFamily::Object, Vec3{50.0f, 3.0f, 40.0f});
    dead.linkId = 9999;
    base.entities.push_back(dead);

    map::SpawnGroup group;
    group.id = 4001;
    group.name = "A_SPWN_BACKUP";
    group.points.push_back({21, 0, 6, Vec3{40.0f, 3.0f, 40.0f}});
    group.points.push_back({23, 0, 8, Vec3{60.0f, 3.0f, 40.0f}});
    file.spawnGroups.push_back(group);
    return file;
}

} // namespace

TEST_CASE("the links of a map are the lines both ends of which stand somewhere", "[render][map]")
{
    const map::Map file = linkedMap();
    const render::MapLinks links = render::buildMapLinks(file);
    // the spawner of the placed entity and the two steps of the path draw;
    // the squad stands nowhere, the spawn point is the spawn layer's, the
    // dead id is nobody's
    REQUIRE(links.links.size() == 3);
    CHECK(links.placelessTargets == 1);
    CHECK(links.spawnPointLinks == 1);
    CHECK(links.deadLinks == 1);
    CHECK(links.links[0].kind == render::MapLinkKind::SpawnerTarget);
    CHECK(links.links[0].fromId == 1);
    CHECK(links.links[0].toId == 2);
    CHECK(links.links[0].to.x == Approx(20.0f));
    CHECK(links.links[1].kind == render::MapLinkKind::Reference);
    CHECK(links.links[1].fromId == 11);
    CHECK(links.links[1].toId == 12);
    CHECK(links.links[1].group == 0);
    CHECK(links.links[2].fromId == 12);
    CHECK(links.links[2].toId == 13);

    render::MapFilter everything;
    const render::LineBatch all = render::linkLines(links, everything);
    REQUIRE(all.points.size() == 6);
    CHECK(all.colors.size() == 6);
    // the ends are lifted off the ground so the line is not buried in it
    CHECK(all.points[0].y == Approx(1.0f + render::kLinkLift));
    CHECK(all.colors[0] == render::spawnerLinkColor());
    CHECK(all.colors[2] == render::referenceLinkColor());
    CHECK(render::shownLinks(links, everything) == 3);

    // a link follows the group switch of its source: the second step starts
    // in BASE and stays while the story layer that holds its end is hidden
    render::MapFilter noStory;
    noStory.resizeGroups(2);
    noStory.groups[1] = false;
    CHECK(render::shownLinks(links, noStory) == 3);
    render::MapFilter noBase;
    noBase.resizeGroups(2);
    noBase.groups[0] = false;
    CHECK(render::shownLinks(links, noBase) == 0);
    render::MapFilter noLinks;
    noLinks.links = false;
    CHECK(render::shownLinks(links, noLinks) == 0);
    CHECK(render::linkLines(links, noLinks).points.empty());
}

TEST_CASE("the selection reaches out to what the entity is linked with", "[render][map]")
{
    const map::Map file = linkedMap();
    const render::MapLinks links = render::buildMapLinks(file);
    const glm::vec4 color(1.0f, 0.8f, 0.2f, 1.0f);

    // the middle point of the path: a line to the next point and one back
    // to the point that names it
    const render::LineBatch middle = render::selectionLinks(file, links, file.groups[0].entities[5], color);
    CHECK(middle.points.size() == 4);
    CHECK_FALSE(middle.depthTest);
    CHECK(middle.colors[0] == color);

    // a spawn point: lines to the other points of its group, not to itself
    const render::LineBatch point = render::selectionLinks(file, links, file.groups[0].entities[6], color);
    REQUIRE(point.points.size() == 2);
    CHECK(point.points[1].x == Approx(60.0f));

    // a spawner whose squad stands nowhere has nothing to reach
    CHECK(render::selectionLinks(file, links, file.groups[0].entities[2], color).points.empty());
    // and so has a logic entity itself
    CHECK(render::selectionLinks(file, links, file.groups[0].entities[3], color).points.empty());
}

TEST_CASE("the links of the installation are the waypoint chains and a few spawner targets", "[map][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t references = 0;
    size_t spawnerTargets = 0;
    size_t placeless = 0;
    size_t spawnPoints = 0;
    size_t dead = 0;
    std::map<std::string, size_t> perMap;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        const render::MapLinks links = render::buildMapLinks(*m);
        for (const render::MapLink& link : links.links) {
            (link.kind == render::MapLinkKind::Reference ? references : spawnerTargets) += 1;
        }
        placeless += links.placelessTargets;
        spawnPoints += links.spawnPointLinks;
        dead += links.deadLinks;
        perMap[f.path.stem().string()] = links.links.size();
    }
    // field 70 of a waypoint marker names the next point of its path: 1 309
    // chains, plus three character spawners naming an entity rather than a
    // group; field 42 of a spawner reaches a placed entity on eighteen of
    // 3 478, the rest belong to sides and squads that stand nowhere
    CHECK(references == 1312);
    CHECK(spawnerTargets == 18);
    CHECK(placeless == 3460);
    CHECK(spawnPoints == 1506);
    // 41 spawners of the tower dungeon name a group that was cut, the 304
    // item spawners an id no record of any map carries, two waypoints a
    // point that is gone
    CHECK(dead == 347);
    CHECK(perMap["SlaveCamp"] == 28);
    CHECK(perMap["PaladinMain"] == 105);
    CHECK(perMap["HalflingMain"] == 183);
}
