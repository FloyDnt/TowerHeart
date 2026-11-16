// What the texture document asks before a picture replaces a texture: the
// sentence that says what will be written, the materials that read the
// texture as a normal map, and the refusals.

#include "texture_replace.hpp"

#include <th/image/encode.hpp>

#include <catch2/catch_test_macros.hpp>
#include <string>

using namespace th;
using namespace th::app;

namespace {

/// A DXT1 texture of `levels` levels from `width` x `height`, its blocks zero.
image::Image texture(image::PixelFormat format, u32 width, u32 height, size_t levels)
{
    image::Image out;
    out.format = format;
    out.width = width;
    out.height = height;
    for (size_t i = 0; i < levels; ++i) {
        const u32 w = std::max(1u, width >> i);
        const u32 h = std::max(1u, height >> i);
        out.levels.push_back(image::MipLevel{w, h, Bytes(image::levelByteSize(format, w, h), 0xff)});
    }
    return out;
}

ReplaceSubject subjectOf(const image::Image& stored, std::string recordClass = "(61,0,65,0)")
{
    return ReplaceSubject{&stored, std::move(recordClass), "brick.dds", {}};
}

bool holds(const std::string& text, const char* part)
{
    return text.find(part) != std::string::npos;
}

} // namespace

TEST_CASE("the question names the size a picture is scaled to and the format it is encoded into", "[state]")
{
    const image::Image stored = texture(image::PixelFormat::Bc3, 256, 128, 9);
    const ReplaceOffer scaled =
        replaceOffer(subjectOf(stored), texture(image::PixelFormat::Rgba8, 300, 200, 1), "photo.png");
    CHECK(scaled.refusal.empty());
    CHECK(holds(scaled.text, "brick.dds (256x128 BC3 (DXT5), 9 levels)"));
    CHECK(holds(scaled.text, "photo.png (300x200 RGBA8)"));
    CHECK(holds(scaled.text, "scaled to 256x128, its 9 levels made by halving and encoded as BC3 (DXT5)"));
    CHECK_FALSE(holds(scaled.text, "normal map"));
    const ReplaceOffer kept = replaceOffer(subjectOf(stored), texture(image::PixelFormat::Rgba8, 256, 128, 1), "p.png");
    CHECK(holds(kept.text, "kept at 256x128"));
    const ReplaceOffer copied =
        replaceOffer(subjectOf(stored), texture(image::PixelFormat::Bc3, 256, 128, 9), "Resources/X.prp|[X]TX\\1");
    CHECK(holds(copied.text, "copied level by level, byte for byte"));
}

TEST_CASE("the question names the materials that read the texture as a normal map", "[state]")
{
    const image::Image stored = texture(image::PixelFormat::Bc3, 64, 64, 7);
    ReplaceSubject subject = subjectOf(stored);
    subject.normalMapOf = {"Stalagmite", "Stalagtite"};
    const ReplaceOffer offer = replaceOffer(subject, texture(image::PixelFormat::Rgba8, 64, 64, 1), "n.png");
    CHECK(holds(offer.text, "The materials Stalagmite, Stalagtite of this pack read it as a normal map"));
    CHECK(holds(offer.text, "x from the alpha and y from the green"));
}

TEST_CASE("a cube map, an interface picture, a loose file and an empty picture take no picture", "[state]")
{
    const image::Image stored = texture(image::PixelFormat::Bc1, 8, 8, 4);
    const image::Image picture = texture(image::PixelFormat::Rgba8, 8, 8, 1);
    CHECK(holds(replaceOffer(subjectOf(stored, "(153,0,65,0)"), picture, "p.png").refusal, "cube map"));
    CHECK(holds(replaceOffer(subjectOf(stored, "(152,0,65,0)"), picture, "p.png").refusal, "interface picture"));
    CHECK(holds(replaceOffer(subjectOf(stored, ""), picture, "p.png").refusal, "loose file"));
    CHECK(holds(replaceOffer(subjectOf(stored), image::Image{}, "p.png").refusal, "holds no pixels"));
    image::Image cube = picture;
    cube.cubeMap = true;
    CHECK(holds(replaceOffer(subjectOf(stored), cube, "p.png").refusal, "cube map"));
}
