// A template dragged from the Assets panel onto the viewport: whether the
// window takes the drag at a point and what the drop adds. No window.

#include "template_drop.hpp"

#include <glm/glm.hpp>

#include <catch2/catch_test_macros.hpp>
#include <optional>

using namespace th;
using namespace th::app;

namespace {

/// The window of the run of the row on a display at 125 %: the viewport of
/// the layout preset at (229, 60) of the window, 681 x 209 logical pixels,
/// the Forge Torch dragged.
DropScene towerScene()
{
    DropScene scene;
    scene.templateId = 163579186u;
    scene.mapOpen = true;
    scene.viewportShown = true;
    scene.viewportCorner = glm::vec2(229.0f, 60.0f);
    scene.viewportSize = glm::vec2(681.0f, 209.0f);
    return scene;
}

} // namespace

TEST_CASE("a template drag is taken over the viewport alone", "[app][drop]")
{
    const DropScene scene = towerScene();
    // over the middle of the viewport, its corner and its last pixel
    CHECK(dragRefusal(scene, glm::vec2(569.0f, 164.0f)) == DropRefusal::None);
    CHECK(dragRefusal(scene, glm::vec2(229.0f, 60.0f)) == DropRefusal::None);
    CHECK(dragRefusal(scene, glm::vec2(909.5f, 268.5f)) == DropRefusal::None);
    // the right and the bottom edge lie off it, and so do the panels round it
    CHECK(dragRefusal(scene, glm::vec2(910.0f, 164.0f)) == DropRefusal::OutsideViewport);
    CHECK(dragRefusal(scene, glm::vec2(569.0f, 269.0f)) == DropRefusal::OutsideViewport);
    CHECK(dragRefusal(scene, glm::vec2(400.0f, 450.0f)) == DropRefusal::OutsideViewport); // the Assets table
    CHECK(viewportPointOf(scene, glm::vec2(569.0f, 164.0f)) == glm::vec2(340.0f, 104.0f));

    // the data, the map and the viewport come first
    DropScene other = scene;
    other.templateId.reset();
    CHECK(dragRefusal(other, glm::vec2(569.0f, 164.0f)) == DropRefusal::NoTemplate);
    other = scene;
    other.mapOpen = false;
    CHECK(dragRefusal(other, glm::vec2(569.0f, 164.0f)) == DropRefusal::NoMap);
    other = scene;
    other.viewportShown = false;
    CHECK(dragRefusal(other, glm::vec2(569.0f, 164.0f)) == DropRefusal::ViewportHidden);
}

TEST_CASE("the enter of a template drag is taken over the Assets panel", "[app][drop]")
{
    // a drag of a row of the Assets table enters the window over the table;
    // the moves and the drop reach only a widget that took the enter, so the
    // enter is taken there, and the moves decide by the point
    const DropScene scene = towerScene();
    const glm::vec2 overTable(400.0f, 450.0f);
    CHECK(enterRefusal(scene) == DropRefusal::None);
    CHECK(dragRefusal(scene, overTable) == DropRefusal::OutsideViewport);
    CHECK(dragRefusal(scene, glm::vec2(569.0f, 164.0f)) == DropRefusal::None);
    CHECK(dropDecision(scene, glm::vec2(569.0f, 164.0f), glm::vec3(310.5f, 168.0f, 262.0f), "BASE").refusal ==
          DropRefusal::None);
    // a drag that can never reach the viewport is refused at the enter
    DropScene other = scene;
    other.templateId.reset();
    CHECK(enterRefusal(other) == DropRefusal::NoTemplate);
    other = scene;
    other.mapOpen = false;
    CHECK(enterRefusal(other) == DropRefusal::NoMap);
    other = scene;
    other.viewportShown = false;
    CHECK(enterRefusal(other) == DropRefusal::ViewportHidden);
}

TEST_CASE("a point of the window in device pixels is taken at the scale of the display", "[app][drop]")
{
    const DropScene scene = towerScene();
    // the middle of the viewport is (711, 205) device pixels at 125 %
    const glm::vec2 device(711.25f, 205.0f);
    CHECK(logicalPoint(device, 1.25f) == glm::vec2(569.0f, 164.0f));
    CHECK(dragRefusal(scene, logicalPoint(device, 1.25f)) == DropRefusal::None);
    // the same device pixels taken as logical ones miss the viewport
    const glm::vec2 farDevice(1100.0f, 300.0f);
    CHECK(dragRefusal(scene, logicalPoint(farDevice, 1.25f)) == DropRefusal::None);
    CHECK(dragRefusal(scene, farDevice) == DropRefusal::OutsideViewport);
    // at a scale of one the point stays
    CHECK(logicalPoint(device, 1.0f) == device);
}

TEST_CASE("a template dropped on the ground adds an entity of it there", "[app][drop]")
{
    const DropScene scene = towerScene();
    const glm::vec2 middle(569.0f, 164.0f);
    const glm::vec3 floor(310.5f, 168.0f, 262.0f);

    // in the group of the selected entity
    DropDecision decision = dropDecision(scene, middle, floor, "A1_TORCHES");
    REQUIRE(decision.refusal == DropRefusal::None);
    CHECK(decision.add.templateId == 163579186u);
    CHECK(decision.add.position == floor);
    CHECK(decision.add.group == "A1_TORCHES");
    // nothing selected: BASE
    decision = dropDecision(scene, middle, floor, "");
    CHECK(decision.add.group == "BASE");

    // no ground under the pointer: refused with a reason a toast says
    decision = dropDecision(scene, middle, std::nullopt, "BASE");
    CHECK(decision.refusal == DropRefusal::NoGround);
    CHECK(std::string(dropRefusalText(decision.refusal)) == "the pointer meets no ground there");
    // off the viewport the drag was never taken: the same refusal as a move
    decision = dropDecision(scene, glm::vec2(400.0f, 450.0f), floor, "BASE");
    CHECK(decision.refusal == DropRefusal::OutsideViewport);
    DropScene none = scene;
    none.templateId.reset();
    CHECK(dropDecision(none, middle, floor, "BASE").refusal == DropRefusal::NoTemplate);
}
