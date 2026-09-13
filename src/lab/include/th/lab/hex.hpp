#pragma once

#include <th/container/list.hpp>
#include <th/core/types.hpp>
#include <th/lab/schema.hpp>

#include <string>
#include <vector>

namespace th::lab {

/// Start of one list field inside the dumped range. `depth` is 0 for the
/// fields of the list itself, 1 for the fields of a list nested in it.
struct FieldBound
{
    u32 id = 0;
    Span span;
    int depth = 0;
    std::string path; // from the record: "16", "1/16"
};

/// Field starts of `list`, and of the lists nested inside its entries down to
/// `maxDepth` levels. Sorted by offset.
[[nodiscard]] std::vector<FieldBound> fieldBounds(ByteSpan file, const container::List& list, int maxDepth = 1);

struct HexOptions
{
    size_t width = 16; // bytes per line
    u64 from = 0;      // first byte to show, counted from the start of the range
    u64 count = 0;     // bytes to show, 0 = to the end of the range
    bool ascii = true;
    bool marks = true;                   // annotate the lines where a field starts
    const ClassSchema* schema = nullptr; // when set, a mark carries the name of its field
};

/// One line of the dump: the absolute offset, the bytes as hex, the same
/// bytes as printable ASCII and the field starts that fall on the line.
struct HexLine
{
    u64 offset = 0;
    std::string hex;
    std::string ascii;
    std::vector<std::string> marks; // "[16] 60 bytes"
};

struct HexDump
{
    Span span; // the range actually shown
    size_t width = 16;
    std::vector<HexLine> lines;
};

[[nodiscard]] HexDump hexDump(ByteSpan file, Span span, const std::vector<FieldBound>& bounds,
                              const HexOptions& options = {});

} // namespace th::lab
