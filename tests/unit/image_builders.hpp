#pragma once

#include "geometry_builders.hpp"

#include <string>
#include <string_view>
#include <vector>

// Synthetic picture records for the image tests. A texture record keeps its
// pixels in a list of level records, so every part of that chain has to be
// bendable on its own.
namespace th::test {

/// Format codes of field 23 of a level record.
inline constexpr i32 kCodeRgb24 = 3;
inline constexpr i32 kCodeBgra32 = 5;
inline constexpr i32 kCodeDxt1 = 7;
inline constexpr i32 kCodeDxt3 = 9;
inline constexpr i32 kCodeDxt5 = 11;

struct LevelSpec
{
    i32 width = 4;
    i32 height = 4;
    i32 code = kCodeDxt1;
    Bytes pixels;
    bool dropFormat = false; // a level record of the game always carries field 23
};

inline Bytes levelRecord(const LevelSpec& level)
{
    ListBuilder record;
    record.add(20, i32Bytes(level.width));
    record.add(21, i32Bytes(level.height));
    if (!level.dropFormat) {
        record.add(23, i32Bytes(level.code));
    }
    record.add(22, level.pixels);
    return recordBytes({36, 0, 65, 0}, record);
}

/// Field 1 of a texture record: { 20 -> [1] -> levels, 21 -> i32 }.
inline Bytes texturePayload(const std::vector<LevelSpec>& levels)
{
    ListBuilder list;
    for (size_t i = 0; i < levels.size(); ++i) {
        list.add(static_cast<u32>(i), levelRecord(levels[i]));
    }
    ListBuilder wrapper;
    wrapper.addList(1, list);
    ListBuilder payload;
    payload.addList(20, wrapper);
    payload.add(21, i32Bytes(0));
    return payload.build();
}

struct TextureOptions
{
    std::string chunk = "[TEST]TX\\0";
    std::string name = "Synthetic.dds";
    std::array<u8, 4> flag{61, 0, 65, 0};
    std::vector<LevelSpec> levels;
    bool emptyPayload = false; // the one byte empty list, as a record without pixels has
};

inline Bytes pixelTextureRecord(const TextureOptions& options)
{
    ListBuilder record;
    record.add(20, options.chunk);
    record.add(21, options.name);
    record.add(19, i32Bytes(-1));
    record.add(1, options.emptyPayload ? u8Bytes(0) : texturePayload(options.levels));
    return recordBytes(options.flag, record);
}

struct PictureOptions
{
    std::string chunk = "[TEST]IMG\\0";
    std::string name = "Synthetic.TIF";
    std::array<u8, 4> flag{152, 0, 65, 0};
    i32 width = 4;
    i32 height = 4;
    bool hasColourKey = false;
    i32 colourKey = 0;
    Bytes pixels;
};

inline Bytes pictureRecord(const PictureOptions& options)
{
    ListBuilder record;
    record.add(20, options.chunk);
    record.add(21, options.name);
    record.add(32, i32Bytes(options.width));
    record.add(33, i32Bytes(options.height));
    if (options.hasColourKey) {
        record.add(40, i32Bytes(options.colourKey));
    }
    record.add(19, i32Bytes(-1));
    ListBuilder payload;
    payload.add(30, options.pixels);
    record.addList(1, payload);
    return recordBytes(options.flag, record);
}

} // namespace th::test
