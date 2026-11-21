// A cube map given six faces and an interface picture given a picture, each
// kept in its size and format as a texture is: read back by the loader, every
// other record as it was, the file laid out as the list writer lays it out;
// every cube map and interface picture of the installation written from its
// own pixels gives its pack back.

#include "edit_builders.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/container/writer.hpp>
#include <th/core/content_root.hpp>
#include <th/image/dds.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>
#include <th/lab/picture_edit.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

constexpr const char* kCube = "[TEST]TX\\0";   // six faces DXT1 8x8, four levels a face
constexpr const char* kIcon = "[TEST]IMG\\0";  // BGRA 3x2, rows padded to eight bytes
constexpr const char* kPlain = "[TEST]IMG\\1"; // RGB565 3x2
constexpr const char* kKeyed = "[TEST]IMG\\2"; // RGB565 3x2 with the colour key 0xF800
constexpr u16 kKey = 0xF800;

Bytes i32Of(i32 value)
{
    ByteWriter w;
    w.i32v(value);
    return w.take();
}

image::Rgba8Picture gradient(u32 width, u32 height, u32 seed)
{
    image::Rgba8Picture out{width, height, Bytes(static_cast<size_t>(width) * height * 4)};
    for (size_t t = 0; t < out.pixels.size() / 4; ++t) {
        out.pixels[t * 4] = static_cast<u8>(t * 7 + seed * 40);
        out.pixels[t * 4 + 1] = static_cast<u8>(255 - t * 5 - seed * 30);
        out.pixels[t * 4 + 2] = static_cast<u8>(t * 13 + seed);
        out.pixels[t * 4 + 3] = 255;
    }
    return out;
}

Bytes encoded(const image::Rgba8Picture& picture, image::PixelFormat format)
{
    Result<Bytes> bytes = image::encodeLevel(picture, format);
    REQUIRE(bytes);
    return std::move(*bytes);
}

Bytes cubeRecord()
{
    RuleList levels;
    u32 index = 0;
    for (u32 face = 0; face < 6; ++face) {
        for (const image::Rgba8Picture& level : image::mipChain(gradient(8, 8, face), 4)) {
            RuleList record;
            record.add(20, i32Of(static_cast<i32>(level.width))).add(21, i32Of(static_cast<i32>(level.height)));
            record.add(23, i32Of(7)).add(22, encoded(level, image::PixelFormat::Bc1));
            levels.add(index++, recordOf({36, 0, 65, 0}, record));
        }
    }
    RuleList wrapper;
    wrapper.addList(1, levels);
    RuleList payload;
    payload.addList(20, wrapper).add(21, i32Of(0));
    RuleList fields;
    fields.add(20, nulString(kCube)).add(21, nulString("cube.dds")).add(19, i32Of(-1)).addList(1, payload);
    return recordOf({153, 0, 65, 0}, fields);
}

/// An interface picture of 3x2 texels, its rows padded to eight bytes with 0x14.
Bytes pictureRecord(const char* chunk, u8 cls, bool keyed)
{
    const size_t row = cls == 152 ? 12 : 6;
    Bytes pixels;
    for (u32 y = 0; y < 2; ++y) {
        for (size_t i = 0; i < row; ++i) {
            pixels.push_back(static_cast<u8>(y * 31 + i * 9 + 1));
        }
        pixels.insert(pixels.end(), ((row + 7) & ~size_t{7}) - row, u8{0x14});
    }
    RuleList payload;
    payload.add(30, pixels);
    RuleList fields;
    fields.add(20, nulString(chunk)).add(21, nulString("Icon.TIF")).add(32, i32Of(3)).add(33, i32Of(2));
    if (keyed) {
        fields.add(40, i32Of(kKey)).add(43, i32Of(3)).add(44, i32Of(2));
    }
    fields.add(19, i32Of(-1)).addList(1, payload);
    return recordOf({cls, 0, 65, 0}, fields);
}

Bytes picturesPack()
{
    const std::vector<Bytes> records{cubeRecord(), pictureRecord(kIcon, 152, false), pictureRecord(kPlain, 118, false),
                                     pictureRecord(kKeyed, 119, true)};
    RuleList list;
    for (size_t i = 0; i < records.size(); ++i) {
        list.add(static_cast<u32>(i), records[i]);
    }
    RuleList item26;
    item26.addList(1, list);
    RuleList top;
    top.addList(container::packItem::kRecords, item26);
    return packBytes(top, "Pictures Pack");
}

lab::EditableFile editable(ByteSpan bytes)
{
    Result<lab::EditableFile> file = lab::openEditable(Bytes(bytes.begin(), bytes.end()), "prp");
    REQUIRE(file);
    return std::move(*file);
}

image::Image loaded(ByteSpan bytes, const char* chunk)
{
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(bytes.begin(), bytes.end()));
    REQUIRE(pack);
    const container::AssetRecord* record = pack->findRecord(chunk);
    REQUIRE(record != nullptr);
    Result<image::Image> picture = image::loadTexture(*record, pack->bytes());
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

/// The bytes of every record but `changed` as they were, and the list writer
/// giving the file back.
void restAsItWas(ByteSpan before, ByteSpan after, const char* changed)
{
    REQUIRE(before.size() == after.size());
    Result<container::Pack> first = container::Pack::fromMemory(Bytes(before.begin(), before.end()));
    Result<container::Pack> second = container::Pack::fromMemory(Bytes(after.begin(), after.end()));
    REQUIRE(first);
    REQUIRE(second);
    for (const container::AssetRecord& record : first->assetRecords()) {
        if (record.chunk != changed) {
            const ByteSpan a = first->recordBytes(record);
            const ByteSpan b = second->recordBytes(*second->findRecord(record.chunk));
            CHECK(std::equal(a.begin(), a.end(), b.begin(), b.end()));
        }
    }
    Result<Bytes> written = container::writePack(*second);
    REQUIRE(written);
    CHECK(std::equal(written->begin(), written->end(), after.begin(), after.end()));
}

} // namespace

TEST_CASE("a cube map takes six pictures, every face kept in the size and format of the record", "[picture][edit]")
{
    const Bytes pack = picturesPack();
    const lab::EditableFile file = editable(pack);
    Result<lab::CubeTarget> target = lab::cubeTarget(file, kCube);
    REQUIRE(target);
    CHECK(target->levelsPerFace == 4);
    std::vector<image::Image> faces;
    for (u32 face = 0; face < 6; ++face) {
        faces.push_back(pictureOf(gradient(16, 16, face + 3)));
    }
    Result<lab::CubePlan> plan = lab::planCube(*target, faces);
    REQUIRE(plan);
    CHECK(plan->scaled);
    CHECK_FALSE(plan->copied);
    CHECK(lab::cubePlanText(*plan, "six pictures") ==
          "six pictures 16x16, scaled to 8x8, 4 levels a face made by halving, encoded as BC1 (DXT1)");
    Bytes written = pack;
    lab::writeCubePlan(written, *plan);
    const image::Image read = loaded(written, kCube);
    REQUIRE(read.cubeMap);
    for (u32 face = 0; face < 6; ++face) {
        INFO("face " << face);
        const image::Rgba8Picture sized = image::scalePicture(gradient(16, 16, face + 3), 8, 8);
        CHECK(read.level(face, 0)->data == encoded(sized, image::PixelFormat::Bc1));
        CHECK(read.level(face, 3)->width == 1);
    }
    restAsItWas(pack, written, kCube);
}

TEST_CASE("a cube map takes a DDS cube map of its size face by face", "[picture][edit]")
{
    const Bytes pack = picturesPack();
    const lab::EditableFile file = editable(pack);
    Result<lab::CubeTarget> target = lab::cubeTarget(file, kCube);
    REQUIRE(target);
    image::Image stored = loaded(pack, kCube);
    for (image::MipLevel& level : stored.levels) {
        std::reverse(level.data.begin(), level.data.end());
    }
    Result<Bytes> dds = image::encodeDds(stored);
    REQUIRE(dds);
    Result<image::Image> cube = image::decodeDds(*dds, "cube.dds");
    REQUIRE(cube);
    Result<lab::CubePlan> plan = lab::planCube(*target, {*cube});
    REQUIRE(plan);
    CHECK(plan->copied);
    Bytes written = pack;
    lab::writeCubePlan(written, *plan);
    const image::Image read = loaded(written, kCube);
    for (size_t i = 0; i < read.levels.size(); ++i) {
        CHECK(read.levels[i].data == stored.levels[i].data);
    }
    restAsItWas(pack, written, kCube);

    CHECK_FALSE(lab::planCube(*target, std::vector<image::Image>(5, pictureOf(gradient(8, 8, 0)))));
    CHECK_FALSE(lab::planCube(*target, {pictureOf(gradient(8, 8, 0))}));
    CHECK_FALSE(lab::cubeTarget(file, kIcon));
    CHECK_FALSE(lab::interfaceTarget(file, kCube));
    Result<lab::InterfaceTarget> icon = lab::interfaceTarget(file, kIcon);
    REQUIRE(icon);
    CHECK_FALSE(lab::planInterfacePicture(*icon, *cube));
}

TEST_CASE("an interface picture keeps its size and its format, the clear texels taking the colour key",
          "[picture][edit]")
{
    const Bytes pack = picturesPack();
    const lab::EditableFile file = editable(pack);
    image::Rgba8Picture given = gradient(3, 2, 1);
    given.pixels[3] = 0; // the texel top left clear
    for (const char* chunk : {kIcon, kPlain, kKeyed}) {
        Result<lab::InterfaceTarget> target = lab::interfaceTarget(file, chunk);
        REQUIRE(target);
        Result<lab::InterfacePlan> plan = lab::planInterfacePicture(*target, pictureOf(given));
        REQUIRE(plan);
        CHECK_FALSE(plan->scaled);
        Bytes written = pack;
        lab::writeInterfacePlan(written, *plan);
        INFO(chunk);
        restAsItWas(pack, written, chunk);
        Result<Bytes> read = image::toRgba8(loaded(written, chunk), 0);
        REQUIRE(read);
        if (chunk == std::string(kIcon)) {
            CHECK(*read == given.pixels);
            continue;
        }
        CHECK(int{(*read)[3]} == (chunk == std::string(kKeyed) ? 0 : 255));
        CHECK(int{(*read)[7]} == 255);
        CHECK(std::abs((*read)[4] - given.pixels[4]) <= 8);
    }
    Result<lab::InterfaceTarget> icon = lab::interfaceTarget(file, kIcon);
    REQUIRE(icon);
    Result<lab::InterfacePlan> scaled = lab::planInterfacePicture(*icon, pictureOf(gradient(6, 4, 2)));
    REQUIRE(scaled);
    CHECK(scaled->scaled);
    CHECK(scaled->pixels == encoded(image::scalePicture(gradient(6, 4, 2), 3, 2), image::PixelFormat::Bgra8));
    Result<lab::InterfaceTarget> keyed = lab::interfaceTarget(file, kKeyed);
    REQUIRE(keyed);
    CHECK(lab::interfaceText(*keyed) == "3x2 RGB565 (119,0,65,0) with the colour key 0xF800");
    image::Rgba8Picture red{1, 1, Bytes{255, 0, 0, 255}};
    CHECK(image::encodeRgb565(red, kKey) == Bytes{0x01, 0xF8}); // a red that is not clear is not the key
    CHECK(image::encodeRgb565(red, std::nullopt) == Bytes{0x00, 0xF8});
}

namespace {

/// The cube maps and interface pictures of one pack written from their own
/// pixels; the pack has to come back byte for byte.
std::pair<size_t, size_t> rewritePictures(const container::Pack& pack)
{
    const lab::EditableFile file = editable(pack.bytes());
    Bytes written(pack.bytes().begin(), pack.bytes().end());
    size_t cubes = 0;
    size_t pictures = 0;
    for (const container::AssetRecord& record : pack.assetRecords()) {
        INFO(pack.path().filename().string() << " " << record.chunk);
        Result<image::Image> stored = image::recordClass::isPicture(record.record.flag)
                                          ? image::loadTexture(record, pack.bytes())
                                          : Result<image::Image>(Error("no picture"));
        if (record.record.flag == image::recordClass::kReflectionMap) {
            Result<lab::CubeTarget> target = lab::cubeTarget(file, record.chunk);
            REQUIRE(target);
            REQUIRE(stored);
            Result<lab::CubePlan> plan = lab::planCube(*target, {*stored});
            REQUIRE(plan);
            CHECK(plan->copied);
            lab::writeCubePlan(written, *plan);
            ++cubes;
        } else if (stored && record.record.flag != image::recordClass::kTexture) {
            Result<lab::InterfaceTarget> target = lab::interfaceTarget(file, record.chunk);
            REQUIRE(target);
            Result<lab::InterfacePlan> plan = lab::planInterfacePicture(*target, *stored);
            REQUIRE(plan);
            CHECK_FALSE(plan->scaled);
            lab::writeInterfacePlan(written, *plan);
            ++pictures;
        }
    }
    CHECK(std::equal(written.begin(), written.end(), pack.bytes().begin(), pack.bytes().end()));
    return {cubes, pictures};
}

} // namespace

TEST_CASE("every cube map and interface picture of the installation written from its own pixels gives its pack",
          "[picture][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    size_t cubes = 0;
    size_t pictures = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        REQUIRE(pack);
        bool holds = false;
        for (const container::AssetRecord& record : pack->assetRecords()) {
            holds = holds || (image::recordClass::isPicture(record.record.flag) &&
                              record.record.flag != image::recordClass::kTexture);
        }
        if (holds) {
            const auto [c, p] = rewritePictures(*pack);
            cubes += c;
            pictures += p;
        }
    }
    CHECK(cubes == 13);
    CHECK(pictures == 287);
}
