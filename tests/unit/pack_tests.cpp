#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>

using namespace th;
using namespace th::container;

namespace {

Bytes buildRecord(std::array<u8, 4> flag, std::string_view chunk, std::string_view name)
{
    ByteWriter w;
    w.bytes(flag.data(), flag.size());
    w.bytes(ListBuilder().add(20, chunk).add(21, name).build());
    return w.take();
}

/// 176 byte header + top list { 26 -> { 1 -> records } }, the same layout as a real pack.
Bytes buildPack()
{
    ListBuilder records;
    records.add(0, buildRecord({53, 0, 65, 0}, "[FIRE_BEETLE]MESH\\10", "Beetle Mesh"));
    records.add(1, buildRecord({75, 0, 65, 0}, "[FIRE_BEETLE]OBJ\\1", "Beetle Model"));

    ListBuilder item26;
    item26.addList(1, records);

    ListBuilder top;
    top.addList(packItem::kRecords, item26);
    const Bytes topBytes = top.build();

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);  // version
    w.u16v(70); // tag
    w.u32v(1);  // pack id
    w.u32v(0);  // payload size, unused by the tests below
    w.fixedString("Test Pack", PackHeader::kTitleSize);
    w.bytes(topBytes);
    return w.take();
}

} // namespace

TEST_CASE("Pack::findRecord looks a synthetic pack's chunk up in O(1)", "[container]")
{
    Result<Pack> pack = Pack::fromMemory(buildPack());
    REQUIRE(pack);

    const AssetRecord* mesh = pack->findRecord("[FIRE_BEETLE]MESH\\10");
    REQUIRE(mesh != nullptr);
    CHECK(mesh->name == "Beetle Mesh");
    CHECK(mesh->record.flag == std::array<u8, 4>{53, 0, 65, 0});

    CHECK(pack->findRecord("[FIRE_BEETLE]MESH\\999") == nullptr);

    // same pointer on the second lookup: the cache is built once, not reparsed per call
    CHECK(pack->findRecord("[FIRE_BEETLE]MESH\\10") == mesh);
}

TEST_CASE("Pack::recordBytes returns exactly the record's bytes", "[container]")
{
    Result<Pack> pack = Pack::fromMemory(buildPack());
    REQUIRE(pack);

    const AssetRecord* model = pack->findRecord("[FIRE_BEETLE]OBJ\\1");
    REQUIRE(model != nullptr);

    const Bytes expected = buildRecord({75, 0, 65, 0}, "[FIRE_BEETLE]OBJ\\1", "Beetle Model");
    const ByteSpan actual = pack->recordBytes(*model);
    REQUIRE(actual.size() == expected.size());
    CHECK(std::equal(actual.begin(), actual.end(), expected.begin()));
}

TEST_CASE("Pack caches assetRecords() across calls", "[container]")
{
    Result<Pack> pack = Pack::fromMemory(buildPack());
    REQUIRE(pack);

    REQUIRE(pack->assetRecords().size() == 2);
    const AssetRecord* first = pack->findRecord("[FIRE_BEETLE]MESH\\10");
    const AssetRecord* second = pack->findRecord("[FIRE_BEETLE]MESH\\10");
    CHECK(first == second);
}

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("Pack::findRecord on a real pack matches a known chunk", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<Pack> pack = Pack::open(root / "Resources" / "Character Beetle.prp");
    REQUIRE(pack);

    const AssetRecord* mesh = pack->findRecord("[FIRE_BEETLE]MESH\\10");
    REQUIRE(mesh != nullptr);
    CHECK(mesh->chunk == "[FIRE_BEETLE]MESH\\10");
    CHECK(pack->recordBytes(*mesh).size() == mesh->span.size());

    CHECK(pack->findRecord("[FIRE_BEETLE]NOPE\\0") == nullptr);

    const std::vector<AssetRecord> records = pack->assetRecords();
    REQUIRE(records.size() == 92);
    for (const AssetRecord& r : records) {
        const ByteSpan bytes = pack->recordBytes(r);
        REQUIRE_FALSE(bytes.empty());
        CHECK(std::equal(bytes.begin(), bytes.begin() + 4, r.record.flag.begin()));
    }
}
