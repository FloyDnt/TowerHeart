// The picture edits of textures-2 as steps of an edit session: a texture of
// another shape, a texture added, a slot set and the six faces of a cube map,
// each undone and redone as one step, written into a mod folder with its
// recipe and replayed from it; the pictures a session shows; the edit lines.

#include "test_env.hpp"
#include "texture_builders.hpp"

#include <th/core/file.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/png.hpp>
#include <th/lab/edit_line.hpp>
#include <th/lab/edit_session.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

constexpr const char* kPack = "Resources/Forms Pack.prp";
constexpr const char* kAdded = "[TEST]TX\\4";

Bytes pngOf(const image::Rgba8Picture& picture)
{
    Result<Bytes> png = image::encodePng(picture.width, picture.height, picture.pixels);
    REQUIRE(png);
    return std::move(*png);
}

std::shared_ptr<const lab::TexturePicture> pngPicture(const image::Rgba8Picture& picture, std::string name)
{
    auto out = std::make_shared<lab::TexturePicture>();
    out->path = std::move(name);
    out->bytes = std::make_shared<const Bytes>(pngOf(picture));
    return out;
}

lab::EditRequest pictureRequest(const char* chunk, std::shared_ptr<const lab::TexturePicture> picture)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    request.locator = lab::EditLocator::record(chunk);
    request.picture = std::move(picture);
    return request;
}

/// A texture added: the copy of the colour map under kAdded, then its picture.
std::vector<lab::EditRequest> addRequests()
{
    lab::EditRequest copy;
    copy.kind = lab::EditRequest::Kind::Copy;
    copy.locator = lab::EditLocator::record(kFormsColour);
    copy.newChunk = kAdded;
    copy.newName = "added.dds";
    return {copy, pictureRequest(kAdded, pngPicture(rampPicture(16, 16), "added.png"))};
}

lab::EditRequest slotRequest(const char* field, const char* chunk)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Slot;
    request.locator = lab::EditLocator::record(kFormsMetal);
    request.field = field;
    request.slotTexture.chunk = chunk;
    return request;
}

Bytes bytesOf(const lab::EditSession& session)
{
    return Bytes(session.bytes().begin(), session.bytes().end());
}

/// The session of the three edits: the colour map at the size of its picture
/// in DXT5, a texture added, the mask slot set to the added texture.
lab::EditSession threeEdits()
{
    lab::EditSession session = sessionOf(formsPack(), kPack);
    lab::EditRequest reshape = pictureRequest(kFormsColour, pngPicture(rampPicture(16, 32), "tall.png"));
    REQUIRE(lab::addFormWord(reshape.form, "size=picture"));
    REQUIRE(lab::addFormWord(reshape.form, "format=dxt5"));
    REQUIRE(session.apply(reshape));
    REQUIRE(session.applyBatch("texture added.dds added", addRequests()));
    REQUIRE(session.apply(slotRequest("mask", kAdded)));
    return session;
}

} // namespace

TEST_CASE("a texture of another shape, a texture added and a slot set are steps of the session", "[texture][edit]")
{
    lab::EditSession session = threeEdits();
    REQUIRE(session.edits().size() == 3);
    CHECK(session.edits()[0].label() == "picture of colour.dds");
    CHECK(session.edits()[1].label() == "texture added.dds added");
    CHECK(session.edits()[2].label() == "mask of metal");
    const Bytes all = bytesOf(session);
    const image::Image colour = textureOfPack(all, kFormsColour);
    CHECK(colour.width == 16);
    CHECK(colour.height == 32);
    CHECK(colour.format == image::PixelFormat::Bc3);
    CHECK(textureOfPack(all, kAdded).width == 16); // the added texture keeps the size of the one it copies
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(all));
    REQUIRE(pack);
    Result<geometry::Material> metal = geometry::GeometryLoader(*pack).loadMaterial(kFormsMetal);
    REQUIRE(metal);
    REQUIRE(metal->slot(44) != nullptr);
    CHECK(metal->slot(44)->chunk == kAdded);
    CHECK(metal->slot(44)->name == "added.dds");

    REQUIRE(session.undo());
    REQUIRE(session.undo());
    CHECK(textureOfPack(bytesOf(session), kFormsColour).width == 16);
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == formsPack());
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    CHECK(bytesOf(session) == all);
}

TEST_CASE("the pictures of a session are its picture edits on the original", "[texture][edit]")
{
    const lab::EditSession session = threeEdits();
    CHECK(lab::holdsTextureEdits(session));
    Result<Bytes> pictures = lab::sessionPictures(session);
    REQUIRE(pictures);
    CHECK(textureOfPack(*pictures, kFormsColour).format == image::PixelFormat::Bc3);
    CHECK(textureOfPack(*pictures, kAdded).levels.front().data ==
          textureOfPack(session.bytes(), kAdded).levels.front().data);
    Result<container::Pack> shown = container::Pack::fromMemory(Bytes(*pictures));
    REQUIRE(shown);
    Result<geometry::Material> metal = geometry::GeometryLoader(*shown).loadMaterial(kFormsMetal);
    REQUIRE(metal);
    REQUIRE(metal->slot(44) != nullptr); // a slot pointed at a texture is shown with the pictures
    CHECK(metal->slot(44)->chunk == kAdded);
}

TEST_CASE("the pictures of a session leave out the edits that draw no picture", "[texture][edit]")
{
    lab::EditSession session = threeEdits();
    lab::EditRequest renamed;
    renamed.locator = lab::EditLocator::record(kFormsMetal);
    renamed.field = "21";
    renamed.value.text = "renamed";
    REQUIRE(session.apply(renamed));
    Result<Bytes> pictures = lab::sessionPictures(session);
    REQUIRE(pictures);
    Result<container::Pack> shown = container::Pack::fromMemory(Bytes(*pictures));
    REQUIRE(shown);
    const container::AssetRecord* metal = shown->findRecord(kFormsMetal);
    REQUIRE(metal != nullptr);
    CHECK(metal->name == "metal");
}

TEST_CASE("a refused form or slot leaves the session as it was", "[texture][edit]")
{
    lab::EditSession session = sessionOf(formsPack(), kPack);
    lab::EditRequest mask = pictureRequest(kFormsNormal, pngPicture(rampPicture(8, 8), "flat.png"));
    REQUIRE(lab::addFormWord(mask.form, "levels=top"));
    REQUIRE(lab::addFormWord(mask.form, "format=bgra"));
    REQUIRE(session.apply(mask)); // a normal map of the game may hold its top level alone in BGRA
    lab::EditRequest odd = pictureRequest(kFormsColour, pngPicture(rampPicture(12, 8), "odd.png"));
    REQUIRE(lab::addFormWord(odd.form, "size=picture"));
    Result<lab::SessionEdit> refused = session.apply(odd);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("powers of two") != std::string::npos);
    lab::EditRequest elsewhere = slotRequest("30", "[ELF]TX\\3");
    elsewhere.slotTexture.pack = "Resources/Env Elf.prp";
    elsewhere.slotTexture.name = "elf.dds";
    CHECK_FALSE(session.apply(elsewhere));
    lab::EditRequest unnamed = slotRequest("30", "[SYSTEM]TX\\1");
    unnamed.slotTexture.pack = "Resources/System.psp";
    CHECK_FALSE(session.apply(unnamed));
    CHECK(session.edits().size() == 1);
}

TEST_CASE("the recipe of a mod folder keeps the form, the texture added, the slot and the six faces", "[texture][edit]")
{
    lab::EditSession session = threeEdits();
    const std::filesystem::path scratch = scratchFolder("th_texture_forms_recipe");
    const std::filesystem::path game = scratch / "game";
    std::filesystem::create_directories((game / kPack).parent_path());
    REQUIRE(file::writeAll(game / kPack, formsPack()));
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", game);
    REQUIRE(saved);
    Result<Bytes> recipe = file::readAll(saved->recipe);
    REQUIRE(recipe);
    const std::string text = std::string(asText(*recipe));
    CHECK(text.find("\"form\"") != std::string::npos);
    CHECK(text.find("\"size=picture\"") != std::string::npos);
    CHECK(text.find("\"name\": \"added.dds\"") != std::string::npos);
    CHECK(text.find("\"slot\"") != std::string::npos);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
    CHECK(replayed->edits().size() == 3);
    std::filesystem::remove_all(scratch);
}

TEST_CASE("a picture line asks a form and names six faces; a slot line names its texture", "[texture][edit]")
{
    const std::filesystem::path scratch = scratchFolder("th_texture_forms_lines");
    const std::filesystem::path png = scratch / "face.png";
    REQUIRE(file::writeAll(png, pngOf(rampPicture(8, 8))));
    const std::string at = "@" + file::toUtf8(png);
    Result<lab::EditRequest> formed =
        lab::parseEditRequest("texture=[TEST]TX\\0 size=picture format=dxt5 levels=top normal=turn " + at);
    REQUIRE(formed);
    CHECK(formed->form.words() == std::vector<std::string>{"size=picture", "format=dxt5", "levels=top", "normal=turn"});
    REQUIRE(formed->picture);
    std::string six = "texture=[TEST]TX\\3 faces=" + at;
    for (int i = 1; i < 6; ++i) {
        six += "|" + at;
    }
    Result<lab::EditRequest> faces = lab::parseEditRequest(six);
    REQUIRE(faces);
    CHECK(faces->faces.size() == 6);
    CHECK_FALSE(lab::parseEditRequest("texture=[TEST]TX\\3 faces=" + at + "|" + at));
    CHECK_FALSE(lab::parseEditRequest("texture=[TEST]TX\\0 format=bc7 " + at));

    Result<lab::EditRequest> own = lab::parseEditRequest("slot=[TEST]MAT\\0 normal [TEST]TX\\1");
    REQUIRE(own);
    CHECK(own->kind == lab::EditRequest::Kind::Slot);
    CHECK(own->field == "normal");
    CHECK(own->slotTexture.chunk == "[TEST]TX\\1");
    Result<lab::EditRequest> system = lab::parseEditRequest("slot=[TEST]MAT\\0 30 Resources/System.psp|[SYSTEM]TX\\1");
    REQUIRE(system);
    CHECK(system->slotTexture.pack == "Resources/System.psp");
    CHECK(system->slotTexture.chunk == "[SYSTEM]TX\\1");
    CHECK_FALSE(lab::parseEditRequest("slot=[TEST]MAT\\0 30"));
    Result<lab::EditRequest> copy = lab::parseEditRequest("copy record=[TEST]TX\\0 chunk=[TEST]TX\\9 name=added.dds");
    REQUIRE(copy);
    CHECK(copy->newName == "added.dds");
    std::filesystem::remove_all(scratch);
}

TEST_CASE("a record a catalog found is found again in a pack its pictures moved", "[texture][edit]")
{
    const Bytes original = formsPack();
    Result<container::Pack> before = container::Pack::fromMemory(Bytes(original));
    REQUIRE(before);
    const container::AssetRecord* metal = before->findRecord(kFormsMetal);
    REQUIRE(metal != nullptr);
    const Span catalogued = metal->span;
    const lab::EditSession session = threeEdits();
    Result<Bytes> pictures = lab::sessionPictures(session);
    REQUIRE(pictures);
    Result<container::Pack> shown = container::Pack::fromMemory(Bytes(*pictures));
    REQUIRE(shown);
    const std::optional<container::AssetRecord> moved = container::recordAtOrByChunk(*shown, catalogued, kFormsMetal);
    REQUIRE(moved);
    CHECK(moved->span.offset != catalogued.offset); // the texture before it grew
    CHECK(moved->chunk == kFormsMetal);
    CHECK(container::recordAtOrByChunk(*before, catalogued, kFormsMetal)->span.offset == catalogued.offset);
    CHECK_FALSE(container::recordAtOrByChunk(*shown, catalogued, "[TEST]MAT\\9"));
}

namespace {

lab::EditRequest copyOf(const char* chunk, const char* into, const char* name)
{
    lab::EditRequest copy;
    copy.kind = lab::EditRequest::Kind::Copy;
    copy.locator = lab::EditLocator::record(chunk);
    copy.newChunk = into;
    copy.newName = name;
    return copy;
}

/// The colour slot of the material in the pictures of the session.
std::string colourSlotShown(const lab::EditSession& session)
{
    Result<Bytes> pictures = lab::sessionPictures(session);
    REQUIRE(pictures);
    Result<container::Pack> shown = container::Pack::fromMemory(Bytes(*pictures));
    REQUIRE(shown);
    Result<geometry::Material> metal = geometry::GeometryLoader(*shown).loadMaterial(kFormsMetal);
    REQUIRE(metal);
    return metal->slot(30) != nullptr ? metal->slot(30)->chunk : std::string();
}

} // namespace

TEST_CASE("a copy of a texture the session added is judged on the bytes it meets", "[texture][edit]")
{
    lab::EditSession session = sessionOf(formsPack(), kPack);
    REQUIRE(session.apply(copyOf(kFormsColour, "[TEST]TX\4", "b.dds")));
    REQUIRE(session.apply(copyOf("[TEST]TX\4", "[TEST]TX\5", "c.dds")));
    REQUIRE(session.apply(pictureRequest("[TEST]TX\5", pngPicture(rampPicture(8, 8), "c.png"))));
    REQUIRE(session.apply(slotRequest("colour", "[TEST]TX\5")));
    CHECK(colourSlotShown(session) == "[TEST]TX\5");
    Result<Bytes> pictures = lab::sessionPictures(session);
    REQUIRE(pictures);
    CHECK(textureOfPack(*pictures, "[TEST]TX\5").levels.front().data ==
          textureOfPack(session.bytes(), "[TEST]TX\5").levels.front().data);

    REQUIRE(session.undo());
    CHECK(colourSlotShown(session) == kFormsColour);
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    CHECK(colourSlotShown(session) == "[TEST]TX\5");
}

TEST_CASE("a set that renames a texture in front of a picture edit goes with the pictures", "[texture][edit]")
{
    lab::EditSession session = sessionOf(formsPack(), kPack);
    REQUIRE(session.apply(copyOf(kFormsColour, "[TEST]TX\4", "b.dds")));
    lab::EditRequest rename;
    rename.locator = lab::EditLocator::record("[TEST]TX\4");
    rename.field = "20";
    rename.value.text = "[TEST]TX\7";
    REQUIRE(session.apply(rename));
    REQUIRE(session.apply(pictureRequest("[TEST]TX\7", pngPicture(rampPicture(8, 8), "d.png"))));
    REQUIRE(session.apply(slotRequest("colour", "[TEST]TX\7")));
    CHECK(colourSlotShown(session) == "[TEST]TX\7");
}

TEST_CASE("a picture file whose path holds a space and an at sign is one file", "[texture][edit]")
{
    const std::filesystem::path scratch = scratchFolder("th_texture_forms_at");
    const std::filesystem::path folder = scratch / "pics @2";
    std::filesystem::create_directories(folder);
    const std::filesystem::path png = folder / "a @b.png";
    REQUIRE(file::writeAll(png, pngOf(rampPicture(8, 8))));
    // one file is the whole rest of the line, as before this branch
    Result<lab::EditRequest> one = lab::parseEditRequest("texture=[TEST]TX\\0 @" + file::toUtf8(png));
    REQUIRE(one);
    REQUIRE(one->picture);
    CHECK(one->picture->path == file::toUtf8(png));
    // six faces stand behind faces= and between bars, which no path of the system holds
    std::string six = "texture=[TEST]TX\\3 faces=@" + file::toUtf8(png);
    for (int i = 1; i < 6; ++i) {
        six += "|@" + file::toUtf8(png);
    }
    Result<lab::EditRequest> faces = lab::parseEditRequest(six);
    REQUIRE(faces);
    REQUIRE(faces->faces.size() == 6);
    CHECK(faces->faces.back()->path == file::toUtf8(png));
    CHECK_FALSE(lab::parseEditRequest("texture=[TEST]TX\\3 faces=@" + file::toUtf8(png) + "|" + file::toUtf8(png)));

    // a recipe of a picture written as textures-1 wrote one reads as it did
    lab::EditSession session = sessionOf(formsPack(), kPack);
    REQUIRE(session.apply(*one));
    const std::filesystem::path game = scratch / "game";
    std::filesystem::create_directories((game / kPack).parent_path());
    REQUIRE(file::writeAll(game / kPack, formsPack()));
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", game);
    REQUIRE(saved);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
    std::filesystem::remove_all(scratch);
}

namespace {

/// A set of field 20 of a record: its chunk renamed.
lab::EditRequest renameOf(const char* chunk, const char* to)
{
    lab::EditRequest rename;
    rename.locator = lab::EditLocator::record(chunk);
    rename.field = "20";
    rename.value.text = to;
    return rename;
}

/// Every texel the normal (0.6, 0, 0.8) in x red, y green, z blue, opaque.
image::Rgba8Picture blueNormalPicture(u32 side)
{
    image::Rgba8Picture out = rampPicture(side, side);
    for (size_t t = 0; t + 4 <= out.pixels.size(); t += 4) {
        out.pixels[t] = 204;
        out.pixels[t + 1] = 128;
        out.pixels[t + 2] = 229;
        out.pixels[t + 3] = 255;
    }
    return out;
}

} // namespace

TEST_CASE("two renames in a row in front of a picture edit go with the pictures", "[texture][edit]")
{
    // B a copy of A, B renamed Y, Y renamed Z, a picture given to Z
    lab::EditSession session = sessionOf(formsPack(), kPack);
    REQUIRE(session.apply(copyOf(kFormsColour, "[TEST]TX\10", "b.dds")));
    REQUIRE(session.apply(renameOf("[TEST]TX\10", "[TEST]TX\11")));
    REQUIRE(session.apply(renameOf("[TEST]TX\11", "[TEST]TX\12")));
    REQUIRE(session.apply(pictureRequest("[TEST]TX\12", pngPicture(rampPicture(8, 8), "z.png"))));
    CHECK(lab::holdsTextureEdits(session));
    Result<Bytes> pictures = lab::sessionPictures(session);
    REQUIRE(pictures);
    CHECK(textureOfPack(*pictures, "[TEST]TX\12").levels.front().data ==
          textureOfPack(session.bytes(), "[TEST]TX\12").levels.front().data);
}

TEST_CASE("a copy whose source is renamed later is judged on the bytes it met", "[texture][edit]")
{
    lab::EditSession session = sessionOf(formsPack(), kPack);
    REQUIRE(session.apply(copyOf(kFormsColour, "[TEST]TX\10", "b.dds")));
    REQUIRE(session.apply(renameOf(kFormsColour, "[TEST]TX\13")));
    CHECK(lab::holdsTextureEdits(session));
    Result<Bytes> pictures = lab::sessionPictures(session);
    REQUIRE(pictures);
    // the copy of the colour map, under the name the session gave it; the
    // rename draws no picture of its own and stays out
    CHECK(textureOfPack(*pictures, "[TEST]TX\10").levels.front().data ==
          textureOfPack(formsPack(), kFormsColour).levels.front().data);
}

TEST_CASE("the warning of an unturned blue normal map names the format asked", "[texture][edit]")
{
    lab::EditSession session = sessionOf(formsPack(), kPack);
    // the normal map is DXT5, which holds an alpha; DXT1 asked holds none
    lab::EditRequest dxt1 = pictureRequest(kFormsNormal, pngPicture(blueNormalPicture(8), "blue.png"));
    REQUIRE(lab::addFormWord(dxt1.form, "format=dxt1"));
    Result<lab::SessionEdit> applied = session.apply(dxt1);
    REQUIRE(applied);
    REQUIRE(applied->result.warnings.size() == 1);
    CHECK(applied->result.warnings.front().find("(BC1 (DXT1) holds none): format=dxt5") != std::string::npos);
    // the format of the target kept: no word of a format
    lab::EditSession kept = sessionOf(formsPack(), kPack);
    Result<lab::SessionEdit> same =
        kept.apply(pictureRequest(kFormsNormal, pngPicture(blueNormalPicture(8), "blue.png")));
    REQUIRE(same);
    REQUIRE(same->result.warnings.size() == 1);
    CHECK(same->result.warnings.front().find("format=dxt5") == std::string::npos);
}
