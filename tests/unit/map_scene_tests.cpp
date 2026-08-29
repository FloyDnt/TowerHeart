// The terrain builder of a map: the pure part on a grid written out by hand,
// and the landscape of a real map rendered offscreen. The [gl] tests skip
// themselves when the machine cannot create an OpenGL 4.5 context.

#include "gl_fixture.hpp"

#include <th/map/map.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/renderer.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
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

map::Map syntheticMap(f32 waterLevel)
{
    map::Map m;
    m.mapId = "SYNTHETIC";
    m.width = m.terrain.width = kGrid;
    m.height = m.terrain.height = kGrid;
    m.terrain.waterLevel = waterLevel;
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
