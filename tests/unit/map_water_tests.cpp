// Water bodies read out of the terrain of a map that stores no water level.
// The synthetic cases build a grid by hand and pin what the rule keeps and
// what it turns down; the [game] ones pin the counts of the installation and
// use the maps that do store a level as the control.

#include <th/core/content_root.hpp>
#include <th/map/map.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

constexpr u32 kGrid = 48;
constexpr u16 kLand = 640; // raw height 20.0
constexpr u16 kBed = 320;  // raw height 10.0

/// A square of land at kLand with nothing else in it.
map::Terrain plainGrid()
{
    map::Terrain terrain;
    terrain.width = kGrid;
    terrain.height = kGrid;
    terrain.cells.resize(static_cast<size_t>(kGrid) * kGrid);
    for (map::TerrainCell& cell : terrain.cells) {
        cell.rawHeight = kLand;
        cell.flags = 0x2;
    }
    return terrain;
}

/// Sinks the box x0..x1 by z0..z1 to `height` and paints `banks` of its rows
/// with a bank tile, the rest with plain grass.
void carve(map::Terrain& terrain, u32 x0, u32 z0, u32 x1, u32 z1, u16 height, u32 banks)
{
    for (u32 z = z0; z <= z1; ++z) {
        for (u32 x = x0; x <= x1; ++x) {
            map::TerrainCell& cell = terrain.cells[static_cast<size_t>(z) * terrain.width + x];
            cell.rawHeight = height;
            cell.paletteIndex = z < z0 + banks ? map::kBankTiles[0] : 0;
        }
    }
}

} // namespace

TEST_CASE("a flat bed painted as a bank is read as water", "[map]")
{
    map::Terrain terrain = plainGrid();
    // 20 x 20 = 400 cells, over the threshold of 384
    carve(terrain, 10, 10, 29, 29, kBed, 20);

    const std::vector<map::WaterBasin> basins = map::waterBasins(terrain);
    REQUIRE(basins.size() == 1);
    CHECK(basins[0].level == Approx(10.0f));
    CHECK(basins[0].cells == 400);
    CHECK(basins[0].bankShare == Approx(1.0f));
    CHECK(basins[0].drainedCells == 400);
    CHECK(basins[0].minX == 10);
    CHECK(basins[0].maxX == 29);
    CHECK(basins[0].minZ == 10);
    CHECK(basins[0].maxZ == 29);
}

TEST_CASE("a bed the water would run off the map from is not water", "[map]")
{
    map::Terrain terrain = plainGrid();
    carve(terrain, 10, 10, 29, 29, kBed, 20);
    // a ditch at the height of the bed from the bed to the border of the grid
    carve(terrain, 20, 30, 21, kGrid - 1, kBed, 0);

    CHECK(map::waterBasins(terrain).empty());

    // the same ditch stopped one cell short of the border holds its water,
    // and is then part of the bed rather than a way out of it
    for (u32 x = 20; x <= 21; ++x) {
        terrain.cells[static_cast<size_t>(kGrid - 1) * kGrid + x].rawHeight = kLand;
    }
    const std::vector<map::WaterBasin> held = map::waterBasins(terrain);
    REQUIRE(held.size() == 1);
    CHECK(held[0].cells == 400 + 2 * (kGrid - 1 - 30));
    CHECK(held[0].drainedCells == held[0].cells);
    CHECK(held[0].maxZ == kGrid - 2);
}

TEST_CASE("beds that do not touch are separate bodies of water", "[map]")
{
    map::Terrain terrain = plainGrid();
    carve(terrain, 2, 2, 21, 21, kBed, 20);
    carve(terrain, 25, 25, 46, 44, kBed, 20);

    const std::vector<map::WaterBasin> basins = map::waterBasins(terrain);
    REQUIRE(basins.size() == 2);
    // the larger bed comes first
    CHECK(basins[0].cells == 22 * 20);
    CHECK(basins[0].minX == 25);
    CHECK(basins[1].cells == 400);
    CHECK(basins[1].minX == 2);

    // a channel of the same height between them makes one body of the two
    carve(terrain, 22, 21, 25, 21, kBed, 1);
    carve(terrain, 25, 22, 25, 24, kBed, 3);
    const std::vector<map::WaterBasin> joined = map::waterBasins(terrain);
    REQUIRE(joined.size() == 1);
    CHECK(joined[0].cells == 400 + 22 * 20 + 4 + 3);
    CHECK(joined[0].minX == 2);
    CHECK(joined[0].maxX == 46);
}

TEST_CASE("a flat bed that is barely painted or barely large is not water", "[map]")
{
    SECTION("under the bank share")
    {
        map::Terrain terrain = plainGrid();
        // nine rows of twenty painted of twenty rows: 0.45, under the 0.5 the
        // rule asks for
        carve(terrain, 10, 10, 29, 29, kBed, 9);
        CHECK(map::waterBasins(terrain).empty());

        carve(terrain, 10, 10, 29, 29, kBed, 10);
        CHECK(map::waterBasins(terrain).size() == 1);
    }

    SECTION("under the smallest bed")
    {
        map::Terrain terrain = plainGrid();
        carve(terrain, 10, 10, 28, 28, kBed, 19); // 19 x 19 = 361 cells
        CHECK(map::waterBasins(terrain).empty());

        carve(terrain, 10, 10, 29, 28, kBed, 19); // 20 x 19 = 380 cells
        CHECK(map::waterBasins(terrain).empty());

        carve(terrain, 10, 10, 29, 29, kBed, 20); // 20 x 20 = 400 cells
        CHECK(map::waterBasins(terrain).size() == 1);
    }
}

TEST_CASE("a grid too small to hold a basin answers with none", "[map]")
{
    map::Terrain empty;
    CHECK(map::waterBasins(empty).empty());

    map::Terrain unread;
    unread.width = 512;
    unread.height = 512; // no cells behind the size
    CHECK(map::waterBasins(unread).empty());
}

TEST_CASE("the maps of the installation split into stored and inferred water", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t maps = 0;
    size_t stored = 0;     // maps that carry field 36
    size_t inferred = 0;   // maps that do not
    size_t wet = 0;        // of those, the ones a basin was found on
    size_t basins = 0;     // basins over all of them
    size_t aboveLevel = 0; // basins over the water level of a map that has one
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        ++maps;
        const std::vector<map::WaterBasin> found = map::waterBasins(m->terrain);
        if (m->terrain.hasWaterLevel) {
            ++stored;
            // the control: a map whose water the file does state must not grow
            // any water above that level out of the rule
            for (const map::WaterBasin& basin : found) {
                if (basin.level > m->terrain.waterLevel + 0.001f) {
                    ++aboveLevel;
                }
            }
            continue;
        }
        ++inferred;
        basins += found.size();
        wet += found.empty() ? 0 : 1;

        if (f.path.filename() == "HalflingMain.omp") {
            // the pond of the Mellow Hills, the one the water plants stand around
            REQUIRE(found.size() == 1);
            CHECK(found[0].level == Approx(14.375f));
            CHECK(found[0].cells == 763);
            CHECK(found[0].bankShare == Approx(477.0f / 763.0f));
            CHECK(found[0].drainedCells == 4234);
            CHECK(found[0].minX == 267);
            CHECK(found[0].maxX == 314);
            CHECK(found[0].minZ == 90);
            CHECK(found[0].maxZ == 131);
        }
        if (f.path.filename() == "PaladinMain.omp") {
            // the canals of Heaven's Peak, largest first
            REQUIRE(found.size() == 3);
            CHECK(found[0].cells == 3362);
            CHECK(found[0].level == Approx(14.375f));
            CHECK(found[1].cells == 1529);
            CHECK(found[1].level == Approx(14.09375f));
            CHECK(found[2].cells == 411);
            CHECK(found[2].level == Approx(14.09375f));
        }
        if (f.path.filename() == "EntryCastleSpree.omp") {
            // a sub map over the same terrain as the Mellow Hills
            REQUIRE(found.size() == 1);
            CHECK(found[0].cells == 753);
            CHECK(found[0].level == Approx(14.375f));
        }
    }
    CHECK(maps == 37);
    CHECK(stored == 20);
    CHECK(inferred == 17);
    CHECK(aboveLevel == 0);
    CHECK(basins == 5);
    CHECK(wet == 3);
}
