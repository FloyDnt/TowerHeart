#pragma once

#include <glm/glm.hpp>

#include <optional>

namespace th::render {

/// Orbit camera (model viewer) that can also fly (map viewer). Distances are
/// in game units; the game world is Y up.
class Camera
{
public:
    enum class Mode
    {
        Orbit,
        Fly
    };

    /// Shape of the frustum. Orthographic is what a plan view of a map wants:
    /// no perspective to read the relief against, and every cell of the height
    /// grid the same size on screen.
    enum class Projection
    {
        Perspective,
        Orthographic
    };

    /// Axis-aligned framing directions, the numpad convention DCC tools use.
    enum class Preset
    {
        Front, // camera on +Z, looking toward -Z
        Side,  // camera on +X, looking toward -X
        Top    // camera above, looking down
    };

    [[nodiscard]] glm::mat4 view() const;
    [[nodiscard]] glm::mat4 projection(float aspect) const;
    [[nodiscard]] glm::vec3 position() const;
    [[nodiscard]] glm::vec3 forward() const;

    /// Switches Orbit and Fly. Orbit's eye is target + direction * distance,
    /// looking back at the target (forward = -direction); Fly's eye is the
    /// target itself, looking along the direction (forward = +direction) - the
    /// same yaw/pitch read as opposite ways to face. So a switch flips them
    /// (yaw + pi, -pitch negates the direction) and moves the target to keep
    /// both the eye and the way it is looking unchanged, rather than snapping
    /// the view to whatever the angles used to mean in the other mode.
    void setMode(Mode mode);
    [[nodiscard]] Mode mode() const { return m_mode; }

    // orbit
    void setTarget(const glm::vec3& target) { m_target = target; }
    [[nodiscard]] const glm::vec3& target() const { return m_target; }
    void setDistance(float distance);
    [[nodiscard]] float distance() const { return m_distance; }
    void orbit(float yawDelta, float pitchDelta);
    void pan(float dx, float dy);
    void dolly(float factor);

    // fly
    void setPosition(const glm::vec3& position);
    void look(float yawDelta, float pitchDelta) { orbit(yawDelta, pitchDelta); }
    void move(const glm::vec3& localDelta);
    /// Points forward() at `direction` (normalised internally): yaw and pitch
    /// alone, no roll, since view() always hands glm::lookAt the world up. Used
    /// to start a map in the direction its file camera looked.
    void setLookDirection(const glm::vec3& direction);

    /// Frames a bounding box without touching the mode: in Orbit, target goes
    /// to the centre and distance to the radius, as always; in Fly, the eye is
    /// placed back from the centre along the current look direction instead,
    /// since the fly "target" is the eye itself and cannot sit inside the box.
    void frame(const glm::vec3& boundsMin, const glm::vec3& boundsMax);

    /// Frames a bounding box the way frame() does and points the camera along
    /// one of the three axis presets instead of keeping the current look
    /// direction. Top's pitch stops short of straight down (the same clamp
    /// orbit dragging respects) so view()'s up vector never runs parallel to
    /// the look direction.
    void framePreset(Preset preset, const glm::vec3& boundsMin, const glm::vec3& boundsMax);

    /// Turns the view along one of the three presets about `point`, keeping
    /// the distance from the eye to it: the eye goes in front of the point,
    /// beside it or above it and looks at it, so the point stays in the middle
    /// of the view. What a preset does on a map, where a frame of the whole
    /// grid would leave a view much like the one before; the clip planes stay.
    void turnToPreset(Preset preset, const glm::vec3& point);

    void setProjectionMode(Projection projection) { m_projection = projection; }
    /// World units the frame covers vertically in the orthographic mode;
    /// frame() and framePreset() set it from the box they are given.
    void setOrthoHeight(float height);

    void setFov(float degrees) { m_fovDegrees = degrees; }
    /// The distance from the eye to the farthest corner of the near plane seen
    /// at `aspect`: a face nearer the eye than this can cut the near plane.
    [[nodiscard]] float nearReach(float aspect) const;
    void setClip(float near, float far)
    {
        m_near = near;
        m_far = far;
    }

    [[nodiscard]] float yaw() const { return m_yaw; }
    [[nodiscard]] float pitch() const { return m_pitch; }
    void setAngles(float yaw, float pitch);

private:
    /// The angles of a preset in the current mode.
    void setPresetAngles(Preset preset);
    /// Target, distance and clip planes shared by frame() and framePreset();
    /// the angles are the only thing that tells the two apart.
    void frameBounds(const glm::vec3& boundsMin, const glm::vec3& boundsMax);

    Mode m_mode = Mode::Orbit;
    Projection m_projection = Projection::Perspective;
    glm::vec3 m_target{0.0f, 1.0f, 0.0f};
    float m_distance = 5.0f;
    float m_orthoHeight = 10.0f;
    float m_yaw = 0.6f;    // radians around Y
    float m_pitch = 0.35f; // radians above the horizon
    float m_fovDegrees = 50.0f;
    float m_near = 0.05f;
    float m_far = 4000.0f;
};

/// Held movement keys of Fly mode, sampled once a frame by the viewport rather
/// than taken from key auto-repeat: WASD in the view plane, Q/E along world
/// up and down, and the Shift boost.
struct FlyInput
{
    bool forward = false;
    bool backward = false;
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
    bool boost = false;
};

/// Shift's multiplier on the base fly speed.
inline constexpr float kFlySpeedBoost = 4.0f;

/// Movement of one fly step, in the local space Camera::move() expects (x =
/// right, y = world up, z = forward): the held keys of `input` combine into
/// one direction, normalised so a diagonal press (e.g. W+D) does not outrun a
/// straight one, then scaled by `baseSpeed` (boosted by kFlySpeedBoost while
/// input.boost is held) and `dtSeconds`. Zero while nothing is held.
[[nodiscard]] glm::vec3 flyStep(const FlyInput& input, float baseSpeed, float dtSeconds);

/// The two settings that turn the look of Fly mode the other way, each on
/// its own axis; both off is the look that follows the hand.
struct FlyLookInvert
{
    bool horizontal = false;
    bool vertical = false;
};

/// Radians of turn per pixel of a look drag.
inline constexpr float kFlyLookRadiansPerPixel = 0.008f;

/// The yaw (x) and pitch (y) Camera::look() takes for a drag of `dragPixels`
/// with the right button in Fly mode (x to the right, y downwards, as the
/// window counts pixels), at `radiansPerPixel`. With `invert` off, a drag to
/// the right turns forward() toward the right of the view and a drag up turns
/// it up: Fly's yaw grows from +Z toward +X, which the view shows to the left,
/// so the yaw goes against the drag, while the pitch grows upwards, against
/// the window's y.
[[nodiscard]] glm::vec2 flyLookTurn(const glm::vec2& dragPixels, float radiansPerPixel, FlyLookInvert invert);

/// One wheel notch of the base fly speed: a geometric ladder (each notch is
/// kFlySpeedStepFactor of the last) so a handful of clicks covers everything
/// from creeping along a wall to dashing across the map, clamped so the wheel
/// cannot zero the speed out or send it past a usable range.
inline constexpr float kFlySpeedStepFactor = 1.25f;
inline constexpr float kFlySpeedMin = 0.5f;
inline constexpr float kFlySpeedMax = 1000.0f;
[[nodiscard]] float flySpeedStep(float speed, int notches);

/// Margin flyFence() adds above and below the map box; only the
/// ceiling is asked for, but a symmetric floor is the same "cannot fly off to
/// infinity" guarantee applied the other way, and it costs no extra state.
inline constexpr float kFlyVerticalMargin = 100.0f;

/// The fence of a flight round the box of what a map places: the horizontal
/// (x, z) span widened 2x from its centre, the vertical span widened by
/// kFlyVerticalMargin both ways. Frame scene (F) always finds the way back, so
/// the fence only stops flying off from becoming flying off forever.
struct FlyFence
{
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

[[nodiscard]] FlyFence flyFence(const glm::vec3& boundsMin, const glm::vec3& boundsMax);

/// Where a fly step from `from` to `to` leaves the eye, fenced by flyFence()
/// of the box: a step inside the fence goes where it says and one out of it
/// stops at its edge. An eye outside already (a framing places the eye where
/// its distance says, fence or not) may stay or come inwards, axis by axis: a
/// step neither carries it further out nor pulls it to the fence.
[[nodiscard]] glm::vec3 clampFlyStep(const glm::vec3& from, const glm::vec3& to, const glm::vec3& boundsMin,
                                     const glm::vec3& boundsMax);

/// The point a preset turns the view of a map about (Camera::turnToPreset()):
/// the middle of the selection when there is one, else where the middle ray
/// of the view meets the scene, else the point ahead of the eye of `camera`
/// at its distance to the middle of the fence.
[[nodiscard]] glm::vec3 presetPivot(const std::optional<glm::vec3>& selection, const std::optional<glm::vec3>& hit,
                                    const Camera& camera, const glm::vec3& fenceMiddle);

} // namespace th::render
