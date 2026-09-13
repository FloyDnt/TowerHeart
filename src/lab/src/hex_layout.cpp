#include <th/lab/hex_layout.hpp>

#include <algorithm>

namespace th::lab {

namespace {

u64 lineWidth(const HexLayout& layout)
{
    return std::max<u64>(1, layout.width);
}

/// The offset held inside the range: the last byte, never the end, so the
/// cell a caller gets back is always one that is drawn.
u64 clamped(const HexLayout& layout, u64 offset)
{
    if (layout.span.empty()) {
        return layout.span.offset;
    }
    return std::clamp<u64>(offset, layout.span.offset, layout.span.end - 1);
}

} // namespace

u64 HexLayout::rows() const
{
    const u64 size = span.size();
    if (size == 0) {
        return 0;
    }
    const u64 line = lineWidth(*this);
    return (size + line - 1) / line;
}

u64 HexLayout::rowOf(u64 offset) const
{
    return (clamped(*this, offset) - span.offset) / lineWidth(*this);
}

size_t HexLayout::columnOf(u64 offset) const
{
    return static_cast<size_t>((clamped(*this, offset) - span.offset) % lineWidth(*this));
}

u64 HexLayout::offsetAt(u64 row, size_t column) const
{
    const u64 line = lineWidth(*this);
    return clamped(*this, span.offset + row * line + std::min<u64>(column, line - 1));
}

size_t HexLayout::bytesOnRow(u64 row) const
{
    const u64 line = lineWidth(*this);
    if (row >= rows()) {
        return 0;
    }
    const u64 left = span.size() - row * line;
    return static_cast<size_t>(std::min<u64>(line, left));
}

HexLayout::Cells HexLayout::rowCells(u64 row, Span range) const
{
    const size_t bytes = bytesOnRow(row);
    if (bytes == 0 || range.empty()) {
        return {};
    }
    const u64 line = lineWidth(*this);
    const u64 rowStart = span.offset + row * line;
    const u64 rowEnd = rowStart + bytes;
    const u64 from = std::max<u64>(range.offset, rowStart);
    const u64 to = std::min<u64>(range.end, rowEnd);
    if (to <= from) {
        return {};
    }
    return {static_cast<size_t>(from - rowStart), static_cast<size_t>(to - rowStart)};
}

} // namespace th::lab
