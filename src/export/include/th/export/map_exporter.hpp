#pragma once

#include <th/core/json.hpp>
#include <th/export/exporter.hpp>
#include <th/export/gltf_writer.hpp>
#include <th/export/map_report.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/map/texture_set.hpp>

#include <array>
#include <set>
#include <string>
#include <vector>

namespace th::exporter {

/// The pictures the paint of a landscape is made of: the colour atlas of the
/// texture set of the map (a 4 x 4 sheet of tiles) and the four side maps its
/// cliff faces take. A side the set does not resolve stays empty and bakes
/// the neutral grey the renderer binds in its place.
struct TerrainPaint
{
    map::TerrainTextureSet set;
    std::string pack; // the file the record was read from
    image::Image atlas;
    std::array<image::Image, 4> sides;
    std::array<std::string, 4> sideChunks;
    /// The atlas was found and decoded. Without it there is nothing to bake:
    /// the indoor sets of the game name no atlas at all.
    bool ready = false;
};

/// Reads the terrain texture set of `map` and decodes the pictures a bake
/// needs. The record sits in the pack the high bits of main list item 26
/// name, which is the route the renderer takes as well.
[[nodiscard]] Result<TerrainPaint> readTerrainPaint(const map::Map& map, const map::TemplateIndex& templates,
                                                    const ExportContext& context);

/// The landscape as one mesh: a vertex per cell of the height grid at
/// (x, height, z), two triangles per quad wound the way the records wind them
/// (clockwise seen from above, which writeGltf then turns around), normals
/// from the central differences of the neighbouring heights, and a texture
/// coordinate spread over the whole grid, (x / (width - 1), z / (height - 1)),
/// so that one baked picture covers the map. The renderer cuts the same
/// surface into tiles with repeated border vertices to give its culling
/// something to reject; a document has no frustum, so this is one piece.
[[nodiscard]] geometry::Mesh buildTerrainMesh(const map::Terrain& terrain);

/// The albedo of the landscape baked into a square picture of `size` texels a
/// side, with the arithmetic of the terrain shader: a cell whose flags carry
/// bit 1 takes the atlas tile of its palette index, repeating every
/// map::kTerrainTileSpan units, and a cliff face takes the side map its
/// largest 2 bit weight picks, laid along the face and down the world height
/// every map::kTerrainSideSpan units; the four cells around a point are
/// blended bilinearly, which is the soft transition the game shows between
/// two kinds of ground. Sampling and blending run in linear light, as the
/// shader does with its sRGB samplers, and the result is encoded back to
/// sRGB, which is how a glTF viewer reads a base colour map.
///
/// The one bit mask of item 37 plays no part: the renderer does not read it
/// either, and it is no visibility mask (see terrainCoverMask).
[[nodiscard]] Result<image::Image> bakeTerrainAlbedo(const map::Terrain& terrain, const TerrainPaint& paint, u32 size,
                                                     const ProgressCallback& progress = {},
                                                     const CancelToken* cancel = nullptr);

/// The raw cell bytes of the grid as a picture, one texel per cell, row major
/// from z = 0: red the palette index, green the flags, blue the side weights,
/// alpha the cover variant. The same plane the terrain shader reads, written
/// beside a map so that the paint can be rebuilt from the data rather than
/// from the bake.
[[nodiscard]] image::Image terrainCellPlane(const map::Terrain& terrain);

/// The mask of item 37 as a picture of 2 * width by 2 * height texels, a set
/// bit white and a clear bit black. Empty when the map carries no mask.
///
/// It is not a hole mask, and nothing of the geometry hangs on it: on the
/// developer map it is empty while the map still draws, and on Mellow Hills it
/// covers the meadows and avoids the village and the roads, which as holes
/// would take the ground out from under the houses. The reading that holds is
/// vegetation cover, and that is a hypothesis, so the mask goes out as data.
[[nodiscard]] image::Image terrainCoverMask(const map::Terrain& terrain);

/// Where one entity of a map ended up, in the order the entities were walked
/// (every group of the file, every entity of the group).
struct MapEntityPlacement
{
    u32 group = 0;  // index into Map::groups
    u32 entity = 0; // index into the entities of that group
    map::EntityPlacement kind = map::EntityPlacement::Skipped;
    std::string node;       // name of the node it became, empty when it became none
    std::string modelChunk; // the drawable record it draws, empty for none
    f32 scale = 1.0f;
    bool editorHelper = false; // it draws a stand-in of the map editor
};

/// What one map scene came to. Everything here is data about the game rather
/// than a fault: a third of the entities of a map are logic, triggers and
/// spawn markers that name no model at all.
struct MapSceneCounts
{
    size_t entities = 0; // entities of the file, every group
    size_t placed = 0;   // of those, the ones that became a node with a mesh
    size_t markers = 0;  // standing somewhere, drawing nothing
    size_t skipped = 0;  // carrying no position at all
    size_t emptyNodes = 0;
    size_t models = 0; // distinct records read, each written once
    size_t noTemplateId = 0;
    size_t unresolvedTemplate = 0;
    size_t templateWithoutModel = 0;
    size_t modelMissing = 0;
    size_t modelFailed = 0;
    size_t editorHelpers = 0;       // instances drawing a stand-in of the editor
    size_t fromEnvironmentPack = 0; // models taken from the environment pack of the map
    u64 terrainVertices = 0;
    u64 terrainTriangles = 0;
    u64 modelTriangles = 0;    // the geometry as written, every model once
    u64 instanceTriangles = 0; // what the copies add up to, which is what a viewer draws
};

/// A map turned into a document: the landscape and every model it places
/// once, with a node per copy over them.
struct MapGltfScene
{
    GltfScene scene;
    MapSceneCounts counts;
    TerrainPaint paint;
    std::vector<MapEntityPlacement> placements; // one per entity, in walk order
    /// The bake, empty when ExportOptions::mapTerrainTexture is zero or the
    /// texture set of the map holds no atlas.
    std::shared_ptr<const image::Image> terrainAlbedo;
    /// The state of the structure pieces no stage sets (ExportOptions::mapStructureState).
    int structureState = kExportedState;
    /// The states ExportOptions::mapStage gives the pieces; empty for none.
    map::StageStates stage;
    /// The helper boxes kept (ExportOptions::helperBoxes): the stand-in goes
    /// out where a piece names it, and the report names it.
    bool helperBoxes = false;
    /// Without them, the models of helper boxes alone the entities name
    /// (helperBoxModels): no entity goes out with one, and the report names
    /// none.
    std::set<std::string> leftOut;
};

/// Builds the scene of one map: the landscape as one mesh with its baked
/// albedo, every model the entities resolve to written once as a group of
/// slots, and one node per placed entity carrying the instance matrix of the
/// records (map::instanceMatrix, the same arithmetic the viewport places a
/// map with). A model that rides a skeleton goes out in its rest pose without
/// a skin and without clips, the way the viewport draws a character standing
/// on a map. Nothing of the water reaches the scene: the level of a map that
/// carries none is inferred, and an inference has no place in geometry.
///
/// Shared with the tests, which check the scene before it ever reaches a file.
[[nodiscard]] Result<MapGltfScene> buildMapGltfScene(const map::Map& map, const map::TemplateIndex& templates,
                                                     const ExportContext& context, const ExportOptions& options,
                                                     std::vector<std::string>& warnings,
                                                     const ProgressCallback& progress = {},
                                                     const CancelToken* cancel = nullptr);

/// The report of a map beside its scene: the map itself, the lighting of its
/// environment preset as the record stores it, the water (read or inferred),
/// the counts above and every entity with the fields map_report resolves.
[[nodiscard]] json::Value mapSceneToJson(const map::Map& map, const map::TemplateIndex& templates,
                                         const MapGltfScene& built, const ExportContext& context);

/// The side-car of the landscape: the grid, the texture set with its palette
/// table, the rule the paint follows and the files the raw cell data went to.
/// `albedo`, `cells` and `cover` are the file names as written beside it.
[[nodiscard]] json::Value terrainToJson(const map::Terrain& terrain, const TerrainPaint& paint, u32 bakeSize,
                                        const std::string& albedo, const std::string& cells, const std::string& cover);

/// Writes a map as a glTF 2.0 scene of its landscape and its objects, with
/// the entity report beside it: `<name>.gltf` (or `.glb`) with the pictures
/// of the models named after their records, `<name>_terrain.png` (the baked
/// albedo of the landscape), `<name>.terrain.json` with the raw cell data,
/// `<name>.entities.csv` and `<name>.map.json`.
class MapExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "map"; }
    [[nodiscard]] bool accepts(AssetKind kind) const override;
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

} // namespace th::exporter
