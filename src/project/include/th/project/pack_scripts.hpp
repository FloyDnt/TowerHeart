#pragma once

#include <th/container/pack.hpp>
#include <th/core/types.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::project {

/// Lua byte code inside a resource pack sits in a field of a record, and the
/// record walk of the catalog reaches the main asset list and the namespace
/// branches only. One pack keeps records outside both: the campaign item of
/// the system pack holds the buyable rooms and banners of the tower, the
/// debug commands and a copy of the quest file, and each of those records
/// carries byte code in a block of its own. This is how such a record is
/// found, addressed and read.
///
/// A record is addressed by the field path that leads to it from the top
/// list of the pack ("70/92/1/0"), which is the path the structure view and
/// the research bench print for the same bytes.
struct PackScriptRecord
{
    std::string path;
    std::array<u8, 4> flag{};
    std::string name;  // field 2, or field 21 where the class carries none
    Span span;         // the record inside the pack
    size_t chunks = 0; // Lua chunks the record holds
};

/// One chunk a record keeps: the field path it sits under inside the record,
/// its bytes and the source the editor stored in the same block. The block is
/// {21 source lines, 22 size, 23 byte code} - the shape a map record uses for
/// its scripts too - and a record may hold several: an entity template keeps
/// two of them under one field ("115/13" and "115/14").
struct RecordChunk
{
    std::string path;
    Span span; // offsets count from the start of the record
    std::string stored;
    Span storedSpan; // the source field the text was read from; empty when the block keeps none
};

/// The chunks of one record, in the order they lie in it. `record` is the
/// bytes of the record, flag first.
[[nodiscard]] std::vector<RecordChunk> recordChunks(ByteSpan record);

/// Every record of the pack that carries byte code and lies outside the
/// lists the catalog walks. Empty for every pack but the system one.
[[nodiscard]] std::vector<PackScriptRecord> packScriptRecords(const container::Pack& pack);

/// The prefix of a chunk key that names byte code rather than a record of
/// the main asset list.
inline constexpr std::string_view kScriptChunkPrefix = "script:";

/// "script:70/92/1/0" from the field path.
[[nodiscard]] std::string scriptChunkKey(std::string_view path);

/// The field path a script chunk key carries, empty when the key is none.
[[nodiscard]] std::string_view scriptChunkPath(std::string_view chunk);

/// The record one field path names, read straight from the pack without
/// walking the rest of it. Empty when the path leads to no record.
[[nodiscard]] std::optional<PackScriptRecord> packScriptRecordAt(const container::Pack& pack, std::string_view path);

/// The record a selector names: its field path, or the name it carries. This
/// is what a command line and the `--open` key of the application take.
[[nodiscard]] std::optional<PackScriptRecord> findPackScriptRecord(const container::Pack& pack,
                                                                   std::string_view selector);

/// The bytes a field path names inside a pack; an empty span when the path
/// leads nowhere.
[[nodiscard]] Span packSpanAt(const container::Pack& pack, std::string_view path);

} // namespace th::project
