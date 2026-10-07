#include <th/container/lzx.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <array>
#include <vector>

namespace th::container {
namespace {

constexpr u32 kMinMatch = 2;
constexpr u32 kPrimaryLengths = 7;
constexpr size_t kLengthSymbols = 249;
constexpr size_t kPretreeSymbols = 20;
constexpr size_t kAlignedSymbols = 8;
constexpr u32 kMaxCodeLength = 16;

/// Bits of the stream: 16 bit little endian words, each read from its top bit.
/// Past the end the stream reads as zero words, and `overrun` tells.
class BitReader
{
public:
    explicit BitReader(ByteSpan data) : m_data(data) {}

    u32 read(u32 count)
    {
        u32 value = 0;
        while (count > 0) {
            if (m_left == 0) {
                fill();
            }
            const u32 take = count < m_left ? count : m_left;
            const u32 shift = m_left - take;
            value = (value << take) | ((m_word >> shift) & ((1u << take) - 1));
            m_left -= take;
            count -= take;
        }
        return value;
    }

    /// Skips one to sixteen bits up to the next word: an uncompressed block
    /// starts there, and a header that ends on a word boundary is still
    /// followed by one word of padding.
    void align()
    {
        if (m_left == 0) {
            m_pos += 2;
        }
        m_left = 0;
    }

    [[nodiscard]] size_t bytePosition() const { return m_pos; }
    void seekBytes(size_t pos)
    {
        m_pos = pos;
        m_left = 0;
    }
    [[nodiscard]] bool overrun() const { return m_pos > m_data.size(); }

private:
    void fill()
    {
        m_word = 0;
        if (m_pos + 1 < m_data.size()) {
            m_word = static_cast<u32>(m_data[m_pos]) | (static_cast<u32>(m_data[m_pos + 1]) << 8);
        }
        m_pos += 2;
        m_left = 16;
    }

    ByteSpan m_data;
    size_t m_pos = 0;
    u32 m_word = 0;
    u32 m_left = 0;
};

/// A canonical prefix code built from code lengths: shorter codes first, and
/// within one length the lower symbol first.
class Huffman
{
public:
    bool build(const std::vector<u8>& lengths)
    {
        m_count.fill(0);
        m_symbols.clear();
        for (const u8 length : lengths) {
            if (length > kMaxCodeLength) {
                return false;
            }
            ++m_count[length];
        }
        m_count[0] = 0;
        u32 code = 0;
        size_t index = 0;
        for (u32 length = 1; length <= kMaxCodeLength; ++length) {
            m_first[length] = code;
            m_offset[length] = index;
            code = (code + m_count[length]) << 1;
            index += m_count[length];
        }
        m_symbols.resize(index);
        std::array<size_t, kMaxCodeLength + 1> next = m_offset;
        for (size_t symbol = 0; symbol < lengths.size(); ++symbol) {
            if (lengths[symbol] != 0) {
                m_symbols[next[lengths[symbol]]++] = static_cast<u16>(symbol);
            }
        }
        return true;
    }

    /// The next symbol, or -1 when the bits match no code of the table.
    int decode(BitReader& bits) const
    {
        u32 code = 0;
        for (u32 length = 1; length <= kMaxCodeLength; ++length) {
            code = (code << 1) | bits.read(1);
            if (code - m_first[length] < m_count[length]) {
                return m_symbols[m_offset[length] + (code - m_first[length])];
            }
        }
        return -1;
    }

private:
    std::array<u32, kMaxCodeLength + 1> m_count{};
    std::array<u32, kMaxCodeLength + 1> m_first{};
    std::array<size_t, kMaxCodeLength + 1> m_offset{};
    std::vector<u16> m_symbols;
};

/// Reads the lengths [first, last) of a tree through a pretree of twenty
/// symbols. Every length is sent as a step down from the length the same
/// symbol had in the previous block, modulo 17; 17 and 18 are runs of zeros,
/// 19 a short run of one length.
bool readLengths(BitReader& bits, std::vector<u8>& lengths, size_t first, size_t last)
{
    std::vector<u8> pre(kPretreeSymbols);
    for (u8& length : pre) {
        length = static_cast<u8>(bits.read(4));
    }
    Huffman pretree;
    if (!pretree.build(pre)) {
        return false;
    }
    size_t at = first;
    while (at < last) {
        const int symbol = pretree.decode(bits);
        if (symbol < 0) {
            return false;
        }
        if (symbol == 17 || symbol == 18) {
            const u32 run = symbol == 17 ? bits.read(4) + 4 : bits.read(5) + 20;
            for (u32 i = 0; i < run && at < last; ++i) {
                lengths[at++] = 0;
            }
        } else if (symbol == 19) {
            const u32 run = bits.read(1) + 4;
            const int step = pretree.decode(bits);
            if (step < 0 || step > 16) {
                return false;
            }
            const u8 length = static_cast<u8>((lengths[at] + 17 - step) % 17);
            for (u32 i = 0; i < run && at < last; ++i) {
                lengths[at++] = length;
            }
        } else {
            lengths[at] = static_cast<u8>((lengths[at] + 17 - symbol) % 17);
            ++at;
        }
    }
    return true;
}

u32 positionSlots(u32 windowBits)
{
    switch (windowBits) {
    case 15: return 30;
    case 16: return 32;
    case 17: return 34;
    case 18: return 36;
    case 19: return 38;
    case 20: return 42;
    case 21: return 50;
    default: return 0;
    }
}

/// One frame of the call translation, its E8 bytes in [at, end).
void untranslateFrame(Bytes& out, size_t at, size_t end, u32 translationSize)
{
    while (at < end) {
        if (out[at] != 0xE8) {
            ++at;
            continue;
        }
        const i32 absolute =
            static_cast<i32>(static_cast<u32>(out[at + 1]) | (static_cast<u32>(out[at + 2]) << 8) |
                             (static_cast<u32>(out[at + 3]) << 16) | (static_cast<u32>(out[at + 4]) << 24));
        const i64 position = static_cast<i64>(at);
        if (absolute >= -position && absolute < static_cast<i64>(translationSize)) {
            const i64 relative = absolute >= 0 ? absolute - position : absolute + static_cast<i64>(translationSize);
            const u32 value = static_cast<u32>(static_cast<i32>(relative));
            out[at + 1] = static_cast<u8>(value);
            out[at + 2] = static_cast<u8>(value >> 8);
            out[at + 3] = static_cast<u8>(value >> 16);
            out[at + 4] = static_cast<u8>(value >> 24);
        }
        at += 5;
    }
}

/// Undoes the call translation: every E8 byte followed by an absolute 32 bit
/// target inside the translation size gets its relative displacement back.
/// The encoder walks frames of 32 KB and leaves the last ten bytes of each.
void untranslate(Bytes& out, u32 translationSize)
{
    constexpr size_t kFrame = 32768;
    for (size_t frame = 0; frame < out.size(); frame += kFrame) {
        const size_t frameEnd = std::min(out.size(), frame + kFrame);
        if (frameEnd - frame > 10) {
            untranslateFrame(out, frame, frameEnd - 10, translationSize);
        }
    }
}

} // namespace

Result<Bytes> lzxDecode(ByteSpan stream, size_t outSize, u32 windowBits)
{
    const u32 slots = positionSlots(windowBits);
    if (slots == 0) {
        return Error(str::format("LZX window of 2^{} bytes is not one the format knows", windowBits));
    }
    // offsets of the position slots: two slots per extra bit from slot 4 on,
    // capped at 17 extra bits
    std::vector<u32> extra(slots);
    std::vector<u32> base(slots);
    u32 next = 0;
    for (u32 slot = 0; slot < slots; ++slot) {
        extra[slot] = slot < 4 ? 0 : std::min<u32>((slot - 2) / 2, 17);
        base[slot] = next;
        next += 1u << extra[slot];
    }

    BitReader bits(stream);
    const bool translated = bits.read(1) != 0;
    const u32 translationSize = translated ? bits.read(32) : 0;

    std::vector<u8> mainLengths(256 + 8 * static_cast<size_t>(slots), 0);
    std::vector<u8> lengthLengths(kLengthSymbols, 0);
    std::array<u32, 3> repeat{1, 1, 1};
    // outSize comes from a header the stream does not vouch for: reserve no
    // more than eight bytes per stream byte, past that the output grows as
    // it is decoded
    Bytes out;
    out.reserve(std::min(outSize, stream.size() * 8));

    while (out.size() < outSize) {
        const u32 type = bits.read(3);
        const u32 blockSize = bits.read(24);
        if (bits.overrun()) {
            return Error("LZX stream ends inside a block header");
        }
        const size_t blockEnd = std::min<size_t>(out.size() + blockSize, outSize);
        if (type == 3) {
            // uncompressed: the three repeated offsets, then the bytes, padded
            // to an even count
            bits.align();
            size_t at = bits.bytePosition();
            if (at + 12 > stream.size()) {
                return Error("LZX uncompressed block runs past the stream");
            }
            for (u32& offset : repeat) {
                offset = static_cast<u32>(stream[at]) | (static_cast<u32>(stream[at + 1]) << 8) |
                         (static_cast<u32>(stream[at + 2]) << 16) | (static_cast<u32>(stream[at + 3]) << 24);
                at += 4;
            }
            const size_t count = blockEnd - out.size();
            if (at + count > stream.size()) {
                return Error("LZX uncompressed block runs past the stream");
            }
            out.insert(out.end(), stream.begin() + static_cast<std::ptrdiff_t>(at),
                       stream.begin() + static_cast<std::ptrdiff_t>(at + count));
            bits.seekBytes(at + blockSize + (blockSize & 1));
            continue;
        }
        if (type != 1 && type != 2) {
            return Error(str::format("LZX block of type {} at output byte {}", type, out.size()));
        }
        Huffman aligned;
        if (type == 2) {
            std::vector<u8> alignedLengths(kAlignedSymbols);
            for (u8& length : alignedLengths) {
                length = static_cast<u8>(bits.read(3));
            }
            aligned.build(alignedLengths);
        }
        if (!readLengths(bits, mainLengths, 0, 256) || !readLengths(bits, mainLengths, 256, mainLengths.size()) ||
            !readLengths(bits, lengthLengths, 0, kLengthSymbols)) {
            return Error("LZX tree lengths do not decode");
        }
        Huffman mainTree;
        Huffman lengthTree;
        if (!mainTree.build(mainLengths) || !lengthTree.build(lengthLengths)) {
            return Error("LZX tree lengths do not make a code");
        }
        while (out.size() < blockEnd) {
            const int symbol = mainTree.decode(bits);
            if (symbol < 0 || bits.overrun()) {
                return Error(str::format("LZX main code does not decode at output byte {}", out.size()));
            }
            if (symbol < 256) {
                out.push_back(static_cast<u8>(symbol));
                continue;
            }
            const u32 element = static_cast<u32>(symbol) - 256;
            u32 length = element & 7;
            if (length == kPrimaryLengths) {
                const int footer = lengthTree.decode(bits);
                if (footer < 0) {
                    return Error("LZX length code does not decode");
                }
                length += static_cast<u32>(footer);
            }
            length += kMinMatch;
            const u32 slot = element >> 3;
            u32 offset = 0;
            if (slot < 3) {
                offset = repeat[slot];
                repeat[slot] = repeat[0];
                repeat[0] = offset;
            } else {
                const u32 bitsExtra = extra[slot];
                if (type == 2 && bitsExtra >= 3) {
                    const u32 high = bits.read(bitsExtra - 3) << 3;
                    const int low = aligned.decode(bits);
                    if (low < 0) {
                        return Error("LZX aligned offset code does not decode");
                    }
                    offset = base[slot] - 2 + high + static_cast<u32>(low);
                } else {
                    offset = base[slot] - 2 + bits.read(bitsExtra);
                }
                repeat[2] = repeat[1];
                repeat[1] = repeat[0];
                repeat[0] = offset;
            }
            if (offset == 0 || offset > out.size()) {
                return Error(str::format("LZX match reaches {} bytes back from output byte {}", offset, out.size()));
            }
            for (u32 i = 0; i < length && out.size() < outSize; ++i) {
                out.push_back(out[out.size() - offset]);
            }
        }
    }
    if (translated) {
        untranslate(out, translationSize);
    }
    return out;
}

} // namespace th::container
