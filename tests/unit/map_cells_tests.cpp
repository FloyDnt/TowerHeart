// The rare bits of the cell flags and the sector grid of item 39, counted
// over every map of the installation. Bit 1 of the flags is the ground bit
// (task 7.2a); bits 0, 2 and 3 are rare, and the census here is what the
// files say about them: where they sit and how steep the cells under them
// are. Nothing of it names a meaning; the numbers are pinned as facts.
#include <th/core/content_root.hpp>
#include <th/map/map.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Largest height difference to a four-neighbour, in units per cell.
f32 slopeAt(const map::Terrain& t, u32 x, u32 z)
{
    const f32 h = t.at(x, z).height();
    f32 worst = 0.0f;
    if (x > 0) {
        worst = std::max(worst, std::abs(h - t.at(x - 1, z).height()));
    }
    if (x + 1 < t.width) {
        worst = std::max(worst, std::abs(h - t.at(x + 1, z).height()));
    }
    if (z > 0) {
        worst = std::max(worst, std::abs(h - t.at(x, z - 1).height()));
    }
    if (z + 1 < t.height) {
        worst = std::max(worst, std::abs(h - t.at(x, z + 1).height()));
    }
    return worst;
}

} // namespace

TEST_CASE("the rare flag bits and the sector grid of every map", "[map][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t maps = 0;
    size_t cellsWithBit[4] = {0, 0, 0, 0};
    size_t mapsWithBit[4] = {0, 0, 0, 0};
    size_t steepWithBit[4] = {0, 0, 0, 0}; // slope above one unit per cell
    std::set<u8> nibbles;
    size_t withSectors = 0;
    std::map<u8, size_t> sectorValues;
    std::vector<std::string> withoutSectors;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        REQUIRE(m);
        ++maps;
        const map::Terrain& t = m->terrain;
        bool seen[4] = {false, false, false, false};
        for (u32 z = 0; z < t.height; ++z) {
            for (u32 x = 0; x < t.width; ++x) {
                const u8 flags = t.at(x, z).flags;
                nibbles.insert(flags);
                for (int bit = 0; bit < 4; ++bit) {
                    if ((flags & (1u << bit)) == 0) {
                        continue;
                    }
                    ++cellsWithBit[bit];
                    seen[bit] = true;
                    steepWithBit[bit] += slopeAt(t, x, z) > 1.0f ? 1 : 0;
                }
            }
        }
        for (int bit = 0; bit < 4; ++bit) {
            mapsWithBit[bit] += seen[bit] ? 1 : 0;
        }
        if (t.sectors.size() == 256) {
            ++withSectors;
            for (const u8 v : t.sectors) {
                ++sectorValues[v];
            }
        } else {
            withoutSectors.push_back(f.path.filename().string());
        }
    }
    CHECK(maps == 37);
    // bit 1 is the ground bit of every map; the other three are rare
    CHECK(mapsWithBit[1] == 37);
    CHECK(cellsWithBit[1] == 8755463);
    CHECK(mapsWithBit[0] == 5);
    CHECK(cellsWithBit[0] == 8809);
    CHECK(mapsWithBit[2] == 11);
    CHECK(cellsWithBit[2] == 24076);
    CHECK(mapsWithBit[3] == 11);
    CHECK(cellsWithBit[3] == 24928);
    // bit 3 sits on steep cells far more often than the others: 11 227 of its
    // cells drop more than a unit to a neighbour, against 638 for bit 0 and
    // 2 287 for bit 2
    CHECK(steepWithBit[0] == 638);
    CHECK(steepWithBit[2] == 2287);
    CHECK(steepWithBit[3] == 11227);
    CHECK(nibbles.size() == 16);
    // the sector grid: 36 maps carry the 16 x 16 bytes, the player map none;
    // 1 over the played area, 0 over unused sectors, 2 and 3 on 66 sectors
    CHECK(withSectors == 36);
    CHECK(withoutSectors == std::vector<std::string>{"PlayerMap.omp"});
    CHECK(sectorValues[0] == 3621);
    CHECK(sectorValues[1] == 5529);
    CHECK(sectorValues[2] == 46);
    CHECK(sectorValues[3] == 20);
    CHECK(sectorValues.size() == 4);
}
