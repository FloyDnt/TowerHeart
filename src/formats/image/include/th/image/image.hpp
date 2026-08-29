#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <optional>
#include <string>
#include <vector>

namespace th::image {

/// Format of the bytes kept in a MipLevel. Compressed levels go to the GPU
/// as they are and are only expanded for export or preview.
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

/// What the file held before this module touched it. The first five entries
/// are the format codes 3, 5, 7, 9 and 11 of a texture level record; Rgb565
/// belongs to the interface picture classes, which carry no code and are
/// widened to BGRA8 while loading.
enum class SourceFormat
{
    Unknown,
    Rgb24,
    Bgra32,
    Dxt1,
    Dxt3,
    Dxt5,
    Rgb565
};

[[nodiscard]] const char* pixelFormatName(PixelFormat format);
[[nodiscard]] const char* sourceFormatName(SourceFormat format);
[[nodiscard]] bool isCompressed(PixelFormat format);

/// Byte size of one mip level, rows packed without padding.
[[nodiscard]] u64 levelByteSize(PixelFormat format, u32 width, u32 height);

struct MipLevel
{
    u32 width = 0;
    u32 height = 0;
    Bytes data;
};

/// Decoded container: levels stay in the stored pixel format, because that is
/// what an upload and a re-export both want, and a full chain of a 1024x1024
/// texture costs five times more as RGBA8. Callers ask for RGBA8 per level
/// through toRgba8(), so nothing is expanded that nobody looks at.
struct Image
{
    std::string name;
    PixelFormat format = PixelFormat::Unknown;
    SourceFormat source = SourceFormat::Unknown;
    u32 width = 0;
    u32 height = 0;
    bool cubeMap = false;
    /// Colour the keyed interface class names as "nothing here", as it is
    /// stored (RGB565); those texels come out of the loader transparent.
    /// Empty for every other class.
    std::optional<u32> colourKey;
    std::vector<MipLevel> levels; // faces() * mipCount() entries, face major

    [[nodiscard]] bool empty() const { return levels.empty(); }
    [[nodiscard]] u32 faces() const { return cubeMap ? 6u : 1u; }
    [[nodiscard]] u32 mipCount() const { return static_cast<u32>(levels.size()) / faces(); }
    [[nodiscard]] const MipLevel* level(u32 face, u32 mip) const;
};

/// Converts one level to RGBA8 (block decompression included); `level` is the
/// flat index into Image::levels.
[[nodiscard]] Result<Bytes> toRgba8(const Image& image, size_t level = 0);

/// The same for one mip of one cube face.
[[nodiscard]] Result<Bytes> toRgba8(const Image& image, u32 face, u32 mip);

/// Vertical flip in place of an RGBA8 buffer (for exporters that want the
/// first row at the bottom).
void flipRgba8(Bytes& pixels, u32 width, u32 height);

} // namespace th::image
