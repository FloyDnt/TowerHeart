// Stands in for codec_png.cpp when the PNG writer header is not installed:
// everything else still builds, and writing a PNG says why it cannot.

#include <th/image/png.hpp>

namespace th::image {

bool pngWriterAvailable()
{
    return false;
}

Result<Bytes> encodePng(u32 width, u32 height, ByteSpan rgba)
{
    (void)width;
    (void)height;
    (void)rgba;
    return Error("this build carries no PNG writer");
}

} // namespace th::image
