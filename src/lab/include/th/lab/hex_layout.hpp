#pragma once

#include <th/core/types.hpp>

#include <cstddef>

namespace th::lab {

/// Where a byte sits in a hex view: the bytes of `span` laid out `width` to a
/// line. Row 0 begins at span.offset, so a record that starts in the middle of
/// its file still starts on a line of its own instead of being indented by
/// whatever stands in front of it.
struct HexLayout
{
    Span span;
    size_t width = 16;

    [[nodiscard]] u64 rows() const;

    /// Row and column of an offset. An offset outside the range is clamped to
    /// the nearest byte inside it, so a caller never checks the bounds twice.
    [[nodiscard]] u64 rowOf(u64 offset) const;
    [[nodiscard]] size_t columnOf(u64 offset) const;

    /// Offset of a cell, clamped the same way.
    [[nodiscard]] u64 offsetAt(u64 row, size_t column) const;

    /// Bytes on `row`: fewer than `width` on the last one.
    [[nodiscard]] size_t bytesOnRow(u64 row) const;

    [[nodiscard]] bool contains(u64 offset) const { return span.contains(offset); }

    /// Columns of `row` a range covers, as [first, last). Empty when the range
    /// misses the row.
    struct Cells
    {
        size_t first = 0;
        size_t last = 0;

        [[nodiscard]] bool empty() const { return last <= first; }
        [[nodiscard]] size_t count() const { return last > first ? last - first : 0; }
    };

    [[nodiscard]] Cells rowCells(u64 row, Span range) const;
};

} // namespace th::lab
