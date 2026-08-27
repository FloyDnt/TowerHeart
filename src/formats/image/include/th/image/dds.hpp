#pragma once

#include <th/core/result.hpp>
#include <th/image/image.hpp>

#include <string>

namespace th::image {

/// Parses a DDS file held in memory ("DDS " magic, 124 byte header). The packs
/// do not store DDS files; this reads the loose ones that sit next to them
/// (loading screens, legal screens, terrain atlases).
[[nodiscard]] Result<Image> decodeDds(ByteSpan data, const std::string& name = {});

/// Parses a TGA file (formats 2 and 10, 24/32 bit) held in memory.
[[nodiscard]] Result<Image> decodeTga(ByteSpan data, const std::string& name = {});

} // namespace th::image
