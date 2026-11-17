// The encoder of the five formats a texture record stores, the chain made by
// halving a picture, and the picture files a texture edit reads.

#include "image_builders.hpp"
#include "test_env.hpp"

#include <th/image/dds.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>
#include <th/image/png.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

/// A picture whose channels run across it, every texel of its own.
image::Rgba8Picture gradient(u32 width, u32 height, u32 seed = 0)
{
    image::Rgba8Picture out{width, height, Bytes(static_cast<size_t>(width) * height * 4)};
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* texel = out.pixels.data() + (static_cast<size_t>(y) * width + x) * 4;
            texel[0] = static_cast<u8>((x * 255) / std::max(1u, width - 1));
            texel[1] = static_cast<u8>((y * 255) / std::max(1u, height - 1));
            texel[2] = static_cast<u8>((x * 37 + y * 11 + seed) & 0xff);
            texel[3] = static_cast<u8>(255 - (x + y) * 8);
        }
    }
    return out;
}

Bytes encoded(const image::Rgba8Picture& picture, image::PixelFormat format,
              image::Bc1Alpha alpha = image::Bc1Alpha::Opaque)
{
    Result<Bytes> bytes = image::encodeLevel(picture, format, alpha);
    REQUIRE(bytes);
    return std::move(*bytes);
}

Bytes pngOf(const image::Rgba8Picture& picture)
{
    Result<Bytes> png = image::encodePng(picture.width, picture.height, picture.pixels);
    REQUIRE(png);
    return std::move(*png);
}

/// Peak signal to noise of two RGBA8 pictures over the channels `channels`.
double psnr(const Bytes& a, const Bytes& b, u32 channels)
{
    double sum = 0.0;
    size_t count = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (i % 4 < channels) {
            const double d = static_cast<double>(a[i]) - b[i];
            sum += d * d;
            ++count;
        }
    }
    return sum == 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / (sum / static_cast<double>(count)));
}

Bytes decodedLevel(const Bytes& level, image::PixelFormat format, u32 width, u32 height)
{
    image::Image picture;
    picture.format = format;
    picture.width = width;
    picture.height = height;
    picture.levels.push_back(image::MipLevel{width, height, level});
    Result<Bytes> rgba = image::toRgba8(picture, 0);
    REQUIRE(rgba);
    return std::move(*rgba);
}

/// A DXT1 chain of four levels from 8 x 8, the picture of the DDS case.
image::Image dxt1Chain()
{
    image::Image out;
    out.format = image::PixelFormat::Bc1;
    out.width = 8;
    out.height = 8;
    for (const image::Rgba8Picture& level : image::mipChain(gradient(8, 8), 4)) {
        out.levels.push_back(image::MipLevel{level.width, level.height, encoded(level, image::PixelFormat::Bc1)});
    }
    return out;
}

} // namespace

TEST_CASE("the encoder writes the plain formats as given and the block formats near the picture", "[texture][edit]")
{
    const image::Rgba8Picture picture = gradient(16, 16);
    const Bytes bgr = decodedLevel(encoded(picture, image::PixelFormat::Bgr8), image::PixelFormat::Bgr8, 16, 16);
    CHECK(psnr(bgr, picture.pixels, 3) == 99.0);
    const Bytes bgra = decodedLevel(encoded(picture, image::PixelFormat::Bgra8), image::PixelFormat::Bgra8, 16, 16);
    CHECK(bgra == picture.pixels);
    for (const image::PixelFormat format :
         {image::PixelFormat::Bc1, image::PixelFormat::Bc2, image::PixelFormat::Bc3}) {
        const Bytes level = encoded(picture, format);
        CHECK(level.size() == image::levelByteSize(format, 16, 16));
        // the blue of the picture is noise inside every block, which four
        // colours on a line hold only roughly
        const Bytes back = decodedLevel(level, format, 16, 16);
        CHECK(psnr(back, picture.pixels, 3) > 20.0);
        if (format != image::PixelFormat::Bc1) {
            CHECK(psnr(back, picture.pixels, 4) > 20.0);
        }
    }
    // the four bit alpha of DXT3 goes to the nearest of its sixteen steps
    image::Rgba8Picture alpha = gradient(4, 4);
    for (size_t i = 0; i < 16; ++i) {
        alpha.pixels[i * 4 + 3] = static_cast<u8>(i * 16 + 3);
    }
    const Bytes back = decodedLevel(encoded(alpha, image::PixelFormat::Bc2), image::PixelFormat::Bc2, 4, 4);
    for (size_t i = 0; i < 16; ++i) {
        CHECK(std::abs(static_cast<int>(back[i * 4 + 3]) - static_cast<int>(alpha.pixels[i * 4 + 3])) <= 8);
    }
    CHECK_FALSE(image::encodeLevel(picture, image::PixelFormat::Gray8));
    CHECK_FALSE(image::encodeLevel(image::Rgba8Picture{}, image::PixelFormat::Bc1));
}

TEST_CASE("a DXT1 level holds the texel that is not there only when asked", "[texture][edit]")
{
    image::Rgba8Picture picture = gradient(8, 4);
    for (u32 y = 0; y < 2; ++y) {
        for (u32 x = 0; x < 2; ++x) {
            picture.pixels[(y * 8 + x) * 4 + 3] = 0; // the corner of the first block
        }
    }
    for (u32 y = 0; y < 4; ++y) {
        for (u32 x = 4; x < 8; ++x) {
            picture.pixels[(y * 8 + x) * 4 + 3] = 10; // the whole second block
        }
    }
    const Bytes punch = encoded(picture, image::PixelFormat::Bc1, image::Bc1Alpha::PunchThrough);
    CHECK(image::usesPunchThrough(image::MipLevel{8, 4, punch}));
    const Bytes back = decodedLevel(punch, image::PixelFormat::Bc1, 8, 4);
    for (u32 y = 0; y < 4; ++y) {
        for (u32 x = 0; x < 8; ++x) {
            const bool clear = x >= 4 || (x < 2 && y < 2);
            CHECK(back[(y * 8 + x) * 4 + 3] == (clear ? 0 : 255));
        }
    }
    const Bytes opaque = encoded(picture, image::PixelFormat::Bc1);
    CHECK_FALSE(image::usesPunchThrough(image::MipLevel{8, 4, opaque}));
    const Bytes solid = decodedLevel(opaque, image::PixelFormat::Bc1, 8, 4);
    for (size_t i = 0; i < 32; ++i) {
        CHECK(solid[i * 4 + 3] == 255);
    }
}

TEST_CASE("a picture is halved by the mean of its bytes into the sizes of a chain", "[texture][edit]")
{
    image::Rgba8Picture picture{2, 2, Bytes(16, 0)};
    const u8 reds[4] = {1, 2, 2, 2};
    for (size_t i = 0; i < 4; ++i) {
        picture.pixels[i * 4] = reds[i];
        picture.pixels[i * 4 + 3] = static_cast<u8>(i * 80);
    }
    const image::Rgba8Picture half = image::halvePicture(picture);
    REQUIRE(half.width == 1);
    REQUIRE(half.height == 1);
    CHECK(half.pixels[0] == 1);   // 7 / 4, cut down
    CHECK(half.pixels[3] == 120); // (0 + 80 + 160 + 240) / 4
    const std::vector<image::Rgba8Picture> chain = image::mipChain(gradient(8, 2), 4);
    REQUIRE(chain.size() == 4);
    CHECK(chain[1].width == 4);
    CHECK(chain[1].height == 1);
    CHECK(chain[2].width == 2);
    CHECK(chain[3].width == 1);
    CHECK(chain[3].height == 1);
    const image::Rgba8Picture scaled = image::scalePicture(gradient(5, 3), 8, 4);
    CHECK(scaled.width == 8);
    CHECK(scaled.height == 4);
    CHECK(scaled.pixels.size() == 8 * 4 * 4);
}

TEST_CASE("a picture file is read by what it holds", "[texture][edit]")
{
    const image::Rgba8Picture picture = gradient(6, 3);
    Result<image::Image> png = image::decodePictureFile(pngOf(picture), "a.png");
    REQUIRE(png);
    CHECK(png->format == image::PixelFormat::Rgba8);
    CHECK(png->levels.front().data == picture.pixels);
    Result<Bytes> tga = image::encodeTga(6, 3, picture.pixels);
    REQUIRE(tga);
    Result<image::Image> fromTga = image::decodePictureFile(*tga, "a.tga");
    REQUIRE(fromTga);
    CHECK(image::topPicture(*fromTga)->pixels == picture.pixels);
    const image::Image stored = dxt1Chain();
    Result<Bytes> dds = image::encodeDds(stored);
    REQUIRE(dds);
    Result<image::Image> fromDds = image::decodePictureFile(*dds, "a.dds");
    REQUIRE(fromDds);
    CHECK(fromDds->format == image::PixelFormat::Bc1);
    CHECK(fromDds->levels.size() == 4);
    const Bytes junk{1, 2, 3, 4, 5};
    Result<image::Image> refused = image::decodePictureFile(junk, "junk.png");
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("junk.png") != std::string::npos);
}
