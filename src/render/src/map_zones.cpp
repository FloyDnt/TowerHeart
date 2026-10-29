#include <th/render/map_filter.hpp>
#include <th/render/map_zones.hpp>

#include <cmath>

namespace th::render {

namespace {

constexpr glm::vec4 kZoneColor{0.35f, 0.85f, 0.95f, 1.0f};
constexpr f32 kInnerRingShade = 0.55f; // alpha of the inner ring against the outer one

glm::vec3 toGlm(const Vec3& v)
{
    return glm::vec3(v.x, v.y, v.z);
}

void addLine(LineBatch& batch, const glm::vec3& from, const glm::vec3& to, const glm::vec4& color)
{
    batch.points.push_back(from);
    batch.points.push_back(to);
    batch.colors.push_back(color);
    batch.colors.push_back(color);
}

bool shown(const MapZone& entry, const MapFilter& filter)
{
    return filter.zones && filter.showsGroup(entry.zone.group) && filter.showsEntity(entry.zone.entityId);
}

} // namespace

glm::vec4 zoneColor()
{
    return kZoneColor;
}

void addZoneRing(LineBatch& batch, const glm::vec3& centre, f32 radius, const glm::vec4& color)
{
    if (radius <= 0.0f) {
        return;
    }
    constexpr f32 kTwoPi = 2.0f * 3.14159265358979323846f;
    glm::vec3 previous = centre + glm::vec3(radius, 0.0f, 0.0f);
    for (u32 i = 1; i <= kZoneSegments; ++i) {
        const f32 angle = kTwoPi * static_cast<f32>(i) / static_cast<f32>(kZoneSegments);
        const glm::vec3 next = centre + glm::vec3(radius * std::cos(angle), 0.0f, radius * std::sin(angle));
        addLine(batch, previous, next, color);
        previous = next;
    }
}

void addZone(LineBatch& batch, const map::EnvironmentZone& zone, const glm::vec4& color)
{
    const glm::vec3 centre = toGlm(zone.position) + glm::vec3(0.0f, kZoneLift, 0.0f);
    addLine(batch, centre - glm::vec3(kZoneCross, 0.0f, 0.0f), centre + glm::vec3(kZoneCross, 0.0f, 0.0f), color);
    addLine(batch, centre - glm::vec3(0.0f, 0.0f, kZoneCross), centre + glm::vec3(0.0f, 0.0f, kZoneCross), color);
    addZoneRing(batch, centre, zone.rangeEnd, color);
    if (zone.rangeStart > 0.0f && zone.rangeStart != zone.rangeEnd) {
        addZoneRing(batch, centre, zone.rangeStart, glm::vec4(glm::vec3(color), color.a * kInnerRingShade));
    }
}

LineBatch zoneLines(const std::vector<MapZone>& zones, const MapFilter& filter)
{
    LineBatch batch;
    for (const MapZone& entry : zones) {
        if (shown(entry, filter)) {
            addZone(batch, entry.zone, kZoneColor);
        }
    }
    return batch;
}

size_t shownZones(const std::vector<MapZone>& zones, const MapFilter& filter)
{
    size_t count = 0;
    for (const MapZone& entry : zones) {
        count += shown(entry, filter) ? 1 : 0;
    }
    return count;
}

LineBatch selectionZone(const std::vector<MapZone>& zones, u32 entityId, const glm::vec4& color)
{
    LineBatch batch;
    batch.depthTest = false;
    if (const MapZone* entry = findZone(zones, entityId)) {
        addZone(batch, entry->zone, color);
    }
    return batch;
}

const MapZone* findZone(const std::vector<MapZone>& zones, u32 entityId)
{
    for (const MapZone& entry : zones) {
        if (entry.zone.entityId == entityId) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace th::render
