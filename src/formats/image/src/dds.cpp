#include <th/core/byte_reader.hpp>
#include <th/image/dds.hpp>

#include <algorithm>

namespace th::image {

namespace {

constexpr u32 kDdsHeaderSize = 124;
constexpr u32 kDdpfFourCc = 0x4;
constexpr u32 kDdpfRgb = 0x40;
constexpr u32 kDdpfAlphaPixels = 0x1;
constexpr u32 kDdpfLuminance = 0x20000;
constexpr u32 kCubeMapFlag = 0x200;

constexpr u32 fourCc(char a, char b, char c, char d)
{
    return static_cast<u32>(a) | (static_cast<u32>(b) << 8) | (static_cast<u32>(c) << 16) | (static_cast<u32>(d) << 24);
}

} // namespace

Result<Image> decodeDds(ByteSpan data, const std::string& name)
{
    try {
        ByteReader r(data);
        if (r.fixedString(4) != "DDS ") {
            return Error("missing DDS signature");
        }
        if (r.u32v() != kDdsHeaderSize) {
            return Error("unexpected DDS header size");
        }
        r.u32v(); // flags
        const u32 height = r.u32v();
        const u32 width = r.u32v();
        r.u32v(); // pitch or linear size
        r.u32v(); // depth
        const u32 mipCount = r.u32v();
        r.skip(11 * 4); // reserved
        // pixel format
        r.u32v(); // size (32)
        const u32 pfFlags = r.u32v();
        const u32 code = r.u32v();
        const u32 bitCount = r.u32v();
        const u32 rMask = r.u32v();
        r.u32v(); // g mask
        r.u32v(); // b mask
        r.u32v(); // a mask
        r.u32v(); // caps
        const u32 caps2 = r.u32v();
        r.skip(3 * 4);

        Image image;
        image.name = name;
        image.width = width;
        image.height = height;
        image.cubeMap = (caps2 & kCubeMapFlag) != 0;

        if (pfFlags & kDdpfFourCc) {
            if (code == fourCc('D', 'X', 'T', '1')) {
                image.format = PixelFormat::Bc1;
                image.source = SourceFormat::Dxt1;
            } else if (code == fourCc('D', 'X', 'T', '3')) {
                image.format = PixelFormat::Bc2;
                image.source = SourceFormat::Dxt3;
            } else if (code == fourCc('D', 'X', 'T', '5')) {
                image.format = PixelFormat::Bc3;
                image.source = SourceFormat::Dxt5;
            } else {
                return Error("unsupported DDS four character code");
            }
        } else if (pfFlags & kDdpfRgb) {
            if (bitCount == 32) {
                image.format = rMask == 0x00FF0000 ? PixelFormat::Bgra8 : PixelFormat::Rgba8;
                image.source = SourceFormat::Bgra32;
            } else if (bitCount == 24) {
                image.format = rMask == 0x00FF0000 ? PixelFormat::Bgr8 : PixelFormat::Rgb8;
                image.source = SourceFormat::Rgb24;
            } else {
                return Error("unsupported DDS bit depth");
            }
            (void)kDdpfAlphaPixels;
        } else if (pfFlags & kDdpfLuminance) {
            image.format = PixelFormat::Gray8;
        } else {
            return Error("unsupported DDS pixel format");
        }

        const u32 faces = image.cubeMap ? 6 : 1;
        const u32 mips = mipCount == 0 ? 1 : mipCount;
        u32 shortest = mips;
        for (u32 face = 0; face < faces; ++face) {
            u32 w = width;
            u32 h = height;
            u32 read = 0;
            for (u32 level = 0; level < mips; ++level) {
                const u64 size = levelByteSize(image.format, w, h);
                if (size == 0 || size > r.remaining()) {
                    // some files are truncated after the top levels; keep what we have
                    break;
                }
                MipLevel mip;
                mip.width = w;
                mip.height = h;
                ByteSpan raw = r.bytes(size);
                mip.data.assign(raw.begin(), raw.end());
                image.levels.push_back(std::move(mip));
                ++read;
                w = w > 1 ? w / 2 : 1;
                h = h > 1 ? h / 2 : 1;
            }
            shortest = std::min(shortest, read);
        }
        if (shortest == 0) {
            return Error("DDS file holds no pixel data");
        }
        // Every face carries the same number of levels, so a file that runs out
        // in the middle keeps only the levels all of them have.
        if (shortest != mips) {
            std::vector<MipLevel> kept;
            kept.reserve(static_cast<size_t>(faces) * shortest);
            size_t at = 0;
            for (u32 face = 0; face < faces; ++face) {
                const size_t stored = image.levels.size() / faces;
                for (u32 level = 0; level < shortest; ++level) {
                    kept.push_back(std::move(image.levels[at + level]));
                }
                at += stored;
            }
            image.levels = std::move(kept);
        }
        image.cutoutAlpha = isCutoutAlpha(alphaShapeOf(image));
        return image;
    } catch (const ReadError& e) {
        return Error(std::string("malformed DDS: ") + e.what());
    }
}

Result<Image> decodeTga(ByteSpan data, const std::string& name)
{
    try {
        ByteReader r(data);
        const u8 idLength = r.u8v();
        r.u8v(); // colour map type
        const u8 imageType = r.u8v();
        r.skip(5); // colour map spec
        r.u16v();  // x origin
        r.u16v();  // y origin
        const u16 width = r.u16v();
        const u16 height = r.u16v();
        const u8 depth = r.u8v();
        const u8 descriptor = r.u8v();
        r.skip(idLength);

        if (imageType != 2 && imageType != 10) {
            return Error("unsupported TGA image type");
        }
        if (depth != 24 && depth != 32) {
            return Error("unsupported TGA bit depth");
        }
        const u32 bpp = depth / 8;
        const size_t pixels = static_cast<size_t>(width) * height;
        Bytes raw(pixels * bpp);

        if (imageType == 2) {
            ByteSpan src = r.bytes(raw.size());
            raw.assign(src.begin(), src.end());
        } else {
            size_t written = 0;
            while (written < raw.size()) {
                const u8 packet = r.u8v();
                const size_t count = static_cast<size_t>(packet & 0x7F) + 1;
                if (packet & 0x80) {
                    ByteSpan px = r.bytes(bpp);
                    for (size_t i = 0; i < count && written < raw.size(); ++i) {
                        std::copy(px.begin(), px.end(), raw.begin() + static_cast<std::ptrdiff_t>(written));
                        written += bpp;
                    }
                } else {
                    const size_t n = std::min(count * bpp, raw.size() - written);
                    ByteSpan px = r.bytes(n);
                    std::copy(px.begin(), px.end(), raw.begin() + static_cast<std::ptrdiff_t>(written));
                    written += n;
                }
            }
        }

        Image image;
        image.name = name;
        image.width = width;
        image.height = height;
        image.format = bpp == 4 ? PixelFormat::Bgra8 : PixelFormat::Bgr8;
        image.source = bpp == 4 ? SourceFormat::Bgra32 : SourceFormat::Rgb24;
        MipLevel mip;
        mip.width = width;
        mip.height = height;
        mip.data = std::move(raw);
        // TGA rows run bottom-up unless bit 5 of the descriptor is set
        if ((descriptor & 0x20) == 0) {
            const size_t row = static_cast<size_t>(width) * bpp;
            for (u32 y = 0; y < height / 2u; ++y) {
                u8* a = mip.data.data() + static_cast<size_t>(y) * row;
                u8* b = mip.data.data() + static_cast<size_t>(height - 1 - y) * row;
                std::swap_ranges(a, a + row, b);
            }
        }
        image.levels.push_back(std::move(mip));
        image.cutoutAlpha = isCutoutAlpha(alphaShapeOf(image));
        return image;
    } catch (const ReadError& e) {
        return Error(std::string("malformed TGA: ") + e.what());
    }
}

} // namespace th::image
