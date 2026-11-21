#include "colour565.hpp"
#include "stb_codecs.hpp"

#include <th/core/strings.hpp>
#include <th/image/dds.hpp>
#include <th/image/encode.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

namespace th::image {

namespace {

constexpr std::array<u8, 8> kPngSignature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
constexpr std::array<u8, 4> kDdsMagic{'D', 'D', 'S', ' '};
constexpr u32 kBlockSide = 4;
constexpr size_t kBlockTexels = 16;

bool startsWith(ByteSpan data, std::span<const u8> magic)
{
    return data.size() >= magic.size() && std::equal(magic.begin(), magic.end(), data.begin());
}

Result<Image> decodeAny(ByteSpan data, const std::string& name)
{
    if (startsWith(data, kPngSignature)) {
        Result<Rgba8Picture> png = stb::readPng(data);
        if (!png) {
            return png.error();
        }
        Image image;
        image.name = name;
        image.format = PixelFormat::Rgba8;
        image.width = png->width;
        image.height = png->height;
        image.levels.push_back(MipLevel{png->width, png->height, std::move(png->pixels)});
        return image;
    }
    if (startsWith(data, kDdsMagic)) {
        return decodeDds(data, name);
    }
    return decodeTga(data, name);
}

/// The sixteen texels of the block at (bx, by) as RGBA8 in rows of four; a
/// block past the edge of a level smaller than four repeats its last row and
/// column, so the encoder fits the texels that are there.
std::array<u8, 64> blockAt(const Rgba8Picture& picture, u32 bx, u32 by)
{
    std::array<u8, 64> out{};
    for (u32 y = 0; y < kBlockSide; ++y) {
        const u32 py = std::min(by * kBlockSide + y, picture.height - 1);
        for (u32 x = 0; x < kBlockSide; ++x) {
            const u32 px = std::min(bx * kBlockSide + x, picture.width - 1);
            std::memcpy(out.data() + (y * kBlockSide + x) * 4,
                        picture.pixels.data() + (static_cast<size_t>(py) * picture.width + px) * 4, 4);
        }
    }
    return out;
}

/// DXT3 alpha: four bits a texel, the even texel in the low nibble, rounded
/// to the nearest of the sixteen steps the decoder spreads by 17.
void alphaNibbles(u8* out, const u8* rgba16)
{
    for (size_t i = 0; i < kBlockTexels; i += 2) {
        const u32 low = (static_cast<u32>(rgba16[i * 4 + 3]) * 15 + 127) / 255;
        const u32 high = (static_cast<u32>(rgba16[(i + 1) * 4 + 3]) * 15 + 127) / 255;
        out[i / 2] = static_cast<u8>(low | (high << 4));
    }
}

u32 distance(const u8* a, const std::array<u8, 3>& b)
{
    u32 sum = 0;
    for (size_t c = 0; c < 3; ++c) {
        const int d = static_cast<int>(a[c]) - static_cast<int>(b[c]);
        sum += static_cast<u32>(d * d);
    }
    return sum;
}

/// A DXT1 block in the three colour mode: the end points the colour encoder
/// finds for the texels that are there (a texel not there takes the colour
/// of the first one that is), put so that c0 <= c1; a texel not there takes
/// index 3, every other the nearest of c0, c1 and their mean.
void punchThroughBlock(u8* out, const u8* rgba16)
{
    const u8* first = nullptr;
    for (size_t i = 0; i < kBlockTexels && first == nullptr; ++i) {
        first = rgba16[i * 4 + 3] >= kPunchThroughAlpha ? rgba16 + i * 4 : nullptr;
    }
    if (first == nullptr) {
        const std::array<u8, 8> clear{0, 0, 0, 0, 0xff, 0xff, 0xff, 0xff};
        std::memcpy(out, clear.data(), clear.size());
        return;
    }
    std::array<u8, 64> filled{};
    for (size_t i = 0; i < kBlockTexels; ++i) {
        const bool there = rgba16[i * 4 + 3] >= kPunchThroughAlpha;
        std::memcpy(filled.data() + i * 4, there ? rgba16 + i * 4 : first, 3);
        filled[i * 4 + 3] = 255;
    }
    u8 fitted[8];
    stb::colourBlock(fitted, filled.data());
    const u16 a = static_cast<u16>(fitted[0] | (fitted[1] << 8));
    const u16 b = static_cast<u16>(fitted[2] | (fitted[3] << 8));
    const u16 c0 = std::min(a, b);
    const u16 c1 = std::max(a, b);
    std::array<std::array<u8, 3>, 3> palette{expand565(c0), expand565(c1), {}};
    for (size_t c = 0; c < 3; ++c) {
        palette[2][c] = static_cast<u8>((static_cast<u32>(palette[0][c]) + palette[1][c]) / 2);
    }
    u32 bits = 0;
    for (size_t i = 0; i < kBlockTexels; ++i) {
        u32 index = 3;
        if (rgba16[i * 4 + 3] >= kPunchThroughAlpha) {
            index = 0;
            for (u32 p = 1; p < 3; ++p) {
                index = distance(rgba16 + i * 4, palette[p]) < distance(rgba16 + i * 4, palette[index]) ? p : index;
            }
        }
        bits |= index << (2 * i);
    }
    const std::array<u8, 8> block{static_cast<u8>(c0),         static_cast<u8>(c0 >> 8),   static_cast<u8>(c1),
                                  static_cast<u8>(c1 >> 8),    static_cast<u8>(bits),      static_cast<u8>(bits >> 8),
                                  static_cast<u8>(bits >> 16), static_cast<u8>(bits >> 24)};
    std::memcpy(out, block.data(), block.size());
}

bool holdsClearTexel(const std::array<u8, 64>& block)
{
    for (size_t i = 0; i < kBlockTexels; ++i) {
        if (block[i * 4 + 3] < kPunchThroughAlpha) {
            return true;
        }
    }
    return false;
}

void encodeBlock(u8* out, const std::array<u8, 64>& block, PixelFormat format, Bc1Alpha alpha)
{
    switch (format) {
    case PixelFormat::Bc1:
        if (alpha == Bc1Alpha::PunchThrough && holdsClearTexel(block)) {
            punchThroughBlock(out, block.data());
        } else {
            stb::colourBlock(out, block.data());
        }
        return;
    case PixelFormat::Bc2:
        alphaNibbles(out, block.data());
        stb::colourBlock(out + 8, block.data());
        return;
    default: stb::dxt5Block(out, block.data()); return;
    }
}

Bytes encodeBlocks(const Rgba8Picture& picture, PixelFormat format, Bc1Alpha alpha)
{
    const u32 blocksX = std::max(1u, (picture.width + kBlockSide - 1) / kBlockSide);
    const u32 blocksY = std::max(1u, (picture.height + kBlockSide - 1) / kBlockSide);
    const size_t stride = format == PixelFormat::Bc1 ? 8 : 16;
    Bytes out(static_cast<size_t>(blocksX) * blocksY * stride);
    for (u32 by = 0; by < blocksY; ++by) {
        for (u32 bx = 0; bx < blocksX; ++bx) {
            encodeBlock(out.data() + (static_cast<size_t>(by) * blocksX + bx) * stride, blockAt(picture, bx, by),
                        format, alpha);
        }
    }
    return out;
}

/// The plain formats: blue, green, red and, for BGRA, the alpha.
Bytes encodePlain(const Rgba8Picture& picture, u32 bytesPerTexel)
{
    const size_t texels = static_cast<size_t>(picture.width) * picture.height;
    Bytes out(texels * bytesPerTexel);
    for (size_t t = 0; t < texels; ++t) {
        const u8* in = picture.pixels.data() + t * 4;
        u8* to = out.data() + t * bytesPerTexel;
        to[0] = in[2];
        to[1] = in[1];
        to[2] = in[0];
        if (bytesPerTexel == 4) {
            to[3] = in[3];
        }
    }
    return out;
}

} // namespace

Result<Image> decodePictureFile(ByteSpan data, const std::string& name)
{
    Result<Image> image = decodeAny(data, name);
    if (!image) {
        return Error(str::format("{} does not read as a picture: {}", name, image.error().message));
    }
    if (image->empty() || image->width == 0 || image->height == 0) {
        return Error(str::format("{} holds no pixels", name));
    }
    return image;
}

Result<Rgba8Picture> topPicture(const Image& image)
{
    if (image.empty() || image.levels.front().width == 0 || image.levels.front().height == 0) {
        return Error("the picture holds no pixels");
    }
    Result<Bytes> rgba = toRgba8(image, 0);
    if (!rgba) {
        return rgba.error();
    }
    return Rgba8Picture{image.levels.front().width, image.levels.front().height, std::move(*rgba)};
}

Rgba8Picture scalePicture(const Rgba8Picture& picture, u32 width, u32 height)
{
    if (picture.width == width && picture.height == height) {
        return picture;
    }
    Rgba8Picture out{width, height, Bytes(static_cast<size_t>(width) * height * 4)};
    if (!stb::resize(picture, out)) {
        return Rgba8Picture{};
    }
    return out;
}

Rgba8Picture halvePicture(const Rgba8Picture& picture)
{
    const u32 width = std::max(1u, picture.width / 2);
    const u32 height = std::max(1u, picture.height / 2);
    const u32 spanX = picture.width > 1 ? 2 : 1;
    const u32 spanY = picture.height > 1 ? 2 : 1;
    const u32 count = spanX * spanY;
    Rgba8Picture out{width, height, Bytes(static_cast<size_t>(width) * height * 4)};
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            for (u32 c = 0; c < 4; ++c) {
                u32 sum = 0;
                for (u32 dy = 0; dy < spanY; ++dy) {
                    for (u32 dx = 0; dx < spanX; ++dx) {
                        const size_t at = (static_cast<size_t>(y * spanY + dy) * picture.width + x * spanX + dx) * 4;
                        sum += picture.pixels[at + c];
                    }
                }
                out.pixels[(static_cast<size_t>(y) * width + x) * 4 + c] = static_cast<u8>(sum / count);
            }
        }
    }
    return out;
}

std::vector<Rgba8Picture> mipChain(Rgba8Picture top, size_t count)
{
    std::vector<Rgba8Picture> out;
    out.reserve(count);
    if (count == 0) {
        return out;
    }
    out.push_back(std::move(top));
    while (out.size() < count) {
        out.push_back(halvePicture(out.back()));
    }
    return out;
}

Result<Bytes> encodeLevel(const Rgba8Picture& picture, PixelFormat format, Bc1Alpha alpha)
{
    if (picture.empty() || picture.pixels.size() < static_cast<size_t>(picture.width) * picture.height * 4) {
        return Error("the picture holds no pixels");
    }
    switch (format) {
    case PixelFormat::Bgr8: return encodePlain(picture, 3);
    case PixelFormat::Bgra8: return encodePlain(picture, 4);
    case PixelFormat::Bc1:
    case PixelFormat::Bc2:
    case PixelFormat::Bc3: return encodeBlocks(picture, format, alpha);
    default: break;
    }
    return Error(str::format("no texture record stores {}", pixelFormatName(format)));
}

Bytes encodeRgb565(const Rgba8Picture& picture, std::optional<u16> colourKey)
{
    const size_t texels = static_cast<size_t>(picture.width) * picture.height;
    Bytes out(texels * 2);
    for (size_t t = 0; t < texels && (t + 1) * 4 <= picture.pixels.size(); ++t) {
        const u8* in = picture.pixels.data() + t * 4;
        u16 value = static_cast<u16>(((in[0] * 31u + 127u) / 255u) << 11 | ((in[1] * 63u + 127u) / 255u) << 5 |
                                     (in[2] * 31u + 127u) / 255u);
        if (colourKey && in[3] < kPunchThroughAlpha) {
            value = *colourKey;
        } else if (colourKey && value == *colourKey) {
            // the next blue step, down where the blue is full
            value = (value & 0x1fu) == 0x1fu ? static_cast<u16>(value - 1) : static_cast<u16>(value + 1);
        }
        out[t * 2] = static_cast<u8>(value & 0xffu);
        out[t * 2 + 1] = static_cast<u8>(value >> 8);
    }
    return out;
}

bool looksLikeBlueNormalMap(const Rgba8Picture& picture)
{
    const size_t texels = static_cast<size_t>(picture.width) * picture.height;
    if (texels == 0 || picture.pixels.size() < texels * 4) {
        return false;
    }
    size_t unit = 0;
    for (size_t t = 0; t < texels; ++t) {
        const u8* in = picture.pixels.data() + t * 4;
        if (in[3] != 255) {
            return false;
        }
        const double x = in[0] / 127.5 - 1.0;
        const double y = in[1] / 127.5 - 1.0;
        const double z = in[2] / 127.5 - 1.0;
        const double length = x * x + y * y + z * z;
        unit += z >= 0.0 && length >= 0.64 && length <= 1.44 ? 1 : 0;
    }
    return unit * 10 >= texels * 9;
}

Rgba8Picture turnBlueNormalMap(Rgba8Picture picture)
{
    for (size_t at = 0; at + 4 <= picture.pixels.size(); at += 4) {
        u8* texel = picture.pixels.data() + at;
        texel[3] = texel[0];
        texel[0] = 0;
        texel[2] = 0;
    }
    return picture;
}

bool usesPunchThrough(const MipLevel& level)
{
    const u32 blocksX = std::max(1u, (level.width + kBlockSide - 1) / kBlockSide);
    for (size_t at = 0; at + 8 <= level.data.size(); at += 8) {
        const u8* block = level.data.data() + at;
        const u16 c0 = static_cast<u16>(block[0] | (block[1] << 8));
        const u16 c1 = static_cast<u16>(block[2] | (block[3] << 8));
        if (c0 > c1) {
            continue;
        }
        const u32 bits = static_cast<u32>(block[4]) | (static_cast<u32>(block[5]) << 8) |
                         (static_cast<u32>(block[6]) << 16) | (static_cast<u32>(block[7]) << 24);
        const u32 n = static_cast<u32>(at / 8);
        for (u32 i = 0; i < kBlockTexels; ++i) {
            const u32 x = (n % blocksX) * kBlockSide + i % kBlockSide;
            const u32 y = (n / blocksX) * kBlockSide + i / kBlockSide;
            if (((bits >> (2 * i)) & 3u) == 3u && x < level.width && y < level.height) {
                return true;
            }
        }
    }
    return false;
}

} // namespace th::image
