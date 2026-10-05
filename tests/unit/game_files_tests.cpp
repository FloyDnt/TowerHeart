// Tests that run against a real installation. They are skipped unless the
// environment variable TH_GAME_ROOT points at the game folder.

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>
#include <th/project/catalog.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("every resource pack of the installation opens", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    ContentRoot content(root);
    REQUIRE(content.valid());
    size_t packs = 0;
    size_t records = 0;
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);
        CHECK(pack->header().tag == 70);
        CHECK(pack->header().payloadSize + 192 == f.size);
        records += pack->assetRecords().size();
        ++packs;
    }
    CHECK(packs > 150);
    CHECK(records > 50000);
}

TEST_CASE("the height of a terrain cell is its raw value over a thirty-second", "[map]")
{
    // the four byte cell spells the height out as a nibble of sixteens, a
    // nibble of ones and a nibble of sixteenths, all halved; that is the same
    // number as the twelve raw bits over 32, which is what the loader stores
    for (u32 raw = 0; raw < 4096; ++raw) {
        map::TerrainCell cell;
        cell.rawHeight = static_cast<u16>(raw);
        const u32 b0 = raw & 0xFF;
        const u32 b1 = (raw >> 8) & 0x0F;
        const f32 spelled =
            (16.0f * static_cast<f32>(b1) + static_cast<f32>(b0 >> 4) + static_cast<f32>(b0 & 0x0F) / 16.0f) / 2.0f;
        REQUIRE(cell.height() == Approx(spelled));
    }
    map::TerrainCell highest;
    highest.rawHeight = 4095;
    CHECK(highest.height() == Approx(127.96875f));
}

TEST_CASE("every map of the installation parses", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    ContentRoot content(root);
    size_t maps = 0;
    size_t entities = 0;
    f32 lowest = 1000.0f;
    f32 tallest = -1000.0f;
    size_t onGround = 0;    // maps whose entities sit on the height grid
    std::vector<f32> drops; // distance from an entity to the terrain under it
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        CHECK(m->terrain.width == 512);
        CHECK(m->terrain.cells.size() == static_cast<size_t>(m->terrain.width) * m->terrain.height);
        for (const map::TerrainCell& cell : m->terrain.cells) {
            lowest = std::min(lowest, cell.height());
            tallest = std::max(tallest, cell.height());
        }
        CHECK(m->terrain.waterLevel >= 0.0f);
        const map::Terrain& t = m->terrain;
        const auto ground = [&t](f32 x, f32 z) {
            const auto x0 = static_cast<u32>(x);
            const auto z0 = static_cast<u32>(z);
            const u32 x1 = std::min(x0 + 1, t.width - 1);
            const u32 z1 = std::min(z0 + 1, t.height - 1);
            const f32 fx = x - static_cast<f32>(x0);
            const f32 fz = z - static_cast<f32>(z0);
            const f32 rowZ0 = t.at(x0, z0).height() * (1.0f - fx) + t.at(x1, z0).height() * fx;
            const f32 rowZ1 = t.at(x0, z1).height() * (1.0f - fx) + t.at(x1, z1).height() * fx;
            return rowZ0 * (1.0f - fz) + rowZ1 * fz;
        };
        drops.clear();
        for (const map::EntityGroup& g : m->groups) {
            for (const map::Entity& e : g.entities) {
                if (!e.hasTransform || e.position.x <= 0.0f || e.position.z <= 0.0f ||
                    e.position.x >= static_cast<f32>(t.width - 1) || e.position.z >= static_cast<f32>(t.height - 1)) {
                    continue;
                }
                drops.push_back(std::abs(e.position.y - ground(e.position.x, e.position.z)));
            }
        }
        if (!drops.empty()) {
            std::sort(drops.begin(), drops.end());
            const f32 median = drops[drops.size() / 2];
            INFO(f.relative.generic_string() << " median drop " << median);
            if (median < 0.05f) {
                ++onGround;
            }
            if (f.path.filename() == "SlaveCamp.omp") {
                CHECK(median < 0.01f);
            }
        }
        entities += m->entityCount();
        ++maps;
    }
    CHECK(maps >= 36);
    CHECK(entities > 80000);
    // the whole installation stays well inside the range the twelve bits allow
    CHECK(lowest >= 0.0f);
    CHECK(tallest <= 127.96875f);

    // one cell of the grid is one game unit on both horizontal axes and the
    // height of a cell is a world y: on an outdoor map an entity sits on the
    // surface between the four cells around it, half a hundredth of a unit
    // away. On the indoor maps the grid is a floor under built geometry and
    // the objects stand on structures instead (the median of Tower.omp is 150
    // units), so this counts the maps rather than averaging over all of them.
    INFO("maps whose entities sit on the height grid: " << onGround);
    CHECK(onGround >= 20);
}

TEST_CASE("the catalog covers the installation", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    const auto histogram = catalog->kindHistogram();
    CHECK(histogram.at(project::AssetKind::Mesh) > 20000);
    CHECK(histogram.at(project::AssetKind::Model) > 5000);
    CHECK(histogram.at(project::AssetKind::Texture) > 5000);
    CHECK(histogram.at(project::AssetKind::Animation) > 2000);
    CHECK(catalog->warnings().empty());
}

TEST_CASE("the catalog lists the namespace records of the installation", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    const auto histogram = catalog->kindHistogram();

    // the namespace items of all 192 packs hold 10 930 records; the editor
    // objects count one more, the bare .env preset beside the Blue Cave map,
    // which is the field list of such a record without the record around it;
    // the 160 window layouts of the two interface packs are a kind of their own
    CHECK(histogram.at(project::AssetKind::Template) == 5973);
    CHECK(histogram.at(project::AssetKind::Effect) == 2576);
    CHECK(histogram.at(project::AssetKind::Action) == 1984);
    CHECK(histogram.at(project::AssetKind::Editor) == 237 + 1);
    CHECK(histogram.at(project::AssetKind::Layout) == 69 + 91);

    // a namespace record is a record: the loose file of a namespace kind has
    // no chunk and no global id
    const auto namespaceRecord = [](const project::AssetEntry& a) {
        return !a.chunk.empty() && (a.kind == project::AssetKind::Template || a.kind == project::AssetKind::Effect ||
                                    a.kind == project::AssetKind::Action || a.kind == project::AssetKind::Editor ||
                                    a.kind == project::AssetKind::Layout);
    };
    size_t mainList = 0;
    size_t withGlobalId = 0;
    for (const project::AssetEntry& a : catalog->assets()) {
        (namespaceRecord(a) ? withGlobalId : mainList) += 1;
    }
    // the kinds the catalog listed before, plus the 135 campaign records of
    // the system pack, which are records of no namespace and carry no chunk
    CHECK(mainList == 56339 + 135);
    CHECK(withGlobalId == 10930);

    // every namespace record carries a global id, main list records carry none.
    // The one zero belongs to the first template of the system pack, whose pack
    // id is 0, so (pack id << 22) | index is zero as well.
    size_t zero = 0;
    size_t stray = 0;
    for (const project::AssetEntry& a : catalog->assets()) {
        if (namespaceRecord(a) && a.globalId == 0) {
            ++zero;
            CHECK(a.packId == 0);
            CHECK(a.chunk == "[17]0\\0");
        }
        if (!namespaceRecord(a) && a.globalId != 0) {
            ++stray;
        }
    }
    CHECK(zero == 1);
    CHECK(stray == 0);

    // templates keep the id of the pack that created them, so the id may name
    // another pack than the one holding the record
    const std::vector<const project::AssetEntry*> beetle =
        catalog->search("Fire Beetle", project::AssetKind::Template, false);
    REQUIRE(!beetle.empty());
    CHECK(beetle.front()->name == "Fire Beetle");
    CHECK(beetle.front()->globalId == ((29u << 22) | 0u));
    CHECK(beetle.front()->packId == 29);
}

TEST_CASE("the catalog marks the content of the expansion pack", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const ContentRoot content(root);
    size_t expansionFiles = 0;
    for (const ContentFile& f : content.scan()) {
        if (f.expansion) {
            ++expansionFiles;
        }
    }
    CHECK(expansionFiles == 19);

    Result<project::Catalog> catalog = project::Catalog::build(content);
    REQUIRE(catalog);

    size_t expansionAssets = 0;
    size_t expansionPacks = 0;
    for (const project::AssetEntry& a : catalog->assets()) {
        if (a.expansion) {
            ++expansionAssets;
        }
    }
    for (const project::PackSummary& p : catalog->packs()) {
        std::error_code ec;
        const std::filesystem::path relative = std::filesystem::relative(p.file, root, ec);
        if (!ec && !relative.empty() && str::iequals(relative.begin()->string(), "Expansion")) {
            ++expansionPacks;
        }
    }
    CHECK(expansionAssets == 1585);
    CHECK(expansionPacks == 8);
}
