#include <th/container/lzx.hpp>
#include <th/container/packed_pack.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <bit>

namespace th::container {
namespace {

constexpr u64 kTailSize = 16;

u32 bigEndian32(ByteSpan bytes, u64 at)
{
    return (static_cast<u32>(bytes[at]) << 24) | (static_cast<u32>(bytes[at + 1]) << 16) |
           (static_cast<u32>(bytes[at + 2]) << 8) | static_cast<u32>(bytes[at + 3]);
}

u16 bigEndian16(ByteSpan bytes, u64 at)
{
    return static_cast<u16>((static_cast<u32>(bytes[at]) << 8) | static_cast<u32>(bytes[at + 1]));
}

u64 bigEndian64(ByteSpan bytes, u64 at)
{
    return (static_cast<u64>(bigEndian32(bytes, at)) << 32) | bigEndian32(bytes, at + 4);
}

} // namespace

bool isPackedPack(ByteSpan head)
{
    return head.size() >= 8 && bigEndian32(head, 4) == PackedPackHeader::kMagic;
}

Result<PackedPackHeader> readPackedPackHeader(ByteSpan file)
{
    if (file.size() < PackedPackHeader::kSize + kTailSize || !isPackedPack(file)) {
        return Error("not a packed pack: no compressor header after the size word");
    }
    PackedPackHeader header;
    header.unpackedSize = static_cast<u32>(file[0]) | (static_cast<u32>(file[1]) << 8) |
                          (static_cast<u32>(file[2]) << 16) | (static_cast<u32>(file[3]) << 24);
    header.version = bigEndian16(file, 8);
    // 10: two reserved bytes, 12 and 16: two flag words, all zero in the game
    header.windowSize = bigEndian32(file, 20);
    header.partitionSize = bigEndian32(file, 24);
    const u64 unpacked = bigEndian64(file, 28);
    header.packedSize = bigEndian64(file, 36);
    header.blockSize = bigEndian32(file, 44);
    header.largestBlock = bigEndian32(file, 48);
    if (unpacked != header.unpackedSize) {
        return Error(str::format("packed pack: the size word says {} bytes, the compressor header {}",
                                 header.unpackedSize, unpacked));
    }
    if (header.blockSize == 0 || !std::has_single_bit(header.windowSize)) {
        return Error("packed pack: no block size or a window that is not a power of two");
    }
    return header;
}

Result<Bytes> unpackPack(ByteSpan file)
{
    Result<PackedPackHeader> header = readPackedPackHeader(file);
    if (!header) {
        return header.error();
    }
    const u32 windowBits = static_cast<u32>(std::countr_zero(header->windowSize));
    // the size word is not checked against the blocks until they are
    // unpacked: reserve no more than eight bytes per byte of the file
    Bytes out;
    out.reserve(std::min<u64>(header->unpackedSize, file.size() * 8) + kTailSize);
    u64 at = PackedPackHeader::kSize;
    while (out.size() < header->unpackedSize) {
        if (at + 6 > file.size()) {
            return Error(str::format("packed pack: block header past the end of the file at byte {}", at));
        }
        const u32 blockBytes = bigEndian32(file, at);
        const u16 frameBytes = bigEndian16(file, at + 4);
        if (blockBytes != static_cast<u32>(frameBytes) + 2 || at + 4 + blockBytes > file.size()) {
            return Error(str::format("packed pack: block at byte {} of {} bytes holds a frame of {}", at, blockBytes,
                                     frameBytes));
        }
        const size_t want = std::min<size_t>(header->blockSize, header->unpackedSize - out.size());
        Result<Bytes> block = lzxDecode(file.subspan(at + 6, frameBytes), want, windowBits);
        if (!block) {
            return Error(str::format("packed pack: block at byte {}: {}", at, block.error().message));
        }
        out.insert(out.end(), block->begin(), block->end());
        at += 4 + blockBytes;
    }
    if (file.size() - at != kTailSize) {
        return Error(
            str::format("packed pack: {} bytes after the last block, a pack tail is {}", file.size() - at, kTailSize));
    }
    out.insert(out.end(), file.begin() + static_cast<std::ptrdiff_t>(at), file.end());
    return out;
}

} // namespace th::container
