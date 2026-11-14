#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/scene.hpp>

#include <array>
#include <span>
#include <vector>

namespace th::render {

/// What a viewport shows of an open map: entity families, the stand-in models
/// of the map editor, and the object groups of the file.
struct MapFilter
{
    MapFilter() { families.fill(true); }

    /// One switch per entity family, indexed by familyIndex().
    std::array<bool, kFamilyCount> families{};

    /// Show the stand-in models the editor draws for waypoints, triggers,
    /// lights, sound spheres and navigation blockers. Switched off, the
    /// entities behind them fall back to their family marker instead of
    /// disappearing.
    bool editorHelpers = true;

    /// Show the spawn point layer: one marker wherever a spawn group of the
    /// map file puts its units.
    bool spawnGroups = true;

    /// Show the cutscene camera layer: one marker per camera of the map file,
    /// pointing the way the camera looks.
    bool cameras = true;

    /// Show the links layer: a line from a spawner to the entity it belongs
    /// to and from a waypoint marker to the next point of its path, wherever
    /// both ends stand somewhere.
    bool links = true;

    /// Show the script calls layer: an arrow from the entity a spatial call
    /// of a script moves, teleports or spawns to the entity it names, or from
    /// the entity the script hangs on when the call names no placed source.
    bool calls = true;

    /// Show the point light layer: a marker where every light of the map
    /// shines from, and the lights themselves in the shading of the terrain.
    bool lights = true;

    /// Show the environment zones: a cross and the rings of the radii of
    /// every influencer entity of the map.
    bool zones = true;

    /// One camera of item 102 whose marker is left out: the one the viewport
    /// is standing in, whose own octahedron sits around the eye and would
    /// fill the frame. Its place in map.cameras, the number MapMarker::layer
    /// carries; -1 draws every camera the switch above lets through.
    int hiddenCamera = -1;

    /// One switch per group of the map, in the order of map.groups. An empty
    /// vector lets every group through, which is what a filter says before it
    /// has been told how many groups the map has.
    std::vector<bool> groups;

    /// Entities hidden one by one, by id, sorted and each once: a setting of
    /// the view, never an edit of the file. Their models, markers, lights,
    /// zones and the links and arrows that start or end at them are left out.
    std::vector<u32> hiddenEntities;

    /// Sizes `groups` for that many groups, all of them on.
    void resizeGroups(size_t count);

    [[nodiscard]] bool showsFamily(map::EntityFamily family) const;
    [[nodiscard]] bool showsGroup(u32 group) const;
    /// False for an entity of `hiddenEntities`; zero (a camera, which is no
    /// entity) is always shown.
    [[nodiscard]] bool showsEntity(u32 entityId) const;
    /// Whether a batch of that kind is drawn at all; the family batches ask
    /// showsFamily() with their own family on top of this.
    [[nodiscard]] bool showsKind(MarkerKind kind) const;
    /// Everything but the editor switch, which the two kinds of batch read in
    /// opposite directions.
    [[nodiscard]] bool shows(map::EntityFamily family, u32 group) const;
};

/// A selection of the map as a filter leaves it.
struct ShownSelection
{
    std::vector<u32> ids; // in the order they were given
    u32 current = 0;      // 0 when nothing is left
};

/// The rule of the selection: it holds shown entities only. The entities of
/// `ids` whose family and group `filter` shows (MapFilter::shows) and that
/// are not hidden one by one (MapFilter::showsEntity), the family and the
/// group of each read from `map`; an id the file does not carry is left out.
/// `current` stays the current one while it is kept, else the first one kept
/// takes its place.
[[nodiscard]] ShownSelection shownSelection(const map::Map& map, const MapFilter& filter, std::span<const u32> ids,
                                            u32 current = 0);

/// What a click on an entity makes of the selection.
enum class SelectionClick : u8
{
    Replace, // the entity is shown: it alone is selected (Ctrl toggles it, Shift adds it)
    Clear,   // the click picked nothing: a plain click empties the selection
    Leave,   // the entity is hidden: the selection stays as it was
};

/// The decision of a click of the viewport or of a row of the Outliner that
/// picked `entityId`, zero when it picked nothing. An entity the filter hides
/// (the rule of shownSelection()) is never selected and does not empty the
/// selection either.
[[nodiscard]] SelectionClick selectionClick(const map::Map& map, const MapFilter& filter, u32 entityId);

/// What came through the filter, for the counters of the status bar.
struct MapFilterCounts
{
    size_t models = 0;      // instances of a real model that are drawn
    size_t markers = 0;     // markers that are drawn
    size_t batches = 0;     // draw items of every kind that hold something
    size_t spawnPoints = 0; // spawn point markers that are drawn
    size_t cameras = 0;     // camera markers that are drawn
    size_t links = 0;       // link lines that are drawn
    size_t calls = 0;       // call arrows that are drawn
    size_t lights = 0;      // point light markers that are drawn
    size_t zones = 0;       // environment zones that are drawn
    size_t entities = 0;    // entities of the file, whatever the filter says
    /// Entities the map cannot show at all: they carry no position, or the
    /// record their template names would not read.
    size_t skipped = 0;
};

/// Applies `filter` to the batches of an open map: every model batch and every
/// marker batch is filled again with the instances the filter lets through,
/// and a batch left with none is switched off. Needs the OpenGL context to be
/// current; `scene` has to be the one uploadMapScene(), uploadMapObjects() and
/// uploadMapMarkers() filled from `built`.
///
/// Rebuilding the instance buffers is what a switch costs, rather than a flag
/// on the item: the instances of one model span families and groups (seven
/// models of one map of the game are placed by two families at once), so a
/// batch is not a unit the filter can keep or drop whole.
[[nodiscard]] Result<MapFilterCounts> applyMapFilter(MapScene& built, Scene& scene, const MapFilter& filter);

/// What cullMapInstances() did with the placed copies of one frame.
struct MapCullCounts
{
    size_t kept = 0;       // copies uploaded and drawn
    size_t outOfView = 0;  // copies whose world box misses the frustum
    size_t beyondView = 0; // copies farther from the eye than their template's view distance
    size_t filtered = 0;   // copies the filter hides, as in applyMapFilter
    size_t batches = 0;    // draw items of the models left with something to draw
};

/// Fills the model batches of an open map with the copies one frame can see:
/// the filter first, then the frustum against the precomputed world box of
/// each copy, then the view distance of the template (field 33) against the
/// eye - the same cutoff the game applies, so a far copy vanishes exactly
/// where the game would stop drawing it. Zero view distance means no cutoff.
///
/// The instance buffers a batch shares between its parts are filled once per
/// model, and a batch left empty is switched off, which is where the draw call
/// savings come from: the box of a whole batch spans most of the map, so item
/// level culling alone rejects next to nothing once the camera looks along it.
/// The marker batches follow applyMapFilter() alone: a few hundred copies of
/// an octahedron are not worth a second pass.
///
/// Needs the OpenGL context to be current. Call it when the camera or the
/// filter moved; a still frame draws what the last call left in the buffers.
[[nodiscard]] Result<MapCullCounts> cullMapInstances(MapScene& built, Scene& scene, const MapFilter& filter,
                                                     const Frustum& frustum, const glm::vec3& eye, bool lod = true);

} // namespace th::render
