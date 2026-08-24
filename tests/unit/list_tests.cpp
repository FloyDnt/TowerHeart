#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/container/tree.hpp>
#include <th/core/byte_writer.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace th;
using namespace th::container;

namespace {

/// Small list: two entries, each holding a length string.
Bytes smallList()
{
    ByteWriter w;
    w.u8v(2); // two byte-pair entries
    w.u8v(20);
    w.u8v(0); // id 20 at offset 0
    w.u8v(21);
    w.u8v(9); // id 21 at offset 9 (4 + 5 bytes of "alpha")
    w.lengthString("alpha");
    w.lengthString("beta");
    return w.take();
}

/// Big list (type >= 128) with one byte-pair entry and two int32 entries.
Bytes bigList()
{
    ByteWriter w;
    w.u8v(129); // 1 byte pair
    w.i32v(2);  // 2 int pairs
    w.u8v(10);
    w.u8v(0);
    w.i32v(11);
    w.i32v(4);
    w.i32v(12);
    w.i32v(8);
    w.i32v(-1);     // [10]
    w.f32v(2.5f);   // [11]
    w.u32v(0xdead); // [12]
    return w.take();
}

} // namespace

TEST_CASE("small lists parse with byte sized entries", "[container]")
{
    const Bytes data = smallList();
    std::optional<List> list = parseList(data, Span{0, data.size()});
    REQUIRE(list);
    CHECK(list->type == 2);
    REQUIRE(list->size() == 2);
    CHECK(list->entries[0].id == 20);
    CHECK(list->entries[1].id == 21);
    CHECK(readLengthString(data, list->entries[0]) == "alpha");
    CHECK(readLengthString(data, list->entries[1]) == "beta");
    CHECK(list->entries[0].size() == 9);
}

TEST_CASE("big lists parse with int32 entries", "[container]")
{
    const Bytes data = bigList();
    std::optional<List> list = parseList(data, Span{0, data.size()});
    REQUIRE(list);
    REQUIRE(list->size() == 3);
    CHECK(readI32(data, list->entries[0]) == -1);
    CHECK(readF32(data, list->entries[1]) == 2.5f);
    CHECK(readU32(data, list->entries[2]) == 0xdeadu);
    CHECK(list->find(11) != nullptr);
    CHECK(list->find(99) == nullptr);
}

TEST_CASE("records carry their class flag", "[container]")
{
    ByteWriter w;
    w.u8v(53);
    w.u8v(0);
    w.u8v(65);
    w.u8v(0);
    w.bytes(smallList());
    const Bytes data = w.take();
    std::optional<Record> record = parseRecord(data, Span{0, data.size()});
    REQUIRE(record);
    CHECK(record->flagText() == "(53,0,65,0)");
    CHECK(record->list.size() == 2);
}

TEST_CASE("garbage is rejected as a list", "[container]")
{
    const u8 junk[] = {200, 0xff, 0xff, 0xff, 0x7f, 1, 2, 3};
    CHECK_FALSE(parseList(ByteSpan(junk, sizeof(junk)), Span{0, sizeof(junk)}));
    const u8 unordered[] = {2, 1, 5, 2, 0, 0, 0, 0, 0, 0, 0};
    CHECK_FALSE(parseList(ByteSpan(unordered, sizeof(unordered)), Span{0, sizeof(unordered)}));
}

TEST_CASE("the two sections of a big list interleave in the data", "[container]")
{
    // an entry whose id does not fit a byte moves to the int32 section but keeps
    // its place in the data, so offsets only ascend inside each section
    ByteWriter w;
    w.u8v(130); // two byte pairs
    w.i32v(1);  // one int pair
    w.u8v(20);
    w.u8v(0);
    w.u8v(21);
    w.u8v(8);
    w.i32v(300);
    w.i32v(4);
    w.i32v(1111); // [20]
    w.i32v(2222); // [300]
    w.i32v(3333); // [21]
    const Bytes data = w.take();

    std::optional<List> list = parseList(data, Span{0, data.size()});
    REQUIRE(list);
    REQUIRE(list->size() == 3);
    CHECK(list->entries[0].id == 20);
    CHECK(list->entries[1].id == 300);
    CHECK(list->entries[2].id == 21);
    CHECK(readI32(data, list->entries[0]) == 1111);
    CHECK(readI32(data, list->entries[1]) == 2222);
    CHECK(readI32(data, list->entries[2]) == 3333);
    CHECK(list->entries[0].size() == 4);
    CHECK(list->entries[1].size() == 4);
}

TEST_CASE("the structure tree classifies leaves", "[container]")
{
    const Bytes data = smallList();
    const Node root = buildTree(data, Span{0, data.size()});
    CHECK(root.kind == NodeKind::List);
    REQUIRE(root.children.size() == 2);
    CHECK(root.children[0].kind == NodeKind::String);
    CHECK(root.children[0].preview == "\"alpha\"");
    CHECK_FALSE(renderTree(root, data).empty());
}

TEST_CASE("file kinds are detected from magic bytes", "[container]")
{
    const u8 rpk[] = {'R', 'P', 'K', 0, 6, 0, 70, 0};
    CHECK(detectFileKind(ByteSpan(rpk, sizeof(rpk))) == FileKind::ResourcePack);
    const u8 omp[] = {'O', 'M', 'P', 0, 0x24, 0, 0, 0};
    CHECK(detectFileKind(ByteSpan(omp, sizeof(omp))) == FileKind::MapFile);
    const Bytes list = smallList();
    CHECK(detectFileKind(list) == FileKind::BareList);
}
