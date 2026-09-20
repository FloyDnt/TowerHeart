// The terrain builder of a map: the pure part on a grid written out by hand,
// and the landscape of a real map rendered offscreen. The [gl] tests skip
// themselves when the machine cannot create an OpenGL 4.5 context.

#include "gl_fixture.hpp"
#include "map_fixture.hpp"

#include <th/image/image.hpp>
#include <th/map/map.hpp>
#include <th/map/texture_set.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/renderer.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

/// Grid of the pure tests: a plane h = x + 2z with one raised cell at (1, 1),
/// so the height differences along x and along z differ and one cell breaks
/// the plane. The raw value of a cell is 32 times its height (see
/// TerrainCell::height), which keeps every number here a whole one.
constexpr u32 kGrid = 4;
constexpr f32 kHeights[kGrid][kGrid] = {
    // x = 0    1    2    3
    {0.0f, 1.0f, 2.0f, 3.0f}, // z = 0
    {2.0f, 8.0f, 4.0f, 5.0f}, // z = 1
    {4.0f, 5.0f, 6.0f, 7.0f}, // z = 2
    {6.0f, 7.0f, 8.0f, 9.0f}, // z = 3
};

/// A map with no water level whose grid holds one carved bed: a square of
/// kBasinGrid cells of land with a hollow of kBasinBed by kBasinBed painted as
/// a bank. Large enough to pass map::kWaterBasinMinCells.
constexpr u32 kBasinGrid = 48;
constexpr u32 kBasinBed = 20;

map::Map basinMap(bool storeLevel)
{
    map::Map m;
    m.mapId = "SYNTHETIC BASIN";
    m.width = m.terrain.width = kBasinGrid;
    m.height = m.terrain.height = kBasinGrid;
    m.terrain.hasWaterLevel = storeLevel;
    m.terrain.cells.resize(static_cast<size_t>(kBasinGrid) * kBasinGrid);
    for (u32 z = 0; z < kBasinGrid; ++z) {
        for (u32 x = 0; x < kBasinGrid; ++x) {
            map::TerrainCell& cell = m.terrain.cells[static_cast<size_t>(z) * kBasinGrid + x];
            const bool bed = x >= 10 && x < 10 + kBasinBed && z >= 10 && z < 10 + kBasinBed;
            cell.rawHeight = bed ? 320 : 640; // heights 10 and 20
            cell.flags = 0x2;
            cell.paletteIndex = bed ? map::kBankTiles[0] : 0;
        }
    }
    return m;
}

map::Map syntheticMap(f32 waterLevel)
{
    map::Map m;
    m.mapId = "SYNTHETIC";
    m.width = m.terrain.width = kGrid;
    m.height = m.terrain.height = kGrid;
    m.terrain.waterLevel = waterLevel;
    m.terrain.hasWaterLevel = true;
    m.terrain.cells.resize(static_cast<size_t>(kGrid) * kGrid);
    for (u32 z = 0; z < kGrid; ++z) {
        for (u32 x = 0; x < kGrid; ++x) {
            m.terrain.cells[static_cast<size_t>(z) * kGrid + x].rawHeight =
                static_cast<u16>(kHeights[z][x] * 32.0f + 0.5f);
        }
    }
    return m;
}

const geometry::Vertex& vertexAt(const render::TerrainTile& tile, u32 x, u32 z)
{
    const geometry::Vertex* found = nullptr;
    for (const geometry::Vertex& v : tile.mesh.vertices) {
        if (v.position.x == static_cast<f32>(x) && v.position.z == static_cast<f32>(z)) {
            found = &v;
            break;
        }
    }
    INFO("vertex at " << x << ", " << z);
    REQUIRE(found != nullptr);
    return *found;
}

/// Relative luminance of an RGBA8 pixel, the value the height correlation is
/// measured on.
f64 luminance(const Bytes& rgba, size_t pixel)
{
    return 0.2126 * rgba[pixel * 4] + 0.7152 * rgba[pixel * 4 + 1] + 0.0722 * rgba[pixel * 4 + 2];
}

f64 correlation(const std::vector<f64>& a, const std::vector<f64>& b)
{
    REQUIRE(a.size() == b.size());
    f64 meanA = 0.0;
    f64 meanB = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        meanA += a[i];
        meanB += b[i];
    }
    meanA /= static_cast<f64>(a.size());
    meanB /= static_cast<f64>(b.size());
    f64 covariance = 0.0;
    f64 varianceA = 0.0;
    f64 varianceB = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        const f64 da = a[i] - meanA;
        const f64 db = b[i] - meanB;
        covariance += da * db;
        varianceA += da * da;
        varianceB += db * db;
    }
    const f64 divisor = std::sqrt(varianceA * varianceB);
    return divisor > 0.0 ? covariance / divisor : 0.0;
}

std::filesystem::path slaveCamp(const std::filesystem::path& root)
{
    return root / "Maps" / "domain_01" / "Sub 01 - Slave Camp" / "SlaveCamp.omp";
}

} // namespace

TEST_CASE("the terrain of a grid becomes tiles that share their border", "[render][map]")
{
    const map::Map source = syntheticMap(4.0f);
    const render::MapScene built = render::buildMapScene(source);

    // three quads on each axis, so the cut stops at three tiles and every tile
    // is one quad: four vertices, two triangles
    CHECK(built.tilesX == 3);
    CHECK(built.tilesZ == 3);
    REQUIRE(built.tiles.size() == 9);
    CHECK(built.minHeight == Approx(0.0f));
    CHECK(built.maxHeight == Approx(9.0f));
    CHECK(built.width == kGrid);
    CHECK(built.height == kGrid);

    for (const render::TerrainTile& tile : built.tiles) {
        CHECK(tile.mesh.vertices.size() == 4);
        CHECK(tile.mesh.indices == std::vector<u32>{0, 1, 2, 1, 3, 2});
        CHECK(tile.mesh.layout.stride == 32);
        CHECK(tile.mesh.space == geometry::Space::Game);
        CHECK(tile.cellX == tile.gridX);
        CHECK(tile.cellZ == tile.gridZ);
        // the four corners of the quad the tile covers, heights included
        for (u32 dz = 0; dz < 2; ++dz) {
            for (u32 dx = 0; dx < 2; ++dx) {
                const u32 x = tile.cellX + dx;
                const u32 z = tile.cellZ + dz;
                const geometry::Vertex& v = vertexAt(tile, x, z);
                CHECK(v.position.y == Approx(kHeights[z][x]));
            }
        }
    }
    CHECK(built.vertexCount() == 9 * 4 + 4); // the water quad comes on top
    CHECK(built.triangleCount() == 9 * 2 + 2);

    // the first vertex of a tile is its lowest corner and the winding of the
    // two triangles runs clockwise seen from above
    const render::TerrainTile& first = built.tiles.front();
    CHECK(first.mesh.vertices[0].position.x == Approx(0.0f));
    CHECK(first.mesh.vertices[0].position.z == Approx(0.0f));
    CHECK(first.mesh.vertices[1].position.x == Approx(1.0f));
    CHECK(first.mesh.vertices[1].position.z == Approx(0.0f));
    CHECK(first.mesh.vertices[2].position.x == Approx(0.0f));
    CHECK(first.mesh.vertices[2].position.z == Approx(1.0f));

    SECTION("the border vertices of two neighbouring tiles are the same points")
    {
        for (const render::TerrainTile& tile : built.tiles) {
            for (const render::TerrainTile& other : built.tiles) {
                if (other.gridX != tile.gridX + 1 || other.gridZ != tile.gridZ) {
                    continue;
                }
                for (u32 dz = 0; dz < 2; ++dz) {
                    const geometry::Vertex& mine = vertexAt(tile, tile.cellX + 1, tile.cellZ + dz);
                    const geometry::Vertex& theirs = vertexAt(other, other.cellX, other.cellZ + dz);
                    CHECK(mine.position.y == Approx(theirs.position.y));
                    CHECK(mine.normal.x == Approx(theirs.normal.x));
                    CHECK(mine.normal.y == Approx(theirs.normal.y));
                    CHECK(mine.normal.z == Approx(theirs.normal.z));
                    CHECK(mine.uv.x == Approx(theirs.uv.x));
                }
            }
        }
    }

    SECTION("normals follow the height differences of the neighbouring cells")
    {
        // (0, 0) sits in the corner, so both differences are one sided:
        // dx = 1 - 0, dz = 2 - 0 over one cell
        const glm::vec3 corner = glm::normalize(glm::vec3(-1.0f, 1.0f, -2.0f));
        const geometry::Vertex& v00 = vertexAt(built.tiles.front(), 0, 0);
        CHECK(v00.normal.x == Approx(corner.x));
        CHECK(v00.normal.y == Approx(corner.y));
        CHECK(v00.normal.z == Approx(corner.z));

        // (2, 1) has neighbours on both sides: dx = (5 - 8) / 2, dz = (6 - 2) / 2
        const glm::vec3 inner = glm::normalize(glm::vec3(1.5f, 1.0f, -2.0f));
        const geometry::Vertex& v21 = vertexAt(built.tiles[1], 2, 1);
        CHECK(v21.normal.x == Approx(inner.x));
        CHECK(v21.normal.y == Approx(inner.y));
        CHECK(v21.normal.z == Approx(inner.z));

        // (1, 1) is the raised cell: dx = (4 - 2) / 2, dz = (5 - 1) / 2
        const glm::vec3 bump = glm::normalize(glm::vec3(-1.0f, 1.0f, -2.0f));
        const geometry::Vertex& v11 = vertexAt(built.tiles.front(), 1, 1);
        CHECK(v11.normal.x == Approx(bump.x));
        CHECK(v11.normal.y == Approx(bump.y));
        CHECK(v11.normal.z == Approx(bump.z));
    }

    SECTION("the ramp coordinate runs from the lowest cell to the highest")
    {
        const f32 step = 1.0f / static_cast<f32>(render::kTerrainRampSteps);
        CHECK(vertexAt(built.tiles.front(), 0, 0).uv.x == Approx(0.5f * step));
        CHECK(vertexAt(built.tiles.back(), 3, 3).uv.x == Approx(1.0f - 0.5f * step));
        CHECK(vertexAt(built.tiles.front(), 0, 0).uv.y == Approx(0.5f));

        const image::Image ramp = render::terrainPalette();
        CHECK(ramp.width == render::kTerrainRampSteps);
        CHECK(ramp.height == 1);
        REQUIRE(ramp.levels.size() == 1);
        // low ground is darker than high ground, which is what the height
        // tinting of the fallback is for
        CHECK(ramp.levels[0].data[1] < ramp.levels[0].data[(render::kTerrainRampSteps - 1) * 4 + 1]);
    }

    SECTION("the water plane covers the grid at the water level")
    {
        REQUIRE(built.hasWater());
        CHECK(built.submergedCells == 5); // the first row and the 2 of the second lie under 4
        CHECK(built.water.vertices.size() == 4);
        CHECK(built.water.indices.size() == 6);
        for (const geometry::Vertex& v : built.water.vertices) {
            CHECK(v.position.y == Approx(4.0f));
            CHECK(v.normal.y == Approx(1.0f));
        }
        CHECK(built.water.vertices[3].position.x == Approx(3.0f));
        CHECK(built.water.vertices[3].position.z == Approx(3.0f));
        CHECK(built.boundsMin == glm::vec3(0.0f, 0.0f, 0.0f));
        CHECK(built.boundsMax == glm::vec3(3.0f, 9.0f, 3.0f));
    }
}

TEST_CASE("a map whose ground never reaches the water level gets no water plane", "[render][map]")
{
    const render::MapScene dry = render::buildMapScene(syntheticMap(0.0f));
    CHECK(dry.submergedCells == 0);
    CHECK_FALSE(dry.hasWater());
    CHECK(dry.triangleCount() == 9 * 2);
    // the box still reaches the highest cell and starts at the lowest
    CHECK(dry.boundsMin.y == Approx(0.0f));
    CHECK(dry.boundsMax.y == Approx(9.0f));
}

TEST_CASE("a map without a water level gets a quad over every basin", "[render][map]")
{
    const render::MapScene built = render::buildMapScene(basinMap(false));
    CHECK_FALSE(built.hasWater()); // the level plane belongs to field 36 alone
    REQUIRE(built.basins.size() == 1);
    const render::WaterBasinQuad& quad = built.basins[0];
    CHECK(quad.basin.cells == kBasinBed * kBasinBed);
    CHECK(quad.basin.level == Approx(10.0f));

    // the quad covers the bed and sits one grid step over it, so the flat bed
    // does not fight it for depth
    REQUIRE(quad.mesh.vertices.size() == 4);
    for (const geometry::Vertex& v : quad.mesh.vertices) {
        CHECK(v.position.y == Approx(10.0f + render::kWaterBasinLift));
        CHECK(v.normal.y == Approx(1.0f));
    }
    CHECK(quad.mesh.vertices[0].position.x == Approx(10.0f));
    CHECK(quad.mesh.vertices[0].position.z == Approx(10.0f));
    CHECK(quad.mesh.vertices[3].position.x == Approx(29.0f));
    CHECK(quad.mesh.vertices[3].position.z == Approx(29.0f));
    CHECK(built.triangleCount() == 47 * 47 * 2 + 2);
    CHECK(built.vertexCount() == 51 * 51 + 4);
}

TEST_CASE("a stored water level leaves no room for an inferred basin", "[render][map]")
{
    // the same grid, this time with field 36 in the file: the two never mix
    const render::MapScene built = render::buildMapScene(basinMap(true));
    CHECK(built.basins.empty());
    CHECK_FALSE(built.hasWater()); // the stored level is zero, nothing is under it
}

TEST_CASE("a grid the file does not carry produces no tiles", "[render][map]")
{
    map::Map empty;
    empty.terrain.width = 512;
    empty.terrain.height = 512; // no cells behind the size
    const render::MapScene built = render::buildMapScene(empty);
    CHECK(built.tiles.empty());
    CHECK(built.triangleCount() == 0);
}

TEST_CASE("the landscape of SlaveCamp matches its height grid", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<map::Map> loaded = map::loadMap(slaveCamp(root));
    REQUIRE(loaded);
    const map::Terrain& terrain = loaded->terrain;
    REQUIRE(terrain.width == 512);
    REQUIRE(terrain.height == 512);

    render::MapScene built = render::buildMapScene(*loaded);
    CHECK(built.tiles.size() == 16);
    // 511 quads on each axis, two triangles each, plus the water quad
    CHECK(built.triangleCount() == 511 * 511 * 2 + 2);
    // the tiles repeat the vertices of their three shared columns and rows
    CHECK(built.vertexCount() == 515 * 515 + 4);
    CHECK(built.minHeight == Approx(10.5f));
    CHECK(built.maxHeight == Approx(56.65625f));
    CHECK(built.waterLevel == Approx(16.0f));
    CHECK(built.submergedCells == 234);
    CHECK(built.boundsMin == glm::vec3(0.0f, 10.5f, 0.0f));
    CHECK(built.boundsMax.x == Approx(511.0f));
    CHECK(built.boundsMax.z == Approx(511.0f));

    REQUIRE(gl.context().makeCurrent());
    render::Renderer& renderer = gl.renderer();
    render::Scene scene;
    scene.showGrid = false;
    // black, so a pixel the landscape does not cover is told apart from the
    // darkest colour of the ramp under its lighting
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(scene.items.size() == 17); // sixteen tiles and the water
    REQUIRE(built.waterItem == 16);

    constexpr u32 kSize = 256;
    render::Camera camera;
    camera.setProjectionMode(render::Camera::Projection::Orthographic);
    camera.framePreset(render::Camera::Preset::Top, built.boundsMin, built.boundsMax);
    // exactly the grid, so a frame pixel and a cell of the map are the same
    // place: the frame covers x and z from 0 to 511 at an aspect of one
    camera.setOrthoHeight(static_cast<float>(terrain.width - 1));
    camera.setDistance(2000.0f);
    camera.setClip(1.0f, 4000.0f);

    const Result<Bytes> plan = renderer.renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(plan);
    CHECK(writeTga(renderDumpDir() / "slavecamp_top.tga", kSize, kSize, *plan));

    // the frame and the grid are both averaged into blocks before they are
    // compared: the top preset stops a degree short of straight down (the
    // clamp that keeps the up vector usable), so a tall cell lands about one
    // cell away from where a true plan view would put it
    constexpr u32 kBlocks = 64;
    constexpr u32 kBlockPixels = kSize / kBlocks;
    const size_t blocks = static_cast<size_t>(kBlocks) * kBlocks;
    std::vector<f64> frame(blocks, 0.0);
    // the grid as it is, and read three ways it must not be: axes swapped and
    // mirrored on either axis. They are the control the threshold is set by.
    std::vector<f64> grid(blocks, 0.0);
    std::vector<f64> swapped(blocks, 0.0);
    std::vector<f64> mirroredX(blocks, 0.0);
    std::vector<f64> mirroredZ(blocks, 0.0);
    for (u32 row = 0; row < kSize; ++row) {
        for (u32 col = 0; col < kSize; ++col) {
            const size_t block = static_cast<size_t>(row / kBlockPixels) * kBlocks + col / kBlockPixels;
            frame[block] += luminance(*plan, static_cast<size_t>(row) * kSize + col);
        }
    }
    const u32 cellsPerBlock = terrain.width / kBlocks;
    const auto blockOf = [&](u32 x, u32 z) {
        return static_cast<size_t>(z / cellsPerBlock) * kBlocks + x / cellsPerBlock;
    };
    for (u32 z = 0; z < terrain.height; ++z) {
        for (u32 x = 0; x < terrain.width; ++x) {
            const auto h = static_cast<f64>(terrain.at(x, z).height());
            grid[blockOf(x, z)] += h;
            swapped[blockOf(z, x)] += h;
            mirroredX[blockOf(terrain.width - 1 - x, z)] += h;
            mirroredZ[blockOf(x, terrain.height - 1 - z)] += h;
        }
    }
    const f64 fit = correlation(frame, grid);
    const f64 control =
        std::max({correlation(frame, swapped), correlation(frame, mirroredX), correlation(frame, mirroredZ)});
    // the shading is a height ramp under a lambert term, so a block that is
    // higher on the grid is brighter on the frame unless the mesh puts it
    // somewhere else. The ramp is not linear in the height and the lambert
    // term follows the slope, so the right answer measures 0.84 rather than
    // one; the best scoring wrong reading of the same frame (mirrored along x)
    // measures 0.43, because most of this map is one flat plain and a mirror
    // leaves that part where it was. The two thresholds sit between the pair:
    // a wrong tile order, a swapped axis or a mirrored row lands at the
    // control end of the gap.
    INFO("height correlation " << fit << ", best wrong reading " << control);
    CHECK(fit > 0.75);
    CHECK(fit - control > 0.35);

    // the plan view is the landscape and nothing else: every pixel of the
    // frame is covered by it
    size_t background = 0;
    for (size_t i = 0; i < static_cast<size_t>(kSize) * kSize; ++i) {
        if (luminance(*plan, i) < 8.0) {
            ++background;
        }
    }
    CHECK(background == 0);
}

TEST_CASE("SlaveCamp's own camera is not the one that would frame its box", "[map][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<map::Map> loaded = map::loadMap(slaveCamp(root));
    REQUIRE(loaded);
    const render::MapScene built = render::buildMapScene(*loaded);

    const glm::vec3 filePosition(loaded->cameraPosition.x, loaded->cameraPosition.y, loaded->cameraPosition.z);
    const glm::vec3 fileForward =
        loaded->cameraForward.x == 0.0f && loaded->cameraForward.y == 0.0f && loaded->cameraForward.z == 0.0f
            ? glm::vec3(0.0f, 0.0f, 1.0f)
            : glm::normalize(glm::vec3(loaded->cameraForward.x, loaded->cameraForward.y, loaded->cameraForward.z));

    render::Camera fromBox;
    fromBox.setMode(render::Camera::Mode::Fly);
    fromBox.frame(built.boundsMin, built.boundsMax);

    // the map maker's chosen shot, not a guess centred on the landscape box:
    // this is the whole point of opening a map with the file's own camera
    // rather than 7.2's box frame, so the two have to disagree by a wide margin
    CHECK(glm::distance(filePosition, fromBox.position()) > 50.0f);

    render::Camera fromFile;
    fromFile.setMode(render::Camera::Mode::Fly);
    fromFile.setPosition(filePosition);
    fromFile.setLookDirection(fileForward);
    CHECK(fromFile.forward().x == Approx(fileForward.x).margin(1e-4f));
    CHECK(fromFile.forward().y == Approx(fileForward.y).margin(1e-4f));
    CHECK(fromFile.forward().z == Approx(fileForward.z).margin(1e-4f));

    // inside the map's own footprint and near the ground it stands over: a
    // director's shot of one place in the camp, not a box-centred guess
    // floating outside it (298.22, 28.64, 143.74 against bounds 0..511,
    // 10.5..56.66, 0..511 on this map)
    CHECK(filePosition.x > built.boundsMin.x);
    CHECK(filePosition.x < built.boundsMax.x);
    CHECK(filePosition.z > built.boundsMin.z);
    CHECK(filePosition.z < built.boundsMax.z);
    CHECK(filePosition.y > built.boundsMin.y - 5.0f);
    CHECK(filePosition.y < built.boundsMax.y + 5.0f);
    // looking down at that ground rather than up at the sky: the signature of
    // an establishing shot, not aimed at the box centre the way frame() would
    CHECK(fileForward.y < -0.3f);
}

TEST_CASE("terrain cells answer their texture fields", "[map]")
{
    map::TerrainCell cell;
    // bit 1 of the flags tells ground from cliff; the other bits do not
    cell.flags = 0x2;
    CHECK(cell.ground());
    cell.flags = 0xA;
    CHECK(cell.ground());
    cell.flags = 0x0;
    CHECK_FALSE(cell.ground());
    cell.flags = 0x8;
    CHECK_FALSE(cell.ground());

    // the four one hot weight bytes the maps store, and a tie
    cell.sideWeights = 0x03;
    CHECK(cell.sideIndex() == 0);
    cell.sideWeights = 0x0C;
    CHECK(cell.sideIndex() == 1);
    cell.sideWeights = 0x30;
    CHECK(cell.sideIndex() == 2);
    cell.sideWeights = 0xC0;
    CHECK(cell.sideIndex() == 3);
    cell.sideWeights = 0x00;
    CHECK(cell.sideIndex() == 0); // no weight at all falls back to B1
    cell.sideWeights = 0xCC;
    CHECK(cell.sideIndex() == 1); // a tie goes to the earlier slot

    map::Terrain terrain;
    terrain.width = 4;
    terrain.height = 2;
    // 8 x 4 samples, one byte per row of eight, low bit first
    terrain.coverMask = {0x01, 0x80, 0x00, 0x10};
    CHECK(terrain.coverBit(0, 0));
    CHECK_FALSE(terrain.coverBit(1, 0));
    CHECK(terrain.coverBit(7, 1));
    CHECK(terrain.coverBit(4, 3));
    CHECK_FALSE(terrain.coverBit(8, 0)); // outside the sample grid
    CHECK_FALSE(terrain.coverBit(0, 4));
    map::Terrain bare;
    bare.width = 4;
    bare.height = 2;
    CHECK_FALSE(bare.coverBit(0, 0)); // no mask at all answers false
}

TEST_CASE("the cell plane of a map scene carries the raw texture bytes", "[render][map]")
{
    map::Map source = syntheticMap(0.0f);
    map::TerrainCell& painted = source.terrain.cells[5]; // cell (1, 1)
    painted.paletteIndex = 7;
    painted.flags = 0x2;
    painted.sideWeights = 0x0C;
    painted.coverVariant = 1;

    const render::MapScene built = render::buildMapScene(source);
    const image::Image& cells = built.terrain.cells;
    REQUIRE_FALSE(cells.empty());
    CHECK(cells.width == kGrid);
    CHECK(cells.height == kGrid);
    CHECK(cells.format == image::PixelFormat::Rgba8);
    REQUIRE(cells.levels.size() == 1);
    const Bytes& data = cells.levels[0].data;
    REQUIRE(data.size() == static_cast<size_t>(kGrid) * kGrid * 4);
    CHECK(data[5 * 4 + 0] == 7);
    CHECK(data[5 * 4 + 1] == 0x2);
    CHECK(data[5 * 4 + 2] == 0x0C);
    CHECK(data[5 * 4 + 3] == 1);
    CHECK(data[0] == 0); // an untouched cell stays zero on every plane
    CHECK_FALSE(built.terrain.ready);
}

TEST_CASE("the texture fields of SlaveCamp match the survey", "[map][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<map::Map> loaded = map::loadMap(slaveCamp(root));
    REQUIRE(loaded);
    const map::Terrain& terrain = loaded->terrain;
    REQUIRE(terrain.cells.size() == 512 * 512);

    // the numbers below were measured by the stage one survey scripts over the
    // raw bytes, independently of this parser
    std::array<size_t, 16> palette{};
    std::array<size_t, 4> side{};
    size_t ground = 0;
    for (const map::TerrainCell& cell : terrain.cells) {
        ++palette[cell.paletteIndex];
        ++side[cell.sideIndex()];
        if (cell.ground()) {
            ++ground;
        }
    }
    CHECK(palette[0] == 235138); // grass, the untouched default
    CHECK(palette[7] == 18321);  // "Forest B", the floor of the camp
    CHECK(palette[9] == 1612);   // "river bank to dirt"
    CHECK(palette[15] == 0);     // the black tile is never painted here
    CHECK(ground == 242897);
    CHECK(512 * 512 - ground == 19247); // the cliff faces of the bowl
    CHECK(side[0] == 259977);
    CHECK(side[1] == 2160); // canyon walls painted with the second side set
    CHECK(side[2] == 7);
    CHECK(side[3] == 0);

    // item 37: 2 * width x 2 * height one bit samples, 36 661 of them set
    REQUIRE(terrain.coverMask.size() == 512 * 512 / 2);
    size_t bits = 0;
    for (u32 sz = 0; sz < 1024; ++sz) {
        for (u32 sx = 0; sx < 1024; ++sx) {
            bits += terrain.coverBit(sx, sz) ? 1 : 0;
        }
    }
    CHECK(bits == 36661);
    CHECK(terrain.coverBit(562, 229)); // inside the western field patch
    CHECK_FALSE(terrain.coverBit(0, 0));
}

TEST_CASE("the terrain texture set of an environment pack parses", "[map][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Env Halfling - Work Camp.prp");
    REQUIRE(pack);
    const Result<map::TerrainTextureSet> set = map::parseTerrainTextureSet(*pack);
    REQUIRE(set);
    CHECK(set->chunk == "[4878]TS\\0");
    CHECK(set->name == "Terrain Textures Workcamp");
    CHECK(set->atlasColour.chunk == "[TERRAINTEXTURES_HALFLING_MAIN]TX\\4");
    CHECK(set->atlasColour.name == "TexC_NEW copy.dds");
    CHECK(set->atlasNormal.chunk == "[TERRAINTEXTURES_HALFLING_MAIN]TX\\9");
    CHECK(set->sideColour[0].chunk == "[TERRAINTEXTURES_HALFLING_MAIN]TX\\0"); // TextB1, the rock face
    CHECK(set->sideColour[1].chunk == "[TERRAINTEXTURES_HALFLING_MAIN]TX\\1"); // B2
    // B3 and B4 are stored as names only
    CHECK(set->sideColour[2].chunk.empty());
    CHECK(set->sideColour[2].name == "Cliff3");
    CHECK(set->sideColour[3].empty()); // field 51 is an empty byte in this set
    CHECK(set->sideNormal[3].name == "cliff4_colour_v003 _nm.dds");
    CHECK(set->soil.chunk == "[TERRAINTEXTURES_HALFLING_MAIN]TX\\24");
    CHECK(set->minimap == "1048_map_halfling.BMP");

    // the 64 rows of the palette table: sixteen tiles, then the same sixteen
    // with a vegetation cover definition, then spare rows
    REQUIRE(set->entries.size() == 64);
    CHECK(set->entries[0].name == "Grass");
    CHECK(set->entries[2].name == "Path");
    CHECK(set->entries[10].name == "Rock");
    CHECK(set->entries[15].name == "Black");
    CHECK(set->entries[15].tile == 15);
    CHECK_FALSE(set->entries[0].hasCover);
    CHECK(set->entries[16].name == "Grass_SOIL");
    CHECK(set->entries[16].tile == 0);
    CHECK(set->entries[16].hasCover);
    CHECK(set->entries[17].tile == 1);
    CHECK(set->entries[23].name == "Forest B");
    CHECK(set->entries[23].tile == 7);
    CHECK(set->entries[36].name == "noname");

    // the cover of the grass row: two grasses and a blue flower, small meshes
    // of the halfling terrain namespace, faded between 12 and 24 units
    REQUIRE(set->entries[16].cover.size() == 3);
    const map::TerrainCoverItem& grass = set->entries[16].cover[0];
    CHECK(grass.mesh.chunk == "[TERRAINTEXTURES_HALFLING_MAIN]MESH\\3");
    CHECK(grass.mesh.name == "grass_big_Soilcover");
    CHECK(grass.label == "grass_big");
    CHECK(grass.weight == Approx(1.0f));
    CHECK(grass.fadeStart == Approx(12.0f));
    CHECK(grass.fadeEnd == Approx(24.0f));
    CHECK(grass.sizeMin == Approx(1.0f));
    CHECK(grass.sizeMax == Approx(1.2f));
    CHECK(grass.colorVariation == 13889022u);
    const map::TerrainCoverItem& flower = set->entries[16].cover[2];
    CHECK(flower.label == "blueflower");
    CHECK(flower.weight == Approx(0.3f));
    CHECK(flower.colorVariation == 0xFFFFFFFFu);
    CHECK(set->entries[16].coverPerSquareMeter == 7);
    CHECK(set->entries[16].coverProbability == 60);
    CHECK(set->entries[22].coverPerSquareMeter == 4);
    CHECK(set->entries[22].coverProbability == 50);
    CHECK(set->entries[0].cover.empty());
    // the Work Camp set stores no footstep types; the Halfling set does
    CHECK(set->entries[0].footstepType == 0);
    const Result<container::Pack> halfling = container::Pack::open(root / "Resources" / "Env Halfling.prp");
    REQUIRE(halfling);
    const Result<map::TerrainTextureSet> halflingSet = map::parseTerrainTextureSet(*halfling);
    REQUIRE(halflingSet);
    CHECK(halflingSet->entries[0].footstepType == 1); // Grass
    CHECK(halflingSet->entries[6].footstepType == 7); // Forest A
    CHECK(halflingSet->entries[16].name == "Grass_boterbloem");
    CHECK(halflingSet->entries[16].coverPerSquareMeter == 13);
    CHECK(halflingSet->entries[16].coverProbability == 70);

    // no record of this pack is named Cliff3, so the reference stays a name
    CHECK(map::resolveTextureChunk(*pack, set->sideColour[2]).empty());

    // the Quarry set names its sides b3 / b4 and those records exist, so the
    // name alone resolves; the comparison drops case and extension
    const Result<container::Pack> quarry = container::Pack::open(root / "Resources" / "Env Dwarf - Quarry.prp");
    REQUIRE(quarry);
    const Result<map::TerrainTextureSet> quarrySet = map::parseTerrainTextureSet(*quarry);
    REQUIRE(quarrySet);
    CHECK(quarrySet->sideColour[2].name == "b3");
    CHECK(map::resolveTextureChunk(*quarry, quarrySet->sideColour[2]) == "[TERRAINTEXTURES_DWARF]TX\\2");
    CHECK(map::resolveTextureChunk(*quarry, quarrySet->sideColour[3]) == "[TERRAINTEXTURES_DWARF]TX\\3");
}

TEST_CASE("the terrain of SlaveCamp paints its texture set", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    TemplateFixture& templates = TemplateFixture::instance();
    if (templates.index() == nullptr) {
        SKIP("the template index could not be built: " << templates.failure());
    }
    const Result<map::Map> loaded = map::loadMap(slaveCamp(root));
    REQUIRE(loaded);
    render::MapScene built = render::buildMapScene(*loaded);

    project::PackCache cache;
    CachePacks opener(cache);
    REQUIRE(render::buildTerrainTextures(*loaded, *templates.index(), opener, built));
    REQUIRE(built.terrain.ready);
    CHECK(built.terrain.setName == "Terrain Textures Workcamp");
    CHECK(built.terrain.atlas.width == 2048);
    CHECK(built.terrain.atlas.height == 2048);
    CHECK(built.terrain.sides[0].width == 512);
    CHECK(built.terrain.sides[1].width == 512);
    CHECK(built.terrain.sides[2].empty()); // named Cliff3, which this pack does not hold

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(scene.items.size() == 17);
    CHECK(scene.items.front().material.terrain != nullptr);

    constexpr u32 kSize = 256;
    render::Camera camera;
    camera.setProjectionMode(render::Camera::Projection::Orthographic);
    camera.framePreset(render::Camera::Preset::Top, built.boundsMin, built.boundsMax);
    camera.setOrthoHeight(static_cast<float>(loaded->terrain.width - 1));
    camera.setDistance(2000.0f);
    camera.setClip(1.0f, 4000.0f);
    const Result<Bytes> frame = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(frame);
    CHECK(writeTga(renderDumpDir() / "slavecamp_atlas_top.tga", kSize, kSize, *frame));

    // mean colour of every atlas tile and of the two resolved side textures,
    // out of the same pictures the shader samples
    const Result<Bytes> atlasRgba = image::toRgba8(built.terrain.atlas);
    REQUIRE(atlasRgba);
    std::array<glm::dvec3, 16> tileMean{};
    const u32 tile = built.terrain.atlas.width / map::kAtlasTilesPerSide;
    for (u32 t = 0; t < 16; ++t) {
        glm::dvec3 sum(0.0);
        size_t count = 0;
        for (u32 y = (t / 4) * tile; y < (t / 4 + 1) * tile; y += 8) {
            for (u32 x = (t % 4) * tile; x < (t % 4 + 1) * tile; x += 8) {
                const size_t o = (static_cast<size_t>(y) * built.terrain.atlas.width + x) * 4;
                sum += glm::dvec3((*atlasRgba)[o], (*atlasRgba)[o + 1], (*atlasRgba)[o + 2]);
                ++count;
            }
        }
        tileMean[t] = sum / static_cast<f64>(count);
    }
    std::array<glm::dvec3, 4> sideMean;
    sideMean.fill(glm::dvec3(128.0)); // the neutral grey of an empty slot
    for (size_t side = 0; side < built.terrain.sides.size(); ++side) {
        const image::Image& picture = built.terrain.sides[side];
        if (picture.empty()) {
            continue;
        }
        const Result<Bytes> rgba = image::toRgba8(picture);
        REQUIRE(rgba);
        glm::dvec3 sum(0.0);
        size_t count = 0;
        for (size_t o = 0; o + 3 < rgba->size(); o += 4 * 16) {
            sum += glm::dvec3((*rgba)[o], (*rgba)[o + 1], (*rgba)[o + 2]);
            ++count;
        }
        sideMean[side] = sum / static_cast<f64>(count);
    }

    // the frame against the class picture of the cell fields, both averaged
    // into blocks; a control reads the palette out of the flags nibble, which
    // is what the format note used to claim, and a second control mirrors the
    // right classes along x
    constexpr u32 kBlocks = 128;
    constexpr u32 kBlockPixels = kSize / kBlocks;
    const size_t blocks = static_cast<size_t>(kBlocks) * kBlocks;
    std::vector<f64> frameChannels(blocks * 3, 0.0);
    for (u32 row = 0; row < kSize; ++row) {
        for (u32 col = 0; col < kSize; ++col) {
            const size_t block = static_cast<size_t>(row / kBlockPixels) * kBlocks + col / kBlockPixels;
            const size_t o = (static_cast<size_t>(row) * kSize + col) * 4;
            for (size_t c = 0; c < 3; ++c) {
                frameChannels[block * 3 + c] += (*frame)[o + c];
            }
        }
    }
    std::vector<f64> classes(blocks * 3, 0.0);
    std::vector<f64> flagsReading(blocks * 3, 0.0);
    std::vector<f64> mirrored(blocks * 3, 0.0);
    // blocks where the class picture says anything at all: most of the map is
    // the untouched grass outside the playable bowl, and any reading of any
    // mirror agrees on it, so it would only water the comparison down
    std::vector<bool> informative(blocks, false);
    const map::Terrain& terrain = loaded->terrain;
    const u32 cellsPerBlock = terrain.width / kBlocks;
    for (u32 z = 0; z < terrain.height; ++z) {
        for (u32 x = 0; x < terrain.width; ++x) {
            const map::TerrainCell& cell = terrain.at(x, z);
            const glm::dvec3 expected = cell.ground() ? tileMean[cell.paletteIndex] : sideMean[cell.sideIndex()];
            const glm::dvec3 wrong = tileMean[cell.flags & 15];
            const size_t block = static_cast<size_t>(z / cellsPerBlock) * kBlocks + x / cellsPerBlock;
            const size_t flipped =
                static_cast<size_t>(z / cellsPerBlock) * kBlocks + (terrain.width - 1 - x) / cellsPerBlock;
            if (cell.paletteIndex != 0 || !cell.ground()) {
                informative[block] = true;
                informative[flipped] = true; // the mirror reads it from here
            }
            for (size_t c = 0; c < 3; ++c) {
                classes[block * 3 + c] += expected[static_cast<glm::length_t>(c)];
                flagsReading[block * 3 + c] += wrong[static_cast<glm::length_t>(c)];
                mirrored[flipped * 3 + c] += expected[static_cast<glm::length_t>(c)];
            }
        }
    }
    std::vector<f64> frameOf;
    std::vector<f64> classOf;
    std::vector<f64> flagsOf;
    std::vector<f64> mirrorOf;
    for (size_t block = 0; block < blocks; ++block) {
        if (!informative[block]) {
            continue;
        }
        for (size_t c = 0; c < 3; ++c) {
            frameOf.push_back(frameChannels[block * 3 + c]);
            classOf.push_back(classes[block * 3 + c]);
            flagsOf.push_back(flagsReading[block * 3 + c]);
            mirrorOf.push_back(mirrored[block * 3 + c]);
        }
    }
    const f64 fit = correlation(frameOf, classOf);
    const f64 flagsControl = correlation(frameOf, flagsOf);
    const f64 mirrorControl = correlation(frameOf, mirrorOf);
    // measured on this machine: 3 250 informative blocks, fit 0.770 against
    // 0.465 for the palette read out of the flags nibble (the reading the
    // format note used to claim) and 0.398 for the right classes mirrored
    // along x. The thresholds sit inside those gaps: the fit is not one
    // because the frame is lit (lambert over the slopes) while the class
    // picture is flat colour.
    INFO("blocks " << frameOf.size() / 3 << ", class correlation " << fit << ", flags reading " << flagsControl
                   << ", mirrored " << mirrorControl);
    CHECK(fit > 0.7);
    CHECK(fit - flagsControl > 0.25);
    CHECK(fit - mirrorControl > 0.25);

    // and nothing of the frame is left unpainted
    size_t background = 0;
    for (size_t i = 0; i < static_cast<size_t>(kSize) * kSize; ++i) {
        if (luminance(*frame, i) < 8.0) {
            ++background;
        }
    }
    CHECK(background == 0);
}

TEST_CASE("the water of SlaveCamp fills the hollow of its valley", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<map::Map> loaded = map::loadMap(slaveCamp(root));
    REQUIRE(loaded);
    render::MapScene built = render::buildMapScene(*loaded);
    REQUIRE(built.hasWater());

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(built.waterItem >= 0);

    constexpr u32 kSize = 256;
    render::Camera camera;
    // the pond of this map is a patch of 234 cells around (196, 236); framing
    // the whole map would leave it a few pixels wide
    camera.frame(glm::vec3(170.0f, 10.0f, 205.0f), glm::vec3(225.0f, 30.0f, 270.0f));
    const Result<Bytes> withWater = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(withWater);
    CHECK(writeTga(renderDumpDir() / "slavecamp_water.tga", kSize, kSize, *withWater));

    scene.items[static_cast<size_t>(built.waterItem)].visible = false;
    const Result<Bytes> dry = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(dry);

    size_t covered = 0;
    size_t changed = 0;
    f64 blueShift = 0.0;
    for (size_t i = 0; i < static_cast<size_t>(kSize) * kSize; ++i) {
        if (luminance(*dry, i) >= 8.0) {
            ++covered;
        }
        if ((*withWater)[i * 4] != (*dry)[i * 4] || (*withWater)[i * 4 + 1] != (*dry)[i * 4 + 1] ||
            (*withWater)[i * 4 + 2] != (*dry)[i * 4 + 2]) {
            ++changed;
            const auto blueOf = [](const Bytes& frame, size_t pixel) {
                return static_cast<f64>(frame[pixel * 4 + 2]) - static_cast<f64>(frame[pixel * 4]);
            };
            blueShift += blueOf(*withWater, i) - blueOf(*dry, i);
        }
    }
    const f64 blueGain = changed > 0 ? blueShift / static_cast<f64>(changed) : 0.0;
    INFO("water covers " << changed << " pixels, blue gain " << blueGain);
    // the landscape fills most of the frame; the water covers the 234 cells
    // that lie under its level, which at this angle is about 500 pixels of the
    // 65 536, and it is blended, so the ground under it still reads through
    CHECK(covered > kSize * kSize / 2);
    CHECK(changed > 400);
    // and what changed turned blue: the tint of the water, not a stray pixel
    CHECK(blueGain > 8.0);
}

TEST_CASE("the inferred pond of the Mellow Hills draws over its bed", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<map::Map> loaded = map::loadMap(mapFile(root, "domain_01/Main Domain", "HalflingMain.omp"));
    REQUIRE(loaded);
    CHECK_FALSE(loaded->terrain.hasWaterLevel);

    render::MapScene built = render::buildMapScene(*loaded);
    CHECK_FALSE(built.hasWater());
    REQUIRE(built.basins.size() == 1);
    CHECK(built.basins[0].basin.cells == 763);
    CHECK(built.basins[0].basin.level == Approx(14.375f));

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(scene.items.size() == 17); // sixteen tiles and the one basin
    REQUIRE(built.basins[0].item == 16);

    constexpr u32 kSize = 256;
    render::Camera camera;
    // straight down on the pond, x 267..314 by z 90..131 of the grid
    camera.setProjectionMode(render::Camera::Projection::Orthographic);
    camera.framePreset(render::Camera::Preset::Top, glm::vec3(267.0f, 10.0f, 90.0f), glm::vec3(314.0f, 20.0f, 131.0f));
    camera.setOrthoHeight(56.0f);
    camera.setDistance(500.0f);
    camera.setClip(1.0f, 2000.0f);
    const Result<Bytes> withWater = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(withWater);
    CHECK(writeTga(renderDumpDir() / "halflingmain_pond.tga", kSize, kSize, *withWater));

    scene.items[static_cast<size_t>(built.basins[0].item)].visible = false;
    const Result<Bytes> dry = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(dry);

    size_t changed = 0;
    f64 blueShift = 0.0;
    for (size_t i = 0; i < static_cast<size_t>(kSize) * kSize; ++i) {
        if ((*withWater)[i * 4] != (*dry)[i * 4] || (*withWater)[i * 4 + 1] != (*dry)[i * 4 + 1] ||
            (*withWater)[i * 4 + 2] != (*dry)[i * 4 + 2]) {
            ++changed;
            const auto blueOf = [](const Bytes& frame, size_t pixel) {
                return static_cast<f64>(frame[pixel * 4 + 2]) - static_cast<f64>(frame[pixel * 4]);
            };
            blueShift += blueOf(*withWater, i) - blueOf(*dry, i);
        }
    }
    const f64 blueGain = changed > 0 ? blueShift / static_cast<f64>(changed) : 0.0;
    INFO("the pond covers " << changed << " pixels, blue gain " << blueGain);
    // the pond is framed, so it takes a good part of the picture, and the
    // terrain around it clips the quad rather than the other way round
    CHECK(changed > 4000);
    CHECK(changed < kSize * kSize / 2);
    CHECK(blueGain > 8.0);
}

TEST_CASE("the ground cover of every texture set and the cells that ask for it", "[map][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);

    // every set record of every pack: the pieces of cover and their numbers
    size_t sets = 0;
    size_t coverRows = 0;
    size_t items = 0;
    size_t fadesKept = 0; // fade start 12 and fade end 24
    size_t sizesOrdered = 0;
    size_t meshesFound = 0;
    std::set<std::string> meshChunks;
    std::map<u32, map::TerrainTextureSet> setsById;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<std::shared_ptr<const container::Pack>> pack = installation->packs.open(f.path);
        REQUIRE(pack);
        Result<map::TerrainTextureSet> set = map::parseTerrainTextureSet(**pack);
        if (!set) {
            continue; // a pack without a terrain texture set
        }
        ++sets;
        const u32 packId = (*pack)->header().packId;
        for (const map::TerrainPaletteEntry& row : set->entries) {
            CHECK(row.hasCover == !row.cover.empty());
            coverRows += row.cover.empty() ? 0 : 1;
            for (const map::TerrainCoverItem& item : row.cover) {
                ++items;
                CHECK_FALSE(item.mesh.chunk.empty());
                CHECK_FALSE(item.label.empty());
                fadesKept += item.fadeStart == 12.0f && item.fadeEnd == 24.0f ? 1 : 0;
                sizesOrdered += item.sizeMin <= item.sizeMax ? 1 : 0;
                meshChunks.insert(item.mesh.chunk);
                meshesFound += installation->chunks->file(item.mesh.chunk) != nullptr ? 1 : 0;
            }
        }
        setsById.emplace(packId, std::move(*set));
    }
    CHECK(sets == 27);
    CHECK(coverRows == 145);
    CHECK(items == 406);
    CHECK(fadesKept == 406);
    CHECK(sizesOrdered == 406);
    // the meshes live in the terrain namespace of an environment pack of the
    // same family, which is not always the pack of the set: the set of the
    // gold mine names [TERRAINTEXTURES]MESH pieces its own pack does not hold
    CHECK(meshChunks.size() == 55);
    // the rest name a namespace no pack of the installation carries, the way
    // the dangling references of the models do
    CHECK(meshesFound == 312);

    // the cells: coverVariant 1 asks for the cover of row 16 + palette index
    // of the set of the map, coverVariant 2 for the block after it, which no
    // set of the game fills
    size_t variantOne = 0;
    size_t variantOneCovered = 0;
    size_t variantTwo = 0;
    size_t variantTwoCovered = 0;
    size_t odd = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        REQUIRE(m);
        const auto set = setsById.find(m->textureSetId >> 22);
        REQUIRE(set != setsById.end());
        const std::vector<map::TerrainPaletteEntry>& rows = set->second.entries;
        for (const map::TerrainCell& cell : m->terrain.cells) {
            if (cell.coverVariant == 0) {
                continue;
            }
            const size_t row = static_cast<size_t>(16) * cell.coverVariant + cell.paletteIndex;
            const bool covered = row < rows.size() && !rows[row].cover.empty();
            if (cell.coverVariant == 1) {
                ++variantOne;
                variantOneCovered += covered ? 1 : 0;
            } else if (cell.coverVariant == 2) {
                ++variantTwo;
                variantTwoCovered += covered ? 1 : 0;
            } else {
                ++odd;
            }
        }
    }
    CHECK(variantOne == 332957);
    // eight cells fewer than the census by set id: two pack ids of the
    // installation collide and the lookup by pack id picks the other copy
    CHECK(variantOneCovered == 314378);
    CHECK(variantTwo == 2008);
    CHECK(variantTwoCovered == 0);
    CHECK(odd == 2); // two cells of the Homey Halls carry a nibble of 8
}
