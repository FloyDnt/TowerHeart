#pragma once

#include <th/container/list.hpp>
#include <th/container/writer.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <functional>
#include <span>
#include <vector>

namespace th::map {

/// Bytes in front of the header list of a map: "OMP\0", i32 36, i32 0, an
/// i32 that differs per map (20 to 91), u16 3, u16 70, sixteen zero bytes
/// and seven bytes that are 01 00 00 11 00 46 00 on 36 maps and
/// 01 00 00 6A 00 00 04 on PlayerMap. Nothing reads them; a writer copies them.
inline constexpr u64 kMapHeadSize = 0x2B;

/// A map file as a writer sees it: the head, the header list right after it,
/// the main list right after that (no byte lies between them on any map of
/// the game), then the 16 byte tail of container::FileTail on 36 of the 37
/// maps (PlayerMap.omp ends with its main list).
struct MapFileLayout
{
    container::List header; // bounds run from kMapHeadSize to the main list
    container::List main;   // bounds run from its header to the tail
    u64 tail = 0;           // offset of the tail, the file size without one
};

/// The two lists of a map file with their bounds cut at each other and at
/// the tail. The main list is found by scanning forward from the last header
/// entry for a big list whose first two entries are 20 and 21.
[[nodiscard]] Result<MapFileLayout> readMapFileLayout(ByteSpan file);

/// The map written back: the head copied, both lists re-emitted from their
/// entries with their data copied, the tail copied. The layout must have been
/// read from `file`.
[[nodiscard]] Result<Bytes> writeMapFile(const MapFileLayout& layout, ByteSpan file);

/// The object groups of a map as item 21 of its main list stores them:
/// `21 -> list { 20 -> list { [n] -> list of group records } }`, and in each
/// group record `32 -> list { [n] -> list of entity records }`. `group` is
/// called with every group record, `entity` with every entity record of the
/// group called before it and the entry that holds its bytes; a record that
/// does not parse is passed over. False when item 21 is not a list.
bool visitObjectGroups(
    ByteSpan file, const container::Entry& groups, const std::function<void(const container::Record& record)>& group,
    const std::function<void(const container::Record& record, const container::Entry& entry)>& entity);

/// The bytes of every entity record of the object groups of the main list
/// whose field 10, the id, holds `id`, in the order of the file. An id names
/// one entity on every map of the game; the list lets a caller say so.
[[nodiscard]] std::vector<Span> entitySpans(ByteSpan file, const container::List& main, u32 id);

/// A map with one entry replaced (container::replaceEntry): the chain starts
/// at the header list or the main list of `file`, that list is laid out again
/// up from the entry, the other list is written back as writeMapFile() writes
/// it, the head and the tail are copied.
[[nodiscard]] Result<container::EntryReplacement>
replaceEntryInMapFile(ByteSpan file, std::span<const container::ChainStep> chain, ByteSpan entryBytes);

/// A map with an entry replaced, put in or taken out (container::editEntry),
/// the same way: the edited list is laid out again up from the entry, the
/// other list written back as it was.
[[nodiscard]] Result<container::EntryReplacement>
editEntryInMapFile(ByteSpan file, std::span<const container::ChainStep> chain, const container::EntryEdit& edit);
[[nodiscard]] Result<container::EntryReplacement>
insertEntryInMapFile(ByteSpan file, std::span<const container::ChainStep> chain, size_t index, u32 id, ByteSpan bytes);
[[nodiscard]] Result<container::EntryReplacement>
removeEntryInMapFile(ByteSpan file, std::span<const container::ChainStep> chain, size_t index);

} // namespace th::map
