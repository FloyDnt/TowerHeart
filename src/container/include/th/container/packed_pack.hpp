#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

namespace th::container {

/// A resource pack of the console build written through its compressor. Seven
/// loose files in the root of the installation have this shape (lightset1..6.dta
/// and diffuse1.clr): u32 LE size of the pack without its tail, the native
/// header of the compressor in big endian, blocks {u32 size, u16 frame size, LZX
/// stream}, each unpacking to one block of `blockSize` bytes, and the 16 byte
/// tail of the pack in clear. Inside, the header and the framing of the lists
/// are little endian like a PC pack, the values in the lists big endian, and
/// top item 5555 holds one byte 1.
struct PackedPackHeader
{
    u32 unpackedSize = 0;  // the pack without its 16 byte tail
    u16 version = 0;       // 0x0100
    u32 windowSize = 0;    // 0x20000
    u32 partitionSize = 0; // 0x80000
    u64 packedSize = 0;    // the blocks without their four byte headers
    u32 blockSize = 0;     // bytes one block unpacks to, the last one fewer
    u32 largestBlock = 0;  // the largest block with its frame header

    static constexpr u32 kMagic = 0x0FF512EE;
    static constexpr u64 kSize = 0x34; // the size word and the native header
};

/// Top item of a console pack, absent from every PC pack.
inline constexpr u32 kConsoleMarkerItem = 5555;

/// True when the first bytes carry the size word and the magic of the console
/// compressor right after it.
[[nodiscard]] bool isPackedPack(ByteSpan head);

[[nodiscard]] Result<PackedPackHeader> readPackedPackHeader(ByteSpan file);

/// The pack inside: every block unpacked in turn, then the tail appended, so
/// the bytes are laid out as a pack file is: header, top list, tail.
[[nodiscard]] Result<Bytes> unpackPack(ByteSpan file);

} // namespace th::container
