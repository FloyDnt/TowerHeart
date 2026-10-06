// The arrows of the script calls layer: a line batch with a head of two
// lines per arrow, built from the resolved arrows of a map without an OpenGL
// context, following the group switches the way the links do.

#include <th/map/map.hpp>
#include <th/map/script_calls.hpp>
#include <th/render/map_calls.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_links.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

using namespace th;
using Catch::Approx;

namespace {

map::ScriptArrow arrowOf(map::CallFamily family, u32 from, u32 to, u32 group, const Vec3& a, const Vec3& b)
{
    map::ScriptArrow arrow;
    arrow.family = family;
    arrow.fromId = from;
    arrow.toId = to;
    arrow.group = group;
    arrow.from = a;
    arrow.to = b;
    return arrow;
}

/// Two arrows: a move along x in BASE and a teleport along z in a story layer.
map::MapScriptCalls twoArrows()
{
    map::MapScriptCalls calls;
    calls.arrows.push_back(arrowOf(map::CallFamily::Move, 1, 2, 0, Vec3{0.0f, 1.0f, 0.0f}, Vec3{12.0f, 1.0f, 0.0f}));
    calls.arrows.push_back(arrowOf(map::CallFamily::Teleport, 3, 4, 1, Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, 3.0f}));
    return calls;
}

} // namespace

TEST_CASE("an arrow is a shaft and two lines of a head at its tip", "[render][map]")
{
    render::LineBatch batch;
    render::addCallArrow(batch, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(12.0f, 1.0f, 0.0f),
                         render::callColor(map::CallFamily::Move));
    REQUIRE(batch.points.size() == 6);
    REQUIRE(batch.colors.size() == 6);
    // the ends are lifted off the ground like the links
    CHECK(batch.points[0] == glm::vec3(0.0f, 1.0f + render::kLinkLift, 0.0f));
    CHECK(batch.points[1] == glm::vec3(12.0f, 1.0f + render::kLinkLift, 0.0f));
    // the head starts at the tip and reaches back a head length, spreading
    // sideways in the horizontal plane
    CHECK(batch.points[2] == batch.points[1]);
    CHECK(batch.points[4] == batch.points[1]);
    CHECK(batch.points[3].x == Approx(12.0f - render::kCallHeadLength));
    CHECK(batch.points[3].y == Approx(1.0f + render::kLinkLift));
    CHECK(std::abs(batch.points[3].z) == Approx(render::kCallHeadLength * render::kCallHeadSpread));
    CHECK(batch.points[5].z == Approx(-batch.points[3].z));
    CHECK(batch.colors[0] == render::callColor(map::CallFamily::Move));

    // a short arrow takes a head of a third of its length
    render::LineBatch upright;
    render::addCallArrow(upright, glm::vec3(0.0f), glm::vec3(0.0f, 3.0f, 0.0f),
                         render::callColor(map::CallFamily::Spawn));
    REQUIRE(upright.points.size() == 6);
    CHECK(upright.points[3].y == Approx(3.0f + render::kLinkLift - 1.0f));
    // an upright shaft spreads its head along x
    CHECK(std::abs(upright.points[3].x) == Approx(0.5f));

    // an arrow of no length adds nothing
    render::LineBatch none;
    render::addCallArrow(none, glm::vec3(1.0f), glm::vec3(1.0f), render::callColor(map::CallFamily::Teleport));
    CHECK(none.points.empty());
}

TEST_CASE("the arrows follow the calls switch and the group of their source", "[render][map]")
{
    const map::MapScriptCalls calls = twoArrows();
    render::MapFilter everything;
    CHECK(everything.calls);
    const render::LineBatch all = render::callLines(calls, everything);
    REQUIRE(all.points.size() == 12);
    CHECK(all.colors[0] == render::callColor(map::CallFamily::Move));
    CHECK(all.colors[6] == render::callColor(map::CallFamily::Teleport));
    CHECK(render::shownCalls(calls, everything) == 2);

    render::MapFilter noStory;
    noStory.resizeGroups(2);
    noStory.groups[1] = false;
    CHECK(render::shownCalls(calls, noStory) == 1);
    CHECK(render::callLines(calls, noStory).points.size() == 6);

    render::MapFilter noCalls;
    noCalls.calls = false;
    CHECK(render::shownCalls(calls, noCalls) == 0);
    CHECK(render::callLines(calls, noCalls).points.empty());

    // the families take hues of their own
    CHECK(render::callColor(map::CallFamily::Move) != render::callColor(map::CallFamily::Teleport));
    CHECK(render::callColor(map::CallFamily::Spawn) != render::callColor(map::CallFamily::Waypoint));
    CHECK(render::callColor(map::CallFamily::Spawn) != render::spawnerLinkColor());
}

TEST_CASE("the selection picks the arrows that start or end on the entity", "[render][map]")
{
    const map::MapScriptCalls calls = twoArrows();
    const glm::vec4 color(1.0f, 0.8f, 0.2f, 1.0f);
    map::Entity target;
    target.id = 2;
    const render::LineBatch picked = render::selectionCalls(calls, target, color);
    REQUIRE(picked.points.size() == 6);
    CHECK_FALSE(picked.depthTest);
    CHECK(picked.colors[0] == color);
    // the arrow keeps its direction: the tip stays at the target
    CHECK(picked.points[1].x == Approx(12.0f));

    map::Entity source;
    source.id = 3;
    CHECK(render::selectionCalls(calls, source, color).points.size() == 6);
    map::Entity stranger;
    stranger.id = 9;
    CHECK(render::selectionCalls(calls, stranger, color).points.empty());
}
