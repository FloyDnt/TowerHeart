#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/image/image.hpp>

#include <array>
#include <string>
#include <vector>

namespace th::image {

/// Record classes of the main asset list that hold pictures.
namespace recordClass {
inline constexpr std::array<u8, 4> kTexture{61, 0, 65, 0};              // TX: mip chain
inline constexpr std::array<u8, 4> kReflectionMap{153, 0, 65, 0};       // TX: six faces of a cube map
inline constexpr std::array<u8, 4> kIcon{152, 0, 65, 0};                // IMG: 32 bit interface icons
inline constexpr std::array<u8, 4> kInterfaceImage{118, 0, 65, 0};      // IMG: 16 bit, no colour key
inline constexpr std::array<u8, 4> kInterfaceImageKeyed{119, 0, 65, 0}; // IMG: 16 bit with a colour key

[[nodiscard]] inline bool isPicture(const std::array<u8, 4>& flag)
{
    return flag == kTexture || flag == kReflectionMap || flag == kIcon || flag == kInterfaceImage ||
           flag == kInterfaceImageKeyed;
}
} // namespace recordClass

/// One level record (36,0,65,0) of a texture as the file holds it: its size,
/// its format code (field 23) and where its pixels lie (field 22).
struct StoredLevel
{
    u32 width = 0;
    u32 height = 0;
    i32 code = 0;
    PixelFormat format = PixelFormat::Unknown;
    Span pixels;
};

/// The level records of a texture or a cube map record in file order, every
/// one with its fields 20 to 23, a known format and as many bytes as its rows
/// need; refused as loadTexture() refuses a malformed record.
[[nodiscard]] Result<std::vector<StoredLevel>> storedLevels(const container::AssetRecord& record, ByteSpan file);

/// The bytes one row of a level takes in its record: the rows of the plain
/// formats start on an eight byte boundary, a row of blocks is dense.
[[nodiscard]] u64 storedRowPitch(PixelFormat format, u32 width);

/// Field 23 of a level record for a format a texture holds: 3 BGR, 5 BGRA,
/// 7 DXT1, 9 DXT3, 11 DXT5; none for any other format.
[[nodiscard]] std::optional<i32> formatCode(PixelFormat format);

/// An interface picture (152, 118, 119) as the file holds it: its size
/// (fields 32 and 33), its pixels (field 30 of field 1, rows padded to eight
/// bytes) and, for the keyed class, the colour of field 40 that stands for
/// "nothing here".
struct StoredPicture
{
    u32 width = 0;
    u32 height = 0;
    bool sixteenBit = false; // RGB565 (118, 119); else BGRA (152)
    std::optional<u16> colourKey;
    Span pixels;
};

/// Refused as loadTexture() refuses a malformed picture record.
[[nodiscard]] Result<StoredPicture> storedPicture(const container::AssetRecord& record, ByteSpan file);

/// Reads the picture stored in a texture record. The pixels sit in the record
/// itself, not in an embedded file: field 1 wraps a list of level records, one
/// per mip, six chains in a row for a cube map.
[[nodiscard]] Result<Image> loadTexture(const container::AssetRecord& record, ByteSpan file);

/// Reads pictures out of a pack. One loader per open pack; results are plain
/// value types that the caller may cache.
class TextureLoader
{
public:
    explicit TextureLoader(const container::Pack& pack);

    /// Every record of the five picture classes, in file order.
    [[nodiscard]] std::vector<const container::AssetRecord*> textures() const;

    [[nodiscard]] Result<Image> load(const std::string& chunk) const;
    [[nodiscard]] Result<Image> load(const container::AssetRecord& record) const;

private:
    const container::Pack& m_pack;
    /// The main list of the pack, the copy the pack keeps for its life.
    const std::vector<container::AssetRecord>& m_records;
};

} // namespace th::image
