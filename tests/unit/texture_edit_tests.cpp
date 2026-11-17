// The picture of a texture replaced through its edit session: the request
// that writes the levels over the ones a record holds, its refusals, undo,
// redo and the replay of a recipe with its picture file.

#include "edit_builders.hpp"
#include "image_builders.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>
#include <th/image/png.hpp>
#include <th/lab/edit_line.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/texture_edit.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

constexpr const char* kPack = "Resources/Texture Pack.prp";
constexpr const char* kChain = "[TEST]TX\\0";    // DXT1 8x8, four levels
constexpr const char* kPlain = "[TEST]TX\\1";    // BGRA 4x2, three levels, padded rows
constexpr const char* kCube = "[TEST]TX\\2";     // a cube map
constexpr const char* kPicture = "[TEST]IMG\\0"; // an interface picture
constexpr const char* kPunch = "[TEST]TX\\3";    // DXT1 4x4 using the texel that is not there
constexpr u8 kPadding = 0x14;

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

/// The levels of a chain of `picture` in `format` as level records.
std::vector<LevelSpec> chainLevels(const image::Rgba8Picture& picture, image::PixelFormat format, i32 code,
                                   size_t count)
{
    std::vector<LevelSpec> out;
    for (const image::Rgba8Picture& level : image::mipChain(picture, count)) {
        out.push_back(
            LevelSpec{static_cast<i32>(level.width), static_cast<i32>(level.height), code, encoded(level, format)});
    }
    return out;
}

/// BGRA 4x2, 2x1, 1x1; the 1x1 row is padded to eight bytes with kPadding.
std::vector<LevelSpec> plainLevels()
{
    std::vector<LevelSpec> out = chainLevels(gradient(4, 2), image::PixelFormat::Bgra8, kCodeBgra32, 3);
    out.back().pixels.insert(out.back().pixels.end(), 4, kPadding);
    return out;
}

Bytes texturePack()
{
    image::Rgba8Picture punch = gradient(4, 4);
    punch.pixels[3] = 0;
    const std::vector<Bytes> records{
        pixelTextureRecord(
            {kChain, "chain.dds", {61, 0, 65, 0}, chainLevels(gradient(8, 8), image::PixelFormat::Bc1, kCodeDxt1, 4)}),
        pixelTextureRecord({kPlain, "plain.tga", {61, 0, 65, 0}, plainLevels()}),
        pixelTextureRecord(
            {kCube, "cube.dds", {153, 0, 65, 0}, std::vector<LevelSpec>(6, LevelSpec{4, 4, kCodeDxt1, Bytes(8, 0)})}),
        pictureRecord({kPicture, "Icon.TIF", {152, 0, 65, 0}, 2, 2, false, 0, Bytes(16, 0x40)}),
        pixelTextureRecord(
            {kPunch,
             "punch.dds",
             {61, 0, 65, 0},
             {LevelSpec{4, 4, kCodeDxt1, encoded(punch, image::PixelFormat::Bc1, image::Bc1Alpha::PunchThrough)}}}),
    };
    RuleList list;
    for (size_t i = 0; i < records.size(); ++i) {
        list.add(static_cast<u32>(i), records[i]);
    }
    RuleList item26;
    item26.addList(1, list);
    RuleList top;
    top.addList(container::packItem::kRecords, item26);
    return packBytes(top, "Texture Pack");
}

Bytes pngOf(const image::Rgba8Picture& picture)
{
    Result<Bytes> png = image::encodePng(picture.width, picture.height, picture.pixels);
    REQUIRE(png);
    return std::move(*png);
}

std::shared_ptr<const lab::TexturePicture> filePicture(const Bytes& bytes, std::string name)
{
    auto out = std::make_shared<lab::TexturePicture>();
    out->path = std::move(name);
    out->bytes = std::make_shared<const Bytes>(bytes);
    return out;
}

lab::EditRequest textureRequest(const char* chunk, std::shared_ptr<const lab::TexturePicture> picture)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    request.locator = lab::EditLocator::record(chunk);
    request.picture = std::move(picture);
    return request;
}

/// The texture of the chunk as the bytes hold it.
image::Image textureIn(ByteSpan bytes, const char* chunk)
{
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(bytes.begin(), bytes.end()));
    REQUIRE(pack);
    const container::AssetRecord* record = pack->findRecord(chunk);
    REQUIRE(record != nullptr);
    Result<image::Image> picture = image::loadTexture(*record, pack->bytes());
    REQUIRE(picture);
    return std::move(*picture);
}

} // namespace

TEST_CASE("a texture request writes the levels of the record and nothing else", "[texture][edit]")
{
    const Bytes original = texturePack();
    lab::EditSession session = sessionOf(original, kPack);
    const image::Rgba8Picture picture = gradient(20, 12, 99); // scaled to 8x8
    Result<lab::SessionEdit> applied = session.apply(textureRequest(kChain, filePicture(pngOf(picture), "pic.png")));
    INFO((applied ? std::string() : applied.error().message));
    REQUIRE(applied);
    CHECK(applied->label() == "picture of chain.dds");
    CHECK(applied->result.oldValue == "8x8 BC1 (DXT1), 4 levels");
    CHECK(applied->result.newValue == "pic.png 20x12 RGBA8, scaled to 8x8, 4 levels made by halving, encoded as BC1 "
                                      "(DXT1)");
    const Bytes after = bytesOf(session);
    REQUIRE(after.size() == original.size());
    const image::Image written = textureIn(after, kChain);
    CHECK(written.format == image::PixelFormat::Bc1);
    CHECK(written.levels.size() == 4);
    const image::Rgba8Picture expected = image::scalePicture(picture, 8, 8);
    CHECK(written.levels.front().data == encoded(expected, image::PixelFormat::Bc1));
    // every byte outside the pixels of the four levels as it was
    Result<lab::TextureTarget> target = lab::textureTarget(session.file(), kChain);
    REQUIRE(target);
    Bytes masked = after;
    for (const image::StoredLevel& level : target->levels) {
        std::copy_n(original.begin() + static_cast<std::ptrdiff_t>(level.pixels.offset), level.pixels.size(),
                    masked.begin() + static_cast<std::ptrdiff_t>(level.pixels.offset));
    }
    CHECK(masked == original);
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == original);
    REQUIRE(session.redo());
    CHECK(bytesOf(session) == after);
}

TEST_CASE("a picture of the format and the size of the record is copied, a padded row keeps its bytes",
          "[texture][edit]")
{
    const Bytes original = texturePack();
    lab::EditSession session = sessionOf(original, kPack);
    // a texture of the size, format and levels of the chain, other pixels
    auto other = std::make_shared<lab::TexturePicture>();
    other->origin = lab::TexturePicture::Origin::Texture;
    other->pack = kPack;
    other->chunk = kChain;
    image::Image twin = textureIn(original, kChain);
    twin.levels.front().data.assign(twin.levels.front().data.size(), 0x5a);
    other->texture = std::make_shared<const image::Image>(twin);
    Result<lab::SessionEdit> copied = session.apply(textureRequest(kChain, other));
    REQUIRE(copied);
    CHECK(copied->result.newValue == "Resources/Texture Pack.prp|[TEST]TX\\0 copied level by level");
    CHECK(textureIn(bytesOf(session), kChain).levels.front().data == twin.levels.front().data);
    // a BGRA record: the picture encoded into it, the padding of the 1x1 row kept
    Result<lab::SessionEdit> plain = session.apply(textureRequest(kPlain, filePicture(pngOf(gradient(2, 2)), "p.png")));
    REQUIRE(plain);
    Result<lab::TextureTarget> target = lab::textureTarget(session.file(), kPlain);
    REQUIRE(target);
    const image::StoredLevel& last = target->levels.back();
    REQUIRE(last.pixels.size() == 8);
    const ByteSpan bytes = session.bytes();
    for (size_t i = 4; i < 8; ++i) {
        CHECK(bytes[static_cast<size_t>(last.pixels.offset) + i] == kPadding);
    }
    CHECK(textureIn(bytes, kPlain).levels.front().data ==
          encoded(image::scalePicture(gradient(2, 2), 4, 2), image::PixelFormat::Bgra8));
}

TEST_CASE("a texture request that does not fit is refused with the reason and writes nothing", "[texture][edit]")
{
    const Bytes original = texturePack();
    lab::EditSession session = sessionOf(original, kPack);
    const auto picture = filePicture(pngOf(gradient(4, 4)), "pic.png");
    const auto refusal = [&](const lab::EditRequest& request) {
        Result<lab::SessionEdit> refused = session.apply(request);
        REQUIRE_FALSE(refused);
        CHECK(bytesOf(session) == original);
        CHECK(session.edits().empty());
        return refused.error().message;
    };
    CHECK(refusal(textureRequest(kCube, picture)).find("is a cube map") != std::string::npos);
    CHECK(refusal(textureRequest(kPicture, picture)).find("is an interface picture") != std::string::npos);
    CHECK(refusal(textureRequest("[TEST]TX\\9", picture)).find("no record of the pack carries") != std::string::npos);
    CHECK(refusal(textureRequest(kChain, filePicture(Bytes{1, 2, 3}, "broken.png"))).find("broken.png") !=
          std::string::npos);
    auto empty = std::make_shared<lab::TexturePicture>();
    empty->origin = lab::TexturePicture::Origin::Texture;
    empty->pack = kPack;
    empty->chunk = kChain;
    empty->texture = std::make_shared<const image::Image>();
    CHECK(refusal(textureRequest(kChain, empty)).find("holds no pixels") != std::string::npos);
    auto unread = std::make_shared<lab::TexturePicture>(*empty);
    unread->texture.reset();
    CHECK(refusal(textureRequest(kChain, unread)).find("is not read") != std::string::npos);
    CHECK(refusal(textureRequest(kChain, nullptr)).find("names no picture") != std::string::npos);
}

TEST_CASE("a DXT1 record that uses the texel that is not there keeps it", "[texture][edit]")
{
    lab::EditSession session = sessionOf(texturePack(), kPack);
    Result<lab::TextureTarget> target = lab::textureTarget(session.file(), kPunch);
    REQUIRE(target);
    CHECK(target->punchThrough);
    CHECK_FALSE(lab::textureTarget(session.file(), kChain)->punchThrough);
    image::Rgba8Picture picture = gradient(4, 4);
    picture.pixels[4 * 5 + 3] = 0;
    REQUIRE(session.apply(textureRequest(kPunch, filePicture(pngOf(picture), "hole.png"))));
    const image::Image written = textureIn(session.bytes(), kPunch);
    CHECK(image::usesPunchThrough(written.levels.front()));
    REQUIRE(session.apply(textureRequest(kChain, filePicture(pngOf(picture), "hole.png"))));
    CHECK_FALSE(image::usesPunchThrough(textureIn(session.bytes(), kChain).levels.front()));
}

TEST_CASE("the pictures of a session lay out as the original file, the rest of the session left out", "[texture][edit]")
{
    const Bytes original = texturePack();
    lab::EditSession session = sessionOf(original, kPack);
    CHECK_FALSE(lab::holdsTextureEdits(session));
    // a longer name moves every record behind the plain one
    lab::EditRequest name;
    name.locator = lab::EditLocator::record(kPlain);
    name.field = "21";
    name.value.text = "a much longer name of the plain picture.tga";
    REQUIRE(session.apply(name));
    REQUIRE(session.apply(textureRequest(kPunch, filePicture(pngOf(gradient(4, 4, 7)), "seven.png"))));
    CHECK(lab::holdsTextureEdits(session));
    Result<Bytes> pictures = lab::sessionPictures(session);
    REQUIRE(pictures);
    REQUIRE(pictures->size() == original.size());
    CHECK(textureIn(*pictures, kPunch).levels.front().data == textureIn(session.bytes(), kPunch).levels.front().data);
    Result<lab::TextureTarget> target = lab::textureTarget(sessionOf(original, kPack).file(), kPunch);
    REQUIRE(target);
    Bytes masked = *pictures;
    const Span pixels = target->levels.front().pixels;
    std::copy_n(original.begin() + static_cast<std::ptrdiff_t>(pixels.offset), pixels.size(),
                masked.begin() + static_cast<std::ptrdiff_t>(pixels.offset));
    CHECK(masked == original);
    CHECK(*pictures != original);
}

TEST_CASE("a recipe keeps the picture file of a texture edit in the mod folder", "[texture][edit]")
{
    const std::filesystem::path game = gameWith(scratchInstallation("th_texture_recipe_game"), kPack, texturePack());
    const std::filesystem::path mod = scratchFolder("th_texture_recipe_mod");
    lab::EditSession session = sessionOf(texturePack(), kPack);
    const Bytes first = pngOf(gradient(8, 8, 1));
    REQUIRE(session.apply(textureRequest(kChain, filePicture(first, "D:/pictures/brick.png"))));
    REQUIRE(session.apply(textureRequest(kPunch, filePicture(pngOf(gradient(4, 4, 2)), "C:/other/brick.png"))));
    auto fromGame = std::make_shared<lab::TexturePicture>();
    fromGame->origin = lab::TexturePicture::Origin::Texture;
    fromGame->pack = kPack;
    fromGame->chunk = kPlain;
    REQUIRE(lab::loadGameTexture(*fromGame, game));
    REQUIRE(session.apply(textureRequest(kChain, fromGame)));
    Result<lab::SavedMod> saved = lab::saveAsMod(session, mod, game);
    REQUIRE(saved);
    REQUIRE(saved->pictures.size() == 2);
    const std::filesystem::path folder = mod / "Resources" / "Texture Pack.prp.pictures";
    Result<Bytes> kept = file::readAll(folder / "brick.png");
    REQUIRE(kept);
    CHECK(*kept == first);
    CHECK(std::filesystem::exists(folder / "brick (2).png"));
    Result<Bytes> recipeBytes = file::readAll(saved->recipe);
    REQUIRE(recipeBytes);
    const std::string recipe(asText(*recipeBytes));
    CHECK(recipe.find("Resources/Texture Pack.prp.pictures/brick (2).png") != std::string::npos);
    CHECK(recipe.find("\"from\"") != std::string::npos);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    INFO((replayed ? std::string() : replayed.error().message));
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
    REQUIRE(lab::recipePictures(*replayed).size() == 2);
    std::filesystem::remove(folder / "brick (2).png");
    Result<lab::EditSession> missing = lab::applyRecipeFile(saved->recipe, game);
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message.find("Resources/Texture Pack.prp.pictures/brick (2).png") != std::string::npos);
}

TEST_CASE("a recipe refuses a picture path out of the mod folder and a pack out of the game root", "[texture][edit]")
{
    const std::filesystem::path game = gameWith(scratchInstallation("th_texture_recipe_paths"), kPack, texturePack());
    const lab::EditSession session = sessionOf(texturePack(), kPack);
    Result<json::Value> recipe = lab::recipeOf(session);
    REQUIRE(recipe);
    const auto refusal = [&](json::Value edit) {
        json::Value edits = json::Value::array();
        edits.push(std::move(edit));
        json::Value climbing = *recipe;
        climbing.set("edits", std::move(edits));
        Result<lab::EditSession> replayed = lab::applyRecipe(climbing, {game, game / "mod"});
        REQUIRE_FALSE(replayed);
        return replayed.error().message;
    };
    json::Value file = json::Value::object();
    file.set("texture", std::string(kChain));
    file.set("picture", std::string("../../../photo.png"));
    CHECK(refusal(std::move(file)) ==
          "edit 1 of the recipe: the picture ../../../photo.png climbs out of the mod folder");
    json::Value from = json::Value::object();
    from.set("pack", std::string("../Resources/Texture Pack.prp"));
    from.set("chunk", std::string(kPlain));
    json::Value texture = json::Value::object();
    texture.set("texture", std::string(kChain));
    texture.set("from", std::move(from));
    CHECK(refusal(std::move(texture)) ==
          "edit 1 of the recipe: ../Resources/Texture Pack.prp climbs out of the game root");
}

TEST_CASE("a texture edit line names its picture file or a texture of the game", "[texture][edit]")
{
    const std::filesystem::path folder = scratchFolder("th_texture_line");
    REQUIRE(file::writeAll(folder / "brick.png", pngOf(gradient(4, 4))));
    const std::string path = file::toUtf8(folder / "brick.png");
    Result<lab::EditRequest> fromFile = lab::parseEditRequest("texture=[TEST]TX\\0 @" + path);
    REQUIRE(fromFile);
    CHECK(fromFile->kind == lab::EditRequest::Kind::Texture);
    CHECK(fromFile->locator.chunk == "[TEST]TX\\0");
    REQUIRE(fromFile->picture);
    CHECK(fromFile->picture->loaded());
    CHECK(fromFile->picture->text() == "brick.png");
    Result<lab::EditRequest> fromGame = lab::parseEditRequest("texture=[TEST]TX\\0 Resources/Env Elf.prp|[ELF]TX\\3");
    REQUIRE(fromGame);
    REQUIRE(fromGame->picture);
    CHECK(fromGame->picture->pack == "Resources/Env Elf.prp");
    CHECK(fromGame->picture->chunk == "[ELF]TX\\3");
    CHECK_FALSE(fromGame->picture->loaded());
    CHECK_FALSE(lab::parseEditRequest("texture=[TEST]TX\\0"));
    CHECK_FALSE(lab::parseEditRequest("texture=[TEST]TX\\0 no-bar"));
    CHECK_FALSE(lab::parseEditRequest("texture=[TEST]TX\\0 @" + path + ".missing"));
}
