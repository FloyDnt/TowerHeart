#include <th/core/byte_reader.hpp>
#include <th/core/byte_writer.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace th;

TEST_CASE("ByteReader reads little endian scalars", "[core]")
{
    ByteWriter w;
    w.u8v(0x12);
    w.u16v(0x3456);
    w.u32v(0x789abcde);
    w.i32v(-7);
    w.f32v(1.5f);
    w.lengthString("hello");
    w.fixedString("abc", 8);

    ByteReader r(w.buffer());
    CHECK(r.u8v() == 0x12);
    CHECK(r.u16v() == 0x3456);
    CHECK(r.u32v() == 0x789abcdeu);
    CHECK(r.i32v() == -7);
    CHECK(r.f32v() == 1.5f);
    CHECK(r.lengthString() == "hello");
    CHECK(r.fixedString(8) == "abc");
    CHECK(r.eof());
}

TEST_CASE("ByteReader throws instead of reading past the end", "[core]")
{
    const u8 bytes[] = {1, 2, 3};
    ByteReader r(ByteSpan(bytes, 3));
    CHECK(r.u16v() == 0x0201);
    CHECK_THROWS_AS(r.u16v(), ReadError);
    CHECK_THROWS_AS(r.seek(4), ReadError);
    r.seek(3);
    CHECK(r.remaining() == 0);
}

TEST_CASE("ByteReader peeks without moving the position", "[core]")
{
    ByteWriter w;
    w.u32v(0x11223344);
    w.u16v(0x5566);

    ByteReader r(w.buffer());
    CHECK(r.peek<u32>() == 0x11223344u);
    CHECK(r.peekU32() == 0x11223344u);
    CHECK(r.tell() == 0);
    CHECK(r.peek<u16>(4) == 0x5566);
    CHECK(r.tell() == 0);

    CHECK(r.u32v() == 0x11223344u);
    CHECK_THROWS_AS(r.peek<u32>(), ReadError);
    CHECK(r.peek<u16>() == 0x5566);
}

TEST_CASE("ByteReader reads arrays of POD values", "[core]")
{
    ByteWriter w;
    w.u32v(1);
    w.u32v(2);
    w.u32v(3);
    w.f32v(1.0f);
    w.f32v(2.0f);
    w.f32v(3.0f);
    w.f32v(4.0f);
    w.f32v(5.0f);
    w.f32v(6.0f);
    w.f32v(0.0f);
    w.f32v(0.0f);
    w.f32v(0.0f);
    w.f32v(1.0f);

    ByteReader r(w.buffer());
    const std::vector<u32> u = r.readArray<u32>(3);
    CHECK(u == std::vector<u32>{1, 2, 3});

    const std::vector<Vec3> v = r.readArray<Vec3>(2);
    REQUIRE(v.size() == 2);
    CHECK(v[0].x == 1.0f);
    CHECK(v[0].y == 2.0f);
    CHECK(v[0].z == 3.0f);
    CHECK(v[1].x == 4.0f);
    CHECK(v[1].z == 6.0f);

    const std::vector<Quat> q = r.readArray<Quat>(1);
    REQUIRE(q.size() == 1);
    CHECK(q[0].w == 1.0f);
    CHECK(r.eof());

    CHECK_THROWS_AS(r.readArray<u32>(1), ReadError);
}

TEST_CASE("ByteReader builds a sub-reader over a span of the same buffer", "[core]")
{
    ByteWriter w;
    w.lengthString("head");
    const u64 tailStart = w.size();
    w.lengthString("tail");

    ByteReader r(w.buffer());
    ByteReader sub = r.subReader(Span{tailStart, w.size()});
    CHECK(sub.tell() == 0);
    CHECK(sub.lengthString() == "tail");
    CHECK(sub.eof());

    CHECK_THROWS_AS(r.subReader(Span{0, w.size() + 1}), ReadError);
}
