#include <th/lab/hex.hpp>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>

namespace th::lab {

namespace {

void collect(ByteSpan file, const container::List& list, const std::string& parent, int depth, int maxDepth,
             std::vector<FieldBound>& out)
{
    for (const container::Entry& entry : list.entries) {
        std::string path = joinPath(parent, entry.id);
        out.push_back(FieldBound{entry.id, entry.data, depth, path});
        if (depth >= maxDepth) {
            continue;
        }
        std::optional<container::List> nested = container::parseList(file, entry);
        if (nested && !nested->empty()) {
            collect(file, *nested, path, depth + 1, maxDepth, out);
        }
    }
}

char printable(u8 byte)
{
    return (byte >= 0x20 && byte < 0x7f) ? static_cast<char>(byte) : '.';
}

} // namespace

std::vector<FieldBound> fieldBounds(ByteSpan file, const container::List& list, int maxDepth)
{
    std::vector<FieldBound> bounds;
    collect(file, list, std::string(), 0, maxDepth, bounds);
    std::stable_sort(bounds.begin(), bounds.end(),
                     [](const FieldBound& a, const FieldBound& b) { return a.span.offset < b.span.offset; });
    return bounds;
}

HexDump hexDump(ByteSpan file, Span span, const std::vector<FieldBound>& bounds, const HexOptions& options)
{
    HexDump dump;
    dump.width = std::max<size_t>(1, options.width);

    const u64 fileEnd = file.size();
    const u64 begin = std::min<u64>(span.offset + options.from, std::min<u64>(span.end, fileEnd));
    u64 end = options.count ? begin + options.count : span.end;
    end = std::min<u64>(end, std::min<u64>(span.end, fileEnd));
    dump.span = Span{begin, end};

    // the bounds are sorted by offset and the lines advance, so one cursor
    // walks the field starts alongside them
    std::vector<FieldBound> sorted = bounds;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const FieldBound& a, const FieldBound& b) { return a.span.offset < b.span.offset; });
    size_t nextBound = 0;
    while (nextBound < sorted.size() && sorted[nextBound].span.offset < begin) {
        ++nextBound;
    }

    for (u64 at = begin; at < end; at += dump.width) {
        HexLine line;
        line.offset = at;
        const u64 stop = std::min<u64>(at + dump.width, end);
        char cell[4];
        for (u64 i = at; i < stop; ++i) {
            std::snprintf(cell, sizeof(cell), "%02x", file[static_cast<size_t>(i)]);
            line.hex += (i > at ? " " : "");
            line.hex += cell;
            if (options.ascii) {
                line.ascii += printable(file[static_cast<size_t>(i)]);
            }
        }
        if (options.marks) {
            while (nextBound < sorted.size() && sorted[nextBound].span.offset < stop) {
                const FieldBound& bound = sorted[nextBound++];
                const FieldEntry* named = options.schema ? fieldEntry(*options.schema, bound.path) : nullptr;
                std::string mark =
                    std::string(static_cast<size_t>(bound.depth) * 2, ' ') + "[" + std::to_string(bound.id) + "]";
                if (named) {
                    mark += " " + std::string(named->name);
                }
                mark += " @" + std::to_string(bound.span.offset) + " " + std::to_string(bound.span.size()) + " bytes";
                line.marks.push_back(std::move(mark));
            }
        }
        dump.lines.push_back(std::move(line));
    }
    return dump;
}

} // namespace th::lab
