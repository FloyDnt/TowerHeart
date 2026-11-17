#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/render/map_scene.hpp>

#include <span>
#include <vector>

// The scene of an open map following an edit of its file without being built
// again: an entity moved, copied or taken out changes a few matrices and
// lists, while a build reads every model of the map from the packs and an
// upload sends them all to the GPU once more.
namespace th::render {

/// The point lights of `map`: one per entity with a light block that stands
/// somewhere, in the order of the entities (what buildMapScene() puts into
/// MapScene::lights).
[[nodiscard]] std::vector<MapPointLight> buildMapLights(const map::Map& map);

/// What placeMapEntity() moved.
struct PlacedCopies
{
    bool instance = false; // an instance of a model: the next cull uploads it
    bool marker = false;   // a marker: applyMapFilter() fills the batches again
};

/// Puts everything `built` draws for the entity `entity.id` where `entity`
/// stands, turned the way it is turned: its instance (matrix and world box),
/// its family marker, its spawn point and point light markers, the light it
/// sheds, its zone and the ends of its links. Matrices and positions alone,
/// no GPU work: the preview of a drag, and the first part of a move.
PlacedCopies placeMapEntity(MapScene& built, const map::Entity& entity);

/// What an edit of the map file did to one entity.
enum class MapEntityChange : u8
{
    Moved,   // its position or rotation changed
    Added,   // it is new, a copy of the entity `sourceId`
    Removed, // it was taken out
};

/// Brings `built` up to `map`, the file parsed again after the edit `change`
/// describes, without building the scene again:
///
/// - Moved: placeMapEntity() with the entity as `map` holds it;
/// - Added: every instance, undrawn piece and zone of the entity `sourceId`
///   copied for the new entity `entityId`, placed where `map` puts it (the
///   model, the scale and the preset of the original);
/// - Removed: the instances, the undrawn piece and the zone of `entityId`
///   taken out;
///
/// then the group and entity indices of every instance, undrawn piece and zone
/// read off `map` again (an entity taken out moves the ones behind it in its
/// group down by one, a copy stands at the end of its group), the markers sorted
/// again from the file and the instances (buildMapMarkers(), every batch
/// keeping the item it was uploaded into), the links and the lights read
/// again, the stage shown (MapObjects::stage) applied to `map` again, and the
/// pick ids numbered again. The calls of the scripts are the caller's
/// (map::buildScriptCalls() over the same map).
///
/// False, with `built` left as it was, when the scene cannot follow without
/// the packs or an upload: an entity `map` does not hold (or still holds,
/// for a removal), an instance of an entity the file no longer carries, a
/// marker batch the scene never uploaded, a stage `map` refuses, or a copy
/// the stage gives another state than the one its original is drawn in (a
/// copy without the script name of a piece the stage sets). The caller then
/// builds the scene of the map again.
[[nodiscard]] bool updateMapScene(MapScene& built, const map::Map& map, MapEntityChange change, u32 entityId,
                                  u32 sourceId = 0);

/// One change of one entity among several.
struct MapEntityUpdate
{
    MapEntityChange change = MapEntityChange::Moved;
    u32 entityId = 0;
    u32 sourceId = 0; // Added: the entity the new one is a copy of
};

/// The same for several changes at once, the parts of a batch of the session
/// in the order they were applied (or taken back): each copy, removal and
/// move made on the scene in turn, and `map`, the file after all of them, read
/// once at the end. The checks are those of one change, against the file
/// after the last one: a moved or added entity is in it, a removed one is not.
/// False, with `built` left as it was, on any refusal.
[[nodiscard]] bool updateMapScene(MapScene& built, const map::Map& map, std::span<const MapEntityUpdate> updates);

} // namespace th::render
