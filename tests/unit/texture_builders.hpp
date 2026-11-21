#pragma once

#include "edit_builders.hpp"

#include <th/container/pack.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>

#include <string>
#include <vector>

// A pack of textures and a material laid out by the rule of the game's lists,
// for the tests of a texture of another shape, a texture added and a slot set.
namespace th::test {

inline constexpr const char* kFormsColour = "[TEST]TX\\0"; // DXT1 8x8, four levels, the colour map of the material
inline constexpr const char* kFormsNormal = "[TEST]TX\\1"; // DXT5 8x8, four levels, its normal map
inline constexpr const char* kFormsPlain = "[TEST]TX\\2";  // BGRA 4x2, the top level alone, rows padded
inline constexpr const char* kFormsCube = "[TEST]TX\\3";   // a cube map
inline constexpr const char* kFormsMetal = "[TEST]MAT\\0"; // Metal: 30 the colour map, 42 the normal map, 44 empty

inline Bytes i32Of(i32 value)
{
    ByteWriter w;
    w.i32v(value);
    return w.take();
}

/// Channels that run across the picture, every texel of its own.
inline image::Rgba8Picture rampPicture(u32 width, u32 height)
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
inline Bytes ruleTexture(const TextureSpec& spec)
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

inline Bytes ruleSlot(const char* chunk, const char* name)
{
    RuleList block;
    block.add(20, nulString(chunk)).add(21, nulString(name));
    return block.build();
}

inline Bytes formsPack()
{
    RuleList metal;
    metal.add(20, nulString(kFormsMetal)).add(21, nulString("metal")).add(40, Bytes{0});
    metal.add(30, ruleSlot(kFormsColour, "colour.dds")).add(42, ruleSlot(kFormsNormal, "normal.dds"));
    metal.add(43, Bytes{0}).add(44, Bytes{0}).add(49, Bytes{0}).add(19, i32Of(-1)).add(1, Bytes{0});
    Bytes cube = ruleTexture({kFormsCube, "cube.dds", image::PixelFormat::Bc1, rampPicture(4, 4), 1});
    cube[0] = 153;
    const std::vector<Bytes> records{
        ruleTexture({kFormsColour, "colour.dds", image::PixelFormat::Bc1, rampPicture(8, 8), 4}),
        ruleTexture({kFormsNormal, "normal.dds", image::PixelFormat::Bc3, rampPicture(8, 8), 4}),
        ruleTexture({kFormsPlain, "plain.tga", image::PixelFormat::Bgra8, rampPicture(4, 2), 1}),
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

/// The picture of `chunk` as the bytes hold it.
inline image::Image textureOfPack(ByteSpan bytes, const char* chunk)
{
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(bytes.begin(), bytes.end()));
    REQUIRE(pack);
    const container::AssetRecord* record = pack->findRecord(chunk);
    REQUIRE(record != nullptr);
    Result<image::Image> picture = image::loadTexture(*record, pack->bytes());
    REQUIRE(picture);
    return std::move(*picture);
}

} // namespace th::test
