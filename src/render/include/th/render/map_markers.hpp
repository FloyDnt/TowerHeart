#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/model.hpp>
#include <th/map/map.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

#include <array>
#include <vector>

namespace th::render {

/// The entity families a map file uses, in the order the panels list them.
/// The second flag byte of a record carries one of these and nothing else on
/// any of the maps of the game.
inline constexpr std::array<map::EntityFamily, 7> kEntityFamilies = {
    map::EntityFamily::Object, map::EntityFamily::Structure, map::EntityFamily::DestructibleProp,
    map::EntityFamily::Item,   map::EntityFamily::Spawner,   map::EntityFamily::LightOrZone,
    map::EntityFamily::Logic,
};

inline constexpr size_t kFamilyCount = kEntityFamilies.size();

/// Place of a family in kEntityFamilies, kFamilyCount for a byte no map of the
/// game carries.
[[nodiscard]] size_t familyIndex(map::EntityFamily family);

/// Short label of a family for the switches and the counters.
[[nodiscard]] const char* familyLabel(map::EntityFamily family);

/// Colour of the marker of that family. Linear values: markers are drawn
/// unlit against a white stand-in map, so this is the colour that lands on
/// screen after the shader encodes it to sRGB.
[[nodiscard]] glm::vec4 familyColor(map::EntityFamily family);

/// Half the width of a marker in game units, which is also half a diagonal of
/// the diamond. One cell of a height grid is one unit, so a marker is two
/// cells across: large enough to find between the huts of a camp, small
/// enough not to bury them.
inline constexpr f32 kMarkerRadius = 1.0f;

/// The marker body: an octahedron of `radius` around the origin, three
/// vertices per face so the faces keep their own normals. It is drawn unlit,
/// which is why the mesh carries no texture coordinates worth the name.
[[nodiscard]] geometry::Mesh markerMesh(f32 radius);

/// One entity standing behind a marker. The matrix itself lives in
/// MapMarkerBatch::transforms at the same index, because that array goes to
/// the GPU as it is.
struct MapMarker
{
    u32 entityId = 0;
    u32 templateId = kNoTemplateId;
    u32 group = 0;  // index into map.groups
    u32 entity = 0; // index into the entities of that group
    bool enabled = true;
    /// The entity does have a model, but that model is one of the stand-ins
    /// the map editor draws for itself (see isEditorHelperModel). Such a
    /// marker is only shown while those stand-ins are switched off, so that
    /// the entity does not disappear with them.
    bool fromHelper = false;
};

/// Markers of one family: one batch, one colour, one instanced draw.
struct MapMarkerBatch
{
    map::EntityFamily family = map::EntityFamily::Logic;
    glm::vec4 color{1.0f};
    /// One matrix per marker, in the order the entities were walked.
    std::vector<glm::mat4> transforms;
    std::vector<MapMarker> markers; // aligned with transforms
    /// Pick id of the first marker; the rest follow it one by one, the way
    /// MapModel::pickBase numbers the instances of a model.
    u32 pickBase = 0;
    /// Item of the Scene the batch was uploaded into, -1 while there is none.
    int item = -1;
};

struct MapMarkerStats
{
    size_t entities = 0;   // entities of the file, every group
    size_t modelless = 0;  // of those, the ones that stand somewhere but draw no model
    size_t fromHelper = 0; // the ones whose model is a stand-in of the editor
    /// Entities with no place in the world at all: the logic records of a map
    /// carry no position, so nothing can be drawn for them.
    size_t placeless = 0;
};

/// Every entity of a map that is worth a marker rather than a model, sorted
/// into one batch per family. Building one touches no OpenGL.
struct MapMarkers
{
    std::vector<MapMarkerBatch> batches;
    MapMarkerStats stats;

    [[nodiscard]] size_t markerCount() const;
};

/// Sorts the entities of `map` that buildMapObjects() did not place, plus the
/// ones it placed as editor stand-ins, into marker batches. `objects` is the
/// result of buildMapObjects() over the same map: the entities it turned into
/// instances are the ones left out here.
[[nodiscard]] MapMarkers buildMapMarkers(const map::Map& map, const MapObjects& objects);

/// Uploads the batches of `built` and appends them to `scene`, noting on each
/// batch the item it became. All batches share one mesh and one white
/// stand-in map, so the colour of a batch is its material colour alone. Needs
/// the OpenGL context to be current.
///
/// The instance buffers come up empty: applyMapFilter() decides which markers
/// of a batch are shown, and it has to run at least once before a marker is
/// drawn.
[[nodiscard]] Status uploadMapMarkers(MapMarkers& built, Scene& scene);

} // namespace th::render
