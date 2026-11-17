#include "test_env.hpp"

#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/project/pack_cache.hpp>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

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

/// 176 byte header + top list { 26 -> { 1 -> records } }, the same layout as a real pack.
Bytes buildPack(u32 packId, std::string_view title, size_t records)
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

std::filesystem::path writePack(const std::filesystem::path& folder, const std::string& name, u32 packId,
                                size_t records)
{
    const std::filesystem::path path = folder / name;
    REQUIRE(file::writeAll(path, buildPack(packId, name, records)));
    return path;
}

u64 fileSize(const std::filesystem::path& path)
{
    return static_cast<u64>(std::filesystem::file_size(path));
}

std::vector<std::filesystem::path> gamePacks(const std::filesystem::path& root)
{
    std::vector<std::filesystem::path> packs;
    for (const ContentFile& cf : ContentRoot(root).scan()) {
        if (cf.kind == ContentKind::ResourcePack) {
            packs.push_back(cf.path);
        }
    }
    return packs;
}

} // namespace

TEST_CASE("PackCache hands the same pack to every caller", "[packs]")
{
    const std::filesystem::path folder = scratchFolder("th_pack_cache_share");
    const std::filesystem::path beetle = writePack(folder, "Beetle.prp", 1, 3);
    const std::filesystem::path tower = writePack(folder, "Tower.prp", 2, 2);

    project::PackCache cache;
    Result<std::shared_ptr<const container::Pack>> first = cache.open(beetle);
    REQUIRE(first);
    Result<std::shared_ptr<const container::Pack>> second = cache.open(beetle);
    REQUIRE(second);
    CHECK(first->get() == second->get());
    CHECK((*first)->header().packId == 1);

    Result<std::shared_ptr<const container::Pack>> other = cache.open(tower);
    REQUIRE(other);
    CHECK(other->get() != first->get());

    const project::PackCache::Stats stats = cache.stats();
    CHECK(stats.hits == 1);
    CHECK(stats.misses == 2);
    CHECK(stats.evictions == 0);
    CHECK(stats.totalBytes == fileSize(beetle) + fileSize(tower));

    std::filesystem::remove_all(folder);
}

TEST_CASE("PackCache hands out a shown pack in place of its file until it is shown no more", "[packs]")
{
    const std::filesystem::path folder = scratchFolder("th_pack_cache_shown");
    const std::filesystem::path beetle = writePack(folder, "Beetle.prp", 1, 3);
    project::PackCache cache;
    Result<std::shared_ptr<const container::Pack>> installed = cache.open(beetle);
    REQUIRE(installed);
    Result<container::Pack> other = container::Pack::fromMemory(buildPack(7, "Shown", 2), beetle);
    REQUIRE(other);
    auto shown = std::make_shared<const container::Pack>(std::move(*other));
    // another spelling of the same path names the same file
    cache.show(folder / "." / "Beetle.prp", shown);
    CHECK(cache.shows(beetle));
    Result<std::shared_ptr<const container::Pack>> seen = cache.open(beetle);
    REQUIRE(seen);
    CHECK(seen->get() == shown.get());
    cache.show(beetle, nullptr);
    CHECK_FALSE(cache.shows(beetle));
    Result<std::shared_ptr<const container::Pack>> again = cache.open(beetle);
    REQUIRE(again);
    CHECK((*again)->header().packId == 1);
    cache.show(beetle, shown);
    cache.clear();
    CHECK_FALSE(cache.shows(beetle));
}

TEST_CASE("PackCache reports a missing pack instead of caching it", "[packs]")
{
    const std::filesystem::path folder = scratchFolder("th_pack_cache_missing");

    project::PackCache cache;
    Result<std::shared_ptr<const container::Pack>> pack = cache.open(folder / "Nothing.prp");
    CHECK_FALSE(pack);
    CHECK(cache.stats().totalBytes == 0);

    std::filesystem::remove_all(folder);
}

TEST_CASE("PackCache drops the least recently used pack once the limit is passed", "[packs]")
{
    const std::filesystem::path folder = scratchFolder("th_pack_cache_evict");
    const std::filesystem::path first = writePack(folder, "First.prp", 1, 4);
    const std::filesystem::path second = writePack(folder, "Second.prp", 2, 4);
    const std::filesystem::path third = writePack(folder, "Third.prp", 3, 4);

    // room for two packs at a time, so every third open costs one eviction
    const u64 limit = fileSize(first) + fileSize(second) + fileSize(third) / 2;
    project::PackCache cache(limit);
    CHECK(cache.limitBytes() == limit);

    Result<std::shared_ptr<const container::Pack>> a = cache.open(first);
    REQUIRE(a);
    REQUIRE(cache.open(second));
    REQUIRE(cache.open(third));

    project::PackCache::Stats stats = cache.stats();
    CHECK(stats.evictions == 1);
    CHECK(stats.totalBytes <= limit);

    // the dropped pack is read again, so the caller gets a different object;
    // the pointer taken before the eviction still holds a valid pack
    Result<std::shared_ptr<const container::Pack>> again = cache.open(first);
    REQUIRE(again);
    CHECK(again->get() != a->get());
    CHECK((*a)->header().packId == 1);
    CHECK((*again)->header().packId == 1);

    stats = cache.stats();
    CHECK(stats.hits == 0);
    CHECK(stats.misses == 4);
    CHECK(stats.totalBytes <= limit);

    std::filesystem::remove_all(folder);
}

TEST_CASE("PackCache reads a pack again after the file changed", "[packs]")
{
    const std::filesystem::path folder = scratchFolder("th_pack_cache_invalidate");
    const std::filesystem::path path = writePack(folder, "Beetle.prp", 1, 3);

    project::PackCache cache;
    Result<std::shared_ptr<const container::Pack>> before = cache.open(path);
    REQUIRE(before);
    CHECK((*before)->assetRecords().size() == 3);

    // an open pack is a mapping of its file, which the system keeps from
    // being rewritten or replaced while it is held; what can change under a
    // held pack is its stamp, and a new write time alone has to bring a fresh
    // read, since the bytes are checked by nothing else
    std::error_code ec;
    const std::filesystem::file_time_type stamp = std::filesystem::last_write_time(path, ec);
    REQUIRE_FALSE(ec);
    std::filesystem::last_write_time(path, stamp + std::chrono::seconds(2), ec);
    REQUIRE_FALSE(ec);

    Result<std::shared_ptr<const container::Pack>> after = cache.open(path);
    REQUIRE(after);
    CHECK(after->get() != before->get());
    CHECK((*after)->header().packId == 1);
    CHECK((*after)->assetRecords().size() == 3);
    CHECK(cache.stats().totalBytes == fileSize(path));
    CHECK(cache.stats().misses == 2);

    // the old pack is untouched by the reload
    CHECK((*before)->header().packId == 1);
    CHECK((*before)->assetRecords().size() == 3);

    std::filesystem::remove_all(folder);
}

TEST_CASE("PackCache serves one pack to several threads at once", "[packs]")
{
    const std::filesystem::path folder = scratchFolder("th_pack_cache_threads");
    const std::filesystem::path path = writePack(folder, "Beetle.prp", 1, 8);

    project::PackCache cache;
    constexpr int kThreads = 8;
    std::promise<void> gate;
    std::shared_future<void> opened = gate.get_future().share();

    std::vector<std::future<std::shared_ptr<const container::Pack>>> results;
    for (int i = 0; i < kThreads; ++i) {
        results.push_back(std::async(std::launch::async, [&cache, &path, opened]() {
            opened.wait();
            Result<std::shared_ptr<const container::Pack>> pack = cache.open(path);
            return pack ? *pack : nullptr;
        }));
    }
    gate.set_value();

    for (std::future<std::shared_ptr<const container::Pack>>& result : results) {
        const std::shared_ptr<const container::Pack> pack = result.get();
        REQUIRE(pack != nullptr);
        CHECK(pack->header().packId == 1);
        const container::AssetRecord* record = pack->findRecord("[BEETLE]MESH\\7");
        REQUIRE(record != nullptr);
        CHECK(record->name == "Beetle Mesh 7");
    }

    // whoever won the race, one copy is cached and the counters add up
    const project::PackCache::Stats stats = cache.stats();
    CHECK(stats.hits + stats.misses == kThreads);
    CHECK(stats.totalBytes == fileSize(path));

    // and from here on every open is a hit on that one copy
    Result<std::shared_ptr<const container::Pack>> last = cache.open(path);
    REQUIRE(last);
    CHECK(cache.stats().hits == stats.hits + 1);

    std::filesystem::remove_all(folder);
}

TEST_CASE("PackCache shares a pack of the installation", "[game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path beetle = root / "Resources" / "Character Beetle.prp";
    if (!std::filesystem::exists(beetle)) {
        SKIP("Character Beetle.prp is missing");
    }

    project::PackCache cache;
    Result<std::shared_ptr<const container::Pack>> first = cache.open(beetle);
    REQUIRE(first);
    Result<std::shared_ptr<const container::Pack>> second = cache.open(beetle);
    REQUIRE(second);
    CHECK(first->get() == second->get());
    CHECK(cache.stats().hits == 1);
    CHECK(cache.stats().misses == 1);
    CHECK(cache.stats().totalBytes == fileSize(beetle));
}

TEST_CASE("PackCache stays under its limit over the packs of the installation", "[game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::vector<std::filesystem::path> packs = gamePacks(root);
    REQUIRE_FALSE(packs.empty());
    if (packs.size() > 20) {
        packs.resize(20);
    }

    constexpr u64 kLimit = 64ull * 1024 * 1024;
    project::PackCache cache(kLimit);
    for (const std::filesystem::path& path : packs) {
        Result<std::shared_ptr<const container::Pack>> pack = cache.open(path);
        REQUIRE(pack);
        CHECK(cache.stats().totalBytes <= kLimit);
    }

    const project::PackCache::Stats stats = cache.stats();
    INFO("packs " << packs.size() << ", evictions " << stats.evictions << ", bytes " << stats.totalBytes);
    CHECK(stats.evictions > 0);
    CHECK(stats.totalBytes <= kLimit);
}
