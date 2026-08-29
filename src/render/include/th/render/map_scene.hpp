#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/model.hpp>
#include <th/image/image.hpp>
#include <th/map/map.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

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
    /// One quad at the water level over the whole grid; empty when no cell of
    /// the map lies under that level.
    geometry::Mesh water;
    /// Colour of the fallback shading: a ramp from the lowest cell of the map
    /// to the highest, looked up by the u coordinate of a terrain vertex. The
    /// texture set of the map names its own maps, but how their atlas is laid
    /// out is not known, so the tint stands in for it and says nothing it
    /// cannot back up.
    image::Image palette;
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

/// Turns the height grid of a map into tiles and, when part of the map lies
/// under the water level, a water quad. One cell of the grid is one game unit
/// on both horizontal axes and its height is the y of the vertex: entity
/// positions of the same map land on this surface, which is how the units are
/// known. Normals come from the height differences of the neighbouring cells
/// over the whole grid, so the tiles agree along their shared borders.
[[nodiscard]] MapScene buildMapScene(const map::Map& map);

/// Uploads the tiles and the water plane of `built` and appends them to
/// `scene`, noting on every tile the item it became. Needs the OpenGL context
/// to be current. The tiles share one palette texture. Terrain items are left
/// unpickable: the pick ids of a map belong to its entities.
[[nodiscard]] Status uploadMapScene(MapScene& built, Scene& scene);

/// The fallback ramp on its own: kTerrainRampSteps texels wide and one high,
/// dark green low ground through olive and rock to pale stone at the top.
[[nodiscard]] image::Image terrainPalette();

} // namespace th::render
