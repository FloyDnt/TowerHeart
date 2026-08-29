#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/image/image.hpp>

namespace th::app {

/// What the texture document draws of a picture: all three colour channels
/// over the transparency board, one colour channel as grey levels, or the
/// alpha channel as the mask it is.
enum class TextureChannels
{
    Rgb,
    Red,
    Green,
    Blue,
    Alpha
};

/// Side of one square of the transparency board, in texels of the level shown.
/// The board is composed into the frame instead of being drawn behind it, so a
/// texel keeps the square it sits on at any zoom and the frame is exactly what
/// the tests compare.
inline constexpr u32 kCheckerSquare = 8;
inline constexpr u8 kCheckerLight = 0x99;
inline constexpr u8 kCheckerDark = 0x66;

/// One level of a picture ready to be drawn: RGBA8 rows packed, always opaque,
/// because whatever the alpha let through already sits on the board.
struct TextureFrame
{
    u32 width = 0;
    u32 height = 0;
    Bytes pixels;
};

/// Composes one mip of one face into that frame. `face` is 0 for everything
/// but a cube map, which carries six; a face or a mip out of range is an
/// error, not an empty frame.
[[nodiscard]] Result<TextureFrame> composeTextureFrame(const image::Image& image, u32 face, u32 mip,
                                                       TextureChannels channels);

/// Zoom range of the document: powers of two from 12.5% to 1600%.
inline constexpr float kMinZoom = 0.125f;
inline constexpr float kMaxZoom = 16.0f;

/// Next zoom step above (direction > 0) or below (direction < 0) `zoom`,
/// clamped at both ends.
[[nodiscard]] float zoomStep(float zoom, int direction);

/// Largest step that still shows the whole frame in a view that big. Steps are
/// powers of two, so a fitted picture is drawn with whole texels and the
/// nearest neighbour scaling of the canvas stays exact.
[[nodiscard]] float fitZoom(u32 frameWidth, u32 frameHeight, int viewWidth, int viewHeight);

} // namespace th::app
