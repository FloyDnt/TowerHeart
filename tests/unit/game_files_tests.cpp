// Tests that run against a real installation. They are skipped unless the
// environment variable TH_GAME_ROOT points at the game folder.

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/map/map.hpp>
#include <th/project/catalog.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>

using namespace th;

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

TEST_CASE("every map of the installation parses", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    ContentRoot content(root);
    size_t maps = 0;
    size_t entities = 0;
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        CHECK(m->terrain.width == 512);
        CHECK(m->terrain.cells.size() == static_cast<size_t>(m->terrain.width) * m->terrain.height);
        entities += m->entityCount();
        ++maps;
    }
    CHECK(maps >= 36);
    CHECK(entities > 80000);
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
