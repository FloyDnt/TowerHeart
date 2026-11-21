// A texture record given another size, format or count of levels, a texture
// record added to a pack, a slot of a material pointed at another texture and
// a normal map of the blue kind turned into the layout of the game, each as
// data: read back by the readers, every other record as it was, the file laid
// out as the list writer lays it out, and the refusals.

#include "edit_builders.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/container/writer.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>
#include <th/lab/address.hpp>
#include <th/lab/slot_edit.hpp>
#include <th/lab/texture_forms.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

constexpr const char* kColour = "[TEST]TX\\0"; // DXT1 8x8, four levels, the colour map of the material
constexpr const char* kNormal = "[TEST]TX\\1"; // DXT5 8x8, four levels, its normal map
constexpr const char* kPlain = "[TEST]TX\\2";  // BGRA 4x2, the top level alone, rows padded
constexpr const char* kCube = "[TEST]TX\\3";   // a cube map
constexpr const char* kMetal = "[TEST]MAT\\0";

Bytes i32Of(i32 value)
{
    ByteWriter w;
    w.i32v(value);
    return w.take();
}

image::Rgba8Picture gradient(u32 width, u32 height)
{
    image::Rgba8Picture out{width, height, Bytes(static_cast<size_t>(width) * height * 4)};
    for (size_t t = 0; t < out.pixels.size() / 4; ++t) {
        out.pixels[t * 4] = static_cast<u8>(t * 7);
        out.pixels[t * 4 + 1] = static_cast<u8>(255 - t * 5);
        out.pixels[t * 4 + 2] = static_cast<u8>(t * 13);
        out.pixels[t * 4 + 3] = static_cast<u8>(200 + t % 50);
    }
    return out;
}

struct TextureSpec
{
    const char* chunk;
    const char* name;
    image::PixelFormat format;
    image::Rgba8Picture top;
    size_t count;
};

/// A texture record laid out by the rule: the levels of `count` halvings of
/// the picture in the format given, the plain rows padded with 0x14.
Bytes textureOf(const TextureSpec& spec)
{
    const image::PixelFormat format = spec.format;
    RuleList levels;
    u32 index = 0;
    for (const image::Rgba8Picture& level : image::mipChain(spec.top, spec.count)) {
        Result<Bytes> bytes = image::encodeLevel(level, format);
        REQUIRE(bytes);
        Bytes pixels;
        const size_t row = bytes->size() / level.height;
        const size_t pitch = image::isCompressed(format) ? row : image::storedRowPitch(format, level.width);
        for (u32 y = 0; y < level.height; ++y) {
            pixels.insert(pixels.end(), bytes->begin() + y * row, bytes->begin() + (y + 1) * row);
            pixels.insert(pixels.end(), pitch - row, u8{0x14});
        }
        RuleList record;
        record.add(20, i32Of(static_cast<i32>(level.width))).add(21, i32Of(static_cast<i32>(level.height)));
        record.add(23, i32Of(*image::formatCode(format))).add(22, pixels);
        levels.add(index++, recordOf({36, 0, 65, 0}, record));
    }
    RuleList wrapper;
    wrapper.addList(1, levels);
    RuleList payload;
    payload.addList(20, wrapper).add(21, i32Of(0));
    RuleList fields;
    fields.add(20, nulString(spec.chunk)).add(21, nulString(spec.name)).add(19, i32Of(-1)).addList(1, payload);
    return recordOf({61, 0, 65, 0}, fields);
}

Bytes slotOf(const char* chunk, const char* name)
{
    RuleList block;
    block.add(20, nulString(chunk)).add(21, nulString(name));
    return block.build();
}

Bytes formsPack()
{
    RuleList metal;
    metal.add(20, nulString(kMetal)).add(21, nulString("metal")).add(40, Bytes{0});
    metal.add(30, slotOf(kColour, "colour.dds")).add(42, slotOf(kNormal, "normal.dds"));
    metal.add(43, Bytes{0}).add(44, Bytes{0}).add(49, Bytes{0}).add(19, i32Of(-1)).add(1, Bytes{0});
    Bytes cube = textureOf({kCube, "cube.dds", image::PixelFormat::Bc1, gradient(4, 4), 1});
    cube[0] = 153;
    const std::vector<Bytes> records{
        textureOf({kColour, "colour.dds", image::PixelFormat::Bc1, gradient(8, 8), 4}),
        textureOf({kNormal, "normal.dds", image::PixelFormat::Bc3, gradient(8, 8), 4}),
        textureOf({kPlain, "plain.tga", image::PixelFormat::Bgra8, gradient(4, 2), 1}),
        cube,
        recordOf({36, 6, 65, 0}, metal),
    };
    RuleList list;
    for (size_t i = 0; i < records.size(); ++i) {
        list.add(static_cast<u32>(i), records[i]);
    }
    RuleList item26;
    item26.addList(1, list);
    RuleList top;
    top.addList(container::packItem::kRecords, item26);
    return packBytes(top, "Forms Pack");
}

lab::EditableFile editable(ByteSpan bytes)
{
    Result<lab::EditableFile> file = lab::openEditable(Bytes(bytes.begin(), bytes.end()), "prp");
    REQUIRE(file);
    return std::move(*file);
}

container::Pack packOf(ByteSpan bytes)
{
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(bytes.begin(), bytes.end()));
    REQUIRE(pack);
    return std::move(*pack);
}

/// Every record of `before` but the ones named, byte for byte in `after`.
void othersAsTheyWere(ByteSpan before, ByteSpan after, const std::set<std::string>& changed)
{
    const container::Pack first = packOf(before);
    const container::Pack second = packOf(after);
    for (const container::AssetRecord& record : first.assetRecords()) {
        if (changed.contains(record.chunk)) {
            continue;
        }
        const container::AssetRecord* again = second.findRecord(record.chunk);
        REQUIRE(again != nullptr);
        INFO(record.chunk);
        const ByteSpan a = first.recordBytes(record);
        const ByteSpan b = second.recordBytes(*again);
        CHECK(std::equal(a.begin(), a.end(), b.begin(), b.end()));
    }
}

/// The list writer lays the file out as it is: `thcli lab rewrite` gives it back.
void rewritesAsItIs(ByteSpan bytes)
{
    const container::Pack pack = packOf(bytes);
    Result<Bytes> written = container::writePack(pack);
    REQUIRE(written);
    CHECK(std::equal(written->begin(), written->end(), bytes.begin(), bytes.end()));
}

image::Image loaded(ByteSpan bytes, const char* chunk)
{
    const container::Pack pack = packOf(bytes);
    const container::AssetRecord* record = pack.findRecord(chunk);
    REQUIRE(record != nullptr);
    Result<image::Image> picture = image::loadTexture(*record, pack.bytes());
    REQUIRE(picture);
    return std::move(*picture);
}

image::Image pictureOf(const image::Rgba8Picture& picture)
{
    image::Image out;
    out.format = image::PixelFormat::Rgba8;
    out.width = picture.width;
    out.height = picture.height;
    out.levels.push_back(image::MipLevel{picture.width, picture.height, picture.pixels});
    return out;
}

/// What a reshape asks: the form and the uses that decide what the game holds.
struct Ask
{
    lab::TextureForm form;
    std::set<lab::TextureUse> uses;
};

/// The plan of the form applied to `chunk` and written anew.
Bytes reshaped(ByteSpan bytes, const char* chunk, const image::Image& picture, const Ask& ask)
{
    const lab::TextureForm& form = ask.form;
    const std::set<lab::TextureUse>& uses = ask.uses;
    const lab::EditableFile file = editable(bytes);
    Result<lab::TextureTarget> target = lab::textureTarget(file, chunk);
    REQUIRE(target);
    Result<lab::TexturePlan> plan = lab::planTextureForm(*target, picture, form, uses);
    REQUIRE(plan);
    CHECK(plan->relaid);
    Result<container::EntryReplacement> written = lab::writeTextureLevels(file, *plan);
    REQUIRE(written);
    return std::move(written->bytes);
}

} // namespace

TEST_CASE("a texture written anew takes the size of the picture, the format named and the levels asked",
          "[texture][forms]")
{
    const Bytes pack = formsPack();
    lab::TextureForm form;
    form.size = lab::TextureForm::Size::Picture;
    form.format = image::PixelFormat::Bc3;
    const Bytes larger = reshaped(pack, kColour, pictureOf(gradient(16, 32)), {form, {}});
    const image::Image read = loaded(larger, kColour);
    CHECK(read.width == 16);
    CHECK(read.height == 32);
    CHECK(read.format == image::PixelFormat::Bc3);
    CHECK(read.levels.size() == 6); // the whole chain stays whole: 16x32 down to 1x1
    othersAsTheyWere(pack, larger, {kColour});
    rewritesAsItIs(larger);

    lab::TextureForm top;
    top.levels = lab::TextureForm::Levels::TopAlone;
    const Bytes single = reshaped(pack, kColour, pictureOf(gradient(8, 8)), {top, {lab::TextureUse::Colour}});
    CHECK(loaded(single, kColour).levels.size() == 1);
    othersAsTheyWere(pack, single, {kColour});
    rewritesAsItIs(single);

    lab::TextureForm whole;
    whole.levels = lab::TextureForm::Levels::Whole;
    whole.format = image::PixelFormat::Bgr8;
    const Bytes plain = reshaped(pack, kPlain, pictureOf(gradient(4, 2)), {whole, {}});
    const image::Image bgr = loaded(plain, kPlain);
    CHECK(bgr.format == image::PixelFormat::Bgr8);
    CHECK(bgr.levels.size() == 3);
    CHECK(bgr.levels[1].data.size() == 2 * 3); // dense in the image, padded to eight bytes in the record
    rewritesAsItIs(plain);
}

TEST_CASE("a texture written anew with its own levels gives the pack back, the row padding kept", "[texture][forms]")
{
    const Bytes pack = formsPack();
    const lab::EditableFile file = editable(pack);
    for (const char* chunk : {kColour, kNormal, kPlain}) {
        Result<lab::TextureTarget> target = lab::textureTarget(file, chunk);
        REQUIRE(target);
        Result<lab::TexturePlan> plan = lab::planTexture(*target, loaded(pack, chunk));
        REQUIRE(plan);
        CHECK(plan->copied);
        Result<container::EntryReplacement> written = lab::writeTextureLevels(file, *plan);
        REQUIRE(written);
        INFO(chunk);
        CHECK(written->bytes == pack);
    }
}

TEST_CASE("a form asks only what the game holds and says why it refuses the rest", "[texture][forms]")
{
    const lab::EditableFile file = editable(formsPack());
    Result<lab::TextureTarget> target = lab::textureTarget(file, kColour);
    REQUIRE(target);
    lab::TextureForm size;
    size.size = lab::TextureForm::Size::Picture;
    CHECK(lab::shapeOf(*target, pictureOf(gradient(24, 16)), size, {}).refusal.find("powers of two") !=
          std::string::npos);
    CHECK(lab::shapeOf(*target, pictureOf(gradient(4, 4)), size, {}).refusal.find("from 8 to 2048") !=
          std::string::npos);
    CHECK(lab::shapeOf(*target, pictureOf(gradient(128, 8)), size, {}).refusal.find("8 times") != std::string::npos);
    CHECK(lab::shapeOf(*target, pictureOf(gradient(64, 8)), size, {}).refusal.empty());

    lab::TextureForm bgra;
    bgra.format = image::PixelFormat::Bgra8;
    const lab::TextureShape mask = lab::shapeOf(*target, pictureOf(gradient(8, 8)), bgra, {lab::TextureUse::Mask});
    CHECK(mask.refusal == "no mask of the game is BGRA8: the game holds its masks in BC1 (DXT1), BC2 (DXT3), "
                          "BC3 (DXT5), BGR8");
    CHECK(lab::shapeOf(*target, pictureOf(gradient(8, 8)), bgra, {lab::TextureUse::Colour}).refusal.empty());

    lab::TextureForm top;
    top.levels = lab::TextureForm::Levels::TopAlone;
    CHECK(lab::shapeOf(*target, pictureOf(gradient(8, 8)), top, {lab::TextureUse::Terrain}).refusal ==
          "no terrain picture of the game holds its top level alone");
    Result<lab::TexturePlan> refused =
        lab::planTextureForm(*target, pictureOf(gradient(8, 8)), top, {lab::TextureUse::Terrain});
    CHECK_FALSE(refused);

    lab::TextureForm words;
    for (const char* word : {"size=picture", "format=DXT5", "levels=top", "normal=turn"}) {
        CHECK(lab::addFormWord(words, word));
    }
    CHECK(words.words() == std::vector<std::string>{"size=picture", "format=dxt5", "levels=top", "normal=turn"});
    CHECK_FALSE(lab::addFormWord(words, "format=bc7"));
    CHECK_FALSE(lab::addFormWord(words, "levels=some"));
}

TEST_CASE("the uses of a texture are the roles its pack gives it", "[texture][forms]")
{
    const container::Pack pack = packOf(formsPack());
    CHECK(lab::textureUses(pack, kColour) == std::set<lab::TextureUse>{lab::TextureUse::Colour});
    CHECK(lab::textureUses(pack, kNormal) == std::set<lab::TextureUse>{lab::TextureUse::Normal});
    CHECK(lab::textureUses(pack, kPlain).empty());
}

TEST_CASE("a texture record added to a pack is a copy under a chunk and a name of its own", "[texture][forms]")
{
    const Bytes pack = formsPack();
    const lab::EditableFile file = editable(pack);
    Result<std::string> chunk = lab::nextChunkBeside(file, kColour);
    REQUIRE(chunk);
    CHECK(*chunk == "[TEST]TX\\4");
    const std::optional<container::AssetRecord> original = lab::recordByChunk(file.bytes(), file.tops.front(), kColour);
    REQUIRE(original);
    Result<Bytes> copy = lab::recordCopyBytes(file, original->span, lab::RecordCopy{*chunk, "added.dds", false, 0});
    Result<lab::RecordPlace> place = lab::findRecord(file, original->span, lab::Scope::Pack);
    REQUIRE(copy);
    REQUIRE(place);
    Result<lab::RecordEdit> added = lab::insertRecordBeside(file, *place, *copy);
    REQUIRE(added);
    const container::Pack after = packOf(added->file);
    const container::AssetRecord* record = after.findRecord(*chunk);
    REQUIRE(record != nullptr);
    CHECK(record->name == "added.dds");
    CHECK(loaded(added->file, chunk->c_str()).levels.size() == 4);
    CHECK(loaded(added->file, chunk->c_str()).levels[2].data == loaded(pack, kColour).levels[2].data);
    othersAsTheyWere(pack, added->file, {});
    rewritesAsItIs(added->file);

    Result<Bytes> unnamed = lab::recordCopyBytes(file, original->span, lab::RecordCopy{*chunk, std::string(1, '\0')});
    CHECK_FALSE(unnamed);
}

TEST_CASE("a slot of a material is set to a texture by its chunk and its name", "[texture][forms]")
{
    const Bytes pack = formsPack();
    const lab::EditableFile file = editable(pack);
    Result<lab::FieldEdit> mask = lab::setMaterialSlot(file, kMetal, 44, lab::SlotTexture{kPlain, "ignored", {}});
    REQUIRE(mask);
    CHECK(mask->oldValue == "empty");
    CHECK(mask->newValue == "[TEST]TX\\2 plain.tga");
    const container::Pack after = packOf(mask->file);
    const geometry::GeometryLoader loader(after);
    Result<geometry::Material> material = loader.loadMaterial(kMetal);
    REQUIRE(material);
    const geometry::TextureSlot* slot = material->slot(44);
    REQUIRE(slot != nullptr);
    CHECK(slot->chunk == kPlain);
    CHECK(slot->name == "plain.tga");
    CHECK(slot->resolved);
    othersAsTheyWere(pack, mask->file, {kMetal});
    rewritesAsItIs(mask->file);

    Result<lab::FieldEdit> system =
        lab::setMaterialSlot(file, kMetal, 30, lab::SlotTexture{"[SYSTEM]TX\\1", "white.dds", "Resources/System.psp"});
    REQUIRE(system);
    CHECK(system->oldValue == "[TEST]TX\\0 colour.dds");
    CHECK(system->newValue == "[SYSTEM]TX\\1 white.dds");

    CHECK_FALSE(lab::setMaterialSlot(file, kMetal, 30, {"[ELF]TX\\3", "elf.dds", "Resources/Env Elf.prp"}));
    CHECK_FALSE(lab::setMaterialSlot(file, kMetal, 30, {"[SYSTEM]TX\\1", "", "Resources/System.psp"}));
    CHECK_FALSE(lab::setMaterialSlot(file, kMetal, 42, {kCube, "", {}}));         // a cube map outside a reflection
    CHECK(lab::setMaterialSlot(file, kMetal, 43, {kCube, "", {}}));               // the reflection of Metal reads one
    CHECK_FALSE(lab::setMaterialSlot(file, kMetal, 45, {kColour, "", {}}));       // no slot of Metal
    CHECK_FALSE(lab::setMaterialSlot(file, kColour, 30, {kColour, "", {}}));      // no material
    CHECK_FALSE(lab::setMaterialSlot(file, kMetal, 30, {"[TEST]TX\\9", "", {}})); // no such texture
    CHECK(lab::slotOfWord(36, "normal")->field == 42);
    CHECK(lab::slotOfWord(36, "specular colour")->field == 49);
    CHECK_FALSE(lab::slotOfWord(36, "glow"));
}

TEST_CASE("a normal map of the blue kind is turned into the layout of the game when asked", "[texture][forms]")
{
    image::Rgba8Picture blue{2, 1, Bytes{200, 128, 200, 255, 60, 140, 230, 255}};
    CHECK(image::looksLikeBlueNormalMap(blue));
    const image::Rgba8Picture turned = image::turnBlueNormalMap(blue);
    CHECK(turned.pixels == Bytes{0, 128, 0, 200, 0, 140, 0, 60});
    CHECK_FALSE(image::looksLikeBlueNormalMap(turned)); // the layout of the game keeps x in the alpha
    CHECK_FALSE(image::looksLikeBlueNormalMap(gradient(8, 8)));

    const Bytes pack = formsPack();
    lab::TextureForm form;
    form.turnNormal = true;
    image::Rgba8Picture flat{8, 8, Bytes(8 * 8 * 4)};
    for (size_t t = 0; t < 64; ++t) {
        flat.pixels[t * 4] = 64;
        flat.pixels[t * 4 + 1] = 128;
        flat.pixels[t * 4 + 2] = 240;
        flat.pixels[t * 4 + 3] = 255;
    }
    const lab::EditableFile file = editable(pack);
    Result<lab::TextureTarget> target = lab::textureTarget(file, kNormal);
    REQUIRE(target);
    Result<lab::TexturePlan> plan = lab::planTextureForm(*target, pictureOf(flat), form, {lab::TextureUse::Normal});
    REQUIRE(plan);
    CHECK(plan->turned);
    CHECK_FALSE(plan->relaid);
    Bytes written = pack;
    lab::writeTexturePlan(written, *plan);
    Result<Bytes> top = image::toRgba8(loaded(written, kNormal), 0);
    REQUIRE(top);
    CHECK((*top)[3] == 64);                // x in the alpha
    CHECK(std::abs((*top)[1] - 128) <= 4); // y in the green, as near as its six bits come
    CHECK((*top)[0] < 8);                  // the red and the blue stand empty
}

namespace {

/// Field 1/20 of a texture record as stored.
ByteSpan storedLevelList(ByteSpan file, const container::AssetRecord& record)
{
    const container::Entry* payload = record.record.list.find(1);
    REQUIRE(payload != nullptr);
    const std::optional<container::List> fields = container::parseList(file, *payload);
    REQUIRE(fields);
    const container::Entry* levels = fields->find(20);
    REQUIRE(levels != nullptr);
    return file.subspan(static_cast<size_t>(levels->offset()), static_cast<size_t>(levels->size()));
}

/// Every texture of the pack: its level list written anew from its own levels
/// against the stored one. Returns the count of textures.
size_t relayEvery(const container::Pack& pack)
{
    const lab::EditableFile file = editable(pack.bytes());
    size_t count = 0;
    for (const container::AssetRecord& record : pack.assetRecords()) {
        if (record.record.flag != image::recordClass::kTexture) {
            continue;
        }
        Result<lab::TextureTarget> target = lab::textureTarget(file, record.chunk);
        Result<image::Image> stored = image::loadTexture(record, pack.bytes());
        REQUIRE(target);
        REQUIRE(stored);
        Result<lab::TexturePlan> plan = lab::planTexture(*target, *stored);
        REQUIRE(plan);
        Result<Bytes> list = lab::textureLevelList(file, *plan);
        REQUIRE(list);
        const ByteSpan before = storedLevelList(pack.bytes(), record);
        INFO(pack.path().filename().string() << " " << record.chunk);
        CHECK(std::equal(list->begin(), list->end(), before.begin(), before.end()));
        ++count;
    }
    return count;
}

} // namespace

TEST_CASE("every texture of the installation written anew with its own levels gives its level list",
          "[texture][forms][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    size_t textures = 0;
    std::optional<container::Pack> sample;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        REQUIRE(pack);
        textures += relayEvery(*pack);
        if (!sample && f.relative.generic_string() == "Resources/Overlord - Armor - 01.prp") {
            sample = std::move(*pack);
        }
    }
    CHECK(textures == 6893);
    REQUIRE(sample);
    // a texture of a real pack at half its size in DXT5: read back, the rest as it was, the lists by the rule
    const container::AssetRecord* first = nullptr;
    for (const container::AssetRecord& record : sample->assetRecords()) {
        first = first == nullptr && record.record.flag == image::recordClass::kTexture ? &record : first;
    }
    REQUIRE(first != nullptr);
    const image::Image stored = loaded(sample->bytes(), first->chunk.c_str());
    lab::TextureForm form;
    form.size = lab::TextureForm::Size::Picture;
    form.format = image::PixelFormat::Bc3;
    Result<image::Rgba8Picture> top = image::topPicture(stored);
    REQUIRE(top);
    const Bytes half =
        reshaped(sample->bytes(), first->chunk.c_str(), pictureOf(image::halvePicture(*top)), {form, {}});
    const image::Image read = loaded(half, first->chunk.c_str());
    CHECK(read.width == stored.width / 2);
    CHECK(read.format == image::PixelFormat::Bc3);
    othersAsTheyWere(sample->bytes(), half, {first->chunk});
    rewritesAsItIs(half);
}
