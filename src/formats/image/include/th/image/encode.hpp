#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/image/image.hpp>

#include <string>
#include <vector>

namespace th::image {

/// A picture as RGBA8, the first row on top, rows without padding: what the
/// encoder takes and what the scaling and the halving give.
struct Rgba8Picture
{
    u32 width = 0;
    u32 height = 0;
    Bytes pixels;

    [[nodiscard]] bool empty() const { return width == 0 || height == 0 || pixels.empty(); }
};

/// Reads a picture file a user gives: a PNG (by its signature), a DDS (by its
/// "DDS " magic), else a TGA. `name` goes into the error and Image::name.
[[nodiscard]] Result<Image> decodePictureFile(ByteSpan data, const std::string& name);

/// The top level of `image` (the first face of a cube map) as RGBA8.
[[nodiscard]] Result<Rgba8Picture> topPicture(const Image& image);

/// The picture scaled to `width` x `height`, every channel on its own (an
/// alpha weighs nothing into the colour, since a normal map keeps x there),
/// the bytes taken as they are.
[[nodiscard]] Rgba8Picture scalePicture(const Rgba8Picture& picture, u32 width, u32 height);

/// The next level of a chain: half the width and the height, rounded down
/// and at least one; every texel the mean of the two by two texels it covers
/// (two or one at an edge of one texel), every channel on its own, the bytes
/// taken as they are and the mean cut down to a whole byte, which is how the
/// uncompressed chains of the game were made.
[[nodiscard]] Rgba8Picture halvePicture(const Rgba8Picture& picture);

/// `count` levels: the picture, then each one halved from the one before.
[[nodiscard]] std::vector<Rgba8Picture> mipChain(Rgba8Picture top, size_t count);

/// What a DXT1 block of a level may hold: four colours, or three and the
/// texel that is not there (the punch-through mode, c0 <= c1 and index 3).
enum class Bc1Alpha
{
    Opaque,
    PunchThrough
};

/// Alpha under which a texel is not there in a punch-through block.
inline constexpr u8 kPunchThroughAlpha = 128;

/// One level in `format`, rows without padding: BGR and BGRA by their bytes,
/// DXT1, DXT3 and DXT5 by blocks of four by four texels. A DXT1 level encoded
/// with PunchThrough writes a block that holds a texel with an alpha under
/// kPunchThroughAlpha in the three colour mode, that texel index 3; every
/// other block, and every block with Opaque, in the four colour mode.
[[nodiscard]] Result<Bytes> encodeLevel(const Rgba8Picture& picture, PixelFormat format,
                                        Bc1Alpha alpha = Bc1Alpha::Opaque);

/// The DXT1 blocks of the level hold a texel that is not there (a block in
/// the three colour mode with an index 3) inside the level; the texels a block
/// of a level smaller than four holds past its edge are not counted, since
/// nothing samples them.
[[nodiscard]] bool usesPunchThrough(const MipLevel& level);

} // namespace th::image
