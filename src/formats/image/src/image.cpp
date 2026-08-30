#include <th/image/image.hpp>

#include <algorithm>
#include <array>

namespace th::image {

namespace {

struct Texel
{
    u8 r = 0;
    u8 g = 0;
    u8 b = 0;
    u8 a = 255;
};

constexpr u32 kBlockSide = 4;

/// 5 and 6 bit channels widened by repeating the high bits, so 31 becomes 255.
Texel expand565(u16 colour)
{
    const u32 r5 = (colour >> 11) & 0x1fu;
    const u32 g6 = (colour >> 5) & 0x3fu;
    const u32 b5 = colour & 0x1fu;
    Texel t;
    t.r = static_cast<u8>((r5 << 3) | (r5 >> 2));
    t.g = static_cast<u8>((g6 << 2) | (g6 >> 4));
    t.b = static_cast<u8>((b5 << 3) | (b5 >> 2));
    return t;
}

u8 lerp(u8 a, u8 b, u32 num, u32 den)
{
    return static_cast<u8>((static_cast<u32>(a) * (den - num) + static_cast<u32>(b) * num) / den);
}

/// Colour half of a BCn block: two 565 endpoints and sixteen 2 bit indices,
/// index 0 sitting in the lowest bits. `punchThrough` is the BC1 mode where
/// c0 <= c1 makes index 3 a transparent black texel; BC2 and BC3 always use
/// the four colour ramp.
void decodeColourBlock(const u8* src, bool punchThrough, Texel out[16])
{
    const u16 c0 = static_cast<u16>(src[0] | (src[1] << 8));
    const u16 c1 = static_cast<u16>(src[2] | (src[3] << 8));
    std::array<Texel, 4> palette{};
    palette[0] = expand565(c0);
    palette[1] = expand565(c1);
    if (!punchThrough || c0 > c1) {
        for (u32 i = 0; i < 2; ++i) {
            const u32 num = i + 1;
            palette[2 + i].r = lerp(palette[0].r, palette[1].r, num, 3);
            palette[2 + i].g = lerp(palette[0].g, palette[1].g, num, 3);
            palette[2 + i].b = lerp(palette[0].b, palette[1].b, num, 3);
        }
    } else {
        palette[2].r = lerp(palette[0].r, palette[1].r, 1, 2);
        palette[2].g = lerp(palette[0].g, palette[1].g, 1, 2);
        palette[2].b = lerp(palette[0].b, palette[1].b, 1, 2);
        palette[3] = Texel{0, 0, 0, 0};
    }
    const u32 bits = static_cast<u32>(src[4]) | (static_cast<u32>(src[5]) << 8) | (static_cast<u32>(src[6]) << 16) |
                     (static_cast<u32>(src[7]) << 24);
    for (u32 i = 0; i < 16; ++i) {
        out[i] = palette[(bits >> (2 * i)) & 3u];
    }
}

/// BC2 alpha half: four bits per texel, the even texel in the low nibble.
void decodeAlphaNibbles(const u8* src, Texel out[16])
{
    for (u32 i = 0; i < 16; ++i) {
        const u8 nibble = (i & 1u) ? static_cast<u8>(src[i / 2] >> 4) : static_cast<u8>(src[i / 2] & 0x0f);
        out[i].a = static_cast<u8>(nibble * 17); // 0..15 spread over the full range
    }
}

/// BC3 alpha half: two endpoints and sixteen 3 bit indices packed into the
/// remaining six bytes, index 0 in the lowest bits.
void decodeAlphaRamp(const u8* src, Texel out[16])
{
    const u8 a0 = src[0];
    const u8 a1 = src[1];
    std::array<u8, 8> palette{};
    palette[0] = a0;
    palette[1] = a1;
    if (a0 > a1) {
        for (u32 i = 0; i < 6; ++i) {
            palette[2 + i] = lerp(a0, a1, i + 1, 7);
        }
    } else {
        for (u32 i = 0; i < 4; ++i) {
            palette[2 + i] = lerp(a0, a1, i + 1, 5);
        }
        palette[6] = 0;
        palette[7] = 255;
    }
    u64 bits = 0;
    for (u32 i = 0; i < 6; ++i) {
        bits |= static_cast<u64>(src[2 + i]) << (8 * i);
    }
    for (u32 i = 0; i < 16; ++i) {
        out[i].a = palette[(bits >> (3 * i)) & 7u];
    }
}

u32 blockByteSize(PixelFormat format)
{
    return format == PixelFormat::Bc1 ? 8u : 16u;
}

/// Alpha of the sixteen texels of one block, counted into `shape`. The colour
/// half is not touched: only BC1 carries alpha there, and only as the
/// punch-through texel of a c0 <= c1 block.
void countBlockAlpha(PixelFormat format, const u8* src, AlphaShape& shape)
{
    if (format == PixelFormat::Bc1) {
        const u16 c0 = static_cast<u16>(src[0] | (src[1] << 8));
        const u16 c1 = static_cast<u16>(src[2] | (src[3] << 8));
        if (c0 > c1) {
            shape.solid += 16;
            return;
        }
        const u32 bits = static_cast<u32>(src[4]) | (static_cast<u32>(src[5]) << 8) | (static_cast<u32>(src[6]) << 16) |
                         (static_cast<u32>(src[7]) << 24);
        for (u32 i = 0; i < 16; ++i) {
            if (((bits >> (2 * i)) & 3u) == 3u) {
                ++shape.clear;
            } else {
                ++shape.solid;
            }
        }
        return;
    }
    if (format == PixelFormat::Bc2) {
        for (u32 i = 0; i < 16; ++i) {
            const u8 nibble = (i & 1u) ? static_cast<u8>(src[i / 2] >> 4) : static_cast<u8>(src[i / 2] & 0x0f);
            const u8 alpha = static_cast<u8>(nibble * 17);
            if (alpha < kClearAlpha) {
                ++shape.clear;
            } else if (alpha > kSolidAlpha) {
                ++shape.solid;
            }
        }
        return;
    }
    std::array<u8, 8> palette{};
    palette[0] = src[0];
    palette[1] = src[1];
    if (src[0] > src[1]) {
        for (u32 i = 1; i < 7; ++i) {
            palette[1 + i] = lerp(src[0], src[1], i, 7);
        }
    } else {
        for (u32 i = 1; i < 5; ++i) {
            palette[1 + i] = lerp(src[0], src[1], i, 5);
        }
        palette[6] = 0;
        palette[7] = 255;
    }
    u64 bits = 0;
    for (u32 i = 0; i < 6; ++i) {
        bits |= static_cast<u64>(src[2 + i]) << (8 * i);
    }
    for (u32 i = 0; i < 16; ++i) {
        const u8 alpha = palette[(bits >> (3 * i)) & 7u];
        if (alpha < kClearAlpha) {
            ++shape.clear;
        } else if (alpha > kSolidAlpha) {
            ++shape.solid;
        }
    }
}

Status decompress(PixelFormat format, const MipLevel& mip, Bytes& out)
{
    const u32 blocksX = std::max(1u, (mip.width + kBlockSide - 1) / kBlockSide);
    const u32 blocksY = std::max(1u, (mip.height + kBlockSide - 1) / kBlockSide);
    const u32 stride = blockByteSize(format);
    if (mip.data.size() < static_cast<u64>(blocksX) * blocksY * stride) {
        return Error("truncated block compressed data");
    }
    for (u32 by = 0; by < blocksY; ++by) {
        for (u32 bx = 0; bx < blocksX; ++bx) {
            const u8* src = mip.data.data() + (static_cast<size_t>(by) * blocksX + bx) * stride;
            Texel texels[16];
            switch (format) {
            case PixelFormat::Bc1: decodeColourBlock(src, true, texels); break;
            case PixelFormat::Bc2:
                decodeColourBlock(src + 8, false, texels);
                decodeAlphaNibbles(src, texels);
                break;
            default:
                decodeColourBlock(src + 8, false, texels);
                decodeAlphaRamp(src, texels);
                break;
            }
            for (u32 y = 0; y < kBlockSide; ++y) {
                const u32 py = by * kBlockSide + y;
                if (py >= mip.height) {
                    break;
                }
                for (u32 x = 0; x < kBlockSide; ++x) {
                    const u32 px = bx * kBlockSide + x;
                    if (px >= mip.width) {
                        break;
                    }
                    const Texel& t = texels[y * kBlockSide + x];
                    u8* dst = out.data() + (static_cast<size_t>(py) * mip.width + px) * 4;
                    dst[0] = t.r;
                    dst[1] = t.g;
                    dst[2] = t.b;
                    dst[3] = t.a;
                }
            }
        }
    }
    return Status::success();
}

} // namespace

const char* pixelFormatName(PixelFormat format)
{
    switch (format) {
    case PixelFormat::Unknown: return "unknown";
    case PixelFormat::Bc1: return "BC1 (DXT1)";
    case PixelFormat::Bc2: return "BC2 (DXT3)";
    case PixelFormat::Bc3: return "BC3 (DXT5)";
    case PixelFormat::Rgba8: return "RGBA8";
    case PixelFormat::Bgra8: return "BGRA8";
    case PixelFormat::Rgb8: return "RGB8";
    case PixelFormat::Bgr8: return "BGR8";
    case PixelFormat::Gray8: return "Gray8";
    }
    return "?";
}

const char* sourceFormatName(SourceFormat format)
{
    switch (format) {
    case SourceFormat::Unknown: return "unknown";
    case SourceFormat::Rgb24: return "RGB 24 bit";
    case SourceFormat::Bgra32: return "BGRA 32 bit";
    case SourceFormat::Dxt1: return "DXT1";
    case SourceFormat::Dxt3: return "DXT3";
    case SourceFormat::Dxt5: return "DXT5";
    case SourceFormat::Rgb565: return "RGB565";
    }
    return "?";
}

bool isCompressed(PixelFormat format)
{
    return format == PixelFormat::Bc1 || format == PixelFormat::Bc2 || format == PixelFormat::Bc3;
}

u64 levelByteSize(PixelFormat format, u32 width, u32 height)
{
    const u64 w = std::max<u32>(width, 1);
    const u64 h = std::max<u32>(height, 1);
    switch (format) {
    case PixelFormat::Bc1: return ((w + 3) / 4) * ((h + 3) / 4) * 8;
    case PixelFormat::Bc2:
    case PixelFormat::Bc3: return ((w + 3) / 4) * ((h + 3) / 4) * 16;
    case PixelFormat::Rgba8:
    case PixelFormat::Bgra8: return w * h * 4;
    case PixelFormat::Rgb8:
    case PixelFormat::Bgr8: return w * h * 3;
    case PixelFormat::Gray8: return w * h;
    case PixelFormat::Unknown: return 0;
    }
    return 0;
}

const MipLevel* Image::level(u32 face, u32 mip) const
{
    const u32 mips = mipCount();
    if (face >= faces() || mip >= mips) {
        return nullptr;
    }
    return &levels[static_cast<size_t>(face) * mips + mip];
}

AlphaShape alphaShapeOf(const Image& image, size_t level)
{
    AlphaShape shape;
    if (level >= image.levels.size()) {
        return shape;
    }
    const MipLevel& mip = image.levels[level];
    const u64 texels = static_cast<u64>(mip.width) * mip.height;
    shape.texels = texels;
    switch (image.format) {
    case PixelFormat::Rgba8:
    case PixelFormat::Bgra8: {
        // the alpha byte sits last in both orders
        if (mip.data.size() < texels * 4) {
            return AlphaShape{};
        }
        for (u64 i = 0; i < texels; ++i) {
            const u8 alpha = mip.data[static_cast<size_t>(i) * 4 + 3];
            if (alpha < kClearAlpha) {
                ++shape.clear;
            } else if (alpha > kSolidAlpha) {
                ++shape.solid;
            }
        }
        return shape;
    }
    case PixelFormat::Rgb8:
    case PixelFormat::Bgr8:
    case PixelFormat::Gray8: shape.solid = texels; return shape;
    case PixelFormat::Bc1:
    case PixelFormat::Bc2:
    case PixelFormat::Bc3: break;
    case PixelFormat::Unknown: return AlphaShape{};
    }
    const u32 blocksX = std::max(1u, (mip.width + kBlockSide - 1) / kBlockSide);
    const u32 blocksY = std::max(1u, (mip.height + kBlockSide - 1) / kBlockSide);
    const u32 stride = blockByteSize(image.format);
    if (mip.data.size() < static_cast<u64>(blocksX) * blocksY * stride) {
        return AlphaShape{};
    }
    // the blocks of the edge count whole: a level of the game is a power of
    // two, so only a 1x1 or 2x2 level is padded at all
    shape.texels = static_cast<u64>(blocksX) * blocksY * 16;
    for (u32 block = 0; block < blocksX * blocksY; ++block) {
        countBlockAlpha(image.format, mip.data.data() + static_cast<size_t>(block) * stride, shape);
    }
    return shape;
}

bool isCutoutAlpha(const AlphaShape& shape)
{
    return shape.texels > 0 && shape.clearShare() >= kCutoutClearShare && shape.solidShare() >= kCutoutSolidShare &&
           shape.maskShare() >= kCutoutMaskShare;
}

Result<Bytes> toRgba8(const Image& image, size_t level)
{
    if (level >= image.levels.size()) {
        return Error("mip level out of range");
    }
    const MipLevel& mip = image.levels[level];
    Bytes out(static_cast<size_t>(mip.width) * mip.height * 4);
    switch (image.format) {
    case PixelFormat::Rgba8:
        if (mip.data.size() < out.size()) {
            return Error("truncated pixel data");
        }
        std::copy_n(mip.data.begin(), out.size(), out.begin());
        return out;
    case PixelFormat::Bgra8:
        if (mip.data.size() < out.size()) {
            return Error("truncated pixel data");
        }
        for (size_t i = 0; i + 3 < out.size(); i += 4) {
            out[i] = mip.data[i + 2];
            out[i + 1] = mip.data[i + 1];
            out[i + 2] = mip.data[i];
            out[i + 3] = mip.data[i + 3];
        }
        return out;
    case PixelFormat::Rgb8:
    case PixelFormat::Bgr8: {
        const size_t pixels = static_cast<size_t>(mip.width) * mip.height;
        if (mip.data.size() < pixels * 3) {
            return Error("truncated pixel data");
        }
        const bool bgr = image.format == PixelFormat::Bgr8;
        for (size_t p = 0; p < pixels; ++p) {
            out[p * 4] = mip.data[p * 3 + (bgr ? 2 : 0)];
            out[p * 4 + 1] = mip.data[p * 3 + 1];
            out[p * 4 + 2] = mip.data[p * 3 + (bgr ? 0 : 2)];
            out[p * 4 + 3] = 255;
        }
        return out;
    }
    case PixelFormat::Gray8: {
        const size_t pixels = static_cast<size_t>(mip.width) * mip.height;
        if (mip.data.size() < pixels) {
            return Error("truncated pixel data");
        }
        for (size_t p = 0; p < pixels; ++p) {
            out[p * 4] = out[p * 4 + 1] = out[p * 4 + 2] = mip.data[p];
            out[p * 4 + 3] = 255;
        }
        return out;
    }
    case PixelFormat::Bc1:
    case PixelFormat::Bc2:
    case PixelFormat::Bc3:
        if (Status s = decompress(image.format, mip, out); !s) {
            return s.error();
        }
        return out;
    case PixelFormat::Unknown: break;
    }
    return Error("unknown pixel format");
}

Result<Bytes> toRgba8(const Image& image, u32 face, u32 mip)
{
    const u32 mips = image.mipCount();
    if (face >= image.faces() || mip >= mips) {
        return Error("face or mip level out of range");
    }
    return toRgba8(image, static_cast<size_t>(face) * mips + mip);
}

void flipRgba8(Bytes& pixels, u32 width, u32 height)
{
    const size_t row = static_cast<size_t>(width) * 4;
    for (u32 y = 0; y < height / 2; ++y) {
        u8* a = pixels.data() + static_cast<size_t>(y) * row;
        u8* b = pixels.data() + static_cast<size_t>(height - 1 - y) * row;
        std::swap_ranges(a, a + row, b);
    }
}

} // namespace th::image
