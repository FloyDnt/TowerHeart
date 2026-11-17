// What the texture document asks before a picture replaces a texture: made
// from the rule the session writes by (lab::fitPicture, lab::planTexture), so
// the question promises a copy exactly where the step copies; the materials
// that read the texture as a normal map; the refusals.

#include "texture_replace.hpp"

#include <th/image/encode.hpp>
#include <th/lab/texture_edit.hpp>

#include <catch2/catch_test_macros.hpp>
#include <string>

using namespace th;
using namespace th::app;

namespace {

/// A picture of `levels` levels from `width` x `height`, its bytes as full
/// as the format needs.
image::Image picture(image::PixelFormat format, u32 width, u32 height, size_t levels)
{
    image::Image out;
    out.format = format;
    out.width = width;
    out.height = height;
    for (size_t i = 0; i < levels; ++i) {
        const u32 w = std::max(1u, width >> i);
        const u32 h = std::max(1u, height >> i);
        out.levels.push_back(image::MipLevel{w, h, Bytes(image::levelByteSize(format, w, h), 0x40)});
    }
    return out;
}

/// The target a record of that shape gives (lab::textureTarget, without a file).
lab::TextureTarget target(image::PixelFormat format, u32 width, u32 height, size_t levels)
{
    lab::TextureTarget out;
    out.chunk = "[TEST]TX\\0";
    out.name = "brick.dds";
    out.format = format;
    out.width = width;
    out.height = height;
    for (const image::MipLevel& level : picture(format, width, height, levels).levels) {
        out.levels.push_back(image::StoredLevel{level.width, level.height, 0, format, {}});
    }
    return out;
}

ReplaceOffer offerOf(const lab::TextureTarget& to, const image::Image& from, std::string_view name = "photo.png")
{
    return replaceOffer(to, lab::fitPicture(to, from), name, {});
}

bool holds(const std::string& text, const char* part)
{
    return text.find(part) != std::string::npos;
}

} // namespace

TEST_CASE("the question names the size a picture is scaled to and the format it is encoded into", "[state]")
{
    const lab::TextureTarget stored = target(image::PixelFormat::Bc3, 256, 128, 9);
    const ReplaceOffer scaled = offerOf(stored, picture(image::PixelFormat::Rgba8, 300, 200, 1));
    CHECK(scaled.refusal.empty());
    CHECK(holds(scaled.text, "brick.dds (256x128 BC3 (DXT5), 9 levels)"));
    CHECK(holds(scaled.text, "photo.png (300x200 RGBA8)"));
    CHECK(holds(scaled.text, "scaled to 256x128, its 9 levels made by halving and encoded as BC3 (DXT5)"));
    CHECK_FALSE(holds(scaled.text, "normal map"));
    CHECK(holds(offerOf(stored, picture(image::PixelFormat::Rgba8, 256, 128, 1)).text, "kept at 256x128"));
    CHECK(holds(offerOf(stored, picture(image::PixelFormat::Bc3, 256, 128, 9), "Resources/X.prp|[X]TX\\1").text,
                "copied level by level, byte for byte"));
    lab::TextureTarget punch = target(image::PixelFormat::Bc1, 64, 64, 7);
    punch.punchThrough = true;
    CHECK(holds(offerOf(punch, picture(image::PixelFormat::Rgba8, 64, 64, 1)).text, "a texel with an alpha under 128"));
}

TEST_CASE("the question promises a copy exactly where the session copies", "[state]")
{
    const lab::TextureTarget stored = target(image::PixelFormat::Bc1, 16, 8, 5);
    image::Image truncated = picture(image::PixelFormat::Bc1, 16, 8, 5);
    truncated.levels[2].data.pop_back(); // the size of a level, not the bytes it needs
    const image::Image pictures[] = {
        picture(image::PixelFormat::Bc1, 16, 8, 5),  // the same shape: a copy
        picture(image::PixelFormat::Bc1, 16, 8, 6),  // more levels than the record: a copy of the first five
        picture(image::PixelFormat::Bc1, 16, 8, 3),  // fewer levels: encoded
        picture(image::PixelFormat::Bc3, 16, 8, 5),  // another format: encoded
        picture(image::PixelFormat::Bc1, 32, 16, 6), // another size: encoded
        truncated,                                   // a level short of its bytes: encoded
    };
    size_t copies = 0;
    for (const image::Image& from : pictures) {
        Result<lab::TexturePlan> plan = lab::planTexture(stored, from);
        REQUIRE(plan);
        const ReplaceOffer offer = offerOf(stored, from);
        CHECK(holds(offer.text, "copied level by level") == plan->copied);
        CHECK(holds(offer.text, "scaled to") == plan->scaled);
        copies += plan->copied ? 1 : 0;
    }
    CHECK(copies == 2);
}

TEST_CASE("the question names the materials that read the texture as a normal map", "[state]")
{
    const lab::TextureTarget stored = target(image::PixelFormat::Bc3, 64, 64, 7);
    const image::Image from = picture(image::PixelFormat::Rgba8, 64, 64, 1);
    const ReplaceOffer offer =
        replaceOffer(stored, lab::fitPicture(stored, from), "n.png", {"Stalagmite", "Stalagtite"});
    CHECK(holds(offer.text, "The materials Stalagmite, Stalagtite of this pack read it as a normal map"));
    CHECK(holds(offer.text, "x from the alpha and y from the green"));
    const ReplaceOffer one = replaceOffer(stored, lab::fitPicture(stored, from), "n.png", {"Red"});
    CHECK(holds(one.text, "The material Red of this pack reads it as a normal map"));
}

TEST_CASE("an empty picture and a cube map are refused by the rule of the session", "[state]")
{
    const lab::TextureTarget stored = target(image::PixelFormat::Bc1, 8, 8, 4);
    CHECK(holds(offerOf(stored, image::Image{}).refusal, "holds no pixels"));
    image::Image cube = picture(image::PixelFormat::Rgba8, 8, 8, 1);
    cube.cubeMap = true;
    const ReplaceOffer refused = offerOf(stored, cube);
    CHECK(holds(refused.refusal, "cube map"));
    Result<lab::TexturePlan> plan = lab::planTexture(stored, cube);
    REQUIRE_FALSE(plan);
    CHECK(plan.error().message == refused.refusal);
}
