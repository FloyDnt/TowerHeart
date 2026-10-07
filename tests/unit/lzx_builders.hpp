#pragma once

// LZX streams written bit by bit and the console pack around them: an
// uncompressed block, a verbatim block with its three trees sent through
// pretrees, and the compressor header, block framing and tail of a packed pack.

#include <th/core/types.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <vector>

namespace th::test::lzx {

/// Bits into 16 bit little endian words, each filled from its top bit: the
/// order the decoder reads them in.
class BitWriter
{
public:
    void put(u32 value, u32 count)
    {
        for (u32 i = count; i-- > 0;) {
            m_word = (m_word << 1) | ((value >> i) & 1u);
            if (++m_bits == 16) {
                flush();
            }
        }
    }

    /// Zero bits up to the end of the current word.
    void pad()
    {
        while (m_bits != 0) {
            put(0, 1);
        }
    }

    void raw(const Bytes& bytes) { m_out.insert(m_out.end(), bytes.begin(), bytes.end()); }

    [[nodiscard]] Bytes finish()
    {
        pad();
        return m_out;
    }

private:
    void flush()
    {
        m_out.push_back(static_cast<u8>(m_word & 0xFF));
        m_out.push_back(static_cast<u8>(m_word >> 8));
        m_word = 0;
        m_bits = 0;
    }

    Bytes m_out;
    u32 m_word = 0;
    u32 m_bits = 0;
};

inline Bytes le32(u32 value)
{
    return {static_cast<u8>(value), static_cast<u8>(value >> 8), static_cast<u8>(value >> 16),
            static_cast<u8>(value >> 24)};
}

inline void be32(Bytes& out, u32 value)
{
    out.push_back(static_cast<u8>(value >> 24));
    out.push_back(static_cast<u8>(value >> 16));
    out.push_back(static_cast<u8>(value >> 8));
    out.push_back(static_cast<u8>(value));
}

inline void be16(Bytes& out, u16 value)
{
    out.push_back(static_cast<u8>(value >> 8));
    out.push_back(static_cast<u8>(value));
}

/// One uncompressed block: the header ends four bits into a word, so four
/// bits of padding come before the three repeated offsets and the bytes.
inline Bytes uncompressedStream(const Bytes& data, bool translate, u32 translationSize)
{
    BitWriter bits;
    bits.put(translate ? 1u : 0u, 1);
    if (translate) {
        bits.put(translationSize, 32);
    }
    bits.put(3, 3);
    bits.put(static_cast<u32>(data.size()), 24);
    bits.pad();
    for (u32 i = 0; i < 3; ++i) {
        bits.raw(le32(1));
    }
    Bytes body = data;
    if (body.size() % 2 != 0) {
        body.push_back(0);
    }
    bits.raw(body);
    return bits.finish();
}

/// A pretree in which symbols 13, 17 and 18 have two bit codes 00, 01 and 10:
/// enough to send lengths of 4 and runs of zeros.
inline void sendPretree(BitWriter& bits)
{
    for (u32 symbol = 0; symbol < 20; ++symbol) {
        bits.put(symbol == 13 || symbol == 17 || symbol == 18 ? 2u : 0u, 4);
    }
}

inline void zeros(BitWriter& bits, u32 count)
{
    while (count >= 20) {
        const u32 run = std::min<u32>(count, 51);
        bits.put(2, 2); // symbol 18: 20 to 51 zeros
        bits.put(run - 20, 5);
        count -= run;
    }
    if (count >= 4) {
        bits.put(1, 2); // symbol 17: 4 to 19 zeros
        bits.put(count - 4, 4);
        count = 0;
    }
    REQUIRE(count == 0);
}

inline void fours(BitWriter& bits, u32 count)
{
    for (u32 i = 0; i < count; ++i) {
        bits.put(0, 2); // symbol 13: a length of 4 down from 0, modulo 17
    }
}

/// A verbatim block of five bytes, "ABBBC", in a window of 2^17: the main
/// tree gives the literals A to H and the match element 280 (slot 3, the
/// offset 1, the shortest length 2) four bits each, everything else unused.
inline Bytes verbatimStream()
{
    BitWriter bits;
    bits.put(0, 1);  // no call translation
    bits.put(1, 3);  // verbatim block
    bits.put(5, 24); // of five bytes
    sendPretree(bits);
    zeros(bits, 65);
    fours(bits, 8);
    zeros(bits, 256 - 73);
    sendPretree(bits);
    zeros(bits, 24);
    fours(bits, 1);
    zeros(bits, 528 - 281);
    sendPretree(bits);
    zeros(bits, 249);
    // the codes in the order of their symbols: A 0000 ... H 0111, 280 1000
    bits.put(0b0000, 4); // A
    bits.put(0b0001, 4); // B
    bits.put(0b1000, 4); // the match: B once more, twice
    bits.put(0b0010, 4); // C
    return bits.finish();
}

/// A pack through the console compressor: the u32 LE size of `pack`, the
/// native header in big endian (magic, version 0x0100, a window of 2^17, a
/// partition of 2^19, the sizes), then blocks {u32 frame + 2, u16 frame, LZX
/// stream} of `blockSize` bytes each as uncompressed LZX, then the 16 byte
/// tail in clear.
inline Bytes packedPack(const Bytes& pack, u32 blockSize, const Bytes& tail = Bytes(16, 0))
{
    std::vector<Bytes> frames;
    u32 largest = 0;
    u64 packed = 0;
    for (size_t at = 0; at < pack.size(); at += blockSize) {
        const size_t end = std::min<size_t>(pack.size(), at + blockSize);
        frames.push_back(uncompressedStream(
            Bytes(pack.begin() + static_cast<std::ptrdiff_t>(at), pack.begin() + static_cast<std::ptrdiff_t>(end)),
            false, 0));
        largest = std::max<u32>(largest, static_cast<u32>(frames.back().size() + 6));
        packed += frames.back().size() + 2;
    }
    const u32 size = static_cast<u32>(pack.size());
    Bytes out = le32(size);
    be32(out, 0x0FF512EE);
    be16(out, 0x0100);
    be16(out, 0);
    be32(out, 0);
    be32(out, 0);
    be32(out, 0x20000);
    be32(out, 0x80000);
    be32(out, 0);
    be32(out, size);
    be32(out, static_cast<u32>(packed >> 32));
    be32(out, static_cast<u32>(packed));
    be32(out, blockSize);
    be32(out, largest);
    for (const Bytes& frame : frames) {
        be32(out, static_cast<u32>(frame.size() + 2));
        be16(out, static_cast<u16>(frame.size()));
        out.insert(out.end(), frame.begin(), frame.end());
    }
    out.insert(out.end(), tail.begin(), tail.end());
    return out;
}

} // namespace th::test::lzx
