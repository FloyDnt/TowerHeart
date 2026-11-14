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

/// What a batch of markers stands for. The families come from the entity
/// records; the two layers below are separate data of the map file that has
/// no entity behind it at all.
enum class MarkerKind : u8
{
    Family,         // entities of one family that draw no model
    SpawnPoint,     // places a spawn group of item 100 puts its units at
    CutsceneCamera, // cameras of item 102
    PointLight      // entities carrying a light block, at the point the light shines from
};

/// Colour of the spawn point markers.
[[nodiscard]] glm::vec4 spawnPointColor();

/// Colour of the cutscene camera markers.
[[nodiscard]] glm::vec4 cameraColor();

/// Colour of the point light markers.
[[nodiscard]] glm::vec4 pointLightColor();

/// Half the width of a marker in game units, which is also half a diagonal of
/// the diamond. One cell of a height grid is one unit, so a marker is two
/// cells across: large enough to find between the huts of a camp, small
/// enough not to bury them.
inline constexpr f32 kMarkerRadius = 1.0f;

/// The marker body: an octahedron of `radius` around the origin, three
/// vertices per face so the faces keep their own normals. It is drawn unlit,
/// which is why the mesh carries no texture coordinates worth the name.
[[nodiscard]] geometry::Mesh markerMesh(f32 radius);

/// How far a camera marker reaches along the direction it looks, in units of
/// the marker radius. Long enough to read as an arrow from across a camp.
inline constexpr f32 kCameraNeedle = 4.0f;

/// The camera marker: the same octahedron with a needle along local +Z, the
/// axis the instance matrix of a camera turns onto its forward vector. The
/// needle is a four sided spike so that it is visible from every side.
[[nodiscard]] geometry::Mesh cameraMarkerMesh(f32 radius);

/// Matrix that puts a camera marker at `position` looking along `forward`,
/// with local +Z on the forward vector and local +Y as near `up` as it can
/// be. A forward of no length, or one parallel to `up`, falls back to an
/// unturned marker rather than to a degenerate basis.
[[nodiscard]] glm::mat4 cameraMarkerTransform(const Vec3& position, const Vec3& forward, const Vec3& up);

/// A box around the origin of a marker, in the frame of its instance matrix.
struct MarkerBox
{
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

/// The box of the mark of a camera: kMarkerRadius each way and kMarkerRadius *
/// kCameraNeedle along the needle, the way the camera looks.
[[nodiscard]] MarkerBox cameraMarkerBox();

/// Whether `eye` stands inside a mark: the eye carried into the frame of
/// `transform` lies in `box` widened by `margin` on every side. The view that
/// stands in a camera has its eye at the place of the mark; with the reach of
/// the near plane as the margin (Camera::nearReach()) an eye outside sees the
/// whole mark beyond the near plane, no face of it cut.
[[nodiscard]] bool eyeInsideMark(const glm::vec3& eye, const glm::mat4& transform, const MarkerBox& box, f32 margin);

/// One entity standing behind a marker. The matrix itself lives in
/// MapMarkerBatch::transforms at the same index, because that array goes to
/// the GPU as it is.
struct MapMarker
{
    u32 entityId = 0;
    u32 templateId = kNoTemplateId;
    u32 group = 0;  // index into map.groups
    u32 entity = 0; // index into the entities of that group
    /// Layer markers only: the spawn group or the camera of the map file this
    /// marker was built from. Family markers leave it at zero.
    u32 layer = 0;
    /// The entity does have a model, but that model is one of the stand-ins
    /// the map editor draws for itself (see isEditorHelperModel). Such a
    /// marker is only shown while those stand-ins are switched off, so that
    /// the entity does not disappear with them.
    bool fromHelper = false;
};

/// Markers of one family or one layer: one batch, one colour, one instanced
/// draw.
struct MapMarkerBatch
{
    MarkerKind kind = MarkerKind::Family;
    /// Meaningful for MarkerKind::Family; the layers carry no family.
    map::EntityFamily family = map::EntityFamily::Logic;
    glm::vec4 color{1.0f};
    /// Box of one marker of this batch around the origin: the layers draw a
    /// longer body than the family diamond, and the filter builds the box of
    /// the batch out of this one.
    glm::vec3 localMin{-1.0f};
    glm::vec3 localMax{1.0f};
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
    /// Markers of the layers, which are not entity counts: spawn points and
    /// lights are entities counted above as well, and a camera is no entity
    /// at all.
    size_t spawnPoints = 0;
    size_t cameras = 0;
    size_t lights = 0;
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
/// ones it placed as editor stand-ins, into marker batches, and adds the
/// layer batches after them: one marker per spawn point of item 100, one per
/// camera of item 102 and one per point light, at the point the light shines
/// from. `objects` is the result of buildMapObjects() over the same map: the
/// entities it turned into instances are the ones left out of the family
/// batches.
///
/// A spawn point is an entity as well and may draw a model of its own; its
/// layer marker is drawn over that model rather than instead of it, because
/// the layer answers "where does this group spawn", not "what is missing".
[[nodiscard]] MapMarkers buildMapMarkers(const map::Map& map, const MapObjects& objects);

/// Uploads the batches of `built` and appends them to `scene`, noting on each
/// batch the item it became. The batches share one white stand-in map and one
/// of two meshes (the diamond, or the camera body), so the colour of a batch
/// is its material colour alone. Needs the OpenGL context to be current.
///
/// The instance buffers come up empty: applyMapFilter() decides which markers
/// of a batch are shown, and it has to run at least once before a marker is
/// drawn.
[[nodiscard]] Status uploadMapMarkers(MapMarkers& built, Scene& scene);

/// Frames around the cameras `cameraIds` names, each with a needle along the
/// way that camera looks: what the viewport draws over the camera markers
/// while a cutscene body is picked. Ids the map carries no camera for and
/// cameras without vectors are left out, and the batch comes back without
/// depth test so a frame inside a hut still reads. An empty batch draws
/// nothing, which is what no body picked looks like.
[[nodiscard]] LineBatch cutsceneCameraLines(const map::Map& map, const std::vector<u32>& cameraIds,
                                            const glm::vec4& color);

} // namespace th::render
