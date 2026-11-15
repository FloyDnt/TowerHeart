#include "catalog_status.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/project/catalog.hpp>

#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>

using namespace th;
using namespace th::test;

namespace {

Bytes buildRecord(std::array<u8, 4> flag, std::string_view chunk, std::string_view name)
{
    ByteWriter w;
    w.bytes(flag.data(), flag.size());
    w.bytes(ListBuilder().add(20, chunk).add(21, name).build());
    return w.take();
}

/// Namespace record: chunk, name and the global id in field 22.
Bytes buildTemplate(std::string_view chunk, std::string_view name, u32 globalId)
{
    ByteWriter id;
    id.u32v(globalId);

    ByteWriter w;
    const std::array<u8, 4> flag{46, 0, 70, 0};
    w.bytes(flag.data(), flag.size());
    w.bytes(ListBuilder().add(20, chunk).add(21, name).add(22, id.buffer()).build());
    return w.take();
}

/// 176 byte header + top list { 26 -> { 1 -> records }, 36 -> namespace }, the
/// same layout as a real pack. The namespace is
/// list { 20 number, 21 -> { 1 -> records } }.
Bytes buildPack(u32 packId, std::string_view title, size_t records, size_t templates = 0)
{
    ListBuilder list;
    for (size_t i = 0; i < records; ++i) {
        const std::string index = std::to_string(i);
        list.add(static_cast<u32>(i), buildRecord({53, 0, 65, 0}, "[BEETLE]MESH\\" + index, "Beetle Mesh " + index));
    }

    ListBuilder item26;
    item26.addList(1, list);

    ListBuilder top;
    top.addList(container::packItem::kRecords, item26);
    if (templates > 0) {
        ListBuilder namespaceList;
        for (size_t i = 0; i < templates; ++i) {
            const std::string index = std::to_string(i);
            namespaceList.add(static_cast<u32>(i), buildTemplate("[3729]0\\" + index, "Beetle Template " + index,
                                                                 (packId << 22) | static_cast<u32>(i)));
        }
        ListBuilder branch21;
        branch21.addList(1, namespaceList);

        ListBuilder space;
        space.add(20, "3729");
        space.addList(21, branch21);
        top.addList(36, space);
    }
    const Bytes topBytes = top.build();

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);  // version
    w.u16v(70); // tag
    w.u32v(packId);
    w.u32v(0); // payload size, unused here
    w.fixedString(title, container::PackHeader::kTitleSize);
    w.bytes(topBytes);
    return w.take();
}

void writePack(const std::filesystem::path& path, u32 packId, std::string_view title, size_t records,
               size_t templates = 0)
{
    REQUIRE(file::writeAll(path, buildPack(packId, title, records, templates)));
}

bool samePack(const project::PackSummary& x, const project::PackSummary& y)
{
    return x.file == y.file && x.title == y.title && x.packId == y.packId && x.version == y.version &&
           x.fileSize == y.fileSize && x.recordCount == y.recordCount && x.classHistogram == y.classHistogram &&
           x.topLevelItems == y.topLevelItems;
}

bool sameAsset(const project::AssetEntry& x, const project::AssetEntry& y)
{
    return x.kind == y.kind && x.name == y.name && x.chunk == y.chunk && x.file == y.file && x.packId == y.packId &&
           x.globalId == y.globalId && x.flag == y.flag && x.offset == y.offset && x.size == y.size &&
           x.expansion == y.expansion;
}

/// Every field the cache round-trips. The mismatches are collapsed into one
/// assertion each so the installation wide case stays cheap to run.
void checkSameCatalog(const project::Catalog& a, const project::Catalog& b)
{
    REQUIRE(a.files().size() == b.files().size());
    REQUIRE(a.packs().size() == b.packs().size());
    REQUIRE(a.assets().size() == b.assets().size());
    REQUIRE(a.warnings() == b.warnings());

    std::string firstPack;
    for (size_t i = 0; i < a.packs().size() && firstPack.empty(); ++i) {
        if (!samePack(a.packs()[i], b.packs()[i])) {
            firstPack = file::toUtf8(a.packs()[i].file);
        }
    }
    INFO("pack " << firstPack);
    CHECK(firstPack.empty());

    std::string firstAsset;
    for (size_t i = 0; i < a.assets().size() && firstAsset.empty(); ++i) {
        if (!sameAsset(a.assets()[i], b.assets()[i])) {
            firstAsset = a.assets()[i].name + " " + a.assets()[i].chunk;
        }
    }
    INFO("asset " << firstAsset);
    CHECK(firstAsset.empty());
}

} // namespace

TEST_CASE("the catalog cache is written once and reused on the next build", "[catalog]")
{
    const std::filesystem::path root = scratchInstallation("th_catalog_cache_reuse");
    writePack(root / "Resources" / "Beetle.prp", 1, "Beetle", 3);
    writePack(root / "Resources" / "Tower.prp", 2, "Tower", 2);
    const std::filesystem::path cacheFile = root / "cache" / "catalog.bin";

    Result<project::Catalog> cold = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(cold);
    CHECK_FALSE(cold->cacheStats().loaded);
    CHECK(cold->cacheStats().scanned == 2);
    CHECK(cold->cacheStats().reused == 0);
    CHECK(std::filesystem::exists(cacheFile));
    REQUIRE(cold->files().size() == 2);
    REQUIRE(cold->packs().size() == 2);
    REQUIRE(cold->assets().size() == 5);

    Result<project::Catalog> warm = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(warm);
    CHECK(warm->cacheStats().loaded);
    CHECK(warm->cacheStats().reused == 2);
    CHECK(warm->cacheStats().scanned == 0);
    checkSameCatalog(*cold, *warm);

    // the same numbers as a build that never saw a cache
    Result<project::Catalog> plain = project::Catalog::build(ContentRoot(root));
    REQUIRE(plain);
    checkSameCatalog(*plain, *warm);

    std::filesystem::remove_all(root);
}

TEST_CASE("a pack cut in half is left out with a warning that names it, cold and from the cache", "[catalog]")
{
    const std::filesystem::path root = scratchInstallation("th_catalog_cut_pack");
    writePack(root / "Resources" / "Beetle.prp", 1, "Beetle", 3);
    writePack(root / "Resources" / "Tower.prp", 2, "Tower", 2);
    const Bytes whole = buildPack(3, "Cut", 4, 4); // the namespace of item 36 lies past the cut
    REQUIRE(file::writeAll(root / "Resources" / "Cut.prp", ByteSpan(whole.data(), whole.size() / 2)));
    const std::filesystem::path cacheFile = root / "cache" / "catalog.bin";

    const auto check = [](const project::Catalog& catalog) {
        CHECK(catalog.files().size() == 3);
        CHECK(catalog.packs().size() == 2);
        REQUIRE(catalog.warnings().size() == 1);
        CHECK(catalog.warnings()[0].rfind("Resources/Cut.prp: ", 0) == 0);
        CHECK(app::packsLeftOut(catalog) == 1);
        CHECK(app::catalogStatusText(catalog) == "2 packs, 5 assets; 1 file left out, see the Console");
    };
    Result<project::Catalog> cold = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(cold);
    CHECK(cold->cacheStats().scanned == 3);
    check(*cold);
    Result<project::Catalog> warm = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(warm);
    CHECK(warm->cacheStats().reused == 3);
    check(*warm);

    // nothing left out: the line counts packs and assets alone
    std::filesystem::remove(root / "Resources" / "Cut.prp");
    Result<project::Catalog> intact = project::Catalog::build(ContentRoot(root));
    REQUIRE(intact);
    CHECK(app::packsLeftOut(*intact) == 0);
    CHECK(app::catalogStatusText(*intact) == "2 packs, 5 assets");
    std::filesystem::remove_all(root);
}

TEST_CASE("only the changed content file is scanned again", "[catalog]")
{
    const std::filesystem::path root = scratchInstallation("th_catalog_cache_touch");
    const std::filesystem::path beetle = root / "Resources" / "Beetle.prp";
    writePack(beetle, 1, "Beetle", 3);
    writePack(root / "Resources" / "Tower.prp", 2, "Tower", 2);
    const std::filesystem::path cacheFile = root / "cache" / "catalog.bin";

    REQUIRE(project::Catalog::buildCached(ContentRoot(root), cacheFile));

    writePack(beetle, 1, "Beetle", 5); // different size and contents

    Result<project::Catalog> updated = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(updated);
    CHECK(updated->cacheStats().loaded);
    CHECK(updated->cacheStats().reused == 1);
    CHECK(updated->cacheStats().scanned == 1);
    REQUIRE(updated->assets().size() == 7);
    checkSameCatalog(*project::Catalog::build(ContentRoot(root)), *updated);

    // the rewritten cache carries the new records
    Result<project::Catalog> again = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(again);
    CHECK(again->cacheStats().reused == 2);
    checkSameCatalog(*updated, *again);

    std::filesystem::remove_all(root);
}

TEST_CASE("a deleted content file drops out of the cache", "[catalog]")
{
    const std::filesystem::path root = scratchInstallation("th_catalog_cache_delete");
    writePack(root / "Resources" / "Beetle.prp", 1, "Beetle", 3);
    const std::filesystem::path tower = root / "Resources" / "Tower.prp";
    writePack(tower, 2, "Tower", 2);
    const std::filesystem::path cacheFile = root / "cache" / "catalog.bin";

    REQUIRE(project::Catalog::buildCached(ContentRoot(root), cacheFile));
    std::filesystem::remove(tower);

    Result<project::Catalog> shrunk = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(shrunk);
    CHECK(shrunk->cacheStats().reused == 1);
    CHECK(shrunk->cacheStats().scanned == 0);
    CHECK(shrunk->files().size() == 1);
    CHECK(shrunk->assets().size() == 3);

    Result<project::Catalog> again = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(again);
    CHECK(again->assets().size() == 3);

    std::filesystem::remove_all(root);
}

TEST_CASE("a damaged catalog cache falls back to a full scan", "[catalog]")
{
    const std::filesystem::path root = scratchInstallation("th_catalog_cache_damaged");
    writePack(root / "Resources" / "Beetle.prp", 1, "Beetle", 3);
    writePack(root / "Resources" / "Tower.prp", 2, "Tower", 2);
    const std::filesystem::path cacheFile = root / "cache" / "catalog.bin";

    Result<project::Catalog> cold = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(cold);

    const u64 full = std::filesystem::file_size(cacheFile);
    for (const u64 cut : {u64{0}, u64{3}, u64{9}, full / 2, full - 1}) {
        Result<Bytes> raw = file::readAll(cacheFile);
        REQUIRE(raw);
        raw->resize(static_cast<size_t>(cut));
        REQUIRE(file::writeAll(cacheFile, *raw));

        INFO("truncated to " << cut << " of " << full << " bytes");
        Result<project::Catalog> rebuilt = project::Catalog::buildCached(ContentRoot(root), cacheFile);
        REQUIRE(rebuilt);
        CHECK_FALSE(rebuilt->cacheStats().loaded);
        CHECK(rebuilt->cacheStats().scanned == 2);
        checkSameCatalog(*cold, *rebuilt);
    }

    // a cache written by another layout version is discarded, not misread
    {
        Result<Bytes> raw = file::readAll(cacheFile);
        REQUIRE(raw);
        REQUIRE(raw->size() > 8);
        (*raw)[4] = static_cast<u8>(project::kCatalogCacheVersion + 1);
        REQUIRE(file::writeAll(cacheFile, *raw));

        Result<project::Catalog> rebuilt = project::Catalog::buildCached(ContentRoot(root), cacheFile);
        REQUIRE(rebuilt);
        CHECK_FALSE(rebuilt->cacheStats().loaded);
        checkSameCatalog(*cold, *rebuilt);
    }

    std::filesystem::remove_all(root);
}

TEST_CASE("namespace records reach the catalog with their global id", "[catalog]")
{
    const std::filesystem::path root = scratchInstallation("th_catalog_namespace");
    writePack(root / "Resources" / "Beetle.prp", 7, "Beetle", 2, 3);
    const std::filesystem::path cacheFile = root / "cache" / "catalog.bin";

    Result<project::Catalog> cold = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(cold);
    REQUIRE(cold->assets().size() == 5); // 2 of the main list, 3 of the namespace
    CHECK(cold->packs().front().recordCount == 2);

    const std::vector<const project::AssetEntry*> templates = cold->byKind(project::AssetKind::Template);
    REQUIRE(templates.size() == 3);
    for (size_t i = 0; i < templates.size(); ++i) {
        INFO("template " << i);
        CHECK(templates[i]->name == "Beetle Template " + std::to_string(i));
        CHECK(templates[i]->chunk == "[3729]0\\" + std::to_string(i));
        CHECK(templates[i]->packId == 7);
        // the field is taken as stored, which happens to be (pack id << 22) | index here
        CHECK(templates[i]->globalId == ((7u << 22) | static_cast<u32>(i)));
    }
    // the main list records carry no global id
    for (const project::AssetEntry* mesh : cold->byKind(project::AssetKind::Mesh)) {
        CHECK(mesh->globalId == 0);
    }

    Result<project::Catalog> warm = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(warm);
    CHECK(warm->cacheStats().reused == 1);
    checkSameCatalog(*cold, *warm);
    checkSameCatalog(*project::Catalog::build(ContentRoot(root)), *warm);

    std::filesystem::remove_all(root);
}

TEST_CASE("an asset entry resolves back through its ref", "[catalog]")
{
    const std::filesystem::path root = scratchInstallation("th_catalog_ref_roundtrip");
    writePack(root / "Resources" / "Beetle.prp", 1, "Beetle", 3, 2);
    writePack(root / "Resources" / "Tower.prp", 2, "Tower", 2, 0);
    const std::filesystem::path cacheFile = root / "cache" / "catalog.bin";

    Result<project::Catalog> catalog = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(catalog);
    REQUIRE_FALSE(catalog->assets().empty());

    for (const project::AssetEntry& entry : catalog->assets()) {
        const AssetRef ref = catalog->refOf(entry);
        const project::AssetEntry* found = catalog->find(ref);
        REQUIRE(found != nullptr);
        CHECK(sameAsset(*found, entry));

        // the human readable form carries the same key
        const AssetRef parsed = AssetRef::fromString(ref.toString());
        CHECK(parsed == ref);
        const project::AssetEntry* foundByParsed = catalog->find(parsed);
        REQUIRE(foundByParsed != nullptr);
        CHECK(sameAsset(*foundByParsed, entry));
    }

    AssetRef missing;
    missing.file = "Resources/DoesNotExist.prp";
    missing.chunk = "[0]NOPE";
    CHECK(catalog->find(missing) == nullptr);

    std::filesystem::remove_all(root);
}

TEST_CASE("a ref keeps resolving after the catalog is rebuilt from the cache", "[catalog]")
{
    const std::filesystem::path root = scratchInstallation("th_catalog_ref_rebuild");
    writePack(root / "Resources" / "Beetle.prp", 1, "Beetle", 3, 2);
    const std::filesystem::path cacheFile = root / "cache" / "catalog.bin";

    Result<project::Catalog> cold = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(cold);
    const project::AssetEntry firstEntry = cold->assets().front();
    const AssetRef ref = cold->refOf(firstEntry);

    Result<project::Catalog> warm = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    REQUIRE(warm);
    CHECK(warm->cacheStats().reused == 1);
    const project::AssetEntry* found = warm->find(ref);
    REQUIRE(found != nullptr);
    CHECK(sameAsset(*found, firstEntry));

    std::filesystem::remove_all(root);
}

TEST_CASE("every asset key in the installation resolves and duplicates are counted, not fatal", "[catalog][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    REQUIRE(catalog->assets().size() == 67'404);

    std::unordered_map<std::string, size_t> seen;
    seen.reserve(catalog->assets().size());
    size_t duplicateKeys = 0;
    std::string firstDuplicate;
    for (const project::AssetEntry& entry : catalog->assets()) {
        const size_t count = ++seen[catalog->refOf(entry).toString()];
        if (count == 2) {
            ++duplicateKeys;
            if (firstDuplicate.empty()) {
                firstDuplicate = entry.name + " " + entry.chunk;
            }
        }
    }
    INFO("duplicate keys: " << duplicateKeys << " (first: " << firstDuplicate << ")");
    WARN("duplicate keys: " << duplicateKeys);

    // every entry's own key resolves to an entry, itself when the key is unique
    for (const project::AssetEntry& entry : catalog->assets()) {
        REQUIRE(catalog->find(catalog->refOf(entry)) != nullptr);
    }
}

TEST_CASE("the cached catalog of the installation matches a full scan", "[game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path cacheFile =
        std::filesystem::temp_directory_path() / "th_catalog_cache_game" / "catalog.bin";
    std::filesystem::remove_all(cacheFile.parent_path());

    Result<project::Catalog> plain = project::Catalog::build(ContentRoot(root));
    REQUIRE(plain);

    const auto coldStart = std::chrono::steady_clock::now();
    Result<project::Catalog> cold = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    const auto coldMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - coldStart).count();
    REQUIRE(cold);
    CHECK_FALSE(cold->cacheStats().loaded);

    const auto warmStart = std::chrono::steady_clock::now();
    Result<project::Catalog> warm = project::Catalog::buildCached(ContentRoot(root), cacheFile);
    const auto warmMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - warmStart).count();
    REQUIRE(warm);
    CHECK(warm->cacheStats().loaded);
    CHECK(warm->cacheStats().scanned == 0);
    CHECK(warm->cacheStats().reused == warm->files().size());

    checkSameCatalog(*plain, *cold);
    checkSameCatalog(*plain, *warm);
    CHECK(plain->kindHistogram() == warm->kindHistogram());

    INFO("cold " << coldMs << " ms, warm " << warmMs << " ms");
    CHECK(warmMs < 1000);
    CHECK(warmMs <= coldMs);

    std::filesystem::remove_all(cacheFile.parent_path());
}

TEST_CASE("cancelling the catalog build of the installation stops it quickly", "[catalog][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path cacheFile =
        std::filesystem::temp_directory_path() / "th_catalog_cancel_game" / "catalog.bin";
    std::filesystem::remove_all(cacheFile.parent_path());

    CancelToken cancel;
    Result<project::Catalog> result = Error("the build never ran");
    std::atomic<bool> started{false};
    std::chrono::steady_clock::time_point cancelledAt;
    std::chrono::steady_clock::time_point returnedAt;

    // cancelled from inside the scan, a few dozen files in: a cold scan of
    // the installation is quick enough since the packs are mapped rather than
    // read that a sleep on the side could land after it has finished
    std::thread worker([&]() {
        auto progress = [&](size_t done, size_t, const std::string&) {
            started.store(true);
            if (done == 64) {
                cancelledAt = std::chrono::steady_clock::now();
                cancel.cancel();
            }
        };
        result = project::Catalog::buildCached(ContentRoot(root), cacheFile, progress, &cancel);
        returnedAt = std::chrono::steady_clock::now();
    });
    worker.join();
    CHECK(started.load());
    REQUIRE(cancel.cancelled());

    const auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(returnedAt - cancelledAt).count();
    INFO("returned " << stopMs << " ms after cancel()");
    WARN("cancelling the catalog build took " << stopMs << " ms");
    CHECK(stopMs < 500);

    REQUIRE_FALSE(result);
    CHECK(result.error().message == "cancelled");
    // a cancelled build leaves no half written cache behind
    CHECK_FALSE(std::filesystem::exists(cacheFile));

    std::filesystem::remove_all(cacheFile.parent_path());
}
