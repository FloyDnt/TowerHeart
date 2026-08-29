// Composition of a picture into the frame the texture document draws, tested
// without Qt: the composer is a plain function over RGBA8, so the channel
// views, the transparency board and the choice of level are checked here and
// the widget is left with nothing but zoom and pan.
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <texture_frame.hpp>
#include <vector>

using namespace th;
using app::composeTextureFrame;
using app::TextureChannels;
using app::TextureFrame;

namespace {

struct Texel
{
    u8 r = 0;
    u8 g = 0;
    u8 b = 0;
    u8 a = 255;
};

/// Picture of RGBA8 levels, which the composer takes as they are; the
/// compressed formats come in through the [game] case below.
image::Image makeImage(const std::vector<std::pair<u32, u32>>& sizes, bool cubeMap = false)
{
    image::Image picture;
    picture.format = image::PixelFormat::Rgba8;
    picture.source = image::SourceFormat::Bgra32;
    picture.cubeMap = cubeMap;
    for (const auto& [width, height] : sizes) {
        image::MipLevel level;
        level.width = width;
        level.height = height;
        level.data.assign(static_cast<size_t>(width) * height * 4, 0);
        picture.levels.push_back(std::move(level));
    }
    picture.width = picture.levels.front().width;
    picture.height = picture.levels.front().height;
    return picture;
}

void setTexel(image::Image& picture, size_t level, u32 x, u32 y, const Texel& texel)
{
    image::MipLevel& mip = picture.levels[level];
    u8* at = mip.data.data() + (static_cast<size_t>(y) * mip.width + x) * 4;
    at[0] = texel.r;
    at[1] = texel.g;
    at[2] = texel.b;
    at[3] = texel.a;
}

void fillLevel(image::Image& picture, size_t level, const Texel& texel)
{
    const image::MipLevel& mip = picture.levels[level];
    for (u32 y = 0; y < mip.height; ++y) {
        for (u32 x = 0; x < mip.width; ++x) {
            setTexel(picture, level, x, y, texel);
        }
    }
}

Texel frameTexel(const TextureFrame& frame, u32 x, u32 y)
{
    const u8* at = frame.pixels.data() + (static_cast<size_t>(y) * frame.width + x) * 4;
    return Texel{at[0], at[1], at[2], at[3]};
}

/// Grey of the board under that texel, so a test can name the square without
/// repeating the parity rule.
u8 board(u32 x, u32 y)
{
    return ((x / app::kCheckerSquare) + (y / app::kCheckerSquare)) % 2 == 0 ? app::kCheckerLight : app::kCheckerDark;
}

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("the channel views of a level", "[texture]")
{
    image::Image picture = makeImage({{16, 16}});
    fillLevel(picture, 0, Texel{10, 20, 30, 255});
    setTexel(picture, 0, 0, 0, Texel{200, 100, 50, 255});  // opaque
    setTexel(picture, 0, 1, 0, Texel{200, 100, 50, 0});    // gone, light square
    setTexel(picture, 0, 9, 0, Texel{200, 100, 50, 0});    // gone, dark square
    setTexel(picture, 0, 2, 0, Texel{255, 255, 255, 128}); // half way

    SECTION("RGB puts the colour on the board")
    {
        const Result<TextureFrame> frame = composeTextureFrame(picture, 0, 0, TextureChannels::Rgb);
        REQUIRE(frame);
        CHECK(frame->width == 16);
        CHECK(frame->height == 16);
        CHECK(frame->pixels.size() == 16 * 16 * 4);

        const Texel opaque = frameTexel(*frame, 0, 0);
        CHECK(opaque.r == 200);
        CHECK(opaque.g == 100);
        CHECK(opaque.b == 50);
        CHECK(opaque.a == 255); // the frame is always opaque: the board is in it

        // where the alpha is zero nothing of the colour survives, and the two
        // greys of the board say which square the texel sits on
        const Texel light = frameTexel(*frame, 1, 0);
        CHECK(light.r == app::kCheckerLight);
        CHECK(light.g == app::kCheckerLight);
        CHECK(light.b == app::kCheckerLight);
        const Texel dark = frameTexel(*frame, 9, 0);
        CHECK(dark.r == app::kCheckerDark);
        CHECK(dark.b == app::kCheckerDark);
        CHECK(board(1, 0) == app::kCheckerLight);
        CHECK(board(9, 0) == app::kCheckerDark);
        CHECK(board(1, 8) == app::kCheckerDark);

        // half an alpha lands half way between the board and the colour
        const Texel blended = frameTexel(*frame, 2, 0);
        CHECK(blended.r == 204);
        CHECK(blended.r > app::kCheckerLight);
        CHECK(blended.r < 255);
    }

    SECTION("a single channel is grey and ignores the alpha")
    {
        const Result<TextureFrame> red = composeTextureFrame(picture, 0, 0, TextureChannels::Red);
        REQUIRE(red);
        for (u32 x = 0; x < 2; ++x) {
            // both the opaque texel and the one next to it that is gone carry
            // the same red, and a channel view shows it
            const Texel grey = frameTexel(*red, x, 0);
            CHECK(grey.r == 200);
            CHECK(grey.g == 200);
            CHECK(grey.b == 200);
            CHECK(grey.a == 255);
        }
        CHECK(frameTexel(*red, 5, 5).r == 10);

        const Result<TextureFrame> green = composeTextureFrame(picture, 0, 0, TextureChannels::Green);
        REQUIRE(green);
        CHECK(frameTexel(*green, 0, 0).g == 100);
        CHECK(frameTexel(*green, 5, 5).g == 20);

        const Result<TextureFrame> blue = composeTextureFrame(picture, 0, 0, TextureChannels::Blue);
        REQUIRE(blue);
        CHECK(frameTexel(*blue, 0, 0).b == 50);
        CHECK(frameTexel(*blue, 5, 5).b == 30);
    }

    SECTION("alpha is shown as the mask it is")
    {
        const Result<TextureFrame> frame = composeTextureFrame(picture, 0, 0, TextureChannels::Alpha);
        REQUIRE(frame);
        CHECK(frameTexel(*frame, 0, 0).r == 255);
        CHECK(frameTexel(*frame, 1, 0).r == 0);
        CHECK(frameTexel(*frame, 2, 0).r == 128);
        // no board under a mask: a black texel here means "nothing there"
        CHECK(frameTexel(*frame, 9, 0).r == 0);
        CHECK(frameTexel(*frame, 9, 0).a == 255);
    }
}

TEST_CASE("the composer takes the level and the face it is asked for", "[texture]")
{
    SECTION("mip chain")
    {
        image::Image picture = makeImage({{8, 8}, {4, 4}, {2, 2}, {1, 1}});
        fillLevel(picture, 0, Texel{10, 10, 10, 255});
        fillLevel(picture, 1, Texel{20, 20, 20, 255});
        fillLevel(picture, 2, Texel{30, 30, 30, 255});
        fillLevel(picture, 3, Texel{40, 40, 40, 255});
        CHECK(picture.mipCount() == 4);

        const std::array<u8, 4> expected{10, 20, 30, 40};
        const std::array<u32, 4> sides{8, 4, 2, 1};
        for (u32 mip = 0; mip < 4; ++mip) {
            const Result<TextureFrame> frame = composeTextureFrame(picture, 0, mip, TextureChannels::Rgb);
            REQUIRE(frame);
            CHECK(frame->width == sides[mip]);
            CHECK(frame->height == sides[mip]);
            CHECK(frameTexel(*frame, 0, 0).r == expected[mip]);
        }
        CHECK_FALSE(composeTextureFrame(picture, 0, 4, TextureChannels::Rgb));
        CHECK_FALSE(composeTextureFrame(picture, 1, 0, TextureChannels::Rgb));
    }

    SECTION("cube map faces")
    {
        // six chains of two levels in a row, the way a reflection map stores them
        image::Image picture = makeImage(
            {{4, 4}, {2, 2}, {4, 4}, {2, 2}, {4, 4}, {2, 2}, {4, 4}, {2, 2}, {4, 4}, {2, 2}, {4, 4}, {2, 2}}, true);
        CHECK(picture.faces() == 6);
        CHECK(picture.mipCount() == 2);
        for (u32 face = 0; face < 6; ++face) {
            fillLevel(picture, static_cast<size_t>(face) * 2, Texel{static_cast<u8>(face + 1), 0, 0, 255});
            fillLevel(picture, static_cast<size_t>(face) * 2 + 1, Texel{static_cast<u8>(face + 101), 0, 0, 255});
        }
        for (u32 face = 0; face < 6; ++face) {
            const Result<TextureFrame> top = composeTextureFrame(picture, face, 0, TextureChannels::Red);
            REQUIRE(top);
            CHECK(top->width == 4);
            CHECK(frameTexel(*top, 0, 0).r == face + 1);
            const Result<TextureFrame> small = composeTextureFrame(picture, face, 1, TextureChannels::Red);
            REQUIRE(small);
            CHECK(small->width == 2);
            CHECK(frameTexel(*small, 0, 0).r == face + 101);
        }
        CHECK_FALSE(composeTextureFrame(picture, 6, 0, TextureChannels::Rgb));
    }
}

TEST_CASE("the zoom of the document runs in steps from 12.5% to 1600%", "[texture]")
{
    CHECK(app::kMinZoom == 0.125f);
    CHECK(app::kMaxZoom == 16.0f);

    float zoom = app::kMinZoom;
    std::vector<float> up;
    for (int i = 0; i < 10; ++i) {
        zoom = app::zoomStep(zoom, 1);
        up.push_back(zoom);
    }
    // eight steps in the range, and the top one holds
    CHECK(up == std::vector<float>{0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f, 16.0f, 16.0f, 16.0f});
    CHECK(app::zoomStep(app::kMinZoom, -1) == app::kMinZoom);
    CHECK(app::zoomStep(app::kMaxZoom, 1) == app::kMaxZoom);
    CHECK(app::zoomStep(1.0f, 0) == 1.0f);

    // a zoom between two steps, which is where fitting a picture leaves it,
    // moves to the neighbour on that side
    CHECK(app::zoomStep(0.37f, 1) == 0.5f);
    CHECK(app::zoomStep(0.37f, -1) == 0.25f);
    // and one outside the range is pulled back into it
    CHECK(app::zoomStep(100.0f, -1) == app::kMaxZoom);
    CHECK(app::zoomStep(0.001f, 1) == app::kMinZoom);
}

TEST_CASE("fitting picks the largest step that shows the whole picture", "[texture]")
{
    CHECK(app::fitZoom(512, 512, 1000, 800) == 1.0f);
    CHECK(app::fitZoom(1024, 1024, 1000, 800) == 0.5f);
    CHECK(app::fitZoom(256, 512, 1000, 800) == 1.0f);
    // a small interface picture is blown up instead of sitting in a corner
    CHECK(app::fitZoom(29, 28, 1000, 800) == 16.0f);
    CHECK(app::fitZoom(80, 80, 1000, 800) == 8.0f);
    // and one that does not fit even at the smallest step still gets it
    CHECK(app::fitZoom(4096, 4096, 100, 100) == app::kMinZoom);
    CHECK(app::fitZoom(0, 0, 1000, 800) == 1.0f);
    CHECK(app::fitZoom(64, 64, 0, 0) == 1.0f);
}

TEST_CASE("pictures of every class compose into frames of the document", "[texture][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    ContentRoot content(root);
    REQUIRE(content.valid());

    std::map<std::string, std::filesystem::path> packs;
    std::vector<std::filesystem::path> loose;
    for (const ContentFile& f : content.scan()) {
        if (f.kind == ContentKind::ResourcePack) {
            packs.emplace(f.path.filename().string(), f.path);
        } else if (f.kind == ContentKind::LooseTexture) {
            loose.push_back(f.path);
        }
    }

    struct Wanted
    {
        const char* pack;
        const char* chunk;
        const char* recordClass;
        u32 width;
        u32 height;
        u32 faces;
        u32 mips;
        image::SourceFormat source;
        std::optional<u32> colourKey;
    };
    // one record of every picture class: a mip chained texture with an alpha
    // cutout, a cube map, a 32 bit icon and a 16 bit picture with a colour key
    const std::vector<Wanted> wanted{
        {"Env Dwarf - Quarry.prp", "[DWARF_VEGETATION]TX\\7", "(61,0,65,0)", 256, 512, 1, 10, image::SourceFormat::Dxt5,
         std::nullopt},
        {"System Content1.prp", "[REFLECTIONMAPS]TX\\1", "(153,0,65,0)", 128, 128, 6, 8, image::SourceFormat::Dxt1,
         std::nullopt},
        {"Interface.prp", "[ICON_MINION]IMG\\6", "(152,0,65,0)", 80, 80, 1, 1, image::SourceFormat::Bgra32,
         std::nullopt},
        {"Interface.prp", "[PLACEHOLDER]IMG\\40", "(119,0,65,0)", 7, 6, 1, 1, image::SourceFormat::Rgb565, 0xf800u},
    };

    size_t composed = 0;
    size_t keyedTexels = 0;
    for (const Wanted& w : wanted) {
        INFO(w.pack << " " << w.chunk);
        const auto file = packs.find(w.pack);
        REQUIRE(file != packs.end());
        Result<container::Pack> pack = container::Pack::open(file->second);
        REQUIRE(pack);
        const container::AssetRecord* record = pack->findRecord(w.chunk);
        REQUIRE(record != nullptr);
        CHECK(record->record.flagText() == w.recordClass);
        Result<image::Image> picture = image::loadTexture(*record, pack->bytes());
        REQUIRE(picture);
        CHECK(picture->width == w.width);
        CHECK(picture->height == w.height);
        CHECK(picture->faces() == w.faces);
        CHECK(picture->mipCount() == w.mips);
        CHECK(picture->source == w.source);
        CHECK(picture->colourKey == w.colourKey);

        // every level of every face reaches the canvas at the size the level
        // carries, which is what the mip and face lists of the document offer
        for (u32 face = 0; face < picture->faces(); ++face) {
            for (u32 mip = 0; mip < picture->mipCount(); ++mip) {
                const image::MipLevel* level = picture->level(face, mip);
                REQUIRE(level != nullptr);
                const Result<TextureFrame> frame = composeTextureFrame(*picture, face, mip, TextureChannels::Rgb);
                REQUIRE(frame);
                CHECK(frame->width == level->width);
                CHECK(frame->height == level->height);
                CHECK(frame->pixels.size() == static_cast<size_t>(level->width) * level->height * 4);
                ++composed;
            }
        }
        CHECK_FALSE(composeTextureFrame(*picture, picture->faces(), 0, TextureChannels::Rgb));
        CHECK_FALSE(composeTextureFrame(*picture, 0, picture->mipCount(), TextureChannels::Rgb));

        // the top level in all five views, and the frame stays opaque in each
        for (const TextureChannels channels : {TextureChannels::Rgb, TextureChannels::Red, TextureChannels::Green,
                                               TextureChannels::Blue, TextureChannels::Alpha}) {
            const Result<TextureFrame> frame = composeTextureFrame(*picture, 0, 0, channels);
            REQUIRE(frame);
            bool opaque = true;
            for (size_t i = 3; i < frame->pixels.size(); i += 4) {
                opaque = opaque && frame->pixels[i] == 255;
            }
            CHECK(opaque);
            ++composed;
        }

        // where the picture is transparent the board is all that is left, and
        // for the keyed class that is exactly where the colour key sits
        const Result<Bytes> rgba = image::toRgba8(*picture, 0, 0);
        REQUIRE(rgba);
        const Result<TextureFrame> frame = composeTextureFrame(*picture, 0, 0, TextureChannels::Rgb);
        REQUIRE(frame);
        size_t transparent = 0;
        bool boardShowsThrough = true;
        for (u32 y = 0; y < frame->height; ++y) {
            for (u32 x = 0; x < frame->width; ++x) {
                if ((*rgba)[(static_cast<size_t>(y) * frame->width + x) * 4 + 3] != 0) {
                    continue;
                }
                ++transparent;
                const Texel texel = frameTexel(*frame, x, y);
                const u8 grey = board(x, y);
                boardShowsThrough = boardShowsThrough && texel.r == grey && texel.g == grey && texel.b == grey;
            }
        }
        CHECK(boardShowsThrough);
        if (picture->colourKey) {
            keyedTexels = transparent;
        }
        WARN(w.chunk << ": " << transparent << " of " << frame->width * frame->height
                     << " texels let the board through");
    }

    // the loose files are the only real DDS of the installation; one of them
    // goes through the same composer
    REQUIRE(loose.size() == 97);
    const auto loading = std::find_if(loose.begin(), loose.end(), [](const std::filesystem::path& p) {
        return p.filename().string() == "Overlord_Loading_ENG.dds";
    });
    REQUIRE(loading != loose.end());
    const Result<Bytes> data = file::readAll(*loading);
    REQUIRE(data);
    Result<image::Image> screen = image::decodeDds(*data, loading->filename().string());
    REQUIRE(screen);
    const Result<TextureFrame> frame = composeTextureFrame(*screen, 0, 0, TextureChannels::Rgb);
    REQUIRE(frame);
    CHECK(frame->width == screen->width);
    CHECK(frame->height == screen->height);
    ++composed;
    WARN("Overlord_Loading_ENG.dds: " << screen->width << " x " << screen->height << ", "
                                      << image::sourceFormatName(screen->source) << ", " << screen->mipCount()
                                      << " mips");

    CHECK(composed == 81);
    // the colour key of that check box covers its rounded corners, and every
    // one of those texels comes out of the composer as board
    CHECK(keyedTexels == 15);
}
