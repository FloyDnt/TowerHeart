// Moving the entities of a map with the pointer and following the edits in
// the scene: the ray through a pixel, where it meets the height field, the
// position a drag gives (over the terrain, over the plane at the entity's
// height, upright with Shift, in whole units with Ctrl), the nudge of the
// arrow keys, and the scene of a synthetic map brought up to a moved, copied
// or removed entity without being built again. No window and no context.

#include "map_builders.hpp"

#include <th/lab/edit_session.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/render/camera.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_scene.hpp>

#include <glm/glm.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <optional>
#include <string>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

/// A grid of `size` cells whose ground rises one unit per cell along x, from
/// `base` at x = 0: the height under (x, z) is base + x.
map::Terrain slope(u32 size, f32 base)
{
    map::Terrain terrain;
    terrain.width = size;
    terrain.height = size;
    terrain.cells.resize(static_cast<size_t>(size) * size);
    for (u32 z = 0; z < size; ++z) {
        for (u32 x = 0; x < size; ++x) {
            terrain.cells[static_cast<size_t>(z) * size + x].rawHeight = static_cast<u16>((base + x) * 32.0f);
        }
    }
    return terrain;
}

/// A flat grid at `height`.
map::Terrain flat(u32 size, f32 height)
{
    map::Terrain terrain = slope(size, height);
    for (map::TerrainCell& cell : terrain.cells) {
        cell.rawHeight = static_cast<u16>(height * 32.0f);
    }
    return terrain;
}

render::Ray downAt(f32 x, f32 z, f32 from = 100.0f)
{
    return render::Ray{glm::vec3(x, from, z), glm::vec3(0.0f, -1.0f, 0.0f)};
}

/// A ray from `eye` through `target`.
render::Ray through(const glm::vec3& eye, const glm::vec3& target)
{
    return render::Ray{eye, glm::normalize(target - eye)};
}

} // namespace

TEST_CASE("the ground under a point blends the four cells around it", "[map][drag]")
{
    const map::Terrain terrain = slope(8, 2.0f);
    CHECK(map::groundHeight(terrain, 0.0f, 0.0f) == Approx(2.0f));
    CHECK(map::groundHeight(terrain, 3.0f, 5.0f) == Approx(5.0f));
    CHECK(map::groundHeight(terrain, 3.25f, 1.5f) == Approx(5.25f));
    // off the grid: the height of the nearest edge
    CHECK(map::groundHeight(terrain, -4.0f, 2.0f) == Approx(2.0f));
    CHECK(map::groundHeight(terrain, 40.0f, 2.0f) == Approx(9.0f));
    CHECK(map::groundHeight(terrain, NAN, 2.0f) == Approx(2.0f));
    CHECK(map::groundHeight(map::Terrain{}, 1.0f, 1.0f) == 0.0f);
}

TEST_CASE("a pixel ray goes back through the point the pixel shows", "[map][drag]")
{
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    camera.setPosition(glm::vec3(300.0f, 400.0f, 120.0f));
    camera.setLookDirection(glm::vec3(0.1f, -1.0f, 0.4f));
    const glm::vec2 size(1200.0f, 700.0f);
    const glm::mat4 viewProj = camera.projection(size.x / size.y) * camera.view();
    const glm::vec3 point(308.541779f, 168.083282f, 255.352905f);
    const std::optional<glm::vec2> pixel = render::projectToPixel(viewProj, point, size);
    REQUIRE(pixel);
    const render::Ray ray = render::pixelRay(viewProj, *pixel, size);
    // the ray passes the point within a thousandth of a unit
    const glm::vec3 toPoint = point - ray.origin;
    const glm::vec3 closest = ray.origin + ray.direction * glm::dot(toPoint, ray.direction);
    CHECK(glm::length(closest - point) < 1e-3f);
    // a point behind the eye lands on no pixel
    CHECK_FALSE(render::projectToPixel(viewProj, camera.position() - camera.forward() * 10.0f, size));
}

TEST_CASE("a ray comes down onto the height field where the ground is", "[map][drag]")
{
    const map::Terrain terrain = slope(16, 1.0f);
    // straight down onto the slope
    const std::optional<glm::vec3> down = render::rayTerrain(terrain, downAt(4.5f, 3.0f));
    REQUIRE(down);
    CHECK(down->x == Approx(4.5f));
    CHECK(down->y == Approx(5.5f));
    CHECK(down->z == Approx(3.0f));
    // a slanted ray against the rising ground: where its height meets the slope
    // y = 1 + x along the ray from (0, 20, 5) towards (10, 0, 5): 20 - 2x = 1 + x
    const std::optional<glm::vec3> slanted =
        render::rayTerrain(terrain, through(glm::vec3(0.0f, 20.0f, 5.0f), glm::vec3(10.0f, 0.0f, 5.0f)));
    REQUIRE(slanted);
    CHECK(slanted->x == Approx(19.0f / 3.0f).margin(1e-3));
    CHECK(slanted->y == Approx(1.0f + 19.0f / 3.0f).margin(1e-3));
    // up into the sky, off the grid, and from under the ground: nothing
    CHECK_FALSE(render::rayTerrain(terrain, render::Ray{glm::vec3(4.0f, 30.0f, 4.0f), glm::vec3(0.0f, 1.0f, 0.0f)}));
    CHECK_FALSE(render::rayTerrain(terrain, downAt(40.0f, 4.0f)));
    CHECK_FALSE(render::rayTerrain(terrain, downAt(4.0f, 4.0f, 2.0f)));
    // a plane ahead and behind
    const render::Ray ray = downAt(2.0f, 3.0f, 50.0f);
    const std::optional<glm::vec3> plane = render::rayPlane(ray, glm::vec3(0.0f, 168.0f, 0.0f), glm::vec3(0, 1, 0));
    CHECK_FALSE(plane); // the plane is above the origin: behind the ray
    const std::optional<glm::vec3> floor = render::rayPlane(ray, glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0, 1, 0));
    REQUIRE(floor);
    CHECK(floor->y == Approx(10.0f));
}

TEST_CASE("a drag keeps an entity on the terrain or at its height", "[map][drag]")
{
    const map::Terrain terrain = slope(32, 2.0f);
    const glm::vec3 forward(0.0f, -1.0f, 0.0f);

    SECTION("on the ground it follows the ground")
    {
        const glm::vec3 start(5.0f, map::groundHeight(terrain, 5.0f, 6.0f) + 0.01f, 6.0f);
        CHECK(render::standsOnTerrain(terrain, start));
        const std::optional<render::EntityDrag> drag =
            render::beginEntityDrag(terrain, start, downAt(5.0f, 6.0f), forward, false);
        REQUIRE(drag);
        CHECK(drag->ground == render::DragGround::Terrain);
        // the pointer moved two units along x and one and a half along z
        const std::optional<glm::vec3> moved = render::dragPosition(terrain, *drag, downAt(7.0f, 7.5f), false);
        REQUIRE(moved);
        CHECK(moved->x == Approx(7.0f));
        CHECK(moved->z == Approx(7.5f));
        CHECK(moved->y == Approx(9.0f)); // the height under the new place, 2 + 7
        // Ctrl: the move rounds to whole units
        const std::optional<glm::vec3> snapped = render::dragPosition(terrain, *drag, downAt(7.4f, 7.6f), true);
        REQUIRE(snapped);
        CHECK(snapped->x == Approx(7.0f));
        CHECK(snapped->z == Approx(8.0f));
        CHECK(snapped->y == Approx(9.0f));
        // the pointer off the grid: no position, the viewport keeps the last one
        CHECK_FALSE(render::dragPosition(terrain, *drag, downAt(-20.0f, 7.0f), false));
    }

    SECTION("above the ground it keeps its height")
    {
        // the stair rubble of the tower stands at 168 over a terrain at 18
        const map::Terrain low = flat(400, 18.0f);
        const glm::vec3 start(304.541779f, 168.083282f, 255.352905f);
        CHECK_FALSE(render::standsOnTerrain(low, start));
        const glm::vec3 eye(300.0f, 260.0f, 200.0f);
        const std::optional<render::EntityDrag> drag =
            render::beginEntityDrag(low, start, through(eye, start), glm::normalize(start - eye), false);
        REQUIRE(drag);
        CHECK(drag->ground == render::DragGround::Plane);
        CHECK(glm::length(drag->grab - start) < 1e-3f);
        const glm::vec3 target = start + glm::vec3(2.0f, 0.0f, 0.0f);
        const std::optional<glm::vec3> moved = render::dragPosition(low, *drag, through(eye, target), false);
        REQUIRE(moved);
        CHECK(moved->x == Approx(306.541779f).margin(1e-3));
        CHECK(moved->y == Approx(168.083282f));
        CHECK(moved->z == Approx(255.352905f).margin(1e-3));
        // Ctrl: 2.4 units of pointer travel are a move of 2
        const std::optional<glm::vec3> snapped =
            render::dragPosition(low, *drag, through(eye, start + glm::vec3(2.4f, 0.0f, -0.3f)), true);
        REQUIRE(snapped);
        CHECK(snapped->x == Approx(306.541779f));
        CHECK(snapped->z == Approx(255.352905f));
    }

    SECTION("with Shift only the height changes")
    {
        const glm::vec3 start(10.0f, 40.0f, 10.0f);
        const glm::vec3 eye(10.0f, 45.0f, -20.0f); // looking along +z, a little down
        const glm::vec3 view = glm::normalize(start - eye);
        const std::optional<render::EntityDrag> drag =
            render::beginEntityDrag(terrain, start, through(eye, start), view, true);
        REQUIRE(drag);
        CHECK(drag->ground == render::DragGround::Vertical);
        CHECK(drag->normal.y == 0.0f);
        // the pointer three units higher and one to the side
        const std::optional<glm::vec3> raised =
            render::dragPosition(terrain, *drag, through(eye, start + glm::vec3(1.0f, 3.0f, 0.0f)), false);
        REQUIRE(raised);
        CHECK(raised->x == Approx(10.0f));
        CHECK(raised->z == Approx(10.0f));
        CHECK(raised->y == Approx(43.0f).margin(1e-3));
        const std::optional<glm::vec3> snapped =
            render::dragPosition(terrain, *drag, through(eye, start + glm::vec3(0.0f, 2.6f, 0.0f)), true);
        REQUIRE(snapped);
        CHECK(snapped->y == Approx(43.0f));
    }
}

TEST_CASE("an arrow key moves along the world axis nearest the view", "[map][drag]")
{
    const glm::vec3 alongZ(0.3f, -0.8f, 0.9f);
    CHECK(render::nudgeAxis(render::NudgeKey::Up, alongZ) == glm::vec3(0, 0, 1));
    CHECK(render::nudgeAxis(render::NudgeKey::Down, alongZ) == glm::vec3(0, 0, -1));
    CHECK(render::nudgeAxis(render::NudgeKey::Right, alongZ) == glm::vec3(-1, 0, 0));
    CHECK(render::nudgeAxis(render::NudgeKey::Left, alongZ) == glm::vec3(1, 0, 0));
    const glm::vec3 alongMinusX(-0.9f, -0.2f, 0.1f);
    CHECK(render::nudgeAxis(render::NudgeKey::Up, alongMinusX) == glm::vec3(-1, 0, 0));
    CHECK(render::nudgeAxis(render::NudgeKey::Right, alongMinusX) == glm::vec3(0, 0, -1));

    const map::Terrain terrain = slope(16, 2.0f);
    // on the ground a sideways nudge keeps it there; a nudge with height is the plain sum
    const glm::vec3 grounded(3.0f, 5.0f, 3.0f);
    CHECK(render::nudgedPosition(terrain, grounded, glm::vec3(1, 0, 0)) == glm::vec3(4.0f, 6.0f, 3.0f));
    CHECK(render::nudgedPosition(terrain, grounded, glm::vec3(0, 0.1f, 0)) == glm::vec3(3.0f, 5.1f, 3.0f));
    const glm::vec3 raised(3.0f, 50.0f, 3.0f);
    CHECK(render::nudgedPosition(terrain, raised, glm::vec3(0.1f, 0, 0)) == glm::vec3(3.1f, 50.0f, 3.0f));
}

namespace {

/// Three entities in two groups: 11 and 12 draw the model, 13 stands
/// nowhere a model is found and draws a marker.
Bytes sceneMap()
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock({{"BASE",
                                     {maps::entityRecord(70, 11, Vec3{1.0f, 0.0f, 2.0f}, 0),
                                      maps::entityRecord(70, 12, Vec3{3.0f, 0.0f, 4.0f}, 0)}},
                                    {"CS1_ON", {maps::entityRecord(80, 13, Vec3{5.0f, 0.0f, 5.0f}, 0)}}}));
    maps::addStartCamera(main);
    return maps::mapFileOf(main);
}

/// The scene of the map as buildMapScene, buildMapObjects and buildMapMarkers
/// leave it, with one model drawn by 11 and 12 instead of a model from a pack.
render::MapScene sceneOf(const map::Map& file)
{
    render::MapScene built = render::buildMapScene(file);
    render::MapModel model;
    model.chunk = "[TEST]OBJ\\1";
    model.boundsMin = glm::vec3(-0.5f, 0.0f, -0.5f);
    model.boundsMax = glm::vec3(0.5f, 2.0f, 0.5f);
    model.drawnMin = model.boundsMin;
    model.drawnMax = model.boundsMax;
    for (u32 e = 0; e < 2; ++e) {
        const map::Entity& entity = file.groups[0].entities[e];
        render::MapInstance instance;
        instance.entityId = entity.id;
        instance.templateId = 7;
        instance.group = 0;
        instance.entity = e;
        instance.scale = 1.5f;
        model.instances.push_back(instance);
        model.transforms.push_back(render::instanceTransform(entity, instance.scale));
        glm::vec3 lo(0.0f);
        glm::vec3 hi(0.0f);
        render::transformBounds(model.transforms.back(), model.boundsMin, model.boundsMax, lo, hi);
        model.instanceMin.push_back(lo);
        model.instanceMax.push_back(hi);
    }
    built.objects.models.push_back(std::move(model));
    built.objects.stats.entities = 3;
    built.objects.stats.placed = 2;
    built.markers = render::buildMapMarkers(file, built.objects);
    render::numberMapPicks(built);
    return built;
}

/// The file after one request of a session over `bytes`.
map::Map afterRequest(lab::EditSession& session, const std::string& line)
{
    const Result<lab::EditRequest> request = lab::parseEditRequest(line);
    REQUIRE(request);
    const Result<lab::SessionEdit> applied = session.apply(*request);
    REQUIRE(applied);
    Result<map::Map> parsed = map::parseMap(session.bytes(), "Edit.omp");
    REQUIRE(parsed);
    return std::move(*parsed);
}

glm::vec3 placeOf(const glm::mat4& transform)
{
    return glm::vec3(transform[3]);
}

} // namespace

TEST_CASE("the scene follows a move, a copy and a removal in place", "[map][drag][edit]")
{
    const Bytes original = sceneMap();
    Result<map::Map> parsed = map::parseMap(original, "Edit.omp");
    REQUIRE(parsed);
    render::MapScene built = sceneOf(*parsed);
    REQUIRE(built.markers.markerCount() == 1);
    Result<lab::EditSession> session = lab::EditSession::open(original, "Maps/Test/Edit.omp");
    REQUIRE(session);

    // the position request of a drag: the instance matrix of that entity,
    // scale and all, and its world box; the other copy stays
    const map::Map moved = afterRequest(*session, "entity=12 20 7.5,1.25,3");
    REQUIRE(render::updateMapScene(built, moved, render::MapEntityChange::Moved, 12));
    const render::MapModel& model = built.objects.models[0];
    CHECK(placeOf(model.transforms[1]) == glm::vec3(7.5f, 1.25f, 3.0f));
    CHECK(model.transforms[1][0][0] == Approx(1.5f));
    CHECK(model.instanceMin[1].x == Approx(7.5f - 0.75f));
    CHECK(model.instanceMax[1].y == Approx(1.25f + 3.0f));
    CHECK(placeOf(model.transforms[0]) == glm::vec3(1.0f, 0.0f, 2.0f));
    // the marker of a moved marker entity
    const map::Map markerMoved = afterRequest(*session, "entity=13 20 6,0,9");
    REQUIRE(render::updateMapScene(built, markerMoved, render::MapEntityChange::Moved, 13));
    REQUIRE(built.markers.batches.size() == 1);
    CHECK(placeOf(built.markers.batches[0].transforms[0]) == glm::vec3(6.0f, 0.0f, 9.0f));

    // a copy: one more instance from the model and the scale of the original,
    // at the end of the group the original stands in
    const map::Map copied = afterRequest(*session, "copy entity=11 position=2,0,2");
    const u32 copyId = copied.groups[0].entities.back().id;
    REQUIRE(copyId == 14);
    REQUIRE(render::updateMapScene(built, copied, render::MapEntityChange::Added, copyId, 11));
    REQUIRE(built.objects.models[0].instances.size() == 3);
    const render::MapInstance& copy = built.objects.models[0].instances[2];
    CHECK(copy.entityId == copyId);
    CHECK(copy.scale == 1.5f);
    CHECK(copy.group == 0);
    CHECK(copy.entity == 2);
    CHECK(placeOf(built.objects.models[0].transforms[2]) == glm::vec3(2.0f, 0.0f, 2.0f));
    CHECK(built.objects.stats.placed == 3);
    // every copy on screen answers a pick of its own again
    CHECK(built.picks.size() == 4);
    const render::MapPick* pick = render::mapPickOf(built, built.objects.models[0].pickBase + 2);
    REQUIRE(pick != nullptr);
    CHECK(pick->entityId == copyId);

    // a removal of the first entity of BASE: its instance goes, the ones
    // behind it in the group move down by one
    const map::Map removed = afterRequest(*session, "remove entity=11");
    REQUIRE(render::updateMapScene(built, removed, render::MapEntityChange::Removed, 11));
    REQUIRE(built.objects.models[0].instances.size() == 2);
    CHECK(built.objects.models[0].instances[0].entityId == 12);
    CHECK(built.objects.models[0].instances[0].entity == 0);
    CHECK(built.objects.models[0].instances[1].entityId == copyId);
    CHECK(built.objects.models[0].instances[1].entity == 1);
    CHECK(built.picks.size() == 3);

    // a change the file contradicts leaves the scene as it was
    const render::MapScene before = built;
    CHECK_FALSE(render::updateMapScene(built, removed, render::MapEntityChange::Moved, 11));
    CHECK_FALSE(render::updateMapScene(built, removed, render::MapEntityChange::Removed, 12));
    CHECK_FALSE(render::updateMapScene(built, removed, render::MapEntityChange::Added, 77, 12));
    CHECK(built.objects.models[0].instances.size() == before.objects.models[0].instances.size());
    CHECK(built.picks.size() == before.picks.size());
}

TEST_CASE("a marker batch the scene never uploaded asks for a build", "[map][drag][edit]")
{
    const Bytes original = sceneMap();
    Result<map::Map> parsed = map::parseMap(original, "Edit.omp");
    REQUIRE(parsed);
    render::MapScene built = sceneOf(*parsed);
    Result<lab::EditSession> session = lab::EditSession::open(original, "Maps/Test/Edit.omp");
    REQUIRE(session);
    // the copy of 13 is a structure marker too: the batch is there
    const map::Map copied = afterRequest(*session, "copy entity=13 position=1,0,1");
    const u32 copyId = copied.groups[1].entities.back().id;
    REQUIRE(render::updateMapScene(built, copied, render::MapEntityChange::Added, copyId, 13));
    CHECK(built.markers.markerCount() == 2);
    // with the model of 11 and 12 gone from the scene, both would need a
    // marker batch of the object family, which was never uploaded
    render::MapScene bare = built;
    bare.objects.models.clear();
    const map::Map again = afterRequest(*session, "entity=12 20 0,0,0");
    CHECK_FALSE(render::updateMapScene(bare, again, render::MapEntityChange::Moved, 12));
    CHECK(bare.markers.markerCount() == 2);
}

TEST_CASE("the scene follows a batch of moves, copies and removals part by part", "[map][drag][edit][batch]")
{
    const Bytes original = sceneMap();
    Result<map::Map> parsed = map::parseMap(original, "Edit.omp");
    REQUIRE(parsed);
    render::MapScene built = sceneOf(*parsed);
    Result<lab::EditSession> session = lab::EditSession::open(original, "Maps/Test/Edit.omp");
    REQUIRE(session);
    const auto batchOf = [&session](std::vector<std::string> lines) {
        std::vector<lab::EditRequest> requests;
        for (const std::string& line : lines) {
            Result<lab::EditRequest> request = lab::parseEditRequest(line);
            REQUIRE(request);
            requests.push_back(std::move(*request));
        }
        const Result<lab::SessionEdit> applied = session->applyBatch("batch", requests);
        REQUIRE(applied);
        Result<map::Map> after = map::parseMap(session->bytes(), "Edit.omp");
        REQUIRE(after);
        return std::move(*after);
    };
    using Change = render::MapEntityChange;

    // three moves: the two instances and the marker, each where the file has it
    const map::Map moved = batchOf({"entity=11 20 2,0,3", "entity=12 20 4,0,5", "entity=13 20 6,0,7"});
    const std::vector<render::MapEntityUpdate> moves{
        {Change::Moved, 11, 0}, {Change::Moved, 12, 0}, {Change::Moved, 13, 0}};
    REQUIRE(render::updateMapScene(built, moved, moves));
    CHECK(placeOf(built.objects.models[0].transforms[0]) == glm::vec3(2.0f, 0.0f, 3.0f));
    CHECK(placeOf(built.objects.models[0].transforms[1]) == glm::vec3(4.0f, 0.0f, 5.0f));
    CHECK(placeOf(built.markers.batches[0].transforms[0]) == glm::vec3(6.0f, 0.0f, 7.0f));

    // two copies at once: two instances more, numbered after the group
    const map::Map copied = batchOf({"copy entity=11 position=8,0,8", "copy entity=12 position=9,0,9"});
    REQUIRE(copied.groups[0].entities.size() == 4);
    const std::vector<render::MapEntityUpdate> copies{{Change::Added, 14, 11}, {Change::Added, 15, 12}};
    REQUIRE(render::updateMapScene(built, copied, copies));
    REQUIRE(built.objects.models[0].instances.size() == 4);
    CHECK(built.objects.models[0].instances[2].entityId == 14);
    CHECK(built.objects.models[0].instances[3].entityId == 15);
    CHECK(built.objects.models[0].instances[3].entity == 3);
    CHECK(placeOf(built.objects.models[0].transforms[3]) == glm::vec3(9.0f, 0.0f, 9.0f));
    CHECK(built.picks.size() == 5);

    // two removals at once: one change at a time would find the other entity
    // gone from the file, so they are read off the file once, at the end
    const map::Map removed = batchOf({"remove entity=11", "remove entity=14"});
    const std::vector<render::MapEntityUpdate> removals{{Change::Removed, 11, 0}, {Change::Removed, 14, 0}};
    render::MapScene oneAtATime = built;
    CHECK_FALSE(render::updateMapScene(oneAtATime, removed, Change::Removed, 11));
    REQUIRE(render::updateMapScene(built, removed, removals));
    REQUIRE(built.objects.models[0].instances.size() == 2);
    CHECK(built.objects.models[0].instances[0].entityId == 12);
    CHECK(built.objects.models[0].instances[0].entity == 0);
    CHECK(built.objects.models[0].instances[1].entityId == 15);
    CHECK(built.objects.models[0].instances[1].entity == 1);
    CHECK(built.picks.size() == 3);

    // a part the file contradicts refuses them all and leaves the scene whole
    const render::MapScene before = built;
    const std::vector<render::MapEntityUpdate> wrong{{Change::Moved, 12, 0}, {Change::Removed, 15, 0}};
    CHECK_FALSE(render::updateMapScene(built, removed, wrong));
    CHECK(built.objects.models[0].instances.size() == before.objects.models[0].instances.size());
    CHECK(built.picks.size() == before.picks.size());
}

TEST_CASE("a piece its state shows nothing for keeps a pick and follows an edit in place", "[map][drag][edit]")
{
    const Bytes original = sceneMap();
    Result<map::Map> parsed = map::parseMap(original, "Edit.omp");
    REQUIRE(parsed);
    // entity 13 stands for a structure piece whose state shown has no model
    render::MapScene built = sceneOf(*parsed);
    built.objects.undrawn.push_back({13, 7, 1, 0, render::instanceTransform(parsed->groups[1].entities[0], 1.0f)});
    built.markers = render::buildMapMarkers(*parsed, built.objects);
    render::numberMapPicks(built);
    CHECK(built.markers.markerCount() == 0); // no marker either
    REQUIRE(built.picks.size() == 3);
    const render::MapPick piece = built.picks[2];
    CHECK(piece.entityId == 13);
    CHECK(piece.undrawn == 0);
    CHECK(piece.model < 0);
    CHECK(piece.markerBatch < 0);
    // a box of no size where it stands: the gizmo, a framing and a turn in place take that
    const geometry::Obb box = render::mapPickBounds(built, piece);
    CHECK(glm::vec3(box.center.x, box.center.y, box.center.z) == glm::vec3(5.0f, 0.0f, 5.0f));
    CHECK(box.halfSize.x == 0.0f);

    Result<lab::EditSession> session = lab::EditSession::open(original, "Maps/Test/Edit.omp");
    REQUIRE(session);
    const map::Map moved = afterRequest(*session, "entity=13 20 6,0,9");
    REQUIRE(render::updateMapScene(built, moved, render::MapEntityChange::Moved, 13));
    CHECK(placeOf(built.objects.undrawn[0].transform) == glm::vec3(6.0f, 0.0f, 9.0f));
    CHECK(built.markers.markerCount() == 0);

    // a copy draws nothing either, and stands behind it in its group
    const map::Map copied = afterRequest(*session, "copy entity=13 position=7,0,7");
    const u32 copyId = copied.groups[1].entities.back().id;
    REQUIRE(render::updateMapScene(built, copied, render::MapEntityChange::Added, copyId, 13));
    REQUIRE(built.objects.undrawn.size() == 2);
    CHECK(built.objects.undrawn[1].entityId == copyId);
    CHECK(built.objects.undrawn[1].entity == 1);
    CHECK(placeOf(built.objects.undrawn[1].transform) == glm::vec3(7.0f, 0.0f, 7.0f));
    CHECK(built.picks.size() == 4);

    // taken out, the copy behind it moves down by one
    const map::Map removed = afterRequest(*session, "remove entity=13");
    REQUIRE(render::updateMapScene(built, removed, render::MapEntityChange::Removed, 13));
    REQUIRE(built.objects.undrawn.size() == 1);
    CHECK(built.objects.undrawn[0].entityId == copyId);
    CHECK(built.objects.undrawn[0].entity == 0);
    CHECK(built.markers.markerCount() == 0);
    CHECK(built.picks.size() == 3);
}
