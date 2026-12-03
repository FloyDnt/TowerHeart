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

void Camera::setMode(Mode mode)
{
    if (mode == m_mode) {
        return;
    }
    const glm::vec3 eye = position();
    const glm::vec3 facing = forward();
    // both modes drive the same yaw/pitch pair through directionFrom() but
    // read it as opposite ways to face (see the mode comment on setMode), so
    // keeping the eye pointed the way it already was takes negating that
    // direction, not just carrying the angles across unchanged
    m_yaw += glm::pi<float>();
    m_pitch = -m_pitch;
    m_mode = mode;
    m_target = mode == Mode::Fly ? eye : eye + facing * m_distance;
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

float Camera::nearReach(float aspect) const
{
    const float wide = std::max(aspect, 0.01f);
    if (m_projection == Projection::Orthographic) {
        const float half = m_orthoHeight * 0.5f;
        return std::sqrt(m_near * m_near + half * half * (1.0f + wide * wide));
    }
    const float slope = std::tan(glm::radians(m_fovDegrees) * 0.5f);
    return m_near * std::sqrt(1.0f + slope * slope * (1.0f + wide * wide));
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

void Camera::setLookDirection(const glm::vec3& direction)
{
    const float length = glm::length(direction);
    const glm::vec3 d = length > 1e-6f ? direction / length : glm::vec3(0.0f, 0.0f, 1.0f);
    // the inverse of directionFrom(): pitch off the y component, yaw off the
    // horizontal ones, both taken from a unit vector so cos(pitch) >= 0 and
    // atan2's ratio needs no separate sign fix-up
    m_pitch = std::clamp(std::asin(std::clamp(d.y, -1.0f, 1.0f)), -kPitchLimit, kPitchLimit);
    m_yaw = std::atan2(d.x, d.z);
}

void Camera::frame(const glm::vec3& boundsMin, const glm::vec3& boundsMax)
{
    frameBounds(boundsMin, boundsMax);
}

void Camera::framePreset(Preset preset, const glm::vec3& boundsMin, const glm::vec3& boundsMax)
{
    setPresetAngles(preset);
    // the angles go first: frameBounds() reads them back for Fly's eye, so
    // they have to already be the direction it places the eye along
    frameBounds(boundsMin, boundsMax);
}

void Camera::turnToPreset(Preset preset, const glm::vec3& point)
{
    const float distance = std::max(glm::length(point - position()), 0.01f);
    setPresetAngles(preset);
    if (m_mode == Mode::Orbit) {
        m_target = point;
        m_distance = distance;
    } else {
        m_target = point - forward() * distance;
    }
}

void Camera::setPresetAngles(Preset preset)
{
    // the angles below are written for Orbit's forward = -direction: Front's
    // (0, 0) is the direction from the target to the camera, which is +Z, so
    // the camera stands on +Z looking back toward -Z, as the enum documents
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
    if (m_mode == Mode::Fly) {
        // Fly's forward is +direction instead, so the angles above would face
        // it the opposite way round for the same preset; negating the
        // direction (yaw + pi, -pitch) is the fix setMode() also relies on
        m_yaw += glm::pi<float>();
        m_pitch = -m_pitch;
    }
}

void Camera::frameBounds(const glm::vec3& boundsMin, const glm::vec3& boundsMax)
{
    const glm::vec3 centre = (boundsMin + boundsMax) * 0.5f;
    const float radius = std::max(glm::length(boundsMax - boundsMin) * 0.5f, 0.1f);
    const float distance = radius / std::sin(glm::radians(m_fovDegrees) * 0.5f) * 1.1f;
    if (m_mode == Mode::Orbit) {
        m_target = centre;
        m_distance = distance;
    } else {
        // Fly has no target/distance pair of its own - the eye is m_target
        // itself - so framing means placing the eye this same distance back
        // from the centre, along whichever way the camera is already facing
        m_target = centre - directionFrom(m_yaw, m_pitch) * distance;
    }
    // the same box seen without perspective: the frame is the diameter, with
    // the margin the perspective distance above also leaves
    m_orthoHeight = radius * 2.2f;
    m_near = std::max(distance * 0.001f, 0.01f);
    m_far = std::max(distance * 20.0f, 100.0f);
}

void Camera::setAngles(float yaw, float pitch)
{
    m_yaw = yaw;
    m_pitch = std::clamp(pitch, -kPitchLimit, kPitchLimit);
}

glm::vec3 flyStep(const FlyInput& input, float baseSpeed, float dtSeconds)
{
    glm::vec3 local(0.0f);
    if (input.forward) {
        local.z += 1.0f;
    }
    if (input.backward) {
        local.z -= 1.0f;
    }
    if (input.right) {
        local.x += 1.0f;
    }
    if (input.left) {
        local.x -= 1.0f;
    }
    if (input.up) {
        local.y += 1.0f;
    }
    if (input.down) {
        local.y -= 1.0f;
    }
    if (local == glm::vec3(0.0f)) {
        return local;
    }
    const float speed = baseSpeed * (input.boost ? kFlySpeedBoost : 1.0f);
    return glm::normalize(local) * speed * dtSeconds;
}

glm::vec2 flyLookTurn(const glm::vec2& dragPixels, float radiansPerPixel, FlyLookInvert invert)
{
    const float yawSign = invert.horizontal ? 1.0f : -1.0f;
    const float pitchSign = invert.vertical ? 1.0f : -1.0f;
    return {dragPixels.x * radiansPerPixel * yawSign, dragPixels.y * radiansPerPixel * pitchSign};
}

float flySpeedStep(float speed, int notches)
{
    const float scaled = speed * std::pow(kFlySpeedStepFactor, static_cast<float>(notches));
    return std::clamp(scaled, kFlySpeedMin, kFlySpeedMax);
}

FlyFence flyFence(const glm::vec3& boundsMin, const glm::vec3& boundsMax)
{
    const glm::vec3 centre = (boundsMin + boundsMax) * 0.5f;
    const glm::vec3 half = (boundsMax - boundsMin) * 0.5f;
    FlyFence fence;
    fence.min = glm::vec3(centre.x - half.x * 2.0f, boundsMin.y - kFlyVerticalMargin, centre.z - half.z * 2.0f);
    fence.max = glm::vec3(centre.x + half.x * 2.0f, boundsMax.y + kFlyVerticalMargin, centre.z + half.z * 2.0f);
    return fence;
}

glm::vec3 clampFlyStep(const glm::vec3& from, const glm::vec3& to, const glm::vec3& boundsMin,
                       const glm::vec3& boundsMax)
{
    const FlyFence fence = flyFence(boundsMin, boundsMax);
    // the fence stretched, axis by axis, to take in where the eye already is
    return glm::clamp(to, glm::min(fence.min, from), glm::max(fence.max, from));
}

glm::vec3 presetPivot(const std::optional<glm::vec3>& selection, const std::optional<glm::vec3>& hit,
                      const Camera& camera, const glm::vec3& fenceMiddle)
{
    if (selection) {
        return *selection;
    }
    if (hit) {
        return *hit;
    }
    const glm::vec3 eye = camera.position();
    return eye + camera.forward() * glm::length(fenceMiddle - eye);
}

} // namespace th::render
