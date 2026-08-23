#include <th/image/image.hpp>

#include <algorithm>

namespace th::image {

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
    case PixelFormat::Bc3: return Error("block compressed decoding is not implemented yet (see the plan: Phase 3)");
    case PixelFormat::Unknown: break;
    }
    return Error("unknown pixel format");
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
