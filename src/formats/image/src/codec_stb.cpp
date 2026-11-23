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
#include <string>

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

Result<Bytes> inflate(ByteSpan stream, size_t size)
{
    constexpr size_t kLargest = static_cast<size_t>(std::numeric_limits<int>::max());
    if (stream.size() > kLargest || size > kLargest - 1) {
        return Error("the stream is larger than the decoder takes");
    }
    // deflate gives at most 1032 bytes for a byte of its stream, and a zlib
    // stream ends in the Adler-32 of what it holds
    constexpr size_t kMostPerByte = 1032;
    if (stream.size() < 6 || size > stream.size() * kMostPerByte) {
        return Error("the stream cannot hold " + std::to_string(size) + " bytes");
    }
    // one byte more than asked for, so a stream that holds more is told apart;
    // the decoder is driven by its own state, which knows where the deflate
    // data ended
    Bytes out(size + 1);
    stbi__zbuf z{};
    z.zbuffer = const_cast<stbi_uc*>(stream.data());
    z.zbuffer_end = z.zbuffer + stream.size();
    if (stbi__do_zlib(&z, reinterpret_cast<char*>(out.data()), static_cast<int>(out.size()), 0, 1) == 0) {
        const char* reason = stbi_failure_reason();
        return Error(std::string("the zlib stream is broken: ") + (reason != nullptr ? reason : "unknown reason"));
    }
    const auto got = static_cast<size_t>(z.zout - z.zout_start);
    if (got != size) {
        return Error("the zlib stream holds " + std::to_string(got) + " bytes, not " + std::to_string(size));
    }
    out.resize(size);
    // the bytes the decoder took ahead of the last bit it used are whole bytes
    // of its bit buffer; past the end it lends itself zero bits, so the data ran
    // to the last byte and no checksum follows
    const size_t end = static_cast<size_t>(z.zbuffer - stream.data()) - static_cast<size_t>(z.num_bits / 8);
    if (z.hit_zeof_once != 0 || stream.size() - end < 4) {
        return Error("the zlib stream ends before its Adler-32");
    }
    // the decoder leaves the checksum alone, so it is read here
    u32 a = 1;
    u32 b = 0;
    for (const u8 byte : out) {
        a = (a + byte) % 65521u;
        b = (b + a) % 65521u;
    }
    const u8* tail = stream.data() + end;
    const u32 stored = (u32{tail[0]} << 24) | (u32{tail[1]} << 16) | (u32{tail[2]} << 8) | u32{tail[3]};
    if (stored != ((b << 16) | a)) {
        return Error("the Adler-32 of the zlib stream does not match what it holds");
    }
    return out;
}

} // namespace th::image::stb
