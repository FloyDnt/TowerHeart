#include <th/render/map_drag.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_select.hpp>

#include <algorithm>
#include <cmath>

namespace th::render {

std::vector<u32> entitiesInBox(std::span<const BoxCandidate> candidates, const glm::mat4& viewProj,
                               const glm::vec2& size, const glm::vec2& a, const glm::vec2& b)
{
    const glm::vec2 low = glm::min(a, b);
    const glm::vec2 high = glm::max(a, b);
    std::vector<u32> out;
    for (const BoxCandidate& candidate : candidates) {
        const std::optional<glm::vec2> pixel = projectToPixel(viewProj, candidate.position, size);
        if (!pixel) {
            continue;
        }
        if (pixel->x >= low.x && pixel->x <= high.x && pixel->y >= low.y && pixel->y <= high.y) {
            out.push_back(candidate.entityId);
        }
    }
    return out;
}

glm::vec3 groupMovedPosition(const map::Terrain& terrain, const glm::vec3& position, const glm::vec3& delta,
                             bool sideways)
{
    if (sideways) {
        return nudgedPosition(terrain, position, glm::vec3(delta.x, 0.0f, delta.z));
    }
    return position + delta;
}

std::vector<EntityMove> changingMoves(std::span<const EntityMove> moves)
{
    std::vector<EntityMove> out;
    for (const EntityMove& move : moves) {
        if (move.to != move.from) {
            out.push_back(move);
        }
    }
    return out;
}

TurnedPlace turnedAbout(const glm::vec3& pivot, const glm::vec3& axis, f32 radians, const glm::vec3& position,
                        const Quat& rotation)
{
    TurnedPlace out;
    out.rotation = turnedRotation(rotation, axis, radians);
    const double length = std::sqrt(static_cast<double>(axis.x) * axis.x + static_cast<double>(axis.y) * axis.y +
                                    static_cast<double>(axis.z) * axis.z);
    if (!(length > 1e-9)) {
        out.position = position;
        return out;
    }
    const double kx = axis.x / length;
    const double ky = axis.y / length;
    const double kz = axis.z / length;
    // a whole number of quarter turns lands exactly, so a structure piece
    // turned four times stands where it stood
    constexpr double kQuarter = 1.57079632679489661923;
    const double quarters = static_cast<double>(radians) / kQuarter;
    double c = std::cos(static_cast<double>(radians));
    double s = std::sin(static_cast<double>(radians));
    if (std::abs(quarters - std::round(quarters)) < 1e-6) {
        static constexpr double kCos[4] = {1.0, 0.0, -1.0, 0.0};
        static constexpr double kSin[4] = {0.0, 1.0, 0.0, -1.0};
        const long step = ((std::lround(quarters) % 4) + 4) % 4;
        c = kCos[step];
        s = kSin[step];
    }
    // Rodrigues: v' = v c + (k x v) s + k (k . v) (1 - c)
    const double vx = static_cast<double>(position.x) - pivot.x;
    const double vy = static_cast<double>(position.y) - pivot.y;
    const double vz = static_cast<double>(position.z) - pivot.z;
    const double dot = kx * vx + ky * vy + kz * vz;
    const double cx = ky * vz - kz * vy;
    const double cy = kz * vx - kx * vz;
    const double cz = kx * vy - ky * vx;
    out.position = glm::vec3(static_cast<f32>(pivot.x + vx * c + cx * s + kx * dot * (1.0 - c)),
                             static_cast<f32>(pivot.y + vy * c + cy * s + ky * dot * (1.0 - c)),
                             static_cast<f32>(pivot.z + vz * c + cz * s + kz * dot * (1.0 - c)));
    return out;
}

} // namespace th::render
