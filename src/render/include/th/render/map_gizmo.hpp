#pragma once

#include <th/core/types.hpp>
#include <th/geometry/model.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <optional>
#include <string>
#include <string_view>

// The handles drawn on the selected entity of a map and what the pointer does
// with them: three arrows that move it along one axis, three rings that turn
// it about one, and the centre square that drags it over the ground the way
// a drag of the entity itself does. Arithmetic and lines alone, free of the
// window, so the viewport and the tests run the same code.
namespace th::render {

/// One handle of a gizmo.
enum class GizmoHandle : u8
{
    None,
    MoveX,
    MoveY,
    MoveZ,
    RotateX,
    RotateY,
    RotateZ,
    Centre
};

/// "move-x", "rotate-y", "centre": the names the switches of the window and
/// the log use; "none" for None.
[[nodiscard]] std::string_view gizmoHandleName(GizmoHandle handle);
/// The handle of a name gizmoHandleName() gives, without regard to case.
[[nodiscard]] std::optional<GizmoHandle> gizmoHandleOf(std::string_view name);
/// The axis an arrow or a ring stands for, 0 to 2 for x, y and z; -1 for the
/// centre and for none.
[[nodiscard]] int gizmoAxisIndex(GizmoHandle handle);
[[nodiscard]] bool isMoveHandle(GizmoHandle handle);
/// The arrow or the ring of axis 0 to 2.
[[nodiscard]] GizmoHandle moveHandle(int axis);
[[nodiscard]] GizmoHandle rotateHandle(int axis);

/// Sizes of the handles in logical pixels: the same on screen whatever the
/// distance of the entity, so a pebble far away and a tower close by carry
/// handles a pointer can take.
inline constexpr f32 kGizmoArrowPixels = 96.0f;
inline constexpr f32 kGizmoHeadPixels = 16.0f;
inline constexpr f32 kGizmoRingPixels = 70.0f;
/// Half the side of the centre square.
inline constexpr f32 kGizmoCentrePixels = 7.0f;
/// How near the pointer has to come to an arrow or a ring to take it.
inline constexpr f32 kGizmoPickPixels = 6.0f;
/// Segments of a ring.
inline constexpr int kGizmoRingSegments = 64;
/// A ring whose plane the line of sight meets at less than this cosine of the
/// angle to its axis (about five degrees off edge on), and an arrow that
/// points this close along the line of sight, are drawn faint and cannot be
/// taken: a ring seen edge on is a line no pointer turns around, and a move
/// along the line of sight has no plane to read the pointer on.
inline constexpr f32 kGizmoEdgeOn = 0.08f;

/// One gizmo as one frame sees it.
struct Gizmo
{
    glm::vec3 position{0.0f};
    /// The turn of the handles; the identity puts them along the world axes,
    /// which is what the viewport shows (a turn of the entity's own would
    /// turn the handles with it).
    glm::quat orientation{1.0f, 0.0f, 0.0f, 0.0f};
    /// One pixel to the right and one pixel up on screen, at the depth of the
    /// position, in world units.
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    /// The length of a pixel at the position, in world units.
    f32 pixel = 1.0f;
    /// The line of sight through the position, away from the eye.
    glm::vec3 view{0.0f, 0.0f, -1.0f};
    /// Whether the rings are there: an entity that stores no rotation has
    /// none to turn.
    bool rings = true;
    /// The ring about y alone: a structure piece, which the game turns by its
    /// quarter turns about y (field 61) and by nothing else.
    bool uprightOnly = false;

    /// The world direction of axis 0 to 2 of the handles.
    [[nodiscard]] glm::vec3 axis(int index) const;
    /// The length of an arrow and the radius of a ring, in world units.
    [[nodiscard]] f32 arrowLength() const { return kGizmoArrowPixels * pixel; }
    [[nodiscard]] f32 ringRadius() const { return kGizmoRingPixels * pixel; }
    /// Whether the handle can be taken from where the eye stands.
    [[nodiscard]] bool usable(GizmoHandle handle) const;
};

/// Where the gizmo of an entity stands: the middle of `box`, the box of what it
/// draws, where its position lies outside that box by more than
/// kGizmoFarOutside, else the position. 134 of the 88 201 placed copies of the
/// 37 maps stand so far, 131 of them pieces of the Tower that keep one origin
/// for the building (the throne 57 units from the middle of its model, a hull
/// piece 95); 14 795 lie outside their box at all, 3 721 by more than a unit,
/// most of them pieces whose position is a corner of their cell or models a
/// hair above their foot, and keep the gizmo at the position. A box of no size
/// (a piece that draws nothing) keeps it there too.
[[nodiscard]] glm::vec3 gizmoAnchor(const glm::vec3& position, const geometry::Obb& box);

/// How far outside the box of its model the position of an entity lies before
/// the gizmo leaves it, in world units: two and a half cells of the grid of
/// the structure pieces (4 by 4 by 3), whose meshes lie in or beside their own
/// cell.
inline constexpr f32 kGizmoFarOutside = 10.0f;

/// The gizmo at `position` for a frame of `viewProj` on a viewport of `size`
/// logical pixels; none when the position lies behind the eye.
[[nodiscard]] std::optional<Gizmo> makeGizmo(const glm::vec3& position, const glm::quat& orientation,
                                             const glm::mat4& viewProj, const glm::vec2& size);

/// The lines of the gizmo: the arrows in red, green and blue for x, y and z,
/// the rings in the same colours, the centre square in white; `hovered`
/// drawn brighter, a handle that cannot be taken faint. The caller draws them
/// without the depth test, so the entity never hides its own handles.
[[nodiscard]] LineBatch gizmoLines(const Gizmo& gizmo, GizmoHandle hovered);

/// The handle the pointer at `pixel` takes: the centre square when the
/// pointer is on it, else the arrow or the ring that passes nearest, within
/// kGizmoPickPixels; None when nothing does.
[[nodiscard]] GizmoHandle pickGizmo(const Gizmo& gizmo, const glm::mat4& viewProj, const glm::vec2& pixel,
                                    const glm::vec2& size);

/// A pixel at which pickGizmo() takes `handle`: a point along an arrow, the
/// point of a ring that stands farthest out on screen, the middle of the
/// square. None when no point of the handle is taken there (it is hidden
/// behind another, or cannot be taken from this side).
[[nodiscard]] std::optional<glm::vec2> gizmoHandlePixel(const Gizmo& gizmo, GizmoHandle handle,
                                                        const glm::mat4& viewProj, const glm::vec2& size);

/// A move along one axis: the pointer is read on the plane that holds the
/// axis and faces the eye best, and the entity moves by what the pointer
/// travelled along the axis.
struct AxisMove
{
    glm::vec3 start{0.0f};
    glm::vec3 axis{1.0f, 0.0f, 0.0f};
    glm::vec3 normal{0.0f, 0.0f, 1.0f};
    glm::vec3 grab{0.0f};
};

/// Takes the entity standing at `position` by the arrow of `axis` with the
/// pointer `ray`; none when the axis runs along the ray (no plane holds it
/// and faces the eye) or the ray meets the plane nowhere ahead.
[[nodiscard]] std::optional<AxisMove> beginAxisMove(const glm::vec3& position, const glm::vec3& axis, const Ray& ray);

/// The position of the entity while the pointer is at `ray`: the start moved
/// along the axis by the travel of the pointer, rounded to whole units when
/// `snap`. None when the ray misses the plane (the caller keeps what it
/// showed last).
[[nodiscard]] std::optional<glm::vec3> axisMovePosition(const AxisMove& move, const Ray& ray, bool snap);

/// A turn about one axis: the pointer is read on the plane of the ring, and
/// the angle is the one between the point the ring was taken at and the
/// point under the pointer, seen from the centre.
struct RingTurn
{
    glm::vec3 centre{0.0f};
    glm::vec3 axis{0.0f, 1.0f, 0.0f};
    /// Unit direction from the centre to the point the ring was taken at.
    glm::vec3 grab{1.0f, 0.0f, 0.0f};
    /// That point itself.
    glm::vec3 grabPoint{0.0f};
};

/// Takes the ring about `axis` through `centre` with the pointer `ray`; none
/// when the ring is seen edge on (kGizmoEdgeOn), or the ray meets its plane
/// nowhere ahead or right at the centre.
[[nodiscard]] std::optional<RingTurn> beginRingTurn(const glm::vec3& centre, const glm::vec3& axis, const Ray& ray);

/// The angle in radians, -pi to pi, from the point the ring was taken at to
/// the point under the pointer `ray`, positive by the right hand about the
/// axis (the turn that carries the one point to the other); none when the ray
/// misses the plane or meets it at the centre.
[[nodiscard]] std::optional<f32> ringTurnAngle(const RingTurn& turn, const Ray& ray);

/// `angle` moved by whole turns to lie within half a turn of `previous`: the
/// pointer going round and round adds up, rather than jumping back at -pi.
[[nodiscard]] f32 unwrapAngle(f32 previous, f32 angle);

/// The step a turn snaps to, in degrees: 90 for a structure piece (kind 80,
/// which the game turns by whole quarter turns, Ctrl or not), else 90 with
/// Shift, 15 with Ctrl and 0 (no snap) without either.
[[nodiscard]] f32 rotationSnapDegrees(bool ctrl, bool shift, bool structure);

/// `radians` rounded to the nearest multiple of `stepDegrees`; unchanged for
/// a step of 0.
[[nodiscard]] f32 snapAngle(f32 radians, f32 stepDegrees);

/// The rotation of field 21 as glm holds it: the stored quaternion x, y, z, w
/// with unit length, the identity for one of no length. Read this way it
/// turns a point the way the instance matrix (map::instanceMatrix) does.
[[nodiscard]] glm::quat toGlmQuat(const Quat& rotation);
[[nodiscard]] Quat fromGlmQuat(const glm::quat& rotation);

/// The stored rotation turned by `radians` about the world axis `axis`: the
/// turn of the gizmo applied after the one the entity had, unit length.
[[nodiscard]] Quat turnedRotation(const Quat& stored, const glm::vec3& axis, f32 radians);

/// A rotation as three angles in degrees, the way the inspector shows and
/// takes it: yaw about y (up in the game), pitch about x, roll about z. A
/// point is turned by the roll first, then the pitch, then the yaw, each about
/// the world axes, so a turn about the upright axis alone is a yaw alone
/// whatever its size (yaw and roll -180 to 180, pitch -90 to 90).
struct EulerAngles
{
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    f32 roll = 0.0f;
};
[[nodiscard]] EulerAngles eulerAnglesOf(const Quat& rotation);
/// The rotation of three such angles, unit length.
[[nodiscard]] Quat rotationFromEuler(const EulerAngles& angles);

/// The value of a request on field 21: "x,y,z,w" in the order the file stores
/// them, nine significant digits each, which read back to the same bits.
[[nodiscard]] std::string rotationValueText(const Quat& rotation);

} // namespace th::render
