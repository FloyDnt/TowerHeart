#include <th/render/map_gizmo.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <vector>

namespace th::render {
namespace {

/// Below this a direction counts as no direction at all.
constexpr f32 kTiny = 1e-6f;

/// A point of the pointer on the plane of a ring closer to the centre than
/// this (in world units) says nothing about an angle.
constexpr f32 kNearCentre = 1e-5f;

constexpr f32 kPi = 3.14159265358979323846f;

/// The sine of a pitch this close to a right angle leaves the yaw and the roll
/// one turn about one line (within about a quarter of a degree).
constexpr f32 kStraightUp = 0.99999f;

/// The gap between the centre square and the start of an arrow, in pixels.
constexpr f32 kArrowGapPixels = kGizmoCentrePixels + 3.0f;

/// Radius of the cone of an arrow head as a share of its length, and the
/// lines it is drawn with.
constexpr f32 kHeadRadius = 0.3f;
constexpr int kHeadLines = 8;

/// x red, y green, z blue, the centre white.
const std::array<glm::vec3, 3> kAxisColors = {glm::vec3(0.93f, 0.30f, 0.27f), glm::vec3(0.42f, 0.85f, 0.30f),
                                              glm::vec3(0.30f, 0.55f, 1.0f)};
const glm::vec3 kCentreColor(0.9f, 0.9f, 0.9f);

/// How the colour of a handle is lifted under the pointer, and dimmed when it
/// cannot be taken.
constexpr f32 kHoverLift = 0.6f;
constexpr f32 kRestShade = 0.85f;
constexpr f32 kFaintShade = 0.55f;
constexpr f32 kFaintAlpha = 0.35f;

glm::dvec3 unproject(const glm::dmat4& inverse, double x, double y, double depth)
{
    const glm::dvec4 point = inverse * glm::dvec4(x, y, depth, 1.0);
    return glm::dvec3(point) / point.w;
}

constexpr std::array<GizmoHandle, 6> kAxisHandles = {GizmoHandle::MoveX,   GizmoHandle::MoveY,   GizmoHandle::MoveZ,
                                                     GizmoHandle::RotateX, GizmoHandle::RotateY, GizmoHandle::RotateZ};

/// The two axes a ring about axis `index` lies along, in the order that
/// makes a turn from the first to the second a positive one about the axis.
void ringBasis(const Gizmo& gizmo, int index, glm::vec3& along, glm::vec3& across)
{
    along = gizmo.axis((index + 1) % 3);
    across = gizmo.axis((index + 2) % 3);
}

/// The points a handle is picked by, joined one after another: the shaft of
/// an arrow, the closed circle of a ring.
std::vector<glm::vec3> handleOutline(const Gizmo& gizmo, GizmoHandle handle)
{
    std::vector<glm::vec3> points;
    const int index = gizmoAxisIndex(handle);
    if (index < 0) {
        return points;
    }
    if (isMoveHandle(handle)) {
        const glm::vec3 axis = gizmo.axis(index);
        points.push_back(gizmo.position + axis * (kArrowGapPixels * gizmo.pixel));
        points.push_back(gizmo.position + axis * gizmo.arrowLength());
        return points;
    }
    glm::vec3 along;
    glm::vec3 across;
    ringBasis(gizmo, index, along, across);
    const f32 radius = gizmo.ringRadius();
    points.reserve(kGizmoRingSegments + 1);
    for (int i = 0; i <= kGizmoRingSegments; ++i) {
        const f32 t = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(kGizmoRingSegments);
        points.push_back(gizmo.position + (along * std::cos(t) + across * std::sin(t)) * radius);
    }
    return points;
}

f32 segmentDistance(const glm::vec2& point, const glm::vec2& a, const glm::vec2& b)
{
    const glm::vec2 along = b - a;
    const f32 length2 = glm::dot(along, along);
    const f32 t = length2 > 0.0f ? std::clamp(glm::dot(point - a, along) / length2, 0.0f, 1.0f) : 0.0f;
    return glm::length(point - (a + along * t));
}

/// How far the pointer at `pixel` passes from the outline of `handle` on
/// screen; a segment with an end behind the eye is left out.
f32 screenDistance(const Gizmo& gizmo, GizmoHandle handle, const glm::mat4& viewProj, const glm::vec2& pixel,
                   const glm::vec2& size)
{
    const std::vector<glm::vec3> outline = handleOutline(gizmo, handle);
    f32 best = INFINITY;
    std::optional<glm::vec2> last;
    for (const glm::vec3& point : outline) {
        const std::optional<glm::vec2> at = projectToPixel(viewProj, point, size);
        if (at && last) {
            best = std::min(best, segmentDistance(pixel, *last, *at));
        }
        last = at;
    }
    return best;
}

glm::vec4 handleColor(const Gizmo& gizmo, GizmoHandle handle, GizmoHandle hovered)
{
    const int index = gizmoAxisIndex(handle);
    const glm::vec3 base = index >= 0 ? kAxisColors[static_cast<size_t>(index)] : kCentreColor;
    if (!gizmo.usable(handle)) {
        return glm::vec4(base * kFaintShade, kFaintAlpha);
    }
    if (handle == hovered) {
        return glm::vec4(glm::mix(base, glm::vec3(1.0f), kHoverLift), 1.0f);
    }
    return glm::vec4(base * kRestShade, 1.0f);
}

} // namespace

std::string_view gizmoHandleName(GizmoHandle handle)
{
    switch (handle) {
    case GizmoHandle::None: return "none";
    case GizmoHandle::MoveX: return "move-x";
    case GizmoHandle::MoveY: return "move-y";
    case GizmoHandle::MoveZ: return "move-z";
    case GizmoHandle::RotateX: return "rotate-x";
    case GizmoHandle::RotateY: return "rotate-y";
    case GizmoHandle::RotateZ: return "rotate-z";
    case GizmoHandle::Centre: return "centre";
    }
    return "none";
}

std::optional<GizmoHandle> gizmoHandleOf(std::string_view name)
{
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const GizmoHandle handle :
         {GizmoHandle::None, GizmoHandle::MoveX, GizmoHandle::MoveY, GizmoHandle::MoveZ, GizmoHandle::RotateX,
          GizmoHandle::RotateY, GizmoHandle::RotateZ, GizmoHandle::Centre}) {
        if (gizmoHandleName(handle) == lower) {
            return handle;
        }
    }
    return std::nullopt;
}

int gizmoAxisIndex(GizmoHandle handle)
{
    switch (handle) {
    case GizmoHandle::MoveX:
    case GizmoHandle::RotateX: return 0;
    case GizmoHandle::MoveY:
    case GizmoHandle::RotateY: return 1;
    case GizmoHandle::MoveZ:
    case GizmoHandle::RotateZ: return 2;
    default: return -1;
    }
}

bool isMoveHandle(GizmoHandle handle)
{
    return handle == GizmoHandle::MoveX || handle == GizmoHandle::MoveY || handle == GizmoHandle::MoveZ;
}

GizmoHandle moveHandle(int axis)
{
    switch (axis) {
    case 0: return GizmoHandle::MoveX;
    case 1: return GizmoHandle::MoveY;
    case 2: return GizmoHandle::MoveZ;
    default: return GizmoHandle::None;
    }
}

GizmoHandle rotateHandle(int axis)
{
    switch (axis) {
    case 0: return GizmoHandle::RotateX;
    case 1: return GizmoHandle::RotateY;
    case 2: return GizmoHandle::RotateZ;
    default: return GizmoHandle::None;
    }
}

glm::vec3 Gizmo::axis(int index) const
{
    glm::vec3 unit(0.0f);
    unit[std::clamp(index, 0, 2)] = 1.0f;
    return orientation * unit;
}

bool Gizmo::usable(GizmoHandle handle) const
{
    if (handle == GizmoHandle::Centre) {
        return true;
    }
    const int index = gizmoAxisIndex(handle);
    if (index < 0) {
        return false;
    }
    const f32 along = glm::dot(view, axis(index));
    if (isMoveHandle(handle)) {
        // the sine of the angle between the arrow and the line of sight
        return std::sqrt(std::max(0.0f, 1.0f - along * along)) >= kGizmoEdgeOn;
    }
    return rings && (!uprightOnly || index == 1) && std::abs(along) >= kGizmoEdgeOn;
}

glm::vec3 gizmoAnchor(const glm::vec3& position, const geometry::Obb& box)
{
    const glm::vec3 centre(box.center.x, box.center.y, box.center.z);
    const glm::vec3 half(box.halfSize.x, box.halfSize.y, box.halfSize.z);
    glm::vec3 outside(0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 direction(box.axes[axis].x, box.axes[axis].y, box.axes[axis].z);
        outside[axis] = std::max(std::abs(glm::dot(position - centre, direction)) - half[axis], 0.0f);
    }
    return glm::length(outside) > kGizmoFarOutside ? centre : position;
}

std::optional<Gizmo> makeGizmo(const glm::vec3& position, const glm::quat& orientation, const glm::mat4& viewProj,
                               const glm::vec2& size)
{
    if (!(size.x > 0.0f) || !(size.y > 0.0f)) {
        return std::nullopt;
    }
    // in double, as the pixel ray: the far plane of a map view lies thousands
    // of units away
    const glm::dmat4 matrix(viewProj);
    const glm::dvec4 clip = matrix * glm::dvec4(glm::dvec3(position), 1.0);
    if (clip.w <= kTiny) {
        return std::nullopt;
    }
    const glm::dvec3 ndc = glm::dvec3(clip) / clip.w;
    const glm::dmat4 inverse = glm::inverse(matrix);
    // one pixel to the right and one up, at the depth of the position: what a
    // pixel measures there, and the plane of the screen for the square
    const glm::dvec3 at = unproject(inverse, ndc.x, ndc.y, ndc.z);
    const glm::dvec3 right = unproject(inverse, ndc.x + 2.0 / size.x, ndc.y, ndc.z) - at;
    const glm::dvec3 up = unproject(inverse, ndc.x, ndc.y + 2.0 / size.y, ndc.z) - at;
    const glm::dvec3 sight = unproject(inverse, ndc.x, ndc.y, 1.0) - unproject(inverse, ndc.x, ndc.y, -1.0);
    const double pixel = (glm::length(right) + glm::length(up)) * 0.5;
    if (!std::isfinite(pixel) || pixel <= 0.0 || glm::length(sight) <= kTiny) {
        return std::nullopt;
    }
    Gizmo gizmo;
    gizmo.position = position;
    gizmo.orientation = glm::normalize(orientation);
    gizmo.right = glm::vec3(right);
    gizmo.up = glm::vec3(up);
    gizmo.pixel = static_cast<f32>(pixel);
    gizmo.view = glm::vec3(glm::normalize(sight));
    return gizmo;
}

LineBatch gizmoLines(const Gizmo& gizmo, GizmoHandle hovered)
{
    LineBatch batch;
    batch.depthTest = false;
    // the handle under the pointer goes in three times, one pixel apart on
    // screen, which draws it bold in a batch of one pixel lines
    const auto add = [&batch, &gizmo](const glm::vec3& a, const glm::vec3& b, const glm::vec4& color, bool bold) {
        const glm::vec3 offsets[3] = {glm::vec3(0.0f), gizmo.right, gizmo.up};
        for (int i = 0; i < (bold ? 3 : 1); ++i) {
            batch.addLine(a + offsets[i], b + offsets[i], color);
        }
    };
    for (int index = 0; index < 3; ++index) {
        const GizmoHandle handle = moveHandle(index);
        const glm::vec4 color = handleColor(gizmo, handle, hovered);
        const bool bold = handle == hovered;
        const std::vector<glm::vec3> shaft = handleOutline(gizmo, handle);
        add(shaft[0], shaft[1], color, bold);
        // the head: a cone of lines from the tip to a circle round the shaft
        const glm::vec3 axis = gizmo.axis(index);
        const f32 head = kGizmoHeadPixels * gizmo.pixel;
        const glm::vec3 tip = shaft[1];
        const glm::vec3 base = tip - axis * head;
        glm::vec3 along;
        glm::vec3 across;
        ringBasis(gizmo, index, along, across);
        glm::vec3 previous = base + along * (head * kHeadRadius);
        for (int i = 1; i <= kHeadLines; ++i) {
            const f32 t = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(kHeadLines);
            const glm::vec3 rim = base + (along * std::cos(t) + across * std::sin(t)) * (head * kHeadRadius);
            add(tip, rim, color, bold);
            add(previous, rim, color, bold);
            previous = rim;
        }
    }
    if (gizmo.rings) {
        for (int index = 0; index < 3; ++index) {
            if (gizmo.uprightOnly && index != 1) {
                continue;
            }
            const GizmoHandle handle = rotateHandle(index);
            const glm::vec4 color = handleColor(gizmo, handle, hovered);
            const std::vector<glm::vec3> circle = handleOutline(gizmo, handle);
            for (size_t i = 1; i < circle.size(); ++i) {
                add(circle[i - 1], circle[i], color, handle == hovered);
            }
        }
    }
    const glm::vec4 color = handleColor(gizmo, GizmoHandle::Centre, hovered);
    const glm::vec3 r = gizmo.right * kGizmoCentrePixels;
    const glm::vec3 u = gizmo.up * kGizmoCentrePixels;
    const glm::vec3 corners[4] = {gizmo.position - r - u, gizmo.position + r - u, gizmo.position + r + u,
                                  gizmo.position - r + u};
    for (int i = 0; i < 4; ++i) {
        add(corners[i], corners[(i + 1) % 4], color, hovered == GizmoHandle::Centre);
    }
    return batch;
}

GizmoHandle pickGizmo(const Gizmo& gizmo, const glm::mat4& viewProj, const glm::vec2& pixel, const glm::vec2& size)
{
    const std::optional<glm::vec2> centre = projectToPixel(viewProj, gizmo.position, size);
    if (!centre) {
        return GizmoHandle::None;
    }
    // the square first: every arrow and ring starts or passes near it
    constexpr f32 kSquareReach = kGizmoCentrePixels + 1.0f;
    if (std::abs(pixel.x - centre->x) <= kSquareReach && std::abs(pixel.y - centre->y) <= kSquareReach) {
        return GizmoHandle::Centre;
    }
    GizmoHandle best = GizmoHandle::None;
    f32 nearest = kGizmoPickPixels;
    // arrows before rings, so an arrow wins where a ring crosses it
    for (const GizmoHandle handle : kAxisHandles) {
        if (!gizmo.usable(handle)) {
            continue;
        }
        const f32 distance = screenDistance(gizmo, handle, viewProj, pixel, size);
        if (distance < nearest || (best == GizmoHandle::None && distance <= nearest)) {
            nearest = distance;
            best = handle;
        }
    }
    return best;
}

std::optional<glm::vec2> gizmoHandlePixel(const Gizmo& gizmo, GizmoHandle handle, const glm::mat4& viewProj,
                                          const glm::vec2& size)
{
    if (!gizmo.usable(handle)) {
        return std::nullopt;
    }
    const std::optional<glm::vec2> centre = projectToPixel(viewProj, gizmo.position, size);
    if (!centre) {
        return std::nullopt;
    }
    if (handle == GizmoHandle::Centre) {
        return centre;
    }
    // the candidates in order of preference: along an arrow from near its tip
    // inwards, round a ring from the point that stands farthest out on screen
    std::vector<glm::vec2> candidates;
    const std::vector<glm::vec3> outline = handleOutline(gizmo, handle);
    if (isMoveHandle(handle)) {
        for (int i = 18; i >= 8; --i) {
            const f32 t = static_cast<f32>(i) / 20.0f;
            if (const std::optional<glm::vec2> at =
                    projectToPixel(viewProj, glm::mix(outline[0], outline[1], t), size)) {
                candidates.push_back(*at);
            }
        }
    } else {
        for (size_t i = 0; i + 1 < outline.size(); ++i) {
            if (const std::optional<glm::vec2> at = projectToPixel(viewProj, outline[i], size)) {
                candidates.push_back(*at);
            }
        }
        std::stable_sort(candidates.begin(), candidates.end(), [&centre](const glm::vec2& a, const glm::vec2& b) {
            return glm::length(a - *centre) > glm::length(b - *centre);
        });
    }
    for (const glm::vec2& candidate : candidates) {
        if (pickGizmo(gizmo, viewProj, candidate, size) == handle) {
            return candidate;
        }
    }
    return std::nullopt;
}

std::optional<AxisMove> beginAxisMove(const glm::vec3& position, const glm::vec3& axis, const Ray& ray)
{
    if (glm::length(axis) <= kTiny) {
        return std::nullopt;
    }
    AxisMove move;
    move.start = position;
    move.axis = glm::normalize(axis);
    // the plane that holds the axis and faces the eye best: its normal is the
    // line of sight with the part along the axis taken out
    const glm::vec3 normal = ray.direction - move.axis * glm::dot(ray.direction, move.axis);
    if (glm::length(normal) < kGizmoEdgeOn) {
        return std::nullopt;
    }
    move.normal = glm::normalize(normal);
    const std::optional<glm::vec3> grab = rayPlane(ray, position, move.normal);
    if (!grab) {
        return std::nullopt;
    }
    move.grab = *grab;
    return move;
}

std::optional<glm::vec3> axisMovePosition(const AxisMove& move, const Ray& ray, bool snap)
{
    const std::optional<glm::vec3> hit = rayPlane(ray, move.grab, move.normal);
    if (!hit) {
        return std::nullopt;
    }
    f32 travel = glm::dot(*hit - move.grab, move.axis);
    if (snap) {
        travel = std::round(travel);
    }
    return move.start + move.axis * travel;
}

std::optional<RingTurn> beginRingTurn(const glm::vec3& centre, const glm::vec3& axis, const Ray& ray)
{
    if (glm::length(axis) <= kTiny) {
        return std::nullopt;
    }
    RingTurn turn;
    turn.centre = centre;
    turn.axis = glm::normalize(axis);
    if (std::abs(glm::dot(ray.direction, turn.axis)) < kGizmoEdgeOn) {
        return std::nullopt;
    }
    const std::optional<glm::vec3> hit = rayPlane(ray, centre, turn.axis);
    if (!hit) {
        return std::nullopt;
    }
    glm::vec3 out = *hit - centre;
    out -= turn.axis * glm::dot(out, turn.axis);
    if (glm::length(out) < kNearCentre) {
        return std::nullopt;
    }
    turn.grab = glm::normalize(out);
    turn.grabPoint = *hit;
    return turn;
}

std::optional<f32> ringTurnAngle(const RingTurn& turn, const Ray& ray)
{
    const std::optional<glm::vec3> hit = rayPlane(ray, turn.centre, turn.axis);
    if (!hit) {
        return std::nullopt;
    }
    glm::vec3 out = *hit - turn.centre;
    out -= turn.axis * glm::dot(out, turn.axis);
    if (glm::length(out) < kNearCentre) {
        return std::nullopt;
    }
    out = glm::normalize(out);
    return std::atan2(glm::dot(turn.axis, glm::cross(turn.grab, out)), glm::dot(turn.grab, out));
}

f32 unwrapAngle(f32 previous, f32 angle)
{
    while (angle - previous > kPi) {
        angle -= 2.0f * kPi;
    }
    while (angle - previous < -kPi) {
        angle += 2.0f * kPi;
    }
    return angle;
}

f32 rotationSnapDegrees(bool ctrl, bool shift, bool structure)
{
    // a structure piece turns by whole quarter turns or not at all
    if (structure || shift) {
        return 90.0f;
    }
    return ctrl ? 15.0f : 0.0f;
}

f32 snapAngle(f32 radians, f32 stepDegrees)
{
    if (!(stepDegrees > 0.0f)) {
        return radians;
    }
    const f32 step = glm::radians(stepDegrees);
    return std::round(radians / step) * step;
}

glm::quat toGlmQuat(const Quat& rotation)
{
    const glm::quat q(rotation.w, rotation.x, rotation.y, rotation.z);
    const f32 length = glm::length(q);
    // instanceMatrix() takes a quaternion of no length for no turn at all
    return length > 0.0f ? q / length : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
}

Quat fromGlmQuat(const glm::quat& rotation)
{
    return Quat{rotation.x, rotation.y, rotation.z, rotation.w};
}

Quat turnedRotation(const Quat& stored, const glm::vec3& axis, f32 radians)
{
    if (glm::length(axis) <= kTiny) {
        return fromGlmQuat(toGlmQuat(stored));
    }
    // a column vector is turned by the stored rotation first and by the turn
    // about the world axis after it
    return fromGlmQuat(glm::normalize(glm::angleAxis(radians, glm::normalize(axis)) * toGlmQuat(stored)));
}

EulerAngles eulerAnglesOf(const Quat& rotation)
{
    // R = Ry(yaw) * Rx(pitch) * Rz(roll) in column form: row 1 column 2 is
    // -sin(pitch), row 0 and row 2 of column 2 carry the yaw, row 1 of
    // columns 0 and 1 the roll
    const glm::mat3 m = glm::mat3_cast(toGlmQuat(rotation));
    const auto at = [&m](int row, int column) { return m[column][row]; };
    const f32 sinPitch = std::clamp(-at(1, 2), -1.0f, 1.0f);
    EulerAngles angles;
    angles.pitch = glm::degrees(std::asin(sinPitch));
    if (std::abs(sinPitch) < kStraightUp) {
        angles.yaw = glm::degrees(std::atan2(at(0, 2), at(2, 2)));
        angles.roll = glm::degrees(std::atan2(at(1, 0), at(1, 1)));
    } else {
        // pitched straight up or down, yaw and roll turn about one line: the
        // whole of it is read as a yaw
        angles.yaw = glm::degrees(std::atan2(-at(2, 0), at(0, 0)));
        angles.roll = 0.0f;
    }
    // the sum with zero drops a negative zero
    angles.yaw += 0.0f;
    angles.pitch += 0.0f;
    angles.roll += 0.0f;
    return angles;
}

Quat rotationFromEuler(const EulerAngles& angles)
{
    const glm::quat yaw = glm::angleAxis(glm::radians(angles.yaw), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::quat pitch = glm::angleAxis(glm::radians(angles.pitch), glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::quat roll = glm::angleAxis(glm::radians(angles.roll), glm::vec3(0.0f, 0.0f, 1.0f));
    return fromGlmQuat(glm::normalize(yaw * pitch * roll));
}

std::string rotationValueText(const Quat& rotation)
{
    char text[128];
    std::snprintf(text, sizeof text, "%.9g,%.9g,%.9g,%.9g", static_cast<double>(rotation.x),
                  static_cast<double>(rotation.y), static_cast<double>(rotation.z), static_cast<double>(rotation.w));
    return text;
}

} // namespace th::render
