#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/map/script_index.hpp>

#include <string>
#include <string_view>
#include <vector>

// The ids of the records of a map and what refers to an entity: the facts an
// editor needs before it adds a record to a map or takes one out.
namespace th::map {

/// The highest field 10 among the records of the map that carry one: the
/// entities of every group, the spawn groups, the cameras, the cutscenes and
/// rails, the cutscene bodies and the scripts. On every map of the game these
/// are drawn from one sequence: no id names two records of different kinds.
/// Zero on a map without such records.
[[nodiscard]] u32 highestId(const Map& map);

/// The id a new record of the map takes: one above highestId(). The files
/// store no counter (no field of the header list, the main list or the group
/// records equals the highest id or one above it on any map), so the next id
/// is read off the records themselves; the ids of the game's maps carry one
/// of a few values in their high 16 bits, and the id above the highest keeps
/// the value of the highest.
[[nodiscard]] u32 nextFreeId(const Map& map);

/// Whether a record of the map (one of the kinds highestId() counts) carries
/// `id` as its field 10.
[[nodiscard]] bool carriesId(const Map& map, u32 id);

/// How a record of the map refers to an entity.
enum class ReferenceKind : u8
{
    Target,      // field 42 of a spawner: the id of the entity it belongs to
    Link,        // field 70 {10 -> id} of an entity: the next waypoint, or a link of another class
    Member,      // field 61/1 of a logic entity of class 21: a member by id
    Script,      // a script of item 25 names the entity by one of its names
    MapChunk,    // the chunk of item 33, 36 or 127 of the map names it
    EventScript, // the Lua chunk of a script event of a cutscene body names it
    Event,       // an event of a cutscene body names it: the actor, the spawn point, the centre
    Body         // field 48 of a cutscene body: the entity the scene is centred on
};

[[nodiscard]] std::string_view referenceKindName(ReferenceKind kind);

struct EntityReference
{
    ReferenceKind kind = ReferenceKind::Target;
    /// The entity carrying the reference, for the three kinds by id; zero for
    /// the others.
    u32 fromEntity = 0;
    /// "field 42 of entity 33554700 (SPAWN_1)", "script D1_INTRO (item 25)",
    /// "Spawn Minion event of body FATTY (field 36)".
    std::string what;
};

/// Everything in the map that refers to the entity with `id`: by its id (the
/// fields 42, 70 and 61/1 of the other entities) and by its names, field 12
/// and field 60, compared without regard to case (the scripts of item 25
/// through `index`, which was built from the same map; the chunks of items
/// 33, 36 and 127; the Lua chunks of the script events; the actor, spawn
/// point, target and centre fields of the other events; field 48 of the
/// bodies). Scripts of other files, the quests among them, are not searched.
/// Empty when nothing refers to the entity, or when the map has no entity
/// with that id.
[[nodiscard]] std::vector<EntityReference> referencesTo(const Map& map, const MapScriptIndex& index, u32 id);

} // namespace th::map
