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
