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

/// Builds a DDS file around the levels as they are stored: the header is
/// filled in from the pixel format (a four character code for the block
/// formats, channel masks for the plain ones), and the mip chain follows
/// unconverted, six chains for a cube map. Nothing is recompressed, so what
/// comes back decodes to the same texels as the picture it was given.
[[nodiscard]] Result<Bytes> encodeDds(const Image& image);

/// One RGBA8 level as an uncompressed 32 bit TGA, first row on top.
[[nodiscard]] Result<Bytes> encodeTga(u32 width, u32 height, ByteSpan rgba);

} // namespace th::image
