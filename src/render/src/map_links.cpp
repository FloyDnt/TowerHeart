#include <th/render/map_filter.hpp>
#include <th/render/map_links.hpp>

#include <unordered_map>

namespace th::render {

namespace {

/// The two kinds take hues the markers leave free: a spawner link is orange
/// red, a waypoint chain sky blue.
constexpr glm::vec4 kSpawnerLinkColor{1.0f, 0.45f, 0.30f, 1.0f};
constexpr glm::vec4 kReferenceLinkColor{0.55f, 0.80f, 1.0f, 1.0f};

/// Where an entity of the map stands, by id.
struct Place
{
    u32 group = 0;
    u32 entity = 0;
    bool placed = false;
    glm::vec3 position{0.0f};
};

glm::vec3 toGlm(const Vec3& v)
{
    return glm::vec3(v.x, v.y, v.z);
}

void addLine(LineBatch& batch, const glm::vec3& from, const glm::vec3& to, const glm::vec4& color)
{
    const glm::vec3 lift(0.0f, kLinkLift, 0.0f);
    batch.points.push_back(from + lift);
    batch.points.push_back(to + lift);
    batch.colors.push_back(color);
    batch.colors.push_back(color);
}

bool shown(const MapLink& link, const MapFilter& filter)
{
    return filter.links && filter.showsGroup(link.group) && filter.showsEntity(link.fromId) &&
           filter.showsEntity(link.toId);
}

} // namespace

glm::vec4 spawnerLinkColor()
{
    return kSpawnerLinkColor;
}

glm::vec4 referenceLinkColor()
{
    return kReferenceLinkColor;
}

MapLinks buildMapLinks(const map::Map& map)
{
    std::unordered_map<u32, Place> places;
    places.reserve(map.entityCount());
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            const map::Entity& entity = group.entities[e];
            Place place;
            place.group = static_cast<u32>(g);
            place.entity = static_cast<u32>(e);
            place.placed = entity.hasTransform;
            place.position = toGlm(entity.position);
            places.emplace(entity.id, place);
        }
    }
    std::unordered_map<u32, bool> spawnGroups;
    for (const map::SpawnGroup& group : map.spawnGroups) {
        spawnGroups.emplace(group.id, true);
    }

    MapLinks out;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            const map::Entity& entity = group.entities[e];
            const auto link = [&](u32 targetId, MapLinkKind kind) {
                const auto found = places.find(targetId);
                if (found == places.end()) {
                    ++out.deadLinks;
                    return;
                }
                if (!found->second.placed || !entity.hasTransform) {
                    ++out.placelessTargets;
                    return;
                }
                MapLink line;
                line.kind = kind;
                line.fromId = entity.id;
                line.toId = targetId;
                line.group = static_cast<u32>(g);
                line.entity = static_cast<u32>(e);
                line.from = toGlm(entity.position);
                line.to = found->second.position;
                out.links.push_back(line);
            };
            if (entity.targetId != 0) {
                link(entity.targetId, MapLinkKind::SpawnerTarget);
            }
            if (entity.linkId != 0) {
                // a spawn point names its group through the same field; the
                // spawn layer marks those, so they are not links here
                if (spawnGroups.count(entity.linkId) != 0) {
                    ++out.spawnPointLinks;
                } else {
                    link(entity.linkId, MapLinkKind::Reference);
                }
            }
        }
    }
    return out;
}

LineBatch linkLines(const MapLinks& links, const MapFilter& filter)
{
    LineBatch batch;
    for (const MapLink& link : links.links) {
        if (!shown(link, filter)) {
            continue;
        }
        addLine(batch, link.from, link.to,
                link.kind == MapLinkKind::SpawnerTarget ? kSpawnerLinkColor : kReferenceLinkColor);
    }
    return batch;
}

size_t shownLinks(const MapLinks& links, const MapFilter& filter)
{
    size_t count = 0;
    for (const MapLink& link : links.links) {
        count += shown(link, filter) ? 1 : 0;
    }
    return count;
}

LineBatch selectionLinks(const map::Map& map, const MapLinks& links, const map::Entity& selected,
                         const glm::vec4& color)
{
    LineBatch batch;
    // the lines have to be readable through the huts the entities stand among
    batch.depthTest = false;
    if (!selected.hasTransform) {
        return batch;
    }
    const glm::vec3 here = toGlm(selected.position);
    for (const MapLink& link : links.links) {
        if (link.fromId == selected.id) {
            addLine(batch, here, link.to, color);
        } else if (link.toId == selected.id) {
            addLine(batch, here, link.from, color);
        }
    }
    if (selected.linkId == 0) {
        return batch;
    }
    for (const map::SpawnGroup& group : map.spawnGroups) {
        if (group.id != selected.linkId) {
            continue;
        }
        for (const map::SpawnPoint& point : group.points) {
            if (point.entityId != selected.id) {
                addLine(batch, here, toGlm(point.position), color);
            }
        }
        break;
    }
    return batch;
}

} // namespace th::render
