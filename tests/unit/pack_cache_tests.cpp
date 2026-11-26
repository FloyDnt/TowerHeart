#include "scene_keeper.hpp"
#include "test_env.hpp"

#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/project/pack_cache.hpp>

#include <algorithm>
#include <array>
#include <atomic>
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

/// The record of a map scene as its job makes it: the bytes it was given (null:
/// the file read as installed) and every pack as the cache handed it out.
app::KeptSources recordOf(project::PackCache& cache, const std::filesystem::path& map,
                          const std::shared_ptr<const Bytes>& session, const std::vector<std::filesystem::path>& packs)
{
    app::KeptSources record;
    record.file = "Tower.omp";
    record.document = session ? project::bytesStamp(map, session) : project::fileStamp(map);
    project::SourceStamps stamps;
    for (const std::filesystem::path& pack : packs) {
        REQUIRE(cache.open(pack, &stamps));
    }
    record.packs = stamps.take();
    return record;
}

/// Whether `record` stands against what a read would be built from now, the
/// session of the map being `session`.
bool standsNow(const app::KeptSources& record, const project::PackCache& cache,
               const std::shared_ptr<const Bytes>& session)
{
    return app::sourcesStand(record, app::restamped(record, cache, app::Restamp{session, false, {}}));
}

/// Moves the write time of a file on by two seconds, as a copy over it does.
void touch(const std::filesystem::path& path)
{
    std::error_code ec;
    const std::filesystem::file_time_type stamp = std::filesystem::last_write_time(path, ec);
    REQUIRE_FALSE(ec);
    std::filesystem::last_write_time(path, stamp + std::chrono::seconds(2), ec);
    REQUIRE_FALSE(ec);
}

} // namespace

TEST_CASE("the record of a scene read from a session falls when the edits are discarded", "[keep][packs]")
{
    const std::filesystem::path folder = scratchFolder("th_kept_record_discard");
    const std::filesystem::path map = folder / "Tower.omp";
    REQUIRE(file::writeAll(map, Bytes{1, 2, 3}));
    const std::filesystem::path pack = writePack(folder, "Env.prp", 1, 2);
    project::PackCache cache;
    const auto session = std::make_shared<const Bytes>(Bytes{1, 2, 4});
    const app::KeptSources record = recordOf(cache, map, session, {pack});
    CHECK(standsNow(record, cache, session));
    // discarded while its read again was on its way: no session stands now,
    // and the scene shows the edits the record says it was built from
    CHECK_FALSE(standsNow(record, cache, nullptr));
    // a record made when the tab leaves, from the state of that moment, would
    // stand: the moment it is made is what tells
    const app::KeptSources atLeave = recordOf(cache, map, nullptr, {pack});
    CHECK(standsNow(atLeave, cache, nullptr));
    std::filesystem::remove_all(folder);
}

TEST_CASE("the record of a scene falls when the pictures of a pack it drew change", "[keep][packs]")
{
    const std::filesystem::path folder = scratchFolder("th_kept_record_pictures");
    const std::filesystem::path map = folder / "Tower.omp";
    REQUIRE(file::writeAll(map, Bytes{1, 2, 3}));
    const std::filesystem::path pack = writePack(folder, "Env.prp", 1, 2);
    project::PackCache cache;
    const app::KeptSources installed = recordOf(cache, map, nullptr, {pack});
    CHECK(standsNow(installed, cache, nullptr));

    // a session of the pack shows new pictures in place of the file
    Result<container::Pack> first = container::Pack::fromMemory(buildPack(1, "Env", 2), pack);
    REQUIRE(first);
    auto shown = std::make_shared<const container::Pack>(std::move(*first));
    cache.show(pack, shown);
    CHECK_FALSE(standsNow(installed, cache, nullptr));
    const app::KeptSources drawnShown = recordOf(cache, map, nullptr, {pack});
    CHECK(standsNow(drawnShown, cache, nullptr));

    // a second step of that session, and the session gone
    Result<container::Pack> second = container::Pack::fromMemory(buildPack(1, "Env", 2), pack);
    REQUIRE(second);
    cache.show(pack, std::make_shared<const container::Pack>(std::move(*second)));
    CHECK_FALSE(standsNow(drawnShown, cache, nullptr));
    cache.show(pack, nullptr);
    CHECK_FALSE(standsNow(drawnShown, cache, nullptr));
    CHECK(standsNow(installed, cache, nullptr));
    std::filesystem::remove_all(folder);
}

TEST_CASE("the record of a scene a read again was to replace falls with the step that called the read", "[keep][packs]")
{
    const std::filesystem::path folder = scratchFolder("th_kept_record_step");
    const std::filesystem::path map = folder / "Tower.omp";
    REQUIRE(file::writeAll(map, Bytes{1, 2, 3}));
    project::PackCache cache;
    const auto before = std::make_shared<const Bytes>(Bytes{1, 2, 4});
    const auto after = std::make_shared<const Bytes>(Bytes{1, 2, 4});
    const app::KeptSources record = recordOf(cache, map, before, {});
    CHECK(standsNow(record, cache, before));
    // the same bytes made again by a step are other bytes
    CHECK_FALSE(standsNow(record, cache, after));
    std::filesystem::remove_all(folder);
}

TEST_CASE("the record of a scene of files as installed falls when a file is written under it", "[keep][packs]")
{
    const std::filesystem::path folder = scratchFolder("th_kept_record_installed");
    const std::filesystem::path map = folder / "Tower.omp";
    REQUIRE(file::writeAll(map, Bytes{1, 2, 3}));
    const std::filesystem::path pack = writePack(folder, "Env.prp", 1, 2);
    project::PackCache cache;
    const app::KeptSources record = recordOf(cache, map, nullptr, {pack});
    CHECK(standsNow(record, cache, nullptr));

    SECTION("the map carried in by hand")
    {
        REQUIRE(file::writeAll(map, Bytes{1, 2, 3, 4}));
    }
    SECTION("a pack copied over its file")
    {
        touch(pack);
    }
    CHECK_FALSE(standsNow(record, cache, nullptr));
    std::filesystem::remove_all(folder);
}

TEST_CASE("a file absent when a scene was built and absent now is the same source", "[keep][packs]")
{
    const std::filesystem::path folder = scratchFolder("th_kept_record_absent");
    const std::filesystem::path map = folder / "Tower.omp";
    REQUIRE(file::writeAll(map, Bytes{1, 2, 3}));
    const std::filesystem::path gone = folder / "Gone.prp";
    project::PackCache cache;
    project::SourceStamps stamps;
    CHECK_FALSE(cache.open(gone, &stamps));
    const std::vector<project::SourceStamp> taken = stamps.take();
    REQUIRE(taken.size() == 1);
    CHECK(taken.front().absent);
    // before: a time of 0, which no stamp equals, so such a scene was never kept
    CHECK(project::sameSource(taken.front(), cache.stamp(gone)));
    CHECK(project::sameSource(project::fileStamp(gone), project::fileStamp(gone)));
    app::KeptSources record = recordOf(cache, map, nullptr, {});
    record.packs = taken;
    CHECK(standsNow(record, cache, nullptr));
    // the file come since is another source
    writePack(folder, "Gone.prp", 1, 2);
    CHECK_FALSE(project::sameSource(taken.front(), cache.stamp(gone)));
    CHECK_FALSE(standsNow(record, cache, nullptr));
    // a file that is there whose time cannot be read stands for nothing
    const project::SourceStamp unknown{"Tower.omp", {}, 5, 0, false};
    CHECK_FALSE(project::sameSource(unknown, unknown));
    std::filesystem::remove_all(folder);
}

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

TEST_CASE("PackCache hands the packs it held to whoever releases it, and keeps none", "[packs]")
{
    const std::filesystem::path folder = scratchFolder("th_pack_cache_release");
    const std::filesystem::path beetle = writePack(folder, "Beetle.prp", 1, 3);
    const std::filesystem::path tower = writePack(folder, "Tower.prp", 2, 2);
    project::PackCache cache;
    REQUIRE(cache.open(beetle));
    REQUIRE(cache.open(tower));
    std::vector<std::shared_ptr<const container::Pack>> held = cache.release();
    CHECK(held.size() == 2);
    CHECK(cache.stats().totalBytes == 0);
    CHECK(cache.stats().misses == 0);
    held.clear();
    std::filesystem::remove_all(folder);
}

TEST_CASE("PackCache never hands out the empty place a release leaves", "[packs]")
{
    // a release that moved the packs out under one lock and cleared under a
    // second left the entries between the two with their stamps and no pack:
    // an open there was handed a null pack as a success. Several threads open
    // the packs of a full cache while the main one releases it; no assertion
    // runs while they do, as one that throws would leave them joinable. On the
    // two locks the first null came after 0.01 to 5.4 s in 20 runs of 20 given
    // six seconds (one of twelve given four passed): eight seconds without one
    // is the pass
    const std::filesystem::path folder = scratchFolder("th_pack_cache_release_race");
    constexpr size_t kPacks = 16;
    std::vector<std::filesystem::path> packs;
    for (size_t i = 0; i < kPacks; ++i) {
        packs.push_back(writePack(folder, "Pack" + std::to_string(i) + ".prp", static_cast<u32>(i + 1), 2));
    }
    project::PackCache cache;
    std::atomic<bool> done{false};
    std::atomic<int> nulls{0};
    std::atomic<int> failures{0};
    std::atomic<int> opens{0};
    const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 2u, 8u) - 1;
    std::vector<std::thread> threads;
    for (unsigned w = 0; w < workers; ++w) {
        threads.emplace_back([&, w]() {
            for (size_t i = w; !done.load(); ++i) {
                const Result<std::shared_ptr<const container::Pack>> pack = cache.open(packs[i % kPacks]);
                failures += pack ? 0 : 1;
                nulls += pack && *pack == nullptr ? 1 : 0;
                ++opens;
            }
        });
    }
    int rounds = 0;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (std::chrono::steady_clock::now() < until && nulls.load() == 0) {
        for (const std::filesystem::path& pack : packs) {
            failures += cache.open(pack) ? 0 : 1;
        }
        const std::vector<std::shared_ptr<const container::Pack>> held = cache.release();
        ++rounds;
    }
    done = true;
    for (std::thread& thread : threads) {
        thread.join();
    }
    INFO("threads " << workers << ", releases " << rounds << ", opens " << opens.load());
    CHECK(failures.load() == 0);
    CHECK(nulls.load() == 0);
    std::filesystem::remove_all(folder);
}
