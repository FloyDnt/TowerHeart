#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/image/image.hpp>

#include <array>

namespace th::image {

/// Record classes of the main asset list that hold pictures.
namespace recordClass {
inline constexpr std::array<u8, 4> kTexture{61, 0, 65, 0};        // TX: DDS
inline constexpr std::array<u8, 4> kReflectionMap{153, 0, 65, 0}; // TX: cube maps
inline constexpr std::array<u8, 4> kIcon{152, 0, 65, 0};          // IMG: TIF icons
inline constexpr std::array<u8, 4> kInterfaceImage{118, 0, 65, 0};
inline constexpr std::array<u8, 4> kInterfaceImageAlt{119, 0, 65, 0};
} // namespace recordClass

/// Parses a DDS file held in memory ("DDS " magic, 124 byte header).
[[nodiscard]] Result<Image> decodeDds(ByteSpan data, const std::string& name = {});

/// Parses a TGA file (formats 2 and 10, 24/32 bit) held in memory.
[[nodiscard]] Result<Image> decodeTga(ByteSpan data, const std::string& name = {});

/// Reads the picture stored in a texture record of a pack.
[[nodiscard]] Result<Image> loadTexture(const container::Pack& pack, const container::AssetRecord& record);

} // namespace th::image
