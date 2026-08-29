#pragma once

#include <glm/glm.hpp>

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

    void setMode(Mode mode) { m_mode = mode; }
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

    /// Frames a bounding box: target at the centre, distance from the radius.
    void frame(const glm::vec3& boundsMin, const glm::vec3& boundsMax);

    /// Frames a bounding box the way frame() does and points the camera along
    /// one of the three axis presets instead of keeping the current orbit
    /// angles. Top's pitch stops short of straight down (the same clamp orbit
    /// dragging respects) so view()'s up vector never runs parallel to the
    /// look direction.
    void framePreset(Preset preset, const glm::vec3& boundsMin, const glm::vec3& boundsMax);

    void setProjectionMode(Projection projection) { m_projection = projection; }
    [[nodiscard]] Projection projectionMode() const { return m_projection; }
    /// World units the frame covers vertically in the orthographic mode;
    /// frame() and framePreset() set it from the box they are given.
    void setOrthoHeight(float height);
    [[nodiscard]] float orthoHeight() const { return m_orthoHeight; }

    void setFov(float degrees) { m_fovDegrees = degrees; }
    void setClip(float near, float far)
    {
        m_near = near;
        m_far = far;
    }
    [[nodiscard]] float nearPlane() const { return m_near; }
    [[nodiscard]] float farPlane() const { return m_far; }

    [[nodiscard]] float yaw() const { return m_yaw; }
    [[nodiscard]] float pitch() const { return m_pitch; }
    void setAngles(float yaw, float pitch);

private:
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

} // namespace th::render
