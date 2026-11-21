#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

namespace th::image {

/// The `size` bytes a zlib stream (a two byte head, deflate blocks, an
/// Adler-32) inflates to. The decoder is the one of the PNG reader of this
/// module; a save slot of the game holds such a stream. Refused when the
/// stream is broken or inflates to another count.
[[nodiscard]] Result<Bytes> inflateZlib(ByteSpan stream, size_t size);

} // namespace th::image
