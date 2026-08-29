#include <th/render/camera.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace th::render {

namespace {

constexpr float kPitchLimit = 1.55f; // just short of straight up / down

glm::vec3 directionFrom(float yaw, float pitch)
{
    return glm::normalize(glm::vec3(std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw)));
}

} // namespace

glm::vec3 Camera::forward() const
{
    // orbit: the camera looks at the target from direction (yaw, pitch); fly: it looks along it
    const glm::vec3 d = directionFrom(m_yaw, m_pitch);
    return m_mode == Mode::Orbit ? -d : d;
}

glm::vec3 Camera::position() const
{
    if (m_mode == Mode::Orbit) {
        return m_target + directionFrom(m_yaw, m_pitch) * m_distance;
    }
    return m_target;
}

glm::mat4 Camera::view() const
{
    const glm::vec3 eye = position();
    return glm::lookAt(eye, eye + forward(), glm::vec3(0.0f, 1.0f, 0.0f));
}

glm::mat4 Camera::projection(float aspect) const
{
    const float safeAspect = std::max(aspect, 0.01f);
    if (m_projection == Projection::Orthographic) {
        const float half = m_orthoHeight * 0.5f;
        return glm::ortho(-half * safeAspect, half * safeAspect, -half, half, m_near, m_far);
    }
    return glm::perspective(glm::radians(m_fovDegrees), safeAspect, m_near, m_far);
}

void Camera::setOrthoHeight(float height)
{
    m_orthoHeight = std::max(height, 0.01f);
}

void Camera::setDistance(float distance)
{
    m_distance = std::max(distance, 0.01f);
}

void Camera::orbit(float yawDelta, float pitchDelta)
{
    m_yaw += yawDelta;
    m_pitch = std::clamp(m_pitch + pitchDelta, -kPitchLimit, kPitchLimit);
}

void Camera::pan(float dx, float dy)
{
    const glm::vec3 f = forward();
    const glm::vec3 right = glm::normalize(glm::cross(f, glm::vec3(0.0f, 1.0f, 0.0f)));
    const glm::vec3 up = glm::normalize(glm::cross(right, f));
    const float scale = m_mode == Mode::Orbit ? m_distance : 1.0f;
    m_target += (-right * dx + up * dy) * scale;
}

void Camera::dolly(float factor)
{
    if (m_mode == Mode::Orbit) {
        setDistance(m_distance * factor);
    } else {
        m_target += forward() * (1.0f - factor) * 10.0f;
    }
}

void Camera::setPosition(const glm::vec3& position)
{
    m_target = position;
}

void Camera::move(const glm::vec3& localDelta)
{
    const glm::vec3 f = forward();
    const glm::vec3 right = glm::normalize(glm::cross(f, glm::vec3(0.0f, 1.0f, 0.0f)));
    m_target += right * localDelta.x + glm::vec3(0.0f, localDelta.y, 0.0f) + f * localDelta.z;
}

void Camera::frame(const glm::vec3& boundsMin, const glm::vec3& boundsMax)
{
    frameBounds(boundsMin, boundsMax);
}

void Camera::framePreset(Preset preset, const glm::vec3& boundsMin, const glm::vec3& boundsMax)
{
    frameBounds(boundsMin, boundsMax);
    switch (preset) {
    case Preset::Front: setAngles(0.0f, 0.0f); break;
    case Preset::Side: setAngles(glm::half_pi<float>(), 0.0f); break;
    case Preset::Top:
        // setAngles clamps to kPitchLimit, the same guard orbit dragging
        // stops at just short of straight down: at an exact 90 degrees
        // forward runs parallel to the up vector view() hands glm::lookAt.
        setAngles(0.0f, kPitchLimit + 1.0f);
        break;
    }
}

void Camera::frameBounds(const glm::vec3& boundsMin, const glm::vec3& boundsMax)
{
    const glm::vec3 centre = (boundsMin + boundsMax) * 0.5f;
    const float radius = std::max(glm::length(boundsMax - boundsMin) * 0.5f, 0.1f);
    m_mode = Mode::Orbit;
    m_target = centre;
    m_distance = radius / std::sin(glm::radians(m_fovDegrees) * 0.5f) * 1.1f;
    // the same box seen without perspective: the frame is the diameter, with
    // the margin the perspective distance above also leaves
    m_orthoHeight = radius * 2.2f;
    m_near = std::max(m_distance * 0.001f, 0.01f);
    m_far = std::max(m_distance * 20.0f, 100.0f);
}

void Camera::setAngles(float yaw, float pitch)
{
    m_yaw = yaw;
    m_pitch = std::clamp(pitch, -kPitchLimit, kPitchLimit);
}

} // namespace th::render
