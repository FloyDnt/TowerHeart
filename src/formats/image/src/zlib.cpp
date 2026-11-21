#include "stb_codecs.hpp"

#include <th/image/zlib.hpp>

namespace th::image {

Result<Bytes> inflateZlib(ByteSpan stream, size_t size)
{
    return stb::inflate(stream, size);
}

} // namespace th::image
