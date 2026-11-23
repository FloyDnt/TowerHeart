#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

namespace th::image {

/// The `size` bytes a zlib stream (a two byte head, deflate blocks, an
/// Adler-32) inflates to. The decoder is the one of the PNG reader of this
/// module; a save slot of the game holds such a stream. The Adler-32 is read
/// where the deflate data ends, and bytes behind it are left alone (the list
/// of the slots of a profile keeps 16). Refused when the stream is broken,
/// inflates to another count or ends before its checksum.
[[nodiscard]] Result<Bytes> inflateZlib(ByteSpan stream, size_t size);

} // namespace th::image
