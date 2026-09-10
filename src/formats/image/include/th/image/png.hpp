#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

namespace th::image {

/// Does this build carry the PNG writer? It is a single header library, and a
/// build configured without it still runs: encodePng() then says so instead of
/// writing a file nobody could open.
[[nodiscard]] bool pngWriterAvailable();

/// One RGBA8 level as a PNG file in memory. Alpha is written as the picture
/// carries it: whether a channel is a coverage mask or a gloss map is a
/// question for whoever paints it, not for the writer.
[[nodiscard]] Result<Bytes> encodePng(u32 width, u32 height, ByteSpan rgba);

} // namespace th::image
