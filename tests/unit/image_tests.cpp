#include "image_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <ostream>
#include <string>
#include <vector>

using namespace th;

namespace {

using test::LevelSpec;
using test::PictureOptions;
using test::TextureOptions;

/// Colour half of a BCn block: two 565 endpoints and sixteen 2 bit indices,
/// texel (0,0) in the lowest bits.
Bytes colourBlock(u16 c0, u16 c1, const std::array<u8, 16>& indices)
{
    ByteWriter w;
    w.u16v(c0);
    w.u16v(c1);
    u32 bits = 0;
    for (u32 i = 0; i < 16; ++i) {
        bits |= static_cast<u32>(indices[i] & 3u) << (2 * i);
    }
    w.u32v(bits);
    return w.take();
}

/// BC2 alpha half: one nibble per texel, the even texel in the low nibble.
Bytes alphaNibbles(const std::array<u8, 16>& alphas)
{
    ByteWriter w;
    for (u32 i = 0; i < 16; i += 2) {
        w.u8v(static_cast<u8>((alphas[i] & 0x0f) | ((alphas[i + 1] & 0x0f) << 4)));
    }
    return w.take();
}

/// BC3 alpha half: two endpoints and sixteen 3 bit indices.
Bytes alphaRamp(u8 a0, u8 a1, const std::array<u8, 16>& indices)
{
    ByteWriter w;
    w.u8v(a0);
    w.u8v(a1);
    u64 bits = 0;
    for (u32 i = 0; i < 16; ++i) {
        bits |= static_cast<u64>(indices[i] & 7u) << (3 * i);
    }
    for (u32 i = 0; i < 6; ++i) {
        w.u8v(static_cast<u8>((bits >> (8 * i)) & 0xffu));
    }
    return w.take();
}

Bytes concat(const Bytes& a, const Bytes& b)
{
    Bytes out = a;
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

std::array<u8, 16> ramp()
{
    std::array<u8, 16> out{};
    for (u32 i = 0; i < 16; ++i) {
        out[i] = static_cast<u8>(i);
    }
    return out;
}

Result<image::Image> loadOne(const Bytes& record, const std::string& chunk = "[TEST]TX\\0")
{
    Result<container::Pack> pack = container::Pack::fromMemory(test::packOf({record}, "Image Test"));
    REQUIRE(pack);
    return image::TextureLoader(*pack).load(chunk);
}

/// One RGBA texel of a decoded buffer.
struct Rgba
{
    u8 r = 0;
    u8 g = 0;
    u8 b = 0;
    u8 a = 0;

    bool operator==(const Rgba&) const = default;
};

std::ostream& operator<<(std::ostream& out, const Rgba& c)
{
    return out << "rgba(" << int(c.r) << ", " << int(c.g) << ", " << int(c.b) << ", " << int(c.a) << ")";
}

Rgba texel(const Bytes& rgba, u32 width, u32 x, u32 y)
{
    const size_t at = (static_cast<size_t>(y) * width + x) * 4;
    REQUIRE(at + 3 < rgba.size());
    return {rgba[at], rgba[at + 1], rgba[at + 2], rgba[at + 3]};
}

constexpr u16 kRed565 = 0xF800;
constexpr u16 kBlue565 = 0x001F;
constexpr u16 kBlack565 = 0x0000;
constexpr u16 kWhite565 = 0xFFFF;

std::array<u8, 16> filled(u8 value)
{
    std::array<u8, 16> out{};
    out.fill(value);
    return out;
}

/// A level of `blocks` blocks stacked in one column, built by `block(i)`. The
/// alpha shape of a level is measured block by block, so a column of blocks is
/// the cheapest way to write a known share of clear and solid texels.
image::Image blockColumn(image::PixelFormat format, u32 blocks, const std::function<Bytes(u32)>& block)
{
    image::Image picture;
    picture.format = format;
    picture.width = 4;
    picture.height = 4 * blocks;
    image::MipLevel level;
    level.width = picture.width;
    level.height = picture.height;
    for (u32 i = 0; i < blocks; ++i) {
        const Bytes bytes = block(i);
        level.data.insert(level.data.end(), bytes.begin(), bytes.end());
    }
    picture.levels.push_back(std::move(level));
    return picture;
}

/// BC1: the first `clear` blocks are punch-through everywhere (c0 <= c1 with
/// every index three), the rest opaque.
image::Image bc1Column(u32 blocks, u32 clear)
{
    return blockColumn(image::PixelFormat::Bc1, blocks, [clear](u32 i) {
        return i < clear ? colourBlock(kBlack565, kWhite565, filled(3)) : colourBlock(kWhite565, kBlack565, filled(0));
    });
}

/// BC3: `clear` fully transparent blocks, `solid` fully opaque ones and
/// `middle` blocks of a half transparent grey - the shape of a gloss mask.
image::Image bc3Column(u32 clear, u32 solid, u32 middle)
{
    return blockColumn(image::PixelFormat::Bc3, clear + solid + middle, [clear, solid](u32 i) {
        // endpoints 255 and 0, so index 0 is opaque, index 1 clear and the
        // rest steps of the ramp between them
        const u8 index = i < clear ? u8{1} : (i < clear + solid ? u8{0} : u8{4});
        return concat(alphaRamp(255, 0, filled(index)), colourBlock(kRed565, kBlue565, filled(0)));
    });
}

/// A BGRA level of `texels` texels whose alpha runs through `alphas` in turn.
image::Image bgraLevel(u32 texels, const std::vector<u8>& alphas)
{
    image::Image picture;
    picture.format = image::PixelFormat::Bgra8;
    picture.width = texels;
    picture.height = 1;
    image::MipLevel level;
    level.width = texels;
    level.height = 1;
    for (u32 i = 0; i < texels; ++i) {
        level.data.insert(level.data.end(), {0, 0, 0, alphas[i % alphas.size()]});
    }
    picture.levels.push_back(std::move(level));
    return picture;
}

} // namespace

TEST_CASE("BC1 decodes the four colour ramp of an unordered block", "[image]")
{
    // c0 > c1, so index 3 is the fourth colour of the ramp and every texel is opaque.
    std::array<u8, 16> indices{};
    for (u32 i = 0; i < 16; ++i) {
        indices[i] = static_cast<u8>(i % 4);
    }
    const Bytes block = colourBlock(kRed565, kBlue565, indices);
    Result<image::Image> loaded =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt1, block}}}));
    REQUIRE(loaded);
    CHECK(loaded->format == image::PixelFormat::Bc1);
    CHECK(loaded->source == image::SourceFormat::Dxt1);
    CHECK(loaded->width == 4);
    CHECK(loaded->height == 4);
    CHECK(loaded->faces() == 1);
    CHECK(loaded->mipCount() == 1);

    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    REQUIRE(rgba->size() == 4 * 4 * 4);
    CHECK(texel(*rgba, 4, 0, 0) == Rgba{255, 0, 0, 255});  // c0
    CHECK(texel(*rgba, 4, 1, 0) == Rgba{0, 0, 255, 255});  // c1
    CHECK(texel(*rgba, 4, 2, 0) == Rgba{170, 0, 85, 255}); // (2 c0 + c1) / 3
    CHECK(texel(*rgba, 4, 3, 0) == Rgba{85, 0, 170, 255}); // (c0 + 2 c1) / 3
    CHECK(texel(*rgba, 4, 0, 3) == Rgba{255, 0, 0, 255});  // the pattern repeats per row
    CHECK(texel(*rgba, 4, 3, 3) == Rgba{85, 0, 170, 255});
}

TEST_CASE("BC1 turns index three transparent when the endpoints are ordered", "[image]")
{
    // c0 <= c1 is the one bit alpha mode: three colours plus a hole.
    std::array<u8, 16> indices{};
    for (u32 i = 0; i < 16; ++i) {
        indices[i] = static_cast<u8>(i % 4);
    }
    const Bytes block = colourBlock(kBlack565, kWhite565, indices);
    Result<image::Image> loaded =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt1, block}}}));
    REQUIRE(loaded);
    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    CHECK(texel(*rgba, 4, 0, 0) == Rgba{0, 0, 0, 255});       // black endpoint
    CHECK(texel(*rgba, 4, 1, 0) == Rgba{255, 255, 255, 255}); // white endpoint
    CHECK(texel(*rgba, 4, 2, 0) == Rgba{127, 127, 127, 255}); // the midpoint
    CHECK(texel(*rgba, 4, 3, 0) == Rgba{0, 0, 0, 0});         // the hole
}

TEST_CASE("BC2 reads explicit alpha nibbles over a four colour block", "[image]")
{
    std::array<u8, 16> colourIndices{};
    for (u32 i = 0; i < 16; ++i) {
        colourIndices[i] = static_cast<u8>(i % 4);
    }
    // Ordered endpoints: BC2 has no one bit alpha mode, so index 3 stays a colour.
    const Bytes block = concat(alphaNibbles(ramp()), colourBlock(kBlack565, kWhite565, colourIndices));
    Result<image::Image> loaded =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt3, block}}}));
    REQUIRE(loaded);
    CHECK(loaded->format == image::PixelFormat::Bc2);
    CHECK(loaded->source == image::SourceFormat::Dxt3);

    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    CHECK(texel(*rgba, 4, 0, 0) == Rgba{0, 0, 0, 0});         // nibble 0
    CHECK(texel(*rgba, 4, 1, 0) == Rgba{255, 255, 255, 17});  // nibble 1
    CHECK(texel(*rgba, 4, 2, 0) == Rgba{85, 85, 85, 34});     // nibble 2, third colour of the ramp
    CHECK(texel(*rgba, 4, 3, 0) == Rgba{170, 170, 170, 51});  // index 3 is a colour, not a hole
    CHECK(texel(*rgba, 4, 3, 3) == Rgba{170, 170, 170, 255}); // nibble 15
}

TEST_CASE("BC3 interpolates eight alpha values when the first endpoint wins", "[image]")
{
    std::array<u8, 16> alphaIndices{};
    for (u32 i = 0; i < 16; ++i) {
        alphaIndices[i] = static_cast<u8>(i % 8);
    }
    std::array<u8, 16> colourIndices{};
    const Bytes block = concat(alphaRamp(255, 0, alphaIndices), colourBlock(kRed565, kBlue565, colourIndices));
    Result<image::Image> loaded =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt5, block}}}));
    REQUIRE(loaded);
    CHECK(loaded->format == image::PixelFormat::Bc3);
    CHECK(loaded->source == image::SourceFormat::Dxt5);

    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    const std::array<u8, 8> expected{255, 0, 218, 182, 145, 109, 72, 36};
    for (u32 i = 0; i < 8; ++i) {
        INFO("alpha index " << i);
        CHECK(texel(*rgba, 4, i % 4, i / 4).a == expected[i]);
    }
    CHECK(texel(*rgba, 4, 0, 0) == Rgba{255, 0, 0, 255}); // the colour half is untouched
}

TEST_CASE("BC3 keeps the fixed ends when the alpha endpoints are ordered", "[image]")
{
    std::array<u8, 16> alphaIndices{};
    for (u32 i = 0; i < 16; ++i) {
        alphaIndices[i] = static_cast<u8>(i % 8);
    }
    std::array<u8, 16> colourIndices{};
    const Bytes block = concat(alphaRamp(0, 255, alphaIndices), colourBlock(kRed565, kBlue565, colourIndices));
    Result<image::Image> loaded =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt5, block}}}));
    REQUIRE(loaded);
    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    const std::array<u8, 8> expected{0, 255, 51, 102, 153, 204, 0, 255};
    for (u32 i = 0; i < 8; ++i) {
        INFO("alpha index " << i);
        CHECK(texel(*rgba, 4, i % 4, i / 4).a == expected[i]);
    }
}

TEST_CASE("the alpha shape of a level counts its clear and its solid texels", "[image]")
{
    const image::AlphaShape opaque = image::alphaShapeOf(bc1Column(4, 0));
    CHECK(opaque.texels == 64);
    CHECK(opaque.clear == 0);
    CHECK(opaque.solid == 64);

    const image::AlphaShape holed = image::alphaShapeOf(bc1Column(4, 1));
    CHECK(holed.clear == 16);
    CHECK(holed.solid == 48);
    CHECK(holed.clearShare() == Catch::Approx(0.25));
    CHECK(holed.maskShare() == Catch::Approx(1.0));

    // BC2 nibbles of eight stand for alpha 136, which is neither
    const image::Image middle = blockColumn(image::PixelFormat::Bc2, 2, [](u32) {
        return concat(alphaNibbles(filled(8)), colourBlock(kRed565, kBlue565, filled(0)));
    });
    const image::AlphaShape grey = image::alphaShapeOf(middle);
    CHECK(grey.texels == 32);
    CHECK(grey.clear == 0);
    CHECK(grey.solid == 0);

    const image::AlphaShape bgra = image::alphaShapeOf(bgraLevel(8, {0, 255}));
    CHECK(bgra.texels == 8);
    CHECK(bgra.clear == 4);
    CHECK(bgra.solid == 4);

    // a level nobody stored says nothing rather than dividing by zero
    CHECK(image::alphaShapeOf(image::Image{}).texels == 0);
    CHECK(image::alphaShapeOf(image::Image{}).clearShare() == 0.0);
}

TEST_CASE("a coverage mask is told from a gloss mask by the shape of its alpha", "[image]")
{
    // foliage: a real share of holes, a real share of solid, nothing between
    CHECK(image::isCutoutAlpha(image::alphaShapeOf(bc1Column(4, 1))));
    CHECK(image::isCutoutAlpha(image::alphaShapeOf(bc3Column(8, 8, 0))));
    CHECK(image::isCutoutAlpha(image::alphaShapeOf(bgraLevel(64, {0, 255, 255, 255}))));

    // a colour map without a hole in it
    CHECK_FALSE(image::isCutoutAlpha(image::alphaShapeOf(bc1Column(4, 0))));
    // one hole in a hundred blocks is a stray texel, not a cutout
    CHECK_FALSE(image::isCutoutAlpha(image::alphaShapeOf(bc1Column(100, 1))));
    // a gloss mask: the alpha rides the middle of the range
    CHECK_FALSE(image::isCutoutAlpha(image::alphaShapeOf(bc3Column(2, 0, 14))));
    CHECK_FALSE(image::isCutoutAlpha(image::alphaShapeOf(bgraLevel(64, {120, 130, 140, 0}))));
    // a light beam or a fade: clear and a gradient, with nothing solid left
    CHECK_FALSE(image::isCutoutAlpha(image::alphaShapeOf(bc3Column(8, 0, 8))));
}

TEST_CASE("a texture record answers whether its alpha is a cutout", "[image]")
{
    // half the block transparent, half of it opaque: a leaf card in miniature
    std::array<u8, 16> alphaIndices{};
    for (u32 i = 0; i < 16; ++i) {
        alphaIndices[i] = static_cast<u8>(i < 8 ? 1 : 0); // endpoint 0, then endpoint 255
    }
    const Bytes cutout = concat(alphaRamp(255, 0, alphaIndices), colourBlock(kRed565, kBlue565, filled(0)));
    Result<image::Image> leaf =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt5, cutout}}}));
    REQUIRE(leaf);
    CHECK(leaf->cutoutAlpha);

    const Bytes plain = concat(alphaRamp(255, 0, filled(0)), colourBlock(kRed565, kBlue565, filled(0)));
    Result<image::Image> opaque =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt5, plain}}}));
    REQUIRE(opaque);
    CHECK_FALSE(opaque->cutoutAlpha);
}

TEST_CASE("a block only covers the texels the level really has", "[image]")
{
    std::array<u8, 16> indices{};
    indices[0] = 0;
    indices[1] = 1;
    indices[4] = 1; // texel (0,1) of the block
    const Bytes block = colourBlock(kRed565, kBlue565, indices);
    Result<image::Image> loaded =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{2, 2, test::kCodeDxt1, block}}}));
    REQUIRE(loaded);
    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    REQUIRE(rgba->size() == 2 * 2 * 4);
    CHECK(texel(*rgba, 2, 0, 0) == Rgba{255, 0, 0, 255});
    CHECK(texel(*rgba, 2, 1, 0) == Rgba{0, 0, 255, 255});
    CHECK(texel(*rgba, 2, 0, 1) == Rgba{0, 0, 255, 255});
}

TEST_CASE("a texture record carries its whole mip chain", "[image]")
{
    std::array<u8, 16> indices{};
    const Bytes block = colourBlock(kRed565, kBlue565, indices);
    TextureOptions options;
    options.levels = {LevelSpec{4, 4, test::kCodeDxt1, block}, LevelSpec{2, 2, test::kCodeDxt1, block},
                      LevelSpec{1, 1, test::kCodeDxt1, block}};
    Result<image::Image> loaded = loadOne(test::pixelTextureRecord(options));
    REQUIRE(loaded);
    CHECK(loaded->mipCount() == 3);
    CHECK(loaded->faces() == 1);
    REQUIRE(loaded->level(0, 2) != nullptr);
    CHECK(loaded->level(0, 2)->width == 1);
    CHECK(loaded->level(0, 1)->data.size() == 8); // one block, whatever the level size
    CHECK(loaded->level(0, 3) == nullptr);

    Result<Bytes> smallest = image::toRgba8(*loaded, 0u, 2u);
    REQUIRE(smallest);
    CHECK(smallest->size() == 4);
}

TEST_CASE("a reflection map holds six faces of the same chain", "[image]")
{
    std::array<u8, 16> indices{};
    const Bytes block = colourBlock(kRed565, kBlue565, indices);
    TextureOptions options;
    options.chunk = "[TEST]TX\\9";
    options.flag = {153, 0, 65, 0};
    for (u32 face = 0; face < 6; ++face) {
        options.levels.push_back(LevelSpec{4, 4, test::kCodeDxt1, block});
        options.levels.push_back(LevelSpec{2, 2, test::kCodeDxt1, block});
    }
    Result<image::Image> loaded = loadOne(test::pixelTextureRecord(options), options.chunk);
    REQUIRE(loaded);
    CHECK(loaded->cubeMap);
    CHECK(loaded->faces() == 6);
    CHECK(loaded->mipCount() == 2);
    CHECK(loaded->levels.size() == 12);
    REQUIRE(loaded->level(5, 1) != nullptr);
    CHECK(loaded->level(5, 1)->width == 2);
    CHECK(image::toRgba8(*loaded, 5u, 0u));
    CHECK_FALSE(image::toRgba8(*loaded, 6u, 0u));
}

TEST_CASE("uncompressed levels lose their row padding while loading", "[image]")
{
    // Rows start on an eight byte boundary, so a three pixel wide 32 bit level
    // carries four bytes the picture does not own.
    ByteWriter w;
    for (u32 y = 0; y < 2; ++y) {
        for (u32 x = 0; x < 3; ++x) {
            w.u8v(static_cast<u8>(10 + x)); // blue
            w.u8v(static_cast<u8>(20 + x)); // green
            w.u8v(static_cast<u8>(30 + x)); // red
            w.u8v(static_cast<u8>(40 + y)); // alpha
        }
        w.u32v(0xdeadbeef); // padding to sixteen bytes
    }
    Result<image::Image> loaded =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{3, 2, test::kCodeBgra32, w.take()}}}));
    REQUIRE(loaded);
    CHECK(loaded->format == image::PixelFormat::Bgra8);
    CHECK(loaded->source == image::SourceFormat::Bgra32);
    REQUIRE(loaded->level(0, 0) != nullptr);
    CHECK(loaded->level(0, 0)->data.size() == 3 * 2 * 4);

    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    CHECK(texel(*rgba, 3, 0, 0) == Rgba{30, 20, 10, 40});
    CHECK(texel(*rgba, 3, 2, 1) == Rgba{32, 22, 12, 41});
}

TEST_CASE("a 24 bit level widens to opaque RGBA", "[image]")
{
    ByteWriter w;
    for (u32 y = 0; y < 2; ++y) {
        for (u32 x = 0; x < 3; ++x) {
            w.u8v(static_cast<u8>(1 + x));
            w.u8v(static_cast<u8>(2 + x));
            w.u8v(static_cast<u8>(3 + x));
        }
        w.u8v(0); // nine bytes of pixels padded to sixteen
        w.u8v(0);
        w.u8v(0);
        w.u8v(0);
        w.u8v(0);
        w.u8v(0);
        w.u8v(0);
    }
    Result<image::Image> loaded =
        loadOne(test::pixelTextureRecord({.levels = {LevelSpec{3, 2, test::kCodeRgb24, w.take()}}}));
    REQUIRE(loaded);
    CHECK(loaded->format == image::PixelFormat::Bgr8);
    CHECK(loaded->source == image::SourceFormat::Rgb24);
    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    CHECK(texel(*rgba, 3, 0, 0) == Rgba{3, 2, 1, 255});
    CHECK(texel(*rgba, 3, 2, 1) == Rgba{5, 4, 3, 255});
}

TEST_CASE("an interface icon decodes as 32 bit BGRA", "[image]")
{
    PictureOptions options;
    options.width = 2;
    options.height = 2;
    ByteWriter w;
    for (u32 i = 0; i < 4; ++i) {
        w.u8v(static_cast<u8>(100 + i));
        w.u8v(static_cast<u8>(110 + i));
        w.u8v(static_cast<u8>(120 + i));
        w.u8v(static_cast<u8>(i * 60));
    }
    options.pixels = w.take();
    Result<image::Image> loaded = loadOne(test::pictureRecord(options), options.chunk);
    REQUIRE(loaded);
    CHECK(loaded->format == image::PixelFormat::Bgra8);
    CHECK(loaded->source == image::SourceFormat::Bgra32);
    CHECK(loaded->mipCount() == 1);
    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    CHECK(texel(*rgba, 2, 0, 0) == Rgba{120, 110, 100, 0});
    CHECK(texel(*rgba, 2, 1, 1) == Rgba{123, 113, 103, 180});
}

TEST_CASE("a 16 bit interface picture widens and honours its colour key", "[image]")
{
    PictureOptions options;
    options.chunk = "[TEST]IMG\\1";
    options.name = "Frame.BMP[0]";
    options.flag = {119, 0, 65, 0};
    options.width = 3;
    options.height = 2;
    options.hasColourKey = true;
    options.colourKey = 0xF800; // pure red stands for "nothing here"
    ByteWriter w;
    const std::array<u16, 6> pixels{0xF800, 0xFFFF, 0x0000, 0x07E0, 0x001F, 0xF800};
    for (u32 y = 0; y < 2; ++y) {
        for (u32 x = 0; x < 3; ++x) {
            w.u16v(pixels[y * 3 + x]);
        }
        w.u16v(0); // six bytes of pixels padded to eight
    }
    options.pixels = w.take();
    Result<image::Image> loaded = loadOne(test::pictureRecord(options), options.chunk);
    REQUIRE(loaded);
    CHECK(loaded->format == image::PixelFormat::Bgra8);
    CHECK(loaded->source == image::SourceFormat::Rgb565);
    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    CHECK(texel(*rgba, 3, 0, 0) == Rgba{255, 0, 0, 0}); // the key
    CHECK(texel(*rgba, 3, 1, 0) == Rgba{255, 255, 255, 255});
    CHECK(texel(*rgba, 3, 2, 0) == Rgba{0, 0, 0, 255});
    CHECK(texel(*rgba, 3, 0, 1) == Rgba{0, 255, 0, 255}); // 6 bit green fills the range
    CHECK(texel(*rgba, 3, 1, 1) == Rgba{0, 0, 255, 255});
    CHECK(texel(*rgba, 3, 2, 1) == Rgba{255, 0, 0, 0});
}

TEST_CASE("a 16 bit picture without a colour key stays opaque", "[image]")
{
    PictureOptions options;
    options.chunk = "[TEST]IMG\\2";
    options.flag = {118, 0, 65, 0};
    options.width = 2;
    options.height = 1;
    ByteWriter w;
    w.u16v(0xF800);
    w.u16v(0x0000);
    w.u32v(0); // padding to eight bytes
    options.pixels = w.take();
    Result<image::Image> loaded = loadOne(test::pictureRecord(options), options.chunk);
    REQUIRE(loaded);
    Result<Bytes> rgba = image::toRgba8(*loaded);
    REQUIRE(rgba);
    CHECK(texel(*rgba, 2, 0, 0) == Rgba{255, 0, 0, 255});
    CHECK(texel(*rgba, 2, 1, 0) == Rgba{0, 0, 0, 255});
}

TEST_CASE("malformed texture records fail instead of crashing", "[image]")
{
    std::array<u8, 16> indices{};
    const Bytes block = colourBlock(kRed565, kBlue565, indices);

    SECTION("a record without pixels")
    {
        TextureOptions options;
        options.emptyPayload = true;
        CHECK_FALSE(loadOne(test::pixelTextureRecord(options)));
    }
    SECTION("an unknown format code")
    {
        CHECK_FALSE(loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, 12, block}}})));
    }
    SECTION("a level without its format field")
    {
        LevelSpec level{4, 4, test::kCodeDxt1, block};
        level.dropFormat = true;
        CHECK_FALSE(loadOne(test::pixelTextureRecord({.levels = {level}})));
    }
    SECTION("a level shorter than its block count")
    {
        Bytes half(block.begin(), block.begin() + 4);
        CHECK_FALSE(loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt1, half}}})));
    }
    SECTION("a level of zero size")
    {
        CHECK_FALSE(loadOne(test::pixelTextureRecord({.levels = {LevelSpec{0, 4, test::kCodeDxt1, block}}})));
    }
    SECTION("a chain that does not halve")
    {
        TextureOptions options;
        options.levels = {LevelSpec{4, 4, test::kCodeDxt1, block}, LevelSpec{4, 4, test::kCodeDxt1, block}};
        CHECK_FALSE(loadOne(test::pixelTextureRecord(options)));
    }
    SECTION("levels that disagree on the format")
    {
        Bytes wide = block;
        wide.resize(16);
        TextureOptions options;
        options.levels = {LevelSpec{4, 4, test::kCodeDxt1, block}, LevelSpec{2, 2, test::kCodeDxt5, wide}};
        CHECK_FALSE(loadOne(test::pixelTextureRecord(options)));
    }
    SECTION("a cube map with five faces")
    {
        TextureOptions options;
        options.chunk = "[TEST]TX\\9";
        options.flag = {153, 0, 65, 0};
        for (u32 face = 0; face < 5; ++face) {
            options.levels.push_back(LevelSpec{4, 4, test::kCodeDxt1, block});
            options.levels.push_back(LevelSpec{2, 2, test::kCodeDxt1, block});
        }
        CHECK_FALSE(loadOne(test::pixelTextureRecord(options), options.chunk));
    }
    SECTION("a record of another class")
    {
        Result<container::Pack> pack = container::Pack::fromMemory(test::packOf({test::meshRecord({})}, "Image Test"));
        REQUIRE(pack);
        CHECK_FALSE(image::TextureLoader(*pack).load("[TEST]MESH\\1"));
    }
    SECTION("a chunk that is not in the pack")
    {
        CHECK_FALSE(
            loadOne(test::pixelTextureRecord({.levels = {LevelSpec{4, 4, test::kCodeDxt1, block}}}), "[TEST]TX\\7"));
    }
}

TEST_CASE("malformed pictures fail instead of crashing", "[image]")
{
    SECTION("fewer bytes than the row pitch needs")
    {
        PictureOptions options;
        options.width = 4;
        options.height = 4;
        options.pixels = Bytes(16, 0);
        CHECK_FALSE(loadOne(test::pictureRecord(options), options.chunk));
    }
    SECTION("a negative size")
    {
        PictureOptions options;
        options.width = -1;
        options.pixels = Bytes(64, 0);
        CHECK_FALSE(loadOne(test::pictureRecord(options), options.chunk));
    }
}

TEST_CASE("the loader lists every picture class of a pack", "[image]")
{
    std::array<u8, 16> indices{};
    const Bytes block = colourBlock(kRed565, kBlue565, indices);
    TextureOptions texture;
    texture.levels = {LevelSpec{4, 4, test::kCodeDxt1, block}};
    PictureOptions icon;
    icon.pixels = Bytes(4 * 4 * 4, 0);

    Result<container::Pack> pack = container::Pack::fromMemory(test::packOf(
        {test::pixelTextureRecord(texture), test::pictureRecord(icon), test::meshRecord({})}, "Image Test"));
    REQUIRE(pack);
    const image::TextureLoader loader(*pack);
    CHECK(loader.textures().size() == 2);
}

TEST_CASE("a DDS file with a broken header fails instead of crashing", "[image]")
{
    SECTION("no signature")
    {
        const Bytes data(128, 0);
        CHECK_FALSE(image::decodeDds(data));
    }
    SECTION("a truncated header")
    {
        Bytes data{'D', 'D', 'S', ' '};
        CHECK_FALSE(image::decodeDds(data));
    }
    SECTION("an unexpected header size")
    {
        ByteWriter w;
        w.fixedString("DDS ", 4);
        w.u32v(64);
        w.bytes(Bytes(120, 0));
        CHECK_FALSE(image::decodeDds(w.buffer()));
    }
    SECTION("a header without pixel data")
    {
        ByteWriter w;
        w.fixedString("DDS ", 4);
        w.u32v(124);
        w.u32v(0); // flags
        w.u32v(4); // height
        w.u32v(4); // width
        w.u32v(0); // pitch
        w.u32v(0); // depth
        w.u32v(1); // mip count
        w.bytes(Bytes(11 * 4, 0));
        w.u32v(32); // pixel format size
        w.u32v(0x4);
        w.fixedString("DXT1", 4);
        w.bytes(Bytes(5 * 4, 0));
        w.u32v(0); // caps
        w.u32v(0); // caps2
        w.bytes(Bytes(3 * 4, 0));
        CHECK_FALSE(image::decodeDds(w.buffer()));
    }
}

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

bool powerOfTwo(u32 value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

/// Uncompressed 32 bit TGA with the first row on top, for looking at a decoded
/// texture outside the test run.
Status writeTga(const std::filesystem::path& path, u32 width, u32 height, const Bytes& rgba)
{
    ByteWriter w;
    w.u8v(0);
    w.u8v(0);
    w.u8v(2); // uncompressed true colour
    for (u32 i = 0; i < 5; ++i) {
        w.u8v(0);
    }
    w.u16v(0);
    w.u16v(0);
    w.u16v(static_cast<u16>(width));
    w.u16v(static_cast<u16>(height));
    w.u8v(32);
    w.u8v(0x28); // eight alpha bits, first row on top
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        w.u8v(rgba[i + 2]);
        w.u8v(rgba[i + 1]);
        w.u8v(rgba[i]);
        w.u8v(rgba[i + 3]);
    }
    return file::writeAll(path, w.buffer());
}

} // namespace

TEST_CASE("every picture record of the installation decodes", "[image][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    ContentRoot content(root);
    REQUIRE(content.valid());

    std::map<std::string, size_t> byClass;
    std::map<std::string, size_t> bySource;
    size_t records = 0;
    size_t levels = 0;
    size_t cubeMaps = 0;
    size_t nonPowerOfTwo = 0;
    size_t decodedPixels = 0;
    size_t shortChains = 0;

    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        REQUIRE(pack);
        const image::TextureLoader loader(*pack);
        for (const container::AssetRecord* record : loader.textures()) {
            INFO(f.relative.generic_string() << " " << record->chunk);
            Result<image::Image> image = loader.load(*record);
            REQUIRE(image);
            ++records;
            byClass[record->record.flagText()] += 1;
            bySource[image::sourceFormatName(image->source)] += 1;
            levels += image->levels.size();

            REQUIRE(image->mipCount() >= 1);
            CHECK(image->levels.size() == static_cast<size_t>(image->faces()) * image->mipCount());
            CHECK(image->width == image->levels.front().width);
            CHECK(image->height == image->levels.front().height);

            const bool packed = record->record.flag == image::recordClass::kTexture ||
                                record->record.flag == image::recordClass::kReflectionMap;
            if (record->record.flag == image::recordClass::kReflectionMap) {
                CHECK(image->faces() == 6);
                ++cubeMaps;
            } else {
                CHECK(image->faces() == 1);
            }
            if (packed) {
                // Sizes of the mip chained classes are powers of two throughout.
                CHECK(powerOfTwo(image->width));
                CHECK(powerOfTwo(image->height));
                u32 full = 1;
                for (u32 w = image->width, h = image->height; w > 1 || h > 1; ++full) {
                    w = w > 1 ? w / 2 : 1;
                    h = h > 1 ? h / 2 : 1;
                }
                if (image->mipCount() != full) {
                    ++shortChains;
                }
            } else if (!powerOfTwo(image->width) || !powerOfTwo(image->height)) {
                ++nonPowerOfTwo;
            }

            for (const image::MipLevel& level : image->levels) {
                CHECK(level.data.size() == levelByteSize(image->format, level.width, level.height));
            }
            // Decoding the top level of every face covers every block of the
            // largest surface; the smaller levels use the same code path.
            for (u32 face = 0; face < image->faces(); ++face) {
                Result<Bytes> rgba = image::toRgba8(*image, face, 0);
                REQUIRE(rgba);
                REQUIRE(rgba->size() == static_cast<size_t>(image->width) * image->height * 4);
                decodedPixels += rgba->size() / 4;
            }
        }
    }

    WARN("picture records " << records << ", levels " << levels << ", cube maps " << cubeMaps << ", decoded pixels "
                            << decodedPixels << ", short mip chains " << shortChains
                            << ", pictures whose size is not a power of two " << nonPowerOfTwo);
    for (const auto& [name, count] : byClass) {
        WARN("class " << name << ": " << count);
    }
    for (const auto& [name, count] : bySource) {
        WARN("stored as " << name << ": " << count);
    }

    CHECK(records == 7193);
    CHECK(cubeMaps == 13);
    CHECK(byClass["(61,0,65,0)"] == 6893);
    CHECK(byClass["(153,0,65,0)"] == 13);
    CHECK(byClass["(152,0,65,0)"] == 199);
    CHECK(byClass["(118,0,65,0)"] == 53);
    CHECK(byClass["(119,0,65,0)"] == 35);
    CHECK(bySource["DXT1"] == 4459);
    CHECK(bySource["DXT3"] == 553);
    CHECK(bySource["DXT5"] == 1861);
    CHECK(bySource["BGRA 32 bit"] == 221);
    CHECK(bySource["RGB 24 bit"] == 11);
    CHECK(bySource["RGB565"] == 88);
}

TEST_CASE("every loose DDS file of the installation decodes", "[image][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    ContentRoot content(root);
    size_t files = 0;
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::LooseTexture) {
            continue;
        }
        INFO(f.relative.generic_string());
        Result<Bytes> data = file::readAll(f.path);
        REQUIRE(data);
        Result<image::Image> image = image::decodeDds(*data, f.path.filename().string());
        REQUIRE(image);
        CHECK(image->width > 0);
        CHECK(image->mipCount() >= 1);
        REQUIRE(image::toRgba8(*image, 0, 0));
        ++files;
    }
    CHECK(files == 97);
}

TEST_CASE("write a spread of decoded textures for a look by eye", "[image][game][.dump]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    struct Wanted
    {
        const char* pack;
        const char* chunk;
        u32 face;
    };
    // A spread over the classes, the stored formats and the kinds of artwork:
    // character skin, bark and foliage, terrain, metal, sky, a cube face, an
    // icon with alpha and both interface picture classes.
    const std::vector<Wanted> wanted{
        {"Character Beetle.prp", "[FIRE_BEETLE]TX\\0", 0},
        {"Character Beetle.prp", "[FIRE_BEETLE]TX\\1", 0},
        {"Character Beetle.prp", "[FIRE_BEETLE]TX\\2", 0},
        {"Character Catherine.prp", "[FEMALE]TX\\3", 0},
        {"Character Catherine.prp", "[FEMALE]TX\\0", 0},
        {"Character Halfling.prp", "[HALFLING]TX\\0", 0},
        {"Character Halfling.prp", "[HALFLING]TX\\2", 0},
        {"System Content1.prp", "[OVERLORD]TX\\0", 0},
        {"System Content1.prp", "[HELMETS_OVERLORD]TX\\0", 0},
        {"System Content1.prp", "[TREASURE]TX\\2", 0},
        {"System Content1.prp", "[REFLECTIONMAPS]TX\\1", 0},
        {"System Content1.prp", "[REFLECTIONMAPS]TX\\1", 2},
        {"System Content1.prp", "[ICON_COLOURSMP]IMG\\1", 0},
        {"Env Dwarf - Quarry.prp", "[DWARF_VEGETATION]TX\\0", 0},
        {"Env Dwarf - Quarry.prp", "[DWARF_VEGETATION]TX\\7", 0},
        {"Env Dwarf - Quarry.prp", "[TERRAINTEXTURES_DWARF]TX\\0", 0},
        {"Env Dwarf - Quarry.prp", "[SKY_DOMAIN04]TX\\2", 0},
        {"Interface.prp", "[ICON_MINION]IMG\\6", 0},
        {"Interface.prp", "[PLACEHOLDER]IMG\\0", 0},
        {"Interface.prp", "[PLACEHOLDER]IMG\\66", 0},
    };

    std::map<std::string, std::filesystem::path> packs;
    ContentRoot content(root);
    for (const ContentFile& f : content.scan()) {
        if (f.kind == ContentKind::ResourcePack) {
            packs.emplace(f.path.filename().string(), f.path);
        }
    }

    const std::filesystem::path out = std::filesystem::temp_directory_path() / "towerheart_textures";
    std::filesystem::create_directories(out);
    size_t written = 0;
    for (size_t i = 0; i < wanted.size(); ++i) {
        const Wanted& w = wanted[i];
        INFO(w.pack << " " << w.chunk);
        const auto it = packs.find(w.pack);
        REQUIRE(it != packs.end());
        Result<container::Pack> pack = container::Pack::open(it->second);
        REQUIRE(pack);
        Result<image::Image> picture = image::TextureLoader(*pack).load(w.chunk);
        REQUIRE(picture);
        Result<Bytes> rgba = image::toRgba8(*picture, w.face, 0);
        REQUIRE(rgba);

        std::string name = i < 10 ? "0" + std::to_string(i) : std::to_string(i);
        name += "_";
        name += image::sourceFormatName(picture->source);
        name += "_face" + std::to_string(w.face) + "_" + picture->name;
        const std::string forbidden = R"(\/:*?"<>|& )";
        for (char& c : name) {
            if (forbidden.find(c) != std::string::npos) {
                c = '_';
            }
        }
        REQUIRE(writeTga(out / (name + ".tga"), picture->width, picture->height, *rgba));
        ++written;
    }
    WARN("wrote " << written << " textures to " << out.string());
}
