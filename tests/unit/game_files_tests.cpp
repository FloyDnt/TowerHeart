// Tests that run against a real installation. They are skipped unless the
// environment variable TH_GAME_ROOT points at the game folder.

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/strings.hpp>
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

TEST_CASE("the catalog lists the namespace records of the installation", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    const auto histogram = catalog->kindHistogram();

    // the namespace items of all 192 packs hold 10 930 records
    CHECK(histogram.at(project::AssetKind::Template) == 5973);
    CHECK(histogram.at(project::AssetKind::Effect) == 2576);
    CHECK(histogram.at(project::AssetKind::Action) == 1984);
    CHECK(histogram.at(project::AssetKind::Editor) == 397);

    size_t mainList = 0;
    size_t withGlobalId = 0;
    for (const project::AssetEntry& a : catalog->assets()) {
        switch (a.kind) {
        case project::AssetKind::Template:
        case project::AssetKind::Effect:
        case project::AssetKind::Action:
        case project::AssetKind::Editor: ++withGlobalId; break;
        default: ++mainList; break;
        }
    }
    CHECK(mainList == 56339); // the kinds the catalog listed before
    CHECK(withGlobalId == 10930);

    // every namespace record carries a global id, main list records carry none.
    // The one zero belongs to the first template of the system pack, whose pack
    // id is 0, so (pack id << 22) | index is zero as well.
    size_t zero = 0;
    size_t stray = 0;
    for (const project::AssetEntry& a : catalog->assets()) {
        const bool namespaceRecord = a.kind == project::AssetKind::Template || a.kind == project::AssetKind::Effect ||
                                     a.kind == project::AssetKind::Action || a.kind == project::AssetKind::Editor;
        if (namespaceRecord && a.globalId == 0) {
            ++zero;
            CHECK(a.packId == 0);
            CHECK(a.chunk == "[17]0\\0");
        }
        if (!namespaceRecord && a.globalId != 0) {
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
