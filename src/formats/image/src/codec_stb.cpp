// The one implementation of the stb reader, block encoder and resizer this
// module uses. Compiled with warnings off: upstream code is kept exactly as
// released. Every function of theirs is static here, so the picture reader the
// tests link on their own does not meet a second definition, and only the
// in-memory entry points are built: the library opens no file.

#include "stb_codecs.hpp"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#include <stb_image.h>

#define STB_DXT_STATIC
#define STB_DXT_IMPLEMENTATION
#include <stb_dxt.h>

#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>

#include <cstring>
#include <limits>

namespace th::image::stb {

Result<Rgba8Picture> readPng(ByteSpan data)
{
    if (data.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return Error("the PNG is larger than the reader takes");
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(data.data(), static_cast<int>(data.size()), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        const char* reason = stbi_failure_reason();
        return Error(std::string("the PNG does not read: ") + (reason != nullptr ? reason : "unknown reason"));
    }
    Rgba8Picture out;
    out.width = static_cast<u32>(width);
    out.height = static_cast<u32>(height);
    out.pixels.assign(pixels, pixels + static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    stbi_image_free(pixels);
    return out;
}

void colourBlock(u8* out, const u8* rgba16)
{
    unsigned char block[64];
    std::memcpy(block, rgba16, sizeof block);
    stb_compress_dxt_block(out, block, 0, STB_DXT_HIGHQUAL);
}

void dxt5Block(u8* out, const u8* rgba16)
{
    unsigned char block[64];
    std::memcpy(block, rgba16, sizeof block);
    stb_compress_dxt_block(out, block, 1, STB_DXT_HIGHQUAL);
}

bool resize(const Rgba8Picture& in, Rgba8Picture& out)
{
    return stbir_resize_uint8_linear(in.pixels.data(), static_cast<int>(in.width), static_cast<int>(in.height), 0,
                                     out.pixels.data(), static_cast<int>(out.width), static_cast<int>(out.height), 0,
                                     STBIR_4CHANNEL) != nullptr;
}

} // namespace th::image::stb
