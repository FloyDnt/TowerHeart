#pragma once

#include <th/container/list.hpp>
#include <th/core/types.hpp>

#include <array>
#include <functional>
#include <optional>
#include <string_view>

namespace th::lab::walk {

/// The list stored inside an entry, decided the way the structure tree decides
/// it: a list first, a record when the bytes only parse as one.
[[nodiscard]] std::optional<container::List> nested(ByteSpan file, const container::Entry& entry);

/// A place a path ended on: the list, and the class bytes when the bytes were
/// a record rather than a plain list.
struct Target
{
    container::List list;
    std::array<u8, 4> flag{};
    bool hasFlag = false;
    Span span;
};

using Visit = std::function<void(const Target&)>;

/// A list the walk passes through on its way along a path: the list read out
/// of an entry of a segment before the last one.
using ListVisit = std::function<void(const container::List&)>;

/// Follows `path` from `list` and calls `visit` on everything it ends on. A
/// segment spelled "*" stands for every entry of the list at that point, which
/// is how the wrapped record lists of the format are walked. An empty path
/// ends on `list` itself. `expectRecord` says whether the bytes the path ends
/// on are read as a record first or as a plain list first. `onList` is told
/// of every list the walk steps into on the way.
void forEach(ByteSpan file, const container::List& list, std::string_view path, bool expectRecord, const Visit& visit,
             const ListVisit& onList = {});

using EntryVisit = std::function<void(const container::Entry&)>;

/// Calls `visit` on every entry the path names, "*" standing for every entry
/// of the list at that point: the bytes of a field rather than a list read
/// out of them. `onList` is told of every list the walk steps into on the way.
void forEachEntry(ByteSpan file, const container::List& list, std::string_view path, const EntryVisit& visit,
                  const ListVisit& onList = {});

/// Whether the list carries the field the path names, "*" standing for any
/// entry of the list at that point.
[[nodiscard]] bool hasPath(ByteSpan file, const container::List& list, std::string_view path);

} // namespace th::lab::walk
