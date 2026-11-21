#pragma once

// Save slots made in the tests: the meta table of a profile in the record
// (0,70,0,55), its values big endian, deflated as one stored block of a zlib
// stream behind the little endian length, as a slot file of the game is laid
// out (the inflater reads a stored block as it reads a compressed one).

#include <th/core/byte_writer.hpp>
#include <th/core/types.hpp>

#include <string>
#include <utility>
#include <vector>

namespace th::test {

inline void bigU32(Bytes& out, u32 value)
{
    out.push_back(static_cast<u8>(value >> 24));
    out.push_back(static_cast<u8>(value >> 16));
    out.push_back(static_cast<u8>(value >> 8));
    out.push_back(static_cast<u8>(value));
}

/// A count and the big endian i32 values, the shape of fields 22 and 23 of the
/// table: {22 count, 23 values}.
inline ListBuilder bigArray(const std::vector<i32>& values)
{
    Bytes count;
    bigU32(count, static_cast<u32>(values.size()));
    Bytes array;
    for (const i32 value : values) {
        bigU32(array, static_cast<u32>(value));
    }
    ListBuilder out;
    out.add(22, count);
    out.add(23, array);
    return out;
}

/// The inflated bytes of a slot: version 1, OSG, the record with the table.
inline Bytes slotRaw(const std::vector<std::pair<std::string, i32>>& meta)
{
    Bytes names;
    bigU32(names, static_cast<u32>(meta.size()));
    std::vector<i32> values;
    std::vector<i32> index;
    for (const auto& [name, value] : meta) {
        bigU32(names, static_cast<u32>(name.size()));
        names.insert(names.end(), name.begin(), name.end());
        values.push_back(value);
        index.push_back(static_cast<i32>(index.size()));
    }
    ListBuilder table;
    table.add(20, names);
    table.addList(22, bigArray(values));
    table.addList(23, bigArray(index));
    table.add(24, Bytes{0});
    ListBuilder game;
    game.addList(20, table);
    ListBuilder record;
    record.add(20, game.build());
    Bytes out;
    bigU32(out, 1);
    for (const char c : std::string_view{"OSG\0", 4}) {
        out.push_back(static_cast<u8>(c));
    }
    const Bytes list = record.build();
    out.insert(out.end(), {0, 70, 0, 55});
    out.insert(out.end(), list.begin(), list.end());
    return out;
}

/// `raw` as a zlib stream of one stored block, its Adler-32 behind it.
inline Bytes storedZlib(const Bytes& raw)
{
    Bytes out{0x78, 0x01, 0x01};
    const auto length = static_cast<u16>(raw.size());
    out.push_back(static_cast<u8>(length));
    out.push_back(static_cast<u8>(length >> 8));
    out.push_back(static_cast<u8>(~length));
    out.push_back(static_cast<u8>(static_cast<u16>(~length) >> 8));
    out.insert(out.end(), raw.begin(), raw.end());
    u32 a = 1;
    u32 b = 0;
    for (const u8 byte : raw) {
        a = (a + byte) % 65521u;
        b = (b + a) % 65521u;
    }
    bigU32(out, (b << 16) | a);
    return out;
}

/// A slot file: the length of the inflated bytes, little endian, and the stream.
inline Bytes slotFile(const std::vector<std::pair<std::string, i32>>& meta)
{
    const Bytes raw = slotRaw(meta);
    Bytes out;
    const auto length = static_cast<u32>(raw.size());
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<u8>(length >> shift));
    }
    const Bytes stream = storedZlib(raw);
    out.insert(out.end(), stream.begin(), stream.end());
    return out;
}

} // namespace th::test
