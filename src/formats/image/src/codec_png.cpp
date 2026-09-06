// The one implementation of the PNG writer. Compiled with warnings off:
// upstream code is kept exactly as released. Only the in-memory entry point is
// built, so the library opens no file of its own and paths stay ours.

#include <th/image/png.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

namespace th::image {

bool pngWriterAvailable()
{
    return true;
}

Result<Bytes> encodePng(u32 width, u32 height, ByteSpan rgba)
{
    const u64 needed = static_cast<u64>(width) * height * 4;
    if (width == 0 || height == 0) {
        return Error("a PNG takes a picture of at least one texel");
    }
    if (rgba.size() < needed) {
        return Error("truncated pixel data");
    }
    Bytes out;
    const auto sink = [](void* context, void* data, int size) {
        Bytes* buffer = static_cast<Bytes*>(context);
        const u8* first = static_cast<const u8*>(data);
        buffer->insert(buffer->end(), first, first + size);
    };
    const int stride = static_cast<int>(width) * 4;
    if (stbi_write_png_to_func(sink, &out, static_cast<int>(width), static_cast<int>(height), 4, rgba.data(), stride) ==
        0) {
        return Error("the PNG writer refused the picture");
    }
    return out;
}

} // namespace th::image
