#pragma once

#include <th/core/byte_reader.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace th::container {

/// One entry of a list: a numeric field id and the absolute byte range of
/// the field's data. The range ends where the next entry (by offset) starts,
/// or at the end of the enclosing span.
struct Entry
{
    u32 id = 0;
    Span data;

    [[nodiscard]] u64 offset() const { return data.offset; }
    [[nodiscard]] u64 size() const { return data.size(); }
};

/// The universal container structure of the game files.
///
/// A list starts with a type byte `t`:
///   * t < 128   : `t` entries of (u8 id, u8 offset)
///   * t >= 128  : i32 count, then `t - 128` entries of (u8 id, u8 offset),
///                 then `count` entries of (i32 id, i32 offset)
/// Offsets are relative to the first byte after the list header. Entries are
/// stored in ascending offset order, so each entry's data runs until the next
/// entry begins.
struct List
{
    u8 type = 0;
    u64 headerOffset = 0; // where the type byte sits
    u64 dataBase = 0;     // first byte after the header (offsets are relative to it)
    Span bounds;          // span the list was parsed within
    std::vector<Entry> entries;

    [[nodiscard]] const Entry* find(u32 id) const;
    [[nodiscard]] std::vector<const Entry*> findAll(u32 id) const;
    [[nodiscard]] bool has(u32 id) const { return find(id) != nullptr; }
    [[nodiscard]] size_t size() const { return entries.size(); }
    [[nodiscard]] bool empty() const { return entries.empty(); }
};

/// Four class bytes followed by a list. Almost every "object" in the files
/// (mesh, material, map entity, template) is a record.
struct Record
{
    std::array<u8, 4> flag{};
    List list;

    [[nodiscard]] u32 flagValue() const
    {
        return static_cast<u32>(flag[0]) | (static_cast<u32>(flag[1]) << 8) | (static_cast<u32>(flag[2]) << 16) |
               (static_cast<u32>(flag[3]) << 24);
    }
    [[nodiscard]] std::string flagText() const; // "(53,0,65,0)"
};

/// Parses the list that starts at `span.offset`. Fails (returns nullopt) when
/// the bytes cannot be a list: offsets out of bounds, unordered or negative.
[[nodiscard]] std::optional<List> parseList(ByteSpan file, Span span);

/// Parses a record (4 flag bytes + list) at `span.offset`.
[[nodiscard]] std::optional<Record> parseRecord(ByteSpan file, Span span);

/// Entry data helpers (bounds checked, throw ReadError on malformed data).
[[nodiscard]] ByteReader readerFor(ByteSpan file, const Entry& entry);
[[nodiscard]] std::string readLengthString(ByteSpan file, const Entry& entry);
[[nodiscard]] i32 readI32(ByteSpan file, const Entry& entry);
[[nodiscard]] u32 readU32(ByteSpan file, const Entry& entry);
[[nodiscard]] f32 readF32(ByteSpan file, const Entry& entry);
[[nodiscard]] std::vector<f32> readF32Array(ByteSpan file, const Entry& entry);

/// Sub-list / sub-record stored inside an entry.
[[nodiscard]] std::optional<List> parseList(ByteSpan file, const Entry& entry);
[[nodiscard]] std::optional<Record> parseRecord(ByteSpan file, const Entry& entry);

} // namespace th::container
