// The gizmo at the middle of what an entity draws where its position lies far
// from it: the arithmetic of the place, the move by the travel of the gizmo,
// and the turn about the middle of the throne and of a hull piece of the Tower
// written as one step of the session that keeps the middle where it was.

#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/map_select.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

geometry::Obb boxAt(const glm::vec3& centre, const glm::vec3& half)
{
    geometry::Obb box;
    box.center = {centre.x, centre.y, centre.z};
    box.halfSize = {half.x, half.y, half.z};
    box.axes[0] = {1.0f, 0.0f, 0.0f};
    box.axes[1] = {0.0f, 1.0f, 0.0f};
    box.axes[2] = {0.0f, 0.0f, 1.0f};
    return box;
}

} // namespace

TEST_CASE("the gizmo stands at the middle of a model its position lies far from", "[map][gizmo]")
{
    const geometry::Obb box = boxAt({20.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    // nineteen units outside: the middle
    CHECK(render::gizmoAnchor({0.0f, 0.0f, 0.0f}, box) == glm::vec3(20.0f, 0.0f, 0.0f));
    // inside, on a face and half a unit or ten units outside: the position
    CHECK(render::gizmoAnchor({20.5f, 0.2f, 0.0f}, box) == glm::vec3(20.5f, 0.2f, 0.0f));
    CHECK(render::gizmoAnchor({21.0f, 0.0f, 0.0f}, box) == glm::vec3(21.0f, 0.0f, 0.0f));
    CHECK(render::gizmoAnchor({21.5f, 0.0f, 0.0f}, box) == glm::vec3(21.5f, 0.0f, 0.0f));
    CHECK(render::gizmoAnchor({31.0f, 0.0f, 0.0f}, box) == glm::vec3(31.0f, 0.0f, 0.0f));
    // past ten units along one axis, and along three
    CHECK(render::gizmoAnchor({31.1f, 0.0f, 0.0f}, box) == glm::vec3(20.0f, 0.0f, 0.0f));
    CHECK(render::gizmoAnchor({27.0f, 7.0f, 4.0f}, box) == glm::vec3(27.0f, 7.0f, 4.0f)); // 6, 6, 3: 9 units
    CHECK(render::gizmoAnchor({28.0f, 8.0f, 6.0f}, box) == glm::vec3(20.0f, 0.0f, 0.0f)); // 7, 7, 5: 11 units
    // a piece that draws nothing has a box of no size at its place
    const geometry::Obb none = boxAt({3.0f, 4.0f, 5.0f}, glm::vec3(0.0f));
    CHECK(render::gizmoAnchor({3.0f, 4.0f, 5.0f}, none) == glm::vec3(3.0f, 4.0f, 5.0f));
    // a box turned a quarter about y, long along the world z: the distance is
    // taken along its own axes
    geometry::Obb turned = boxAt({0.0f, 0.0f, 0.0f}, {10.0f, 1.0f, 1.0f});
    turned.axes[0] = {0.0f, 0.0f, 1.0f};
    turned.axes[2] = {-1.0f, 0.0f, 0.0f};
    CHECK(render::gizmoAnchor({0.0f, 0.0f, 19.5f}, turned) == glm::vec3(0.0f, 0.0f, 19.5f));
    CHECK(render::gizmoAnchor({12.0f, 0.0f, 0.0f}, turned) == glm::vec3(0.0f, 0.0f, 0.0f));

    // a move is the same move: the gizmo travels by d, the entity by d
    const glm::vec3 position(254.0f, 168.0f, 238.0f);
    const glm::vec3 anchor =
        render::gizmoAnchor(position, boxAt(position + glm::vec3(56.75f, 2.74f, 4.12f), glm::vec3(1.4f, 1.6f, 1.2f)));
    const glm::vec3 offset = anchor - position;
    const glm::vec3 travel(0.0f, 0.0f, 3.5f);
    CHECK((anchor + travel) - offset == position + travel);
}

namespace {

/// The scene of a map read from `bytes`, its objects and picks.
render::MapScene sceneOf(ByteSpan bytes, const map::TemplateIndex& index, Installation& installation)
{
    Result<map::Map> parsed = map::parseMap(bytes);
    REQUIRE(parsed);
    render::MapScene built = render::buildMapScene(*parsed);
    CachePacks opener(installation.packs);
    render::MapObjectOptions options;
    options.source = installation.source.get();
    built.objects = render::buildMapObjects(*parsed, index, opener, options);
    built.markers = render::buildMapMarkers(*parsed, built.objects);
    render::numberMapPicks(built);
    return built;
}

const map::Entity* entityIn(const map::Map& m, u32 id)
{
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id == id) {
                return &entity;
            }
        }
    }
    return nullptr;
}

glm::vec3 middleOf(const render::MapScene& built, u32 entityId)
{
    const render::MapPick* found = nullptr;
    for (const render::MapPick& pick : built.picks) {
        found = pick.entityId == entityId ? &pick : found;
    }
    INFO("entity " << entityId);
    REQUIRE(found != nullptr);
    const geometry::Obb box = render::mapPickBounds(built, *found);
    return {box.center.x, box.center.y, box.center.z};
}

std::string positionText(const glm::vec3& p)
{
    char text[96];
    std::snprintf(text, sizeof text, "%.9g,%.9g,%.9g", p.x, p.y, p.z);
    return text;
}

/// A quarter turn about y of `entityId` about the place its gizmo stands,
/// applied to `session` as the window applies it: the position and the
/// rotation as one batch. The middle of the model after the turn.
glm::vec3 turnAboutGizmo(lab::EditSession& session, u32 entityId, const map::TemplateIndex& index,
                         Installation& installation)
{
    const render::MapScene before = sceneOf(session.bytes(), index, installation);
    const Result<map::Map> parsed = map::parseMap(session.bytes());
    REQUIRE(parsed);
    const map::Entity* entity = entityIn(*parsed, entityId);
    REQUIRE(entity != nullptr);
    const glm::vec3 position(entity->position.x, entity->position.y, entity->position.z);
    const glm::vec3 middle = middleOf(before, entityId);
    geometry::Obb box;
    for (const render::MapPick& pick : before.picks) {
        if (pick.entityId == entityId) {
            box = render::mapPickBounds(before, pick);
        }
    }
    const glm::vec3 anchor = render::gizmoAnchor(position, box);
    CHECK(anchor == middle); // far from its model: the gizmo stands at its middle
    const render::TurnedPlace turned =
        render::turnedAbout(anchor, glm::vec3(0.0f, 1.0f, 0.0f), glm::half_pi<f32>(), position, entity->rotation);
    lab::EditRequest move{lab::EditLocator::ofEntity(entityId), "20", {positionText(turned.position), false}};
    lab::EditRequest rotate{
        lab::EditLocator::ofEntity(entityId), "21", {render::rotationValueText(turned.rotation), false}};
    REQUIRE(session.applyBatch("turn in place", {move, rotate}));
    return middleOf(sceneOf(session.bytes(), index, installation), entityId);
}

} // namespace

TEST_CASE("a turn about the middle of the throne and of a hull piece is one step that keeps the middle",
          "[map][gizmo][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const TemplateFixture& templates = TemplateFixture::instance();
    INFO(templates.failure());
    REQUIRE(templates.index() != nullptr);
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const Result<Bytes> original = file::readAll(mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(original);
    Result<lab::EditSession> session = lab::EditSession::open(*original, "Maps/Tower/Tower.omp");
    REQUIRE(session);

    for (const u32 piece : {33'554'446u /* BLOCK_025, the throne */, 33'554'468u /* hull BLOCK_004 */}) {
        INFO("entity " << piece);
        const render::MapScene before = sceneOf(session->bytes(), *templates.index(), *installation);
        const glm::vec3 middle = middleOf(before, piece);
        const glm::vec3 after = turnAboutGizmo(*session, piece, *templates.index(), *installation);
        CHECK(after.x == Approx(middle.x).margin(0.05));
        CHECK(after.y == Approx(middle.y).margin(0.05));
        CHECK(after.z == Approx(middle.z).margin(0.05));
        // a quarter turn of a structure piece is its field 61
        const Result<map::Map> parsed = map::parseMap(session->bytes());
        REQUIRE(parsed);
        CHECK(entityIn(*parsed, piece)->quarterTurns == 1);
    }
    // each turn one step: two undos give the file back byte for byte
    REQUIRE(session->undo());
    REQUIRE(session->undo());
    const ByteSpan back = session->bytes();
    CHECK(Bytes(back.begin(), back.end()) == *original);

    // a wall piece whose position is the corner of its block keeps its gizmo there
    const render::MapScene tower = sceneOf(*original, *templates.index(), *installation);
    size_t far = 0;
    size_t pieces = 0;
    const Result<map::Map> parsed = map::parseMap(*original);
    REQUIRE(parsed);
    for (const render::MapPick& pick : tower.picks) {
        const map::Entity* entity = entityIn(*parsed, pick.entityId);
        if (pick.model < 0 || entity == nullptr) {
            continue;
        }
        ++pieces;
        const glm::vec3 position(entity->position.x, entity->position.y, entity->position.z);
        far += render::gizmoAnchor(position, render::mapPickBounds(tower, pick)) != position ? 1 : 0;
    }
    CHECK(pieces == 943 - 58 - 2); // the 58 pieces of the stand-in alone and the 2 of helper boxes draw nothing
    CHECK(far == 131);             // the count of the research: the Tower keeps one origin for the building
}
