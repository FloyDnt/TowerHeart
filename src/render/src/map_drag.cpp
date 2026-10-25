#include <th/map/placement.hpp>
#include <th/render/map_drag.hpp>

#include <cmath>

namespace th::render {
namespace {

/// Below this a direction counts as no direction at all.
constexpr f32 kTiny = 1e-6f;

/// Halvings that settle where a ray crosses the ground between two samples:
/// a quarter of a cell divided this often is far below the step of a height.
constexpr int kRefineSteps = 24;

bool insideGrid(const map::Terrain& terrain, const glm::vec3& point)
{
    return point.x >= 0.0f && point.z >= 0.0f && point.x <= static_cast<f32>(terrain.width - 1) &&
           point.z <= static_cast<f32>(terrain.height - 1);
}

/// How far a point of the ray lies above the ground; meaningful inside the grid.
f32 clearance(const map::Terrain& terrain, const Ray& ray, f32 t)
{
    const glm::vec3 point = ray.origin + ray.direction * t;
    return point.y - map::groundHeight(terrain, point.x, point.z);
}

glm::dvec3 unproject(const glm::dmat4& inverse, double x, double y, double depth)
{
    const glm::dvec4 point = inverse * glm::dvec4(x, y, depth, 1.0);
    return glm::dvec3(point) / point.w;
}

} // namespace

Ray pixelRay(const glm::mat4& viewProj, const glm::vec2& pixel, const glm::vec2& size)
{
    // in double: the far plane of a map view lies thousands of units away,
    // and a float inverse of that projection puts the ray a few hundredths of
    // a unit off where it meets the ground
    const double x = size.x > 0.0f ? static_cast<double>(pixel.x) / size.x * 2.0 - 1.0 : 0.0;
    const double y = size.y > 0.0f ? 1.0 - static_cast<double>(pixel.y) / size.y * 2.0 : 0.0;
    const glm::dmat4 inverse = glm::inverse(glm::dmat4(viewProj));
    // the two ends of the pixel's line through the clip volume
    const glm::dvec3 front = unproject(inverse, x, y, -1.0);
    const glm::dvec3 back = unproject(inverse, x, y, 1.0);
    Ray ray;
    ray.origin = glm::vec3(front);
    const glm::dvec3 along = back - front;
    const double length = glm::length(along);
    ray.direction = length > kTiny ? glm::vec3(along / length) : glm::vec3(0.0f, 0.0f, -1.0f);
    return ray;
}

std::optional<glm::vec2> projectToPixel(const glm::mat4& viewProj, const glm::vec3& point, const glm::vec2& size)
{
    const glm::dvec4 clip = glm::dmat4(viewProj) * glm::dvec4(glm::dvec3(point), 1.0);
    if (clip.w <= kTiny) {
        return std::nullopt;
    }
    const glm::dvec2 ndc = glm::dvec2(clip) / clip.w;
    return glm::vec2(static_cast<float>((ndc.x + 1.0) * 0.5 * size.x),
                     static_cast<float>((1.0 - ndc.y) * 0.5 * size.y));
}

std::optional<glm::vec3> rayTerrain(const map::Terrain& terrain, const Ray& ray, f32 reach)
{
    if (terrain.width < 2 || terrain.height < 2 ||
        terrain.cells.size() < static_cast<size_t>(terrain.width) * terrain.height) {
        return std::nullopt;
    }
    // walk the ray a quarter cell at a time; the ground is crossed between the
    // last sample above it and the first one below it
    bool above = false;
    f32 lastAbove = 0.0f;
    for (f32 t = 0.0f; t <= reach; t += kTerrainRayStep) {
        const glm::vec3 point = ray.origin + ray.direction * t;
        if (!insideGrid(terrain, point)) {
            above = false; // off the grid nothing is ground, and nothing is crossed
            continue;
        }
        const f32 height = clearance(terrain, ray, t);
        if (height >= 0.0f) {
            above = true;
            lastAbove = t;
            continue;
        }
        if (!above) {
            continue; // started under the ground (or came in under it from the edge)
        }
        f32 lo = lastAbove;
        f32 hi = t;
        for (int i = 0; i < kRefineSteps; ++i) {
            const f32 mid = (lo + hi) * 0.5f;
            if (clearance(terrain, ray, mid) >= 0.0f) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        const glm::vec3 hit = ray.origin + ray.direction * ((lo + hi) * 0.5f);
        return glm::vec3(hit.x, map::groundHeight(terrain, hit.x, hit.z), hit.z);
    }
    return std::nullopt;
}

std::optional<glm::vec3> rayPlane(const Ray& ray, const glm::vec3& point, const glm::vec3& normal, f32 reach)
{
    const f32 facing = glm::dot(ray.direction, normal);
    if (std::abs(facing) < kTiny) {
        return std::nullopt;
    }
    const f32 t = glm::dot(point - ray.origin, normal) / facing;
    if (t < 0.0f || t > reach) {
        return std::nullopt;
    }
    return ray.origin + ray.direction * t;
}

bool standsOnTerrain(const map::Terrain& terrain, const glm::vec3& position)
{
    if (terrain.width < 2 || terrain.height < 2 || !insideGrid(terrain, position)) {
        return false;
    }
    return std::abs(position.y - map::groundHeight(terrain, position.x, position.z)) <= kOnGroundTolerance;
}

std::optional<EntityDrag> beginEntityDrag(const map::Terrain& terrain, const glm::vec3& position, const Ray& ray,
                                          const glm::vec3& viewForward, bool vertical)
{
    EntityDrag drag;
    drag.start = position;
    std::optional<glm::vec3> grab;
    if (vertical) {
        // the upright plane through the entity that faces the eye best: its
        // normal is the view direction laid flat
        glm::vec3 flat(viewForward.x, 0.0f, viewForward.z);
        if (glm::length(flat) < kTiny) {
            flat = glm::vec3(0.0f, 0.0f, 1.0f); // straight down: any upright plane is edge on
        }
        drag.ground = DragGround::Vertical;
        drag.normal = glm::normalize(flat);
        grab = rayPlane(ray, position, drag.normal);
    } else if (standsOnTerrain(terrain, position)) {
        drag.ground = DragGround::Terrain;
        grab = rayTerrain(terrain, ray);
    } else {
        drag.ground = DragGround::Plane;
        grab = rayPlane(ray, position, glm::vec3(0.0f, 1.0f, 0.0f));
    }
    if (!grab) {
        return std::nullopt;
    }
    drag.grab = *grab;
    return drag;
}

std::optional<glm::vec3> dragPosition(const map::Terrain& terrain, const EntityDrag& drag, const Ray& ray, bool snap)
{
    std::optional<glm::vec3> hit;
    switch (drag.ground) {
    case DragGround::Terrain: hit = rayTerrain(terrain, ray); break;
    case DragGround::Plane: hit = rayPlane(ray, drag.grab, glm::vec3(0.0f, 1.0f, 0.0f)); break;
    case DragGround::Vertical: hit = rayPlane(ray, drag.grab, drag.normal); break;
    }
    if (!hit) {
        return std::nullopt;
    }
    glm::vec3 move = *hit - drag.grab;
    if (snap) {
        move = glm::vec3(std::round(move.x), std::round(move.y), std::round(move.z));
    }
    glm::vec3 position = drag.start;
    if (drag.ground == DragGround::Vertical) {
        position.y += move.y;
        return position;
    }
    position.x += move.x;
    position.z += move.z;
    if (drag.ground == DragGround::Terrain) {
        position.y = map::groundHeight(terrain, position.x, position.z);
    }
    return position;
}

glm::vec3 nudgedPosition(const map::Terrain& terrain, const glm::vec3& position, const glm::vec3& delta)
{
    glm::vec3 moved = position + delta;
    if (delta.y == 0.0f && standsOnTerrain(terrain, position)) {
        moved.y = map::groundHeight(terrain, moved.x, moved.z);
    }
    return moved;
}

glm::vec3 nudgeAxis(NudgeKey key, const glm::vec3& viewForward)
{
    glm::vec3 ahead(0.0f, 0.0f, -1.0f);
    if (std::abs(viewForward.x) >= std::abs(viewForward.z)) {
        if (std::abs(viewForward.x) > kTiny) {
            ahead = glm::vec3(viewForward.x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f);
        }
    } else {
        ahead = glm::vec3(0.0f, 0.0f, viewForward.z > 0.0f ? 1.0f : -1.0f);
    }
    // the right hand of a viewer looking along `ahead` with +y up
    const glm::vec3 right = glm::cross(ahead, glm::vec3(0.0f, 1.0f, 0.0f));
    switch (key) {
    case NudgeKey::Up: return ahead;
    case NudgeKey::Down: return -ahead;
    case NudgeKey::Right: return right;
    case NudgeKey::Left: return -right;
    }
    return ahead;
}

} // namespace th::render
