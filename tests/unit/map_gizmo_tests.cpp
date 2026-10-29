// The transform gizmo on the selected entity of a map: handles that keep
// their size on screen, the handle the pointer takes, a move along one axis,
// a turn by a ring with its snaps, the angles the inspector shows and takes,
// and the proof that the turn the viewport shows is the turn the file gets:
// the quaternion of a request, written through the session and read back,
// gives the instance matrix of the preview. No window and no context.

#include "map_builders.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/render/camera.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

const glm::vec2 kViewSize(1200.0f, 700.0f);
const glm::quat kWorldAxes(1.0f, 0.0f, 0.0f, 0.0f);

/// A camera at `eye` looking at `target`, and the matrix of its frame.
struct View
{
    render::Camera camera;
    glm::mat4 viewProj{1.0f};
};

View lookingAt(const glm::vec3& eye, const glm::vec3& target)
{
    View view;
    view.camera.setMode(render::Camera::Mode::Fly);
    view.camera.setPosition(eye);
    view.camera.setLookDirection(glm::normalize(target - eye));
    view.viewProj = view.camera.projection(kViewSize.x / kViewSize.y) * view.camera.view();
    return view;
}

/// A view from above and to the side, which sees every ring and every arrow
/// at a slant.
View slanted(const glm::vec3& target, f32 distance = 14.0f)
{
    return lookingAt(target + glm::normalize(glm::vec3(6.0f, 8.0f, 10.0f)) * distance, target);
}

render::Gizmo gizmoOf(const View& view, const glm::vec3& position)
{
    const std::optional<render::Gizmo> gizmo = render::makeGizmo(position, kWorldAxes, view.viewProj, kViewSize);
    REQUIRE(gizmo);
    return *gizmo;
}

render::Ray rayAt(const View& view, const glm::vec2& pixel)
{
    return render::pixelRay(view.viewProj, pixel, kViewSize);
}

glm::vec2 pixelOf(const View& view, const glm::vec3& point)
{
    const std::optional<glm::vec2> pixel = render::projectToPixel(view.viewProj, point, kViewSize);
    REQUIRE(pixel);
    return *pixel;
}

/// The angle a ring gives when the pointer takes it where the gizmo offers it
/// and goes `degrees` round its axis in steps of at most thirty, the way a
/// hand does: what the viewport runs on a drag of a ring, the snap of
/// rotationSnapDegrees() applied at the end.
f32 turnThroughGizmo(const View& view, const glm::vec3& centre, int axis, f32 degrees, bool ctrl, bool shift,
                     bool structure)
{
    const render::Gizmo gizmo = gizmoOf(view, centre);
    const render::GizmoHandle handle = render::rotateHandle(axis);
    const std::optional<glm::vec2> grab = render::gizmoHandlePixel(gizmo, handle, view.viewProj, kViewSize);
    REQUIRE(grab);
    REQUIRE(render::pickGizmo(gizmo, view.viewProj, *grab, kViewSize) == handle);
    const std::optional<render::RingTurn> turn = render::beginRingTurn(centre, gizmo.axis(axis), rayAt(view, *grab));
    REQUIRE(turn);
    const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(degrees) / 30.0f)));
    f32 angle = 0.0f;
    for (int k = 1; k <= steps; ++k) {
        const glm::quat round =
            glm::angleAxis(glm::radians(degrees * static_cast<f32>(k) / static_cast<f32>(steps)), gizmo.axis(axis));
        const glm::vec3 pointer = centre + round * (turn->grabPoint - centre);
        const std::optional<f32> raw = render::ringTurnAngle(*turn, rayAt(view, pixelOf(view, pointer)));
        REQUIRE(raw);
        angle = render::unwrapAngle(angle, *raw);
    }
    return render::snapAngle(angle, render::rotationSnapDegrees(ctrl, shift, structure));
}

/// The upper 3x3 of an instance transform: the turn it gives a point,
/// with the scale divided out.
glm::mat3 turnOf(const glm::mat4& transform, f32 scale)
{
    return glm::mat3(transform) / scale;
}

void checkClose(const glm::mat4& a, const glm::mat4& b, f32 margin)
{
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            INFO("element [" << c << "][" << r << "]");
            CHECK(a[c][r] == Approx(b[c][r]).margin(margin));
        }
    }
}

void checkClose(const glm::mat3& a, const glm::mat3& b, f32 margin)
{
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            INFO("element [" << c << "][" << r << "]");
            CHECK(a[c][r] == Approx(b[c][r]).margin(margin));
        }
    }
}

void checkClose(const Mat4& a, const Mat4& b, f32 margin)
{
    for (int i = 0; i < 16; ++i) {
        INFO("element " << i);
        CHECK(a.m[i] == Approx(b.m[i]).margin(margin));
    }
}

bool sameBits(f32 a, f32 b)
{
    return std::memcmp(&a, &b, sizeof a) == 0;
}

/// Whether the session refuses the request `line`, which itself parses.
bool refused(lab::EditSession& session, const std::string& line)
{
    const Result<lab::EditRequest> request = lab::parseEditRequest(line);
    REQUIRE(request);
    return !session.apply(*request);
}

} // namespace

TEST_CASE("a gizmo handle has a name the switches take", "[map][gizmo]")
{
    for (const render::GizmoHandle handle :
         {render::GizmoHandle::None, render::GizmoHandle::MoveX, render::GizmoHandle::MoveY, render::GizmoHandle::MoveZ,
          render::GizmoHandle::RotateX, render::GizmoHandle::RotateY, render::GizmoHandle::RotateZ,
          render::GizmoHandle::Centre}) {
        CHECK(render::gizmoHandleOf(render::gizmoHandleName(handle)) == handle);
    }
    CHECK(render::gizmoHandleOf("Rotate-Y") == render::GizmoHandle::RotateY);
    CHECK_FALSE(render::gizmoHandleOf("scale-x"));
    CHECK(render::gizmoAxisIndex(render::GizmoHandle::MoveZ) == 2);
    CHECK(render::gizmoAxisIndex(render::GizmoHandle::RotateX) == 0);
    CHECK(render::gizmoAxisIndex(render::GizmoHandle::Centre) == -1);
    CHECK(render::moveHandle(1) == render::GizmoHandle::MoveY);
    CHECK(render::rotateHandle(2) == render::GizmoHandle::RotateZ);
}

TEST_CASE("the handles keep their size on screen at any distance", "[map][gizmo]")
{
    const glm::vec3 position(304.5f, 168.0f, 255.3f);
    for (const f32 distance : {12.0f, 120.0f, 900.0f}) {
        INFO("distance " << distance);
        // looking along -z: the x arrow lies across the screen, the z arrow
        // points at the eye, the z ring faces it and the other two are edge on
        const View view = lookingAt(position + glm::vec3(0.0f, 0.0f, distance), position);
        const render::Gizmo gizmo = gizmoOf(view, position);
        const glm::vec2 centre = pixelOf(view, position);
        const glm::vec2 tip = pixelOf(view, position + gizmo.axis(0) * gizmo.arrowLength());
        CHECK(tip.x - centre.x == Approx(render::kGizmoArrowPixels).margin(0.5));
        CHECK(tip.y == Approx(centre.y).margin(0.01));
        const glm::vec2 top = pixelOf(view, position + gizmo.axis(1) * gizmo.ringRadius());
        CHECK(centre.y - top.y == Approx(render::kGizmoRingPixels).margin(0.5));
        CHECK(glm::length(gizmo.right) == Approx(gizmo.pixel).epsilon(0.01));
        CHECK(gizmo.view.z == Approx(-1.0f).margin(1e-4));

        CHECK(gizmo.usable(render::GizmoHandle::MoveX));
        CHECK(gizmo.usable(render::GizmoHandle::MoveY));
        CHECK_FALSE(gizmo.usable(render::GizmoHandle::MoveZ));
        CHECK(gizmo.usable(render::GizmoHandle::RotateZ));
        CHECK_FALSE(gizmo.usable(render::GizmoHandle::RotateX));
        CHECK_FALSE(gizmo.usable(render::GizmoHandle::RotateY));
        CHECK_FALSE(render::gizmoHandlePixel(gizmo, render::GizmoHandle::RotateX, view.viewProj, kViewSize));
        CHECK_FALSE(render::gizmoHandlePixel(gizmo, render::GizmoHandle::MoveZ, view.viewProj, kViewSize));
    }
    // behind the eye there is no gizmo
    const View view = lookingAt(position + glm::vec3(0.0f, 0.0f, 20.0f), position);
    CHECK_FALSE(render::makeGizmo(position + glm::vec3(0.0f, 0.0f, 40.0f), kWorldAxes, view.viewProj, kViewSize));
}

TEST_CASE("the pointer takes the handle it passes nearest", "[map][gizmo]")
{
    const glm::vec3 position(10.0f, 5.0f, 10.0f);
    const View view = slanted(position);
    const render::Gizmo gizmo = gizmoOf(view, position);
    for (const render::GizmoHandle handle :
         {render::GizmoHandle::MoveX, render::GizmoHandle::MoveY, render::GizmoHandle::MoveZ,
          render::GizmoHandle::RotateX, render::GizmoHandle::RotateY, render::GizmoHandle::RotateZ,
          render::GizmoHandle::Centre}) {
        INFO(render::gizmoHandleName(handle));
        CHECK(gizmo.usable(handle));
        const std::optional<glm::vec2> pixel = render::gizmoHandlePixel(gizmo, handle, view.viewProj, kViewSize);
        REQUIRE(pixel);
        CHECK(render::pickGizmo(gizmo, view.viewProj, *pixel, kViewSize) == handle);
    }
    const glm::vec2 centre = pixelOf(view, position);
    CHECK(render::pickGizmo(gizmo, view.viewProj, centre + glm::vec2(5.0f, -5.0f), kViewSize) ==
          render::GizmoHandle::Centre);
    CHECK(render::pickGizmo(gizmo, view.viewProj, glm::vec2(5.0f, 5.0f), kViewSize) == render::GizmoHandle::None);
    // a few pixels beside the tip of the x arrow, across the shaft on screen,
    // still take it; twice the reach does not
    const glm::vec2 tip = pixelOf(view, position + gizmo.axis(0) * (gizmo.arrowLength() * 0.95f));
    const glm::vec2 base = pixelOf(view, position);
    const glm::vec2 along = glm::normalize(tip - base);
    const glm::vec2 across(-along.y, along.x);
    CHECK(render::pickGizmo(gizmo, view.viewProj, tip + across * 4.0f, kViewSize) == render::GizmoHandle::MoveX);
    CHECK(render::pickGizmo(gizmo, view.viewProj, tip + across * (render::kGizmoPickPixels * 2.0f), kViewSize) !=
          render::GizmoHandle::MoveX);
    // an entity without a stored rotation has no rings to take
    render::Gizmo bare = gizmo;
    bare.rings = false;
    CHECK_FALSE(bare.usable(render::GizmoHandle::RotateY));
    CHECK_FALSE(render::gizmoHandlePixel(bare, render::GizmoHandle::RotateY, view.viewProj, kViewSize));

    // the lines: three arrows of a shaft and a head of sixteen lines, three
    // rings, the square; the handle under the pointer drawn three times over
    // and brighter; no depth test
    const render::LineBatch lines = render::gizmoLines(gizmo, render::GizmoHandle::None);
    CHECK_FALSE(lines.depthTest);
    const size_t arrowLines = 1 + 2 * 8;
    const size_t total = 3 * arrowLines + 3 * render::kGizmoRingSegments + 4;
    CHECK(lines.points.size() == 2 * total);
    CHECK(lines.colors.size() == lines.points.size());
    const render::LineBatch hovered = render::gizmoLines(gizmo, render::GizmoHandle::MoveX);
    CHECK(hovered.points.size() == 2 * (total + 2 * arrowLines));
    const glm::vec4 rest = lines.colors.front();
    const glm::vec4 lifted = hovered.colors.front();
    CHECK(lifted.r + lifted.g + lifted.b > rest.r + rest.g + rest.b + 0.5f);
    CHECK(render::gizmoLines(bare, render::GizmoHandle::None).points.size() == 2 * (3 * arrowLines + 4));
    // a structure piece turns about y alone: the ring about y is there, the
    // other two are neither drawn nor taken
    render::Gizmo piece = gizmo;
    piece.uprightOnly = true;
    CHECK(piece.usable(render::GizmoHandle::RotateY));
    CHECK_FALSE(piece.usable(render::GizmoHandle::RotateX));
    CHECK_FALSE(piece.usable(render::GizmoHandle::RotateZ));
    CHECK_FALSE(render::gizmoHandlePixel(piece, render::GizmoHandle::RotateX, view.viewProj, kViewSize));
    const std::optional<glm::vec2> upright =
        render::gizmoHandlePixel(piece, render::GizmoHandle::RotateY, view.viewProj, kViewSize);
    REQUIRE(upright);
    CHECK(render::pickGizmo(piece, view.viewProj, *upright, kViewSize) == render::GizmoHandle::RotateY);
    CHECK(render::gizmoLines(piece, render::GizmoHandle::None).points.size() ==
          2 * (3 * arrowLines + render::kGizmoRingSegments + 4));
}

TEST_CASE("an arrow moves the entity by the pointer's travel along its axis", "[map][gizmo]")
{
    // the stair rubble of the tower stands about here
    const glm::vec3 start(304.541779f, 168.083282f, 255.352905f);
    const View view = slanted(start, 20.0f);
    const render::Gizmo gizmo = gizmoOf(view, start);
    for (int axis = 0; axis < 3; ++axis) {
        INFO("axis " << axis);
        const std::optional<glm::vec2> grab =
            render::gizmoHandlePixel(gizmo, render::moveHandle(axis), view.viewProj, kViewSize);
        REQUIRE(grab);
        const std::optional<render::AxisMove> move = render::beginAxisMove(start, gizmo.axis(axis), rayAt(view, *grab));
        REQUIRE(move);
        // the pointer goes 2.4 units along the axis, and off it across the
        // plane it is read on as well: only the part along the axis counts
        const glm::vec3 off = glm::normalize(glm::cross(move->normal, move->axis)) * 0.7f;
        const glm::vec3 pointer = move->grab + gizmo.axis(axis) * 2.4f + off;
        const glm::vec2 to = pixelOf(view, pointer);
        const std::optional<glm::vec3> moved = render::axisMovePosition(*move, rayAt(view, to), false);
        REQUIRE(moved);
        CHECK((*moved)[axis] == Approx(start[axis] + 2.4f).margin(2e-3));
        CHECK((*moved)[(axis + 1) % 3] == start[(axis + 1) % 3]);
        CHECK((*moved)[(axis + 2) % 3] == start[(axis + 2) % 3]);
        // Ctrl: whole units of travel
        const std::optional<glm::vec3> snapped = render::axisMovePosition(*move, rayAt(view, to), true);
        REQUIRE(snapped);
        CHECK((*snapped)[axis] == start[axis] + 2.0f);
        const std::optional<glm::vec3> back =
            render::axisMovePosition(*move, rayAt(view, pixelOf(view, move->grab - gizmo.axis(axis) * 1.6f)), true);
        REQUIRE(back);
        CHECK((*back)[axis] == start[axis] - 2.0f);
    }
    // an axis along the line of sight has no plane to read the pointer on
    const render::Ray along{start + glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f)};
    CHECK_FALSE(render::beginAxisMove(start, glm::vec3(1.0f, 0.0f, 0.0f), along));
}

TEST_CASE("a ring turns by the angle between the grab and the pointer", "[map][gizmo]")
{
    const glm::vec3 centre(40.0f, 12.0f, 25.0f);
    const View view = slanted(centre);
    for (int axis = 0; axis < 3; ++axis) {
        INFO("axis " << axis);
        CHECK(turnThroughGizmo(view, centre, axis, 37.0f, false, false, false) ==
              Approx(glm::radians(37.0f)).margin(1e-4));
        CHECK(turnThroughGizmo(view, centre, axis, -50.0f, false, false, false) ==
              Approx(glm::radians(-50.0f)).margin(1e-4));
        // round past half a turn: the angle adds up
        CHECK(turnThroughGizmo(view, centre, axis, 270.0f, false, false, false) ==
              Approx(glm::radians(270.0f)).margin(1e-3));
        // the snaps
        CHECK(turnThroughGizmo(view, centre, axis, 97.0f, false, true, false) == glm::radians(90.0f));
        CHECK(turnThroughGizmo(view, centre, axis, 22.0f, true, false, false) == glm::radians(15.0f));
        CHECK(turnThroughGizmo(view, centre, axis, 50.0f, false, false, true) == glm::radians(90.0f));
        CHECK(turnThroughGizmo(view, centre, axis, 40.0f, false, false, true) == 0.0f);
        CHECK(turnThroughGizmo(view, centre, axis, 40.0f, true, false, true) == 0.0f);
    }
    CHECK(render::rotationSnapDegrees(false, false, false) == 0.0f);
    CHECK(render::rotationSnapDegrees(true, false, false) == 15.0f);
    CHECK(render::rotationSnapDegrees(false, true, false) == 90.0f);
    CHECK(render::rotationSnapDegrees(true, true, false) == 90.0f);
    CHECK(render::rotationSnapDegrees(false, false, true) == 90.0f);
    // a structure piece turns by quarter turns alone: Ctrl does not bring 15
    CHECK(render::rotationSnapDegrees(true, false, true) == 90.0f);
    CHECK(render::snapAngle(0.3f, 0.0f) == 0.3f);
    CHECK(render::unwrapAngle(3.0f, -3.0f) == Approx(-3.0f + 2.0f * glm::pi<f32>()));
    CHECK(render::unwrapAngle(-3.0f, 3.0f) == Approx(3.0f - 2.0f * glm::pi<f32>()));
    // a ring seen edge on is not taken
    const render::Ray edgeOn{centre + glm::vec3(20.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f)};
    CHECK_FALSE(render::beginRingTurn(centre, glm::vec3(0.0f, 1.0f, 0.0f), edgeOn));
}

TEST_CASE("the angles of the inspector are yaw, pitch and roll of the stored quaternion", "[map][gizmo]")
{
    // a turn about the upright axis alone reads as a yaw alone, however large
    const Quat yawed = render::turnedRotation(Quat{}, glm::vec3(0.0f, 1.0f, 0.0f), glm::radians(101.6f));
    const render::EulerAngles yaw = render::eulerAnglesOf(yawed);
    CHECK(yaw.yaw == Approx(101.6f).margin(1e-3));
    CHECK(yaw.pitch == Approx(0.0f).margin(1e-4));
    CHECK(yaw.roll == Approx(0.0f).margin(1e-4));
    // the order: roll about z first, then pitch about x, then yaw about y
    const Quat composed = render::turnedRotation(
        render::turnedRotation(render::turnedRotation(Quat{}, glm::vec3(0, 0, 1), glm::radians(10.0f)),
                               glm::vec3(1, 0, 0), glm::radians(20.0f)),
        glm::vec3(0, 1, 0), glm::radians(30.0f));
    const Quat typed = render::rotationFromEuler(render::EulerAngles{30.0f, 20.0f, 10.0f});
    checkClose(glm::mat3_cast(render::toGlmQuat(typed)), glm::mat3_cast(render::toGlmQuat(composed)), 1e-6f);
    for (const render::EulerAngles& angles :
         {render::EulerAngles{30.0f, 20.0f, 10.0f}, render::EulerAngles{-170.0f, -60.0f, 120.0f},
          render::EulerAngles{0.0f, 89.0f, -45.0f}, render::EulerAngles{179.0f, 0.0f, 0.0f}}) {
        const render::EulerAngles back = render::eulerAnglesOf(render::rotationFromEuler(angles));
        CHECK(back.yaw == Approx(angles.yaw).margin(2e-3));
        CHECK(back.pitch == Approx(angles.pitch).margin(2e-3));
        CHECK(back.roll == Approx(angles.roll).margin(2e-3));
    }
    // pitched straight up the yaw takes the whole turn about the vertical line
    const render::EulerAngles up = render::eulerAnglesOf(render::rotationFromEuler({40.0f, 90.0f, 0.0f}));
    CHECK(up.pitch == Approx(90.0f).margin(0.1));
    CHECK(up.yaw == Approx(40.0f).margin(0.1));
    CHECK(up.roll == 0.0f);
    // no negative zero for the row to show
    const render::EulerAngles none = render::eulerAnglesOf(Quat{0.0f, -0.0f, 0.0f, 1.0f});
    CHECK_FALSE(std::signbit(none.yaw));
    CHECK_FALSE(std::signbit(none.pitch));
    CHECK_FALSE(std::signbit(none.roll));
    // a quaternion of no length stands for no turn, as in the instance matrix
    CHECK(render::toGlmQuat(Quat{0.0f, 0.0f, 0.0f, 0.0f}) == glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    CHECK(render::rotationValueText(Quat{0.0f, 0.707106769f, 0.0f, 0.707106769f}) == "0,0.707106769,0,0.707106769");
}

namespace {

constexpr u32 kTurnedId = 21;
constexpr u32 kPlainId = 22;
constexpr f32 kInstanceScale = 1.25f;

/// An entity of class (60, kind) that stores a rotation and a seed.
Bytes turnedEntity(u8 kind, u32 id, const Vec3& position, const Quat& rotation, u8 seed)
{
    ListBuilder fields;
    fields.add(10, maps::u32Bytes(id));
    fields.add(11, maps::u32Bytes(0xFFFFFFFFu));
    fields.add(20, maps::vec3Bytes(position.x, position.y, position.z));
    ByteWriter quaternion;
    quaternion.f32v(rotation.x);
    quaternion.f32v(rotation.y);
    quaternion.f32v(rotation.z);
    quaternion.f32v(rotation.w);
    fields.add(21, quaternion.take());
    fields.add(41, Bytes{seed});
    return maps::record(60, kind, fields);
}

/// A map of two entities: 21 turned 30 degrees about a slanted axis, with a
/// rotation and a seed; 22 with neither.
Bytes turnMap()
{
    const Quat start = render::turnedRotation(Quat{}, glm::normalize(glm::vec3(1.0f, 2.0f, 0.5f)), glm::radians(30.0f));
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock({{"BASE",
                                     {turnedEntity(70, kTurnedId, Vec3{3.0f, 1.0f, 4.0f}, start, 77),
                                      maps::entityRecord(70, kPlainId, Vec3{5.0f, 0.0f, 5.0f}, 0)}}}));
    maps::addStartCamera(main);
    return maps::mapFileOf(main);
}

/// The scene of the map with one model that the first entity draws, at the
/// scale a template range would give it.
render::MapScene sceneOf(const map::Map& file)
{
    render::MapScene built = render::buildMapScene(file);
    render::MapModel model;
    model.chunk = "[TEST]OBJ\\1";
    model.boundsMin = glm::vec3(-0.5f, 0.0f, -0.5f);
    model.boundsMax = glm::vec3(0.5f, 2.0f, 0.5f);
    const map::Entity& entity = file.groups[0].entities[0];
    render::MapInstance instance;
    instance.entityId = entity.id;
    instance.templateId = 7;
    instance.scale = kInstanceScale;
    model.instances.push_back(instance);
    model.transforms.push_back(render::instanceTransform(entity, instance.scale));
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    render::transformBounds(model.transforms.back(), model.boundsMin, model.boundsMax, lo, hi);
    model.instanceMin.push_back(lo);
    model.instanceMax.push_back(hi);
    built.objects.models.push_back(std::move(model));
    built.markers = render::buildMapMarkers(file, built.objects);
    render::numberMapPicks(built);
    return built;
}

const map::Entity* entityOf(const map::Map& file, u32 id)
{
    for (const map::EntityGroup& group : file.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id == id) {
                return &entity;
            }
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("a turn by the gizmo and the file agree on the quaternion", "[map][gizmo][edit]")
{
    const Bytes original = turnMap();
    Result<map::Map> parsed = map::parseMap(original, "Turn.omp");
    REQUIRE(parsed);
    render::MapScene built = sceneOf(*parsed);
    Result<lab::EditSession> session = lab::EditSession::open(original, "Maps/Test/Turn.omp");
    REQUIRE(session);
    map::Map file = std::move(*parsed);
    REQUIRE(entityOf(file, kTurnedId)->rotationPresent);
    REQUIRE_FALSE(entityOf(file, kPlainId)->rotationPresent);

    struct Turn
    {
        int axis;
        f32 degrees;
        bool shift;
    };
    // 90 about y and about x with Shift, which lands on the right angle
    // exactly, and 37 about z free
    for (const Turn& step : {Turn{1, 90.0f, true}, Turn{0, 90.0f, true}, Turn{2, 37.0f, false}}) {
        INFO("axis " << step.axis << ", " << step.degrees << " degrees");
        const map::Entity before = *entityOf(file, kTurnedId);
        const glm::vec3 centre(before.position.x, before.position.y, before.position.z);
        const View view = slanted(centre);
        const f32 angle = turnThroughGizmo(view, centre, step.axis, step.degrees, false, step.shift, false);
        CHECK(angle == Approx(glm::radians(step.degrees)).margin(1e-4));
        const glm::vec3 axis = gizmoOf(view, centre).axis(step.axis);
        const Quat turned = render::turnedRotation(before.rotation, axis, angle);

        // the preview: the entity shown with the turned quaternion
        map::Entity shown = before;
        shown.rotation = turned;
        REQUIRE(render::placeMapEntity(built, shown).instance);
        const glm::mat4 preview = built.objects.models[0].transforms[0];
        // the turn about the world axis comes after the one the entity had
        checkClose(turnOf(preview, kInstanceScale),
                   glm::mat3_cast(glm::angleAxis(angle, axis)) * turnOf(render::instanceTransform(before, 1.0f), 1.0f),
                   1e-5f);

        // the request the release sends, through the session, and the file read again
        const std::string line = "entity=" + std::to_string(kTurnedId) + " 21 " + render::rotationValueText(turned);
        const Result<lab::EditRequest> request = lab::parseEditRequest(line);
        REQUIRE(request);
        const Result<lab::SessionEdit> applied = session->apply(*request);
        REQUIRE(applied);
        CHECK(applied->label() == "rotation of entity 21");
        Result<map::Map> reread = map::parseMap(session->bytes(), "Turn.omp");
        REQUIRE(reread);
        const map::Entity* after = entityOf(*reread, kTurnedId);
        REQUIRE(after != nullptr);
        // the text carries the bits of the quaternion the preview used
        CHECK(sameBits(after->rotation.x, turned.x));
        CHECK(sameBits(after->rotation.y, turned.y));
        CHECK(sameBits(after->rotation.z, turned.z));
        CHECK(sameBits(after->rotation.w, turned.w));
        checkClose(map::instanceMatrix(*after, kInstanceScale), map::instanceMatrix(shown, kInstanceScale), 1e-5f);
        checkClose(render::instanceTransform(*after, kInstanceScale), preview, 1e-5f);
        // the position and the seed stay
        CHECK(after->position.x == before.position.x);
        CHECK(after->position.y == before.position.y);
        CHECK(after->position.z == before.position.z);
        CHECK(after->seed == 77);
        // the scene follows the file in place
        REQUIRE(render::updateMapScene(built, *reread, render::MapEntityChange::Moved, kTurnedId));
        checkClose(built.objects.models[0].transforms[0], preview, 1e-5f);
        file = std::move(*reread);
    }

    // the three turns on a point of the model, from the start rotation: the
    // x axis of the model after 90 about y lies along -z, as the right hand
    // about y turns it
    const Quat onlyY = render::turnedRotation(Quat{}, glm::vec3(0, 1, 0), glm::radians(90.0f));
    map::Entity probe = *entityOf(file, kTurnedId);
    probe.rotation = onlyY;
    const glm::mat4 turnedY = render::instanceTransform(probe, 1.0f);
    const glm::vec3 xAfter = glm::mat3(turnedY) * glm::vec3(1.0f, 0.0f, 0.0f);
    CHECK(xAfter.x == Approx(0.0f).margin(1e-6));
    CHECK(xAfter.z == Approx(-1.0f));
    probe.rotation = render::turnedRotation(Quat{}, glm::vec3(1, 0, 0), glm::radians(90.0f));
    const glm::vec3 yAfter = glm::mat3(render::instanceTransform(probe, 1.0f)) * glm::vec3(0.0f, 1.0f, 0.0f);
    CHECK(yAfter.z == Approx(1.0f));
    probe.rotation = render::turnedRotation(Quat{}, glm::vec3(0, 0, 1), glm::radians(37.0f));
    const glm::vec3 xTilted = glm::mat3(render::instanceTransform(probe, 1.0f)) * glm::vec3(1.0f, 0.0f, 0.0f);
    CHECK(xTilted.x == Approx(std::cos(glm::radians(37.0f))));
    CHECK(xTilted.y == Approx(std::sin(glm::radians(37.0f))));

    // angles typed into the inspector land as the quaternion they stand for
    const Quat typed = render::rotationFromEuler(render::EulerAngles{-45.0f, 10.0f, 0.0f});
    const Result<lab::EditRequest> fromAngles =
        lab::parseEditRequest("entity=21 rotation " + render::rotationValueText(typed));
    REQUIRE(fromAngles);
    REQUIRE(session->apply(*fromAngles));
    Result<map::Map> angled = map::parseMap(session->bytes(), "Turn.omp");
    REQUIRE(angled);
    const render::EulerAngles read = render::eulerAnglesOf(entityOf(*angled, kTurnedId)->rotation);
    CHECK(read.yaw == Approx(-45.0f).margin(1e-3));
    CHECK(read.pitch == Approx(10.0f).margin(1e-3));
    CHECK(read.roll == Approx(0.0f).margin(1e-3));

    // the seed: field 41 takes a byte, which the template range turns into a scale
    const Result<lab::EditRequest> seed = lab::parseEditRequest("entity=21 41 200");
    REQUIRE(seed);
    const Result<lab::SessionEdit> seeded = session->apply(*seed);
    REQUIRE(seeded);
    CHECK(seeded->label() == "seed of entity 21");
    Result<map::Map> reseeded = map::parseMap(session->bytes(), "Turn.omp");
    REQUIRE(reseeded);
    const map::Entity* withSeed = entityOf(*reseeded, kTurnedId);
    CHECK(withSeed->seedPresent);
    CHECK(withSeed->seed == 200);
    map::ObjectTemplate range;
    range.scaleMin = 0.9f;
    range.scaleMax = 1.1f;
    CHECK(map::instanceScale(range, *withSeed) == Approx(0.9f + 0.2f * 200.0f / 255.0f));
    // out of the byte: refused; an entity that carries no field 41 or 21 gets
    // the field put in where the objects of the game store it (behind 20,
    // and the seed behind the rotation once both are there)
    CHECK(refused(*session, "entity=21 41 256"));
    const Result<lab::EditRequest> putSeed = lab::parseEditRequest("entity=22 41 5");
    REQUIRE(putSeed);
    const Result<lab::SessionEdit> seedIn = session->apply(*putSeed);
    REQUIRE(seedIn);
    CHECK(seedIn->result.inserted);
    CHECK(seedIn->result.insertAfter == 20);
    const Result<lab::EditRequest> putTurn = lab::parseEditRequest("entity=22 21 0,0,0,1");
    REQUIRE(putTurn);
    const Result<lab::SessionEdit> turnIn = session->apply(*putTurn);
    REQUIRE(turnIn);
    CHECK(turnIn->result.inserted);
    CHECK(turnIn->result.insertAfter == 20);
    Result<map::Map> filled = map::parseMap(session->bytes(), "Turn.omp");
    REQUIRE(filled);
    CHECK(entityOf(*filled, 22)->rotationPresent);
    CHECK(entityOf(*filled, 22)->seed == 5);
}

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

constexpr u32 kRubbleId = 33554756; // Stair Rubble PQ_BLOCKER_01 of BASE, in front of the throne

} // namespace

TEST_CASE("the stair rubble of the tower turned by the gizmo is the file's turn", "[map][gizmo][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<Bytes> original = file::readAll(root / "Maps" / "Tower" / "Tower.omp");
    REQUIRE(original);
    Result<map::Map> parsed = map::parseMap(*original);
    REQUIRE(parsed);
    const map::Entity* rubble = entityOf(*parsed, kRubbleId);
    REQUIRE(rubble != nullptr);
    CHECK(rubble->scriptName == "PQ_BLOCKER_01");
    // a turn of about 11.6 degrees about y is stored, and no seed
    REQUIRE(rubble->rotationPresent);
    CHECK_FALSE(rubble->seedPresent);
    CHECK(render::eulerAnglesOf(rubble->rotation).yaw == Approx(11.64f).margin(0.01));

    // 90 degrees about y, the ring taken and turned with Shift
    const glm::vec3 centre(rubble->position.x, rubble->position.y, rubble->position.z);
    const View view = slanted(centre, 25.0f);
    const f32 angle = turnThroughGizmo(view, centre, 1, 90.0f, false, true, false);
    REQUIRE(angle == glm::radians(90.0f));
    const Quat turned = render::turnedRotation(rubble->rotation, glm::vec3(0.0f, 1.0f, 0.0f), angle);
    map::Entity shown = *rubble;
    shown.rotation = turned;

    Result<lab::EditSession> session = lab::EditSession::open(*original, "Maps/Tower/Tower.omp");
    REQUIRE(session);
    const Result<lab::EditRequest> request =
        lab::parseEditRequest("entity=33554756 21 " + render::rotationValueText(turned));
    REQUIRE(request);
    const Result<lab::SessionEdit> applied = session->apply(*request);
    REQUIRE(applied);
    CHECK(applied->label() == "rotation of PQ_BLOCKER_01");
    const ByteSpan edited = session->bytes();
    REQUIRE(edited.size() == original->size());
    Result<map::Map> reread = map::parseMap(edited, "Tower.omp");
    REQUIRE(reread);
    const map::Entity* after = entityOf(*reread, kRubbleId);
    REQUIRE(after != nullptr);
    CHECK(sameBits(after->rotation.x, turned.x));
    CHECK(sameBits(after->rotation.y, turned.y));
    CHECK(sameBits(after->rotation.z, turned.z));
    CHECK(sameBits(after->rotation.w, turned.w));
    checkClose(map::instanceMatrix(*after, 1.0f), map::instanceMatrix(shown, 1.0f), 1e-5f);
    CHECK(render::eulerAnglesOf(after->rotation).yaw == Approx(101.64f).margin(0.01));
    CHECK(render::eulerAnglesOf(after->rotation).pitch == Approx(0.0f).margin(1e-3));

    // the record: the sixteen bytes of field 21 and nothing else
    REQUIRE(after->span.offset == rubble->span.offset);
    REQUIRE(after->span.size() == rubble->span.size());
    size_t differing = 0;
    for (u64 i = rubble->span.offset; i < rubble->span.end; ++i) {
        differing += (*original)[static_cast<size_t>(i)] != edited[static_cast<size_t>(i)] ? 1 : 0;
    }
    CHECK(differing >= 1);
    CHECK(differing <= 16);
    // every other byte of the file as it was
    size_t outside = 0;
    for (size_t i = 0; i < original->size(); ++i) {
        if (i >= rubble->span.offset && i < rubble->span.end) {
            continue;
        }
        outside += (*original)[i] != edited[i] ? 1 : 0;
    }
    CHECK(outside == 0);
    // and every other field of the rubble
    CHECK(after->position.x == rubble->position.x);
    CHECK(after->position.y == rubble->position.y);
    CHECK(after->position.z == rubble->position.z);
    CHECK(after->navX == rubble->navX);
    CHECK(after->navZ == rubble->navZ);
    CHECK(after->templateId == rubble->templateId);
    CHECK(after->scriptName == rubble->scriptName);
    CHECK(after->priority == rubble->priority);
}

TEST_CASE("which placed entities of the maps store a rotation and a seed", "[map][gizmo][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    struct Count
    {
        size_t placed = 0;
        size_t rotation = 0;
        size_t seed = 0;
        size_t identity = 0;    // field 21 there, and no turn in it
        size_t rightAngles = 0; // a turn about y alone by a multiple of 90 degrees
        size_t fromTurns = 0;   // no field 21: the rotation read off field 61
        size_t turned = 0;      // of those, turned at all
    };
    std::map<int, Count> families;
    size_t maps = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        ++maps;
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                if (!entity.hasTransform) {
                    continue;
                }
                Count& count = families[static_cast<int>(entity.family())];
                ++count.placed;
                count.seed += entity.seedPresent ? 1 : 0;
                if (entity.rotationFromTurns) {
                    ++count.fromTurns;
                    const bool identity = entity.rotation.x == 0.0f && entity.rotation.y == 0.0f &&
                                          entity.rotation.z == 0.0f && entity.rotation.w == 1.0f;
                    count.turned += entity.quarterTurns != 0 || !identity ? 1 : 0;
                }
                if (!entity.rotationPresent) {
                    continue;
                }
                ++count.rotation;
                const glm::quat q = render::toGlmQuat(entity.rotation);
                count.identity += std::abs(std::abs(q.w) - 1.0f) < 1e-6f ? 1 : 0;
                const render::EulerAngles angles = render::eulerAnglesOf(entity.rotation);
                const f32 quarter = angles.yaw / 90.0f;
                count.rightAngles += std::abs(angles.pitch) < 0.01f && std::abs(angles.roll) < 0.01f &&
                                             std::abs(quarter - std::round(quarter)) < 1e-4f
                                         ? 1
                                         : 0;
            }
        }
    }
    CHECK(maps == 37);
    // per family: placed, with field 21, of them the identity, of them a turn
    // about y by a multiple of 90 degrees, with field 41
    const std::map<int, std::array<size_t, 5>> expected = {
        {32, {749, 749, 1, 1, 0}},     {33, {3905, 3904, 4, 1, 462}},        {48, {9038, 9022, 11, 62, 682}},
        {64, {3478, 2171, 2, 10, 10}}, {70, {41505, 41361, 106, 856, 4448}}, {80, {29814, 14211, 38, 14211, 0}}};
    REQUIRE(families.size() == expected.size());
    for (const auto& [family, numbers] : expected) {
        INFO("family " << family);
        const Count& count = families[family];
        CHECK(count.placed == numbers[0]);
        CHECK(count.rotation == numbers[1]);
        CHECK(count.identity == numbers[2]);
        CHECK(count.rightAngles == numbers[3]);
        CHECK(count.seed == numbers[4]);
    }
    // every structure piece that stores a turn stands at a right angle about
    // the upright axis; half of them store none and stand as field 61 turns
    // them, which is no turn on every one of the game, so reading the turn of
    // a piece off field 61 changes no installed map
    CHECK(families[80].rightAngles == families[80].rotation);
    CHECK(families[80].fromTurns == 15603);
    CHECK(families[80].fromTurns + families[80].rotation == families[80].placed);
    CHECK(families[80].turned == 0);
    for (const auto& [family, count] : families) {
        if (family != 80) {
            CHECK(count.fromTurns == 0);
        }
    }
}

TEST_CASE("the angles of the command line and the ones of the inspector give one rotation", "[map][gizmo]")
{
    // lab::rotationFromAngles (the --rotation of thcli lab add, free of glm)
    // and render::rotationFromEuler (the inspector) are the same turn: yaw
    // about y, pitch about x, roll about z, the roll applied first
    const std::array<std::array<f32, 3>, 7> triples{{{90.0f, 0.0f, 0.0f},
                                                     {0.0f, 90.0f, 0.0f},
                                                     {0.0f, 0.0f, 37.0f},
                                                     {11.64f, 0.0f, 0.0f},
                                                     {45.0f, 30.0f, -60.0f},
                                                     {-120.0f, 80.0f, 15.0f},
                                                     {180.0f, 0.0f, 180.0f}}};
    for (const std::array<f32, 3>& t : triples) {
        const Quat lab = lab::rotationFromAngles(t[0], t[1], t[2]);
        const Quat inspector = render::rotationFromEuler(render::EulerAngles{t[0], t[1], t[2]});
        INFO(t[0] << ", " << t[1] << ", " << t[2]);
        // the two unit quaternions agree up to the sign of all four parts
        const f32 sign =
            lab.w * inspector.w + lab.x * inspector.x + lab.y * inspector.y + lab.z * inspector.z < 0.0f ? -1.0f : 1.0f;
        CHECK(std::abs(lab.x - sign * inspector.x) < 1e-5f);
        CHECK(std::abs(lab.y - sign * inspector.y) < 1e-5f);
        CHECK(std::abs(lab.z - sign * inspector.z) < 1e-5f);
        CHECK(std::abs(lab.w - sign * inspector.w) < 1e-5f);
        // and the text of the request is the one the gizmo writes
        CHECK(lab::rotationText(inspector) == render::rotationValueText(inspector));
        // the quarter turns of a turn about y are its yaw in right angles
        if (t[1] == 0.0f && t[2] == 0.0f) {
            const render::EulerAngles back = render::eulerAnglesOf(lab);
            CHECK(std::abs(back.yaw - t[0]) < 1e-3f);
            CHECK(lab::quarterTurns(lab) == static_cast<u32>(((std::lround(t[0] / 90.0f) % 4) + 4) % 4));
        }
    }
}
