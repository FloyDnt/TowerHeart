#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

#include <vector>

namespace th::render {

struct MapFilter;

/// What a link between two entities of a map file is: field 42 of a spawner,
/// which names the entity the spawner belongs to, or field 70 of an entity
/// naming another entity. The waypoint markers chain themselves the second
/// way, each naming the next point of its path.
enum class MapLinkKind : u8
{
    SpawnerTarget,
    Reference
};

/// One link both ends of which stand somewhere, so a line can be drawn.
struct MapLink
{
    MapLinkKind kind = MapLinkKind::Reference;
    u32 fromId = 0;
    u32 toId = 0;
    u32 group = 0;  // object group of the source entity; the line follows its switch
    u32 entity = 0; // index of the source entity inside that group
    glm::vec3 from{0.0f};
    glm::vec3 to{0.0f};
};

/// The links of an open map, read once from the file.
struct MapLinks
{
    std::vector<MapLink> links;
    /// Field 42 links whose target stands nowhere: the sides, squads and
    /// script agents most spawners belong to. No line can be drawn for them;
    /// the inspector names the target instead.
    size_t placelessTargets = 0;
    /// Field 70 references that name a spawn group rather than an entity:
    /// the spawn points, which the spawn layer marks on its own.
    size_t spawnPointLinks = 0;
    /// Field 42 and 70 ids no record of the map carries.
    size_t deadLinks = 0;
};

/// Reads the links of `map`: every spawner target that stands somewhere and
/// every field 70 reference to another placed entity.
[[nodiscard]] MapLinks buildMapLinks(const map::Map& map);

/// Colour of the lines from a spawner to the entity it belongs to.
[[nodiscard]] glm::vec4 spawnerLinkColor();

/// Colour of the lines of a field 70 reference, the waypoint chains.
[[nodiscard]] glm::vec4 referenceLinkColor();

/// World units the ends of a line are lifted above the entities, so a line
/// between two markers standing on the ground is not buried in it.
inline constexpr f32 kLinkLift = 0.5f;

/// The links `filter` lets through, as one line batch in the colours of their
/// kinds. A link follows the group switch of its source entity and the links
/// switch itself; an empty batch draws nothing.
[[nodiscard]] LineBatch linkLines(const MapLinks& links, const MapFilter& filter);

/// How many links `filter` lets through.
[[nodiscard]] size_t shownLinks(const MapLinks& links, const MapFilter& filter);

/// Lines from `selected` to everything it is linked with, in `color`: the
/// entity it names or is named by, and, for a spawn point, the other points of
/// its spawn group. Empty when nothing linked to the entity stands anywhere.
[[nodiscard]] LineBatch selectionLinks(const map::Map& map, const MapLinks& links, const map::Entity& selected,
                                       const glm::vec4& color);

} // namespace th::render
