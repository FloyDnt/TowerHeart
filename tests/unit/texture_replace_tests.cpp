// What the texture document asks before a picture replaces a texture: made
// from the rule the session writes by (lab::fitPicture, lab::planTexture), so
// the question promises a copy exactly where the step copies; the materials
// that read the texture as a normal map; the refusals.

#include "texture_replace.hpp"

#include <th/image/encode.hpp>
#include <th/lab/texture_edit.hpp>

#include <catch2/catch_test_macros.hpp>
#include <set>
#include <string>
#include <vector>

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

namespace {

/// A picture of the blue kind: every texel the normal (0.6, 0, 0.8), opaque.
image::Image blueNormal(u32 side)
{
    image::Image out = picture(image::PixelFormat::Rgba8, side, side, 1);
    for (size_t t = 0; t + 4 <= out.levels.front().data.size(); t += 4) {
        Bytes& data = out.levels.front().data;
        data[t] = 204;
        data[t + 1] = 128;
        data[t + 2] = 229;
        data[t + 3] = 255;
    }
    return out;
}

OfferInput inputOf(const lab::TextureTarget& to, image::Image from, std::set<lab::TextureUse> uses = {})
{
    OfferInput out;
    out.target = to;
    out.picture = std::move(from);
    out.pictureName = "photo.png";
    out.uses = std::move(uses);
    return out;
}

} // namespace

TEST_CASE("the question of a form names the shape the record goes to", "[state]")
{
    const OfferInput input = inputOf(target(image::PixelFormat::Bc1, 512, 512, 10),
                                     picture(image::PixelFormat::Rgba8, 256, 256, 1), {lab::TextureUse::Colour});
    lab::TextureForm form;
    form.size = lab::TextureForm::Size::Picture;
    form.format = image::PixelFormat::Bc3;
    const ReplaceOffer offer = formOffer(input, form);
    INFO(offer.text);
    CHECK(offer.refusal.empty());
    CHECK(holds(offer.text, "kept at 256x256, its 9 levels made by halving and encoded as BC3 (DXT5)"));
    CHECK(holds(offer.text, "The record goes to 256x256 BC3 (DXT5), 9 levels: its list of levels is written anew."));
    CHECK(formOffer(input, lab::TextureForm{}).text.find("keeps its size, format and level count") !=
          std::string::npos);

    lab::TextureForm top;
    top.levels = lab::TextureForm::Levels::TopAlone;
    const OfferInput terrain = inputOf(input.target, input.picture, {lab::TextureUse::Terrain});
    CHECK(formOffer(terrain, top).refusal == "no terrain picture of the game holds its top level alone");
}

TEST_CASE("the choices of a replace are what the game holds for the uses of the texture", "[state]")
{
    const lab::TextureTarget mask = target(image::PixelFormat::Bc1, 256, 256, 9);
    const FormChoices choices =
        formChoices(inputOf(mask, picture(image::PixelFormat::Rgba8, 128, 64, 1), {lab::TextureUse::Mask}));
    CHECK(choices.pictureSize);
    CHECK(choices.formats == std::vector<image::PixelFormat>{image::PixelFormat::Bc1, image::PixelFormat::Bc2,
                                                             image::PixelFormat::Bc3, image::PixelFormat::Bgr8});
    CHECK(choices.topAlone);
    CHECK_FALSE(choices.wholeChain); // the chain is whole already
    CHECK_FALSE(choices.blueNormal);
    const FormChoices odd = formChoices(inputOf(mask, picture(image::PixelFormat::Rgba8, 300, 200, 1)));
    CHECK_FALSE(odd.pictureSize);
    CHECK(odd.pictureSizeNote.find("powers of two") != std::string::npos);
    CHECK(odd.formats.size() == 5);

    OfferInput normal = inputOf(target(image::PixelFormat::Bc3, 64, 64, 7), blueNormal(64), {lab::TextureUse::Normal});
    normal.normalMapOf = {"Torso"};
    CHECK(formChoices(normal).blueNormal);
    CHECK(holds(formOffer(normal, lab::TextureForm{}).text, "unless it is turned into the layout of the game"));
    lab::TextureForm turn;
    turn.turnNormal = true;
    CHECK(holds(formOffer(normal, turn).text, "is turned into the layout of the game"));
}

TEST_CASE("six faces are put in the order of a cube map by the ends of their names", "[state]")
{
    Result<std::vector<size_t>> order =
        cubeFaceOrder({"sky_negz.png", "sky_posx.png", "SKY_NEGX.PNG", "sky_posy.tga", "sky_negy.png", "sky_posz.png"});
    REQUIRE(order);
    CHECK(*order == std::vector<size_t>{1, 2, 3, 4, 5, 0});
    CHECK_FALSE(cubeFaceOrder({"a.png", "b.png"}));
    CHECK_FALSE(cubeFaceOrder({"a_posx.png", "a_posx.png", "a_posy.png", "a_negy.png", "a_posz.png", "a_negz.png"}));
    CHECK_FALSE(cubeFaceOrder({"a_posx.png", "b.png", "a_posy.png", "a_negy.png", "a_posz.png", "a_negz.png"}));
    // the question names the file of each face in that order
    CHECK(cubeFacesText({"sky_posx.png", "SKY_NEGX.PNG", "sky_posy.tga", "sky_negy.png", "sky_posz.png",
                         "sky_negz.png"}) == "+X sky_posx.png, -X SKY_NEGX.PNG, +Y sky_posy.tga, -Y sky_negy.png, "
                                             "+Z sky_posz.png, -Z sky_negz.png");
}

TEST_CASE("a normal map is turned only into a format that holds an alpha", "[state]")
{
    OfferInput normal = inputOf(target(image::PixelFormat::Bc1, 64, 64, 7), blueNormal(64), {lab::TextureUse::Normal});
    normal.normalMapOf = {"Torso"};
    const FormChoices choices = formChoices(normal);
    CHECK(choices.blueNormal);
    CHECK_FALSE(offersTurn(choices, image::PixelFormat::Bc1));
    CHECK_FALSE(offersTurn(choices, image::PixelFormat::Bgr8));
    CHECK(offersTurn(choices, image::PixelFormat::Bc3));
    CHECK(offersTurn(choices, image::PixelFormat::Bgra8));
    lab::TextureForm turn;
    turn.turnNormal = true;
    CHECK(formOffer(normal, turn).refusal.find("which BC1 (DXT1) does not hold") != std::string::npos);
    turn.format = image::PixelFormat::Bc3;
    CHECK(formOffer(normal, turn).refusal.empty());
}
