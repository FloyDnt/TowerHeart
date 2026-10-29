#include <th/render/map_calls.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_links.hpp>

#include <algorithm>

namespace th::render {

namespace {

constexpr glm::vec4 kTeleportColor{0.80f, 0.45f, 1.00f, 1.0f};
constexpr glm::vec4 kMoveColor{0.45f, 0.95f, 0.45f, 1.0f};
constexpr glm::vec4 kSpawnCallColor{1.00f, 0.45f, 0.85f, 1.0f};
constexpr glm::vec4 kWaypointColor{0.85f, 1.00f, 0.55f, 1.0f};
constexpr glm::vec4 kOtherColor{0.70f, 0.70f, 0.70f, 1.0f};

glm::vec3 toGlm(const Vec3& v)
{
    return glm::vec3(v.x, v.y, v.z);
}

bool shown(const map::ScriptArrow& arrow, const MapFilter& filter)
{
    return filter.calls && filter.showsGroup(arrow.group) && filter.showsEntity(arrow.fromId) &&
           filter.showsEntity(arrow.toId);
}

} // namespace

glm::vec4 callColor(map::CallFamily family)
{
    switch (family) {
    case map::CallFamily::Teleport: return kTeleportColor;
    case map::CallFamily::Move: return kMoveColor;
    case map::CallFamily::Spawn: return kSpawnCallColor;
    case map::CallFamily::Waypoint: return kWaypointColor;
    case map::CallFamily::Other: break;
    }
    return kOtherColor;
}

void addCallArrow(LineBatch& batch, const glm::vec3& from, const glm::vec3& to, const glm::vec4& color)
{
    const glm::vec3 lift(0.0f, kLinkLift, 0.0f);
    const glm::vec3 a = from + lift;
    const glm::vec3 b = to + lift;
    const glm::vec3 shaft = b - a;
    const float length = glm::length(shaft);
    if (length < 1e-4f) {
        return;
    }
    const glm::vec3 back = -shaft / length;
    // the head spreads sideways in the horizontal plane; a shaft standing
    // upright has no sideways of its own and takes the x axis
    glm::vec3 side = glm::cross(back, glm::vec3(0.0f, 1.0f, 0.0f));
    side = glm::dot(side, side) < 1e-6f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(side);
    const float head = std::min(kCallHeadLength, length / 3.0f);
    const auto line = [&batch, &color](const glm::vec3& p, const glm::vec3& q) {
        batch.points.push_back(p);
        batch.points.push_back(q);
        batch.colors.push_back(color);
        batch.colors.push_back(color);
    };
    line(a, b);
    line(b, b + (back + side * kCallHeadSpread) * head);
    line(b, b + (back - side * kCallHeadSpread) * head);
}

LineBatch callLines(const map::MapScriptCalls& calls, const MapFilter& filter)
{
    LineBatch batch;
    for (const map::ScriptArrow& arrow : calls.arrows) {
        if (shown(arrow, filter)) {
            addCallArrow(batch, toGlm(arrow.from), toGlm(arrow.to), callColor(arrow.family));
        }
    }
    return batch;
}

size_t shownCalls(const map::MapScriptCalls& calls, const MapFilter& filter)
{
    return static_cast<size_t>(
        std::count_if(calls.arrows.begin(), calls.arrows.end(),
                      [&filter](const map::ScriptArrow& arrow) { return shown(arrow, filter); }));
}

LineBatch selectionCalls(const map::MapScriptCalls& calls, const map::Entity& selected, const glm::vec4& color)
{
    LineBatch batch;
    // the arrows have to be readable through whatever the entity stands among
    batch.depthTest = false;
    for (const map::ScriptArrow& arrow : calls.arrows) {
        if (arrow.fromId == selected.id || arrow.toId == selected.id) {
            addCallArrow(batch, toGlm(arrow.from), toGlm(arrow.to), color);
        }
    }
    return batch;
}

} // namespace th::render
