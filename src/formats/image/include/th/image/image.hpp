#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <string>
#include <vector>

namespace th::image {

enum class PixelFormat
{
    Unknown,
    Bc1, // DXT1
    Bc2, // DXT3
    Bc3, // DXT5
    Rgba8,
    Bgra8,
    Rgb8,
    Bgr8,
    Gray8
};

[[nodiscard]] const char* pixelFormatName(PixelFormat format);
[[nodiscard]] bool isCompressed(PixelFormat format);

/// Byte size of one mip level.
[[nodiscard]] u64 levelByteSize(PixelFormat format, u32 width, u32 height);

struct MipLevel
{
    u32 width = 0;
    u32 height = 0;
    Bytes data;
};

/// Decoded container: still in the stored pixel format (compressed formats
/// are uploaded to the GPU as-is, decompressed only for export / preview).
struct Image
{
    std::string name;
    PixelFormat format = PixelFormat::Unknown;
    u32 width = 0;
    u32 height = 0;
    bool cubeMap = false;
    std::vector<MipLevel> levels; // one entry per mip (x6 faces for cube maps)

    [[nodiscard]] bool empty() const { return levels.empty(); }
};

/// Converts any level to RGBA8 (BCn decompression included).
[[nodiscard]] Result<Bytes> toRgba8(const Image& image, size_t level = 0);

/// Vertical flip in place of an RGBA8 buffer (for exporters that want the
/// first row at the bottom).
void flipRgba8(Bytes& pixels, u32 width, u32 height);

} // namespace th::image
