#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/model.hpp>
#include <th/image/image.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/template_index.hpp>
#include <th/map/texture_set.hpp>
#include <th/render/map_links.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_zones.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

#include <array>
#include <vector>

namespace th::render {

/// Tiles the height grid is cut into along each axis: kTerrainTiles squared
/// draw items. A whole 512 x 512 grid is half a million triangles in one
/// buffer, which no frustum can reject in parts; cutting it gives the culling
/// of a later task something to work with while keeping the draw count low.
inline constexpr u32 kTerrainTiles = 4;

/// Steps of the fallback height ramp. Wide enough that the band edges are not
/// visible on a terrain of a hundred units, small enough to stay one texture
/// fetch away from free.
inline constexpr u32 kTerrainRampSteps = 64;

// The two paint scales of the terrain, kept with the texture set they belong
// to so that the shader and the CPU bake of the exporter cannot drift apart.
using map::kTerrainSideSpan;
using map::kTerrainTileSpan;

/// The quad of an inferred basin is lifted one grid step - the smallest height
/// the file can express - above the bed it was read from, so the two do not
/// fight for depth over the whole of a flat pond floor.
inline constexpr f32 kWaterBasinLift = 1.0f / 32.0f;

/// Colours of an environment preset are bytes in the gamma space the fixed
/// pipeline of the game multiplied straight into its (also gamma space)
/// textures, doubled on the way - the near black ambients only make sense
/// with that doubling. This renderer shades in linear space, so each preset
/// colour is doubled and then decoded; the product matches the game exactly
/// on a mid grey surface and drifts a little away from it.
inline constexpr f32 kEnvironmentLightScale = 2.0f;

/// The water of a map as its preset paints it: the Water Color and Water
/// Alpha of the preset as the colour and the opacity of the quad (the colour
/// decoded like the lights, see kEnvironmentLightScale; the opacity is the
/// one of deep water, the depth fade of the game is not reproduced), and the
/// highlight of the sun in the SpecColor of the preset raised to its Specular
/// Power. Not ready, the quad keeps the stand-in water of the renderer.
struct WaterLook
{
    bool ready = false;
    glm::vec4 color{0.16f, 0.34f, 0.45f, 0.55f};
    glm::vec3 specularColor{1.0f, 1.0f, 1.0f};
    float specularPower = 0.0f;
};

/// The lighting of a map turned into renderer terms: the two directional
/// lights and the ambient of the preset (decoded, see kEnvironmentLightScale),
/// the fog band, the fog colour again as the frame background - at the
/// horizon the world fades to the fog, so the empty frame is that colour too
/// - the sky grid of the preset drawn behind the map, and the water.
struct MapEnvironment
{
    /// The preset resolved and read; false keeps the defaults of the Scene.
    bool ready = false;
    std::string name; // display name of the preset record
    Light light;
    Fog fog;
    glm::vec4 background{0.0f, 0.0f, 0.0f, 1.0f};
    Sky sky;
    WaterLook water;
};

/// The Scene lighting values of one preset. Pure arithmetic, split out so the
/// numbers can be tested without packs or a context.
[[nodiscard]] MapEnvironment environmentLook(const map::EnvironmentPreset& preset);

struct MapScene;

/// Puts `look` into `scene`: the lights, the fog, the background, the sky and
/// the material of the water items of `built` (uploadMapScene() does it for
/// the active look; the app does it again when another variant is picked).
/// A look that is not ready leaves the scene alone.
void applyEnvironmentLook(const MapEnvironment& look, const MapScene& built, Scene& scene);

/// Where an entry of MapScene::environments came from: the start preset of
/// the map (item 28), the one selected in the editor at save time (item 27),
/// or a preset an Environment Influencer zone of the map switches to.
enum class EnvironmentSource : u8
{
    Start,
    Editor,
    Zone
};

/// One lighting variant of a map. A map shows several in the game - the
/// influencer zones and the story layers switch between them - so the viewer
/// offers the list and starts on the first entry, the start preset.
struct MapEnvironmentChoice
{
    u32 id = 0; // global id of the preset
    EnvironmentSource source = EnvironmentSource::Start;
    MapEnvironment look;
};

/// The texture set of a map read into pictures, everything CPU side. The cell
/// plane always builds with the scene; the atlas and the side textures need
/// the environment pack, which buildTerrainTextures() reads.
struct TerrainTextures
{
    /// width x height RGBA8 data plane: R = palette index, G = flags,
    /// B = side weights, A = cover variant, raw byte values per cell.
    image::Image cells;
    /// Field 40 of the set: the colour atlas, a 4 x 4 sheet of tiles.
    image::Image atlas;
    /// B1..B4 colour maps (fields 42, 45 and the named 48, 51). A side the
    /// set does not resolve stays empty and draws neutral grey.
    std::array<image::Image, 4> sides;
    std::string setName; // display name of the record
    /// The pack the set and its pictures were read from.
    std::filesystem::path pack;
    /// The atlas was found and decoded; false keeps the height ramp fallback.
    bool ready = false;
};

/// One tile of the terrain: a plain game space mesh, positions at the cell
/// coordinates of the grid. Neighbouring tiles repeat the vertices of their
/// shared border, so the surface has no seam and every tile stands alone.
struct TerrainTile
{
    geometry::Mesh mesh;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    u32 gridX = 0; // place in the tile grid
    u32 gridZ = 0;
    u32 cellX = 0; // first cell of the tile in the height grid
    u32 cellZ = 0;
    /// Item of the Scene the tile was uploaded into, -1 while there is none.
    int item = -1;
};

/// One water body of a map that stores no water level: the basin the shape of
/// the terrain gives (a heuristic, see map::waterBasins) and the quad drawn
/// over its bed. A map takes either the water level of its file or these,
/// never both.
struct WaterBasinQuad
{
    map::WaterBasin basin;
    geometry::Mesh mesh;
    /// Item of the Scene the quad was uploaded into, -1 while there is none.
    int item = -1;
};

/// What one pick id of an open map names: the entity behind the copy that was
/// hit, and where that copy stands among the batches. The three indices are
/// exclusive - a pick is an instance of a placed model, a marker, or a piece
/// its state shown draws nothing for, which no click on the viewport answers
/// with and a selection made elsewhere holds.
struct MapPick
{
    u32 entityId = 0;               // field 10 of the record
    u32 templateId = kNoTemplateId; // field 11
    u32 group = 0;                  // index into map.groups
    u32 entity = 0;                 // index into the entities of that group
    int model = -1;                 // index into MapObjects::models
    int markerBatch = -1;           // index into MapMarkers::batches
    int undrawn = -1;               // index into MapObjects::undrawn
    u32 instance = 0;               // place among the transforms of that batch
};

/// One point light of the map: the block of an entity of class (4,33,70,0)
/// turned into renderer terms, with the entity it came from.
struct MapPointLight
{
    ScenePointLight light;
    u32 entityId = 0;
    u32 group = 0;  // index into map.groups
    u32 entity = 0; // index into the entities of that group
};

/// The light of an entity as the terrain shader takes it: the colour decoded
/// like the colours of a preset (see kEnvironmentLightScale), the position
/// of the entity raised by the offset of the block, the attenuation built
/// from its radius and falloff flag by attenuationOf().
[[nodiscard]] ScenePointLight pointLightLook(const map::Entity& entity);

/// The landscape of a map read into everything a viewport or a test needs of
/// it. Building one touches no OpenGL, so it may run on a worker thread;
/// uploadMapScene() then fills a Scene on the thread owning the context.
struct MapScene
{
    std::vector<TerrainTile> tiles;
    /// The placed entities of the map. buildMapScene() leaves them empty:
    /// they need the packs of the installation, which buildMapObjects() reads.
    MapObjects objects;
    /// The entities that draw a marker rather than a model. Empty until
    /// buildMapMarkers() has seen the objects above.
    MapMarkers markers;
    /// The links between the entities of the file, read by buildMapScene();
    /// the viewport draws them as lines beside the batches.
    MapLinks links;
    /// The calls of the scripts of the file and their arrows. buildMapScene()
    /// leaves them empty: they are read from the byte code by th_map
    /// (map::buildScriptCalls) and handed in by whoever opens the map, so the
    /// renderer takes pairs of points and never a chunk of Lua.
    map::MapScriptCalls calls;
    /// The point lights of the file, read by buildMapScene() in the order of
    /// the entities. applyMapFilter() hands the ones of the shown groups to
    /// the Scene, where the terrain takes the nearest of them.
    std::vector<MapPointLight> lights;
    /// The environment zones of the file with their presets resolved, filled
    /// by buildMapEnvironment() in the order of the entities.
    std::vector<MapZone> zones;
    /// The entity behind every pick id of the map, filled by numberMapPicks().
    /// A pick id is the place here plus one, because zero is what the pick
    /// pass answers where it hit nothing.
    std::vector<MapPick> picks;
    /// One quad at the water level over the whole grid; empty when no cell of
    /// the map lies under that level.
    geometry::Mesh water;
    /// Water read out of the terrain instead, on a map whose file carries no
    /// water level. Always empty when it does: field 36 wins.
    std::vector<WaterBasinQuad> basins;
    /// Colour of the fallback shading: a ramp from the lowest cell of the map
    /// to the highest, looked up by the u coordinate of a terrain vertex. It
    /// stands in when the texture set of the map cannot be read (an indoor set
    /// without an atlas, a missing pack).
    image::Image palette;
    /// The texture set resolved into pictures; terrain.ready says whether the
    /// tiles draw the atlas or the ramp above.
    TerrainTextures terrain;
    /// The lighting of the map, read from its environment preset by
    /// buildMapEnvironment(). uploadMapScene() copies it into the Scene;
    /// while not ready the Scene keeps its defaults.
    MapEnvironment environment;
    /// Every lighting variant of the map buildMapEnvironment() resolved:
    /// the start preset first, then the editor selection and the presets of
    /// the influencer zones, unique by preset id. `environment` starts as
    /// the first entry; the app switches it to another.
    std::vector<MapEnvironmentChoice> environments;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    u32 width = 0; // cells of the height grid
    u32 height = 0;
    /// Tiles the grid was cut into, kTerrainTiles each way unless the grid has
    /// fewer quads than that.
    u32 tilesX = 0;
    u32 tilesZ = 0;
    f32 waterLevel = 0.0f;
    f32 minHeight = 0.0f;
    f32 maxHeight = 0.0f;
    /// Cells that lie under the water level.
    u64 submergedCells = 0;
    /// Item of the Scene the water plane was uploaded into, -1 while there is
    /// none or the map has no water.
    int waterItem = -1;

    [[nodiscard]] bool hasWater() const { return !water.vertices.empty(); }
    /// Vertices and triangles of the landscape alone; the objects count their
    /// own, instance copies included.
    [[nodiscard]] u32 vertexCount() const;
    [[nodiscard]] u32 triangleCount() const;
};

/// The box of everything a map places: the terrain (MapScene::boundsMin and
/// boundsMax), the world box of every instance of its models and the box of
/// every marker. A flight is fenced round it (flyFence()), so an eye among the
/// entities of a map built high above its terrain stays free.
struct PlacedBounds
{
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

[[nodiscard]] PlacedBounds placedBounds(const MapScene& scene);

/// Bytes the CPU side of a map holds in the memory of the process: the
/// meshes and the pictures of its tiles, water and models (each once, however
/// many parts share it), the matrices of its instances and markers and its
/// picks. The containers around them and the parsed file are left out.
[[nodiscard]] u64 privateBytesOf(const MapScene& scene);

/// Turns the height grid of a map into tiles and, when part of the map lies
/// under the water level, a water quad. A map that carries no water level gets
/// one quad per inferred basin instead (map::waterBasins). One cell of the
/// grid is one game unit on both horizontal axes and its height is the y of
/// the vertex: entity positions of the same map land on this surface, which is
/// how the units are known. Normals come from the height differences of the
/// neighbouring cells over the whole grid, so the tiles agree along their
/// shared borders. The cell data plane of the texture shading is built here
/// too; the pictures of the texture set come with buildTerrainTextures().
[[nodiscard]] MapScene buildMapScene(const map::Map& map);

/// Reads the terrain texture set the map names (main list item 26, the record
/// sits in the pack of `textureSetId >> 22`) and decodes its colour atlas and
/// side textures into `built.terrain`. Nothing here touches OpenGL. A map
/// whose set cannot be read keeps the height ramp: the miss is logged and the
/// scene stays usable, so the status is informational.
[[nodiscard]] Status buildTerrainTextures(const map::Map& map, const map::TemplateIndex& templates, PackOpener& packs,
                                          MapScene& built);

/// Reads the environment presets of the map into `built.environment` and
/// `built.environments`: the start preset (main list item 28, falling back to
/// item 27), the editor selection (item 27) and the presets the influencer
/// zones of the map reference, unique by id. The start preset becomes the
/// active one. The zones themselves land in `built.zones` with the radii of
/// their presets where the entity stores none. Nothing here touches OpenGL.
/// A map whose start preset cannot be read keeps the default lighting;
/// informational, like the texture set above. An editor or zone preset that
/// cannot be read is dropped from the list with a log line.
[[nodiscard]] Status buildMapEnvironment(const map::Map& map, const map::TemplateIndex& templates, PackOpener& packs,
                                         MapScene& built);

/// Uploads the tiles and the water plane of `built` and appends them to
/// `scene`, noting on every tile the item it became. Needs the OpenGL context
/// to be current. The tiles share one palette texture. Terrain items are left
/// unpickable: the pick ids of a map belong to its entities.
[[nodiscard]] Status uploadMapScene(MapScene& built, Scene& scene);

/// Hands every instance of every placed model and every marker of `built` a
/// pick id and fills MapScene::picks with the entity behind each. The ids run
/// from one over the models in the order they were built and over the marker
/// batches after them, so each batch owns a contiguous range starting at its
/// pickBase and no side table is needed to hand the GPU the id of a copy.
/// Call it once the objects and the markers are both built.
void numberMapPicks(MapScene& built);

/// The entity a pick id names, or null when the id is zero (nothing was hit)
/// or names no copy of this map.
[[nodiscard]] const MapPick* mapPickOf(const MapScene& built, u32 pickId);

/// Oriented box around the copy `pick` names: the box of the model it draws,
/// or a marker sized cube for a marker, carried through the matrix of that
/// copy. A box of no size for a pick that names nothing of `built`.
[[nodiscard]] geometry::Obb mapPickBounds(const MapScene& built, const MapPick& pick);

/// The fallback ramp on its own: kTerrainRampSteps texels wide and one high,
/// dark green low ground through olive and rock to pale stone at the top.
[[nodiscard]] image::Image terrainPalette();

} // namespace th::render
