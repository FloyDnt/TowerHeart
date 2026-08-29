#include "texture_frame.hpp"

#include <algorithm>
#include <string>

namespace th::app {
namespace {

/// Rounded blend of one channel over the board.
u8 over(u8 board, u8 colour, u8 alpha)
{
    const u32 blended = static_cast<u32>(board) * (255u - alpha) + static_cast<u32>(colour) * alpha;
    return static_cast<u8>((blended + 127u) / 255u);
}

/// Index of the source byte a single channel view reads.
size_t channelByte(TextureChannels channels)
{
    switch (channels) {
    case TextureChannels::Red: return 0;
    case TextureChannels::Green: return 1;
    case TextureChannels::Blue: return 2;
    default: return 3;
    }
}

} // namespace

Result<TextureFrame> composeTextureFrame(const image::Image& image, u32 face, u32 mip, TextureChannels channels)
{
    const image::MipLevel* level = image.level(face, mip);
    if (level == nullptr) {
        return Error("no face " + std::to_string(face) + " mip " + std::to_string(mip) + " in this picture");
    }
    Result<Bytes> rgba = image::toRgba8(image, face, mip);
    if (!rgba) {
        return rgba.error();
    }

    TextureFrame frame;
    frame.width = level->width;
    frame.height = level->height;
    frame.pixels.resize(static_cast<size_t>(frame.width) * frame.height * 4);
    const bool single = channels != TextureChannels::Rgb;
    const size_t byte = channelByte(channels);
    for (u32 y = 0; y < frame.height; ++y) {
        for (u32 x = 0; x < frame.width; ++x) {
            const size_t at = (static_cast<size_t>(y) * frame.width + x) * 4;
            const u8* src = rgba->data() + at;
            u8* dst = frame.pixels.data() + at;
            if (single) {
                // one channel says nothing about coverage, so it is shown flat
                dst[0] = dst[1] = dst[2] = src[byte];
            } else {
                const bool light = ((x / kCheckerSquare) + (y / kCheckerSquare)) % 2 == 0;
                const u8 board = light ? kCheckerLight : kCheckerDark;
                dst[0] = over(board, src[0], src[3]);
                dst[1] = over(board, src[1], src[3]);
                dst[2] = over(board, src[2], src[3]);
            }
            dst[3] = 255;
        }
    }
    return frame;
}

float fitZoom(u32 frameWidth, u32 frameHeight, int viewWidth, int viewHeight)
{
    if (frameWidth == 0 || frameHeight == 0 || viewWidth <= 0 || viewHeight <= 0) {
        return 1.0f;
    }
    const float ratio = std::min(static_cast<float>(viewWidth) / static_cast<float>(frameWidth),
                                 static_cast<float>(viewHeight) / static_cast<float>(frameHeight));
    if (ratio < kMinZoom) {
        return kMinZoom;
    }
    float fitted = kMinZoom;
    for (float step = kMinZoom; step <= kMaxZoom; step *= 2.0f) {
        if (step <= ratio) {
            fitted = step;
        }
    }
    return fitted;
}

float zoomStep(float zoom, int direction)
{
    if (direction == 0) {
        return std::clamp(zoom, kMinZoom, kMaxZoom);
    }
    if (direction > 0) {
        for (float step = kMinZoom; step <= kMaxZoom; step *= 2.0f) {
            if (step > zoom) {
                return step;
            }
        }
        return kMaxZoom;
    }
    for (float step = kMaxZoom; step >= kMinZoom; step /= 2.0f) {
        if (step < zoom) {
            return step;
        }
    }
    return kMinZoom;
}

} // namespace th::app
