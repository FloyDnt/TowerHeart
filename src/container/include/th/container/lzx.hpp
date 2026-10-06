#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

namespace th::container {

/// Decodes one LZX stream into exactly `outSize` bytes. The stream is a run of
/// 16 bit little endian words read from the top bit down: one bit that turns
/// the call translation on and its 32 bit size, then verbatim, aligned offset
/// and uncompressed blocks until `outSize` bytes are out. `windowBits` (15 to
/// 21) fixes the number of position slots; matches reach back into the output
/// of this stream only.
[[nodiscard]] Result<Bytes> lzxDecode(ByteSpan stream, size_t outSize, u32 windowBits);

} // namespace th::container
