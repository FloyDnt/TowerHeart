// Several entities of a map at once: the box drawn on the viewport and the
// entities it takes, the move a selection makes when its current entity
// moves, and the turn of a selection about a pivot, positions and rotations,
// with the snap of a structure piece. No window and no context.

#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/render/camera.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_select.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

const glm::vec2 kViewSize(1200.0f, 700.0f);

/// The frame of a camera at `eye` looking at `target`.
glm::mat4 viewProjection(const glm::vec3& eye, const glm::vec3& target)
{
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    camera.setPosition(eye);
    camera.setLookDirection(glm::normalize(target - eye));
    return camera.projection(kViewSize.x / kViewSize.y) * camera.view();
}

/// A grid of `size` cells whose ground rises one unit per cell along x, from
/// `base` at x = 0.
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

} // namespace

TEST_CASE("a box on the viewport takes the entities whose position projects inside it", "[map][select]")
{
    // the camera above the middle of a field of entities, looking down a slant
    const glm::vec3 centre(50.0f, 0.0f, 50.0f);
    const glm::mat4 viewProj = viewProjection(centre + glm::vec3(0.0f, 40.0f, 30.0f), centre);
    std::vector<render::BoxCandidate> candidates;
    for (u32 i = 0; i < 25; ++i) {
        const glm::vec3 at(40.0f + 5.0f * static_cast<f32>(i % 5), 0.0f, 40.0f + 5.0f * static_cast<f32>(i / 5));
        candidates.push_back({100 + i, at});
    }
    // one behind the eye, which projects nowhere
    candidates.push_back({999, centre + glm::vec3(0.0f, 40.0f, 60.0f)});

    // a box round the pixels of three of them, drawn from either corner
    const auto pixel = [&](u32 index) {
        const std::optional<glm::vec2> p = render::projectToPixel(viewProj, candidates[index].position, kViewSize);
        REQUIRE(p);
        return *p;
    };
    glm::vec2 low = glm::min(pixel(6), glm::min(pixel(7), pixel(8)));
    glm::vec2 high = glm::max(pixel(6), glm::max(pixel(7), pixel(8)));
    low -= glm::vec2(2.0f);
    high += glm::vec2(2.0f);
    const std::vector<u32> row = render::entitiesInBox(candidates, viewProj, kViewSize, low, high);
    CHECK(row == std::vector<u32>{106, 107, 108});
    CHECK(render::entitiesInBox(candidates, viewProj, kViewSize, high, low) == row);
    CHECK(render::entitiesInBox(candidates, viewProj, kViewSize, glm::vec2(low.x, high.y), glm::vec2(high.x, low.y)) ==
          row);
    // the edges are inside: a box of no width on one pixel takes that entity
    const glm::vec2 one = pixel(12);
    CHECK(render::entitiesInBox(candidates, viewProj, kViewSize, one, one) == std::vector<u32>{112});
    // the whole viewport takes every entity in front of the eye, in order
    const std::vector<u32> all = render::entitiesInBox(candidates, viewProj, kViewSize, glm::vec2(0.0f), kViewSize);
    CHECK(all.size() == 25);
    CHECK(all.front() == 100);
    CHECK(all.back() == 124);
    // a box where nothing stands takes nothing
    CHECK(render::entitiesInBox(candidates, viewProj, kViewSize, glm::vec2(0.0f), glm::vec2(3.0f)).empty());
}

TEST_CASE("a selection moves by the delta of its current entity, each on its own ground", "[map][select]")
{
    const map::Terrain terrain = slope(64, 2.0f);
    // one on the terrain (ground 2 + x), one on a floor 30 units above it
    const glm::vec3 onGround(10.0f, map::groundHeight(terrain, 10.0f, 10.0f), 10.0f);
    const glm::vec3 onFloor(20.0f, 60.0f, 10.0f);
    REQUIRE(render::standsOnTerrain(terrain, onGround));
    REQUIRE_FALSE(render::standsOnTerrain(terrain, onFloor));

    // sideways by (3, *, -2): the one on the terrain takes the ground at its
    // new place, the one on the floor keeps its height; the y of the delta
    // (the current entity climbing its own slope) moves neither
    const glm::vec3 delta(3.0f, 3.0f, -2.0f);
    const glm::vec3 groundMoved = render::groupMovedPosition(terrain, onGround, delta, true);
    CHECK(groundMoved.x == 13.0f);
    CHECK(groundMoved.z == 8.0f);
    CHECK(groundMoved.y == Approx(map::groundHeight(terrain, 13.0f, 8.0f)));
    const glm::vec3 floorMoved = render::groupMovedPosition(terrain, onFloor, delta, true);
    CHECK(floorMoved == glm::vec3(23.0f, 60.0f, 8.0f));
    // upright (a drag with Shift, the y arrow, PgUp): the plain sum for both
    const glm::vec3 up(0.0f, 1.5f, 0.0f);
    CHECK(render::groupMovedPosition(terrain, onGround, up, false) == onGround + up);
    CHECK(render::groupMovedPosition(terrain, onFloor, up, false) == onFloor + up);
    // the same delta as a nudge of each: the rule a nudge of one entity keeps
    CHECK(render::groupMovedPosition(terrain, onGround, glm::vec3(1.0f, 0.0f, 0.0f), true) ==
          render::nudgedPosition(terrain, onGround, glm::vec3(1.0f, 0.0f, 0.0f)));
}

TEST_CASE("a move to where an entity is shown is no move", "[map][select]")
{
    // OK on the untouched text of Move to...: the walkway of the row, shown at
    // 315.862183, 168, 259.700073, sent to the same place
    const glm::vec3 walkway(315.862183f, 168.0f, 259.700073f);
    CHECK(render::changingMoves(std::vector<render::EntityMove>{{33555411, walkway, walkway}}).empty());

    // the dialog shows nine digits; a place typed in fewer that read back to
    // the same floats is the shown place again
    const glm::vec3 shown(0.1f, 168.0f, 259.7f);
    char nine[64];
    std::snprintf(nine, sizeof nine, "%.9g %.9g", static_cast<double>(shown.x), static_cast<double>(shown.z));
    REQUIRE(std::string(nine) == "0.100000001 259.700012");
    const auto read = [](std::string_view text) {
        float value = 0.0f;
        REQUIRE(std::from_chars(text.data(), text.data() + text.size(), value).ec == std::errc{});
        return value;
    };
    const glm::vec3 typed(read("0.1"), read("168"), read("259.7"));
    CHECK(render::changingMoves(std::vector<render::EntityMove>{{7, shown, typed}}).empty());
    // a last digit that reads to another float is a move
    const glm::vec3 nudged(read("0.1"), read("168"), read("259.70003"));
    REQUIRE(nudged.z != shown.z);
    CHECK(render::changingMoves(std::vector<render::EntityMove>{{7, shown, nudged}}).size() == 1);

    // a selection of three moved by the delta of its current entity, the
    // walkway, typed back to its place: the delta is zero and none moves
    const std::vector<glm::vec3> places{walkway, shown, glm::vec3(-12.5f, 40.0f, 3.25f)};
    const glm::vec3 delta = walkway - places[0];
    std::vector<render::EntityMove> group;
    for (u32 i = 0; i < 3; ++i) {
        group.push_back({100 + i, places[i], places[i] + delta});
    }
    CHECK(render::changingMoves(group).empty());
    // one member of the group moved: that one alone, with the place asked for
    group[1].to = shown + glm::vec3(0.0f, 0.0f, 0.5f);
    const std::vector<render::EntityMove> changed = render::changingMoves(group);
    REQUIRE(changed.size() == 1);
    CHECK(changed.front().entityId == 101);
    CHECK(changed.front().from == shown);
    CHECK(changed.front().to == glm::vec3(0.1f, 168.0f, 260.2f));
}

TEST_CASE("a selection turns about the pivot of its current entity", "[map][select]")
{
    const glm::vec3 pivot(10.0f, 5.0f, 10.0f);
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    // a quarter turn about y carries +x of the pivot to -z, exactly, and
    // turns the rotation of the entity by the same turn
    const render::TurnedPlace quarter =
        render::turnedAbout(pivot, up, glm::half_pi<f32>(), pivot + glm::vec3(4, 0, 0), Quat{});
    CHECK(quarter.position == glm::vec3(10.0f, 5.0f, 6.0f));
    CHECK(lab::quarterTurns(quarter.rotation) == 1);
    CHECK(lab::isQuarterTurn(quarter.rotation));
    // the pivot itself stays, turned in place
    const render::TurnedPlace still = render::turnedAbout(pivot, up, glm::half_pi<f32>(), pivot, Quat{});
    CHECK(still.position == pivot);
    // four quarter turns bring a point and a rotation back where they were
    glm::vec3 position(13.25f, 7.0f, -2.5f);
    Quat rotation = lab::rotationFromAngles(90.0f, 0.0f, 0.0f);
    for (int i = 0; i < 4; ++i) {
        const render::TurnedPlace next = render::turnedAbout(pivot, up, glm::half_pi<f32>(), position, rotation);
        position = next.position;
        rotation = next.rotation;
    }
    CHECK(position == glm::vec3(13.25f, 7.0f, -2.5f));
    CHECK(lab::quarterTurns(rotation) == 1);
    // half a turn about y and a third of a turn about a slanted axis: the
    // distance to the pivot and the part along the axis stay
    const glm::vec3 p(14.0f, 9.0f, 12.0f);
    const render::TurnedPlace half = render::turnedAbout(pivot, up, glm::pi<f32>(), p, Quat{});
    CHECK(half.position.x == Approx(6.0f));
    CHECK(half.position.y == Approx(9.0f));
    CHECK(half.position.z == Approx(8.0f));
    const glm::vec3 slant = glm::normalize(glm::vec3(1.0f, 2.0f, -1.0f));
    const render::TurnedPlace third = render::turnedAbout(pivot, slant, glm::radians(120.0f), p, Quat{});
    CHECK(glm::length(third.position - pivot) == Approx(glm::length(p - pivot)));
    CHECK(glm::dot(third.position - pivot, slant) == Approx(glm::dot(p - pivot, slant)));
    // the rotation of an entity turned about its own position is the turn of
    // a ring on it alone
    const Quat alone = render::turnedRotation(Quat{}, slant, glm::radians(120.0f));
    CHECK(third.rotation.x == alone.x);
    CHECK(third.rotation.w == alone.w);

    // a turn in place about the centre of the model: the centre stays where it
    // was. The throne of the tower: its mesh centred 57 units from its pivot
    const glm::vec3 throne(254.0f, 168.0f, 238.0f);
    const glm::vec3 centre = throne + glm::vec3(56.75f, 2.74f, 4.12f);
    const render::TurnedPlace inPlace = render::turnedAbout(centre, up, glm::half_pi<f32>(), throne, Quat{});
    const glm::quat turned = render::toGlmQuat(inPlace.rotation);
    const glm::vec3 newCentre = inPlace.position + turned * (centre - throne);
    CHECK(newCentre.x == Approx(centre.x).margin(1e-3));
    CHECK(newCentre.y == Approx(centre.y).margin(1e-3));
    CHECK(newCentre.z == Approx(centre.z).margin(1e-3));
    // about its pivot the same quarter turn swings the centre 57 units away
    const glm::vec3 swung = throne + turned * (centre - throne);
    CHECK(glm::length(swung - centre) > 70.0f);

    // a selection with a structure piece snaps to whole quarter turns, Ctrl or not
    const f32 step = render::rotationSnapDegrees(true, false, true);
    CHECK(step == 90.0f);
    const f32 snapped = render::snapAngle(glm::radians(70.0f), step);
    CHECK(snapped == glm::radians(90.0f));
    const render::TurnedPlace piece = render::turnedAbout(pivot, up, snapped, pivot + glm::vec3(4, 0, 4), Quat{});
    CHECK(lab::isQuarterTurn(piece.rotation));
    CHECK(piece.position == glm::vec3(14.0f, 5.0f, 6.0f));
}
