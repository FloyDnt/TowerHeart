#include <th/container/pack.hpp>
#include <th/container/writer.hpp>
#include <th/core/strings.hpp>
#include <th/map/map_file.hpp>

#include <algorithm>
#include <cstring>

namespace th::map {

using container::List;

namespace {

/// The main list follows the header list; its exact start is found by
/// scanning forward for a big list whose first two entries are 20 and 21.
std::optional<List> findMainList(ByteSpan d, const List& header, u64 end)
{
    u64 start = header.dataBase;
    if (!header.entries.empty()) {
        start = header.entries.back().offset();
    }
    const u64 limit = std::min<u64>(end, start + 65536);
    for (u64 pos = start; pos < limit; ++pos) {
        if (d[static_cast<size_t>(pos)] < 128) {
            continue;
        }
        std::optional<List> candidate = container::parseList(d, Span{pos, end});
        if (!candidate || candidate->size() < 4) {
            continue;
        }
        if (candidate->entries[0].id == 20 && candidate->entries[1].id == 21) {
            return candidate;
        }
    }
    return std::nullopt;
}

} // namespace

Result<MapFileLayout> readMapFileLayout(ByteSpan d)
{
    if (d.size() < 64 || std::memcmp(d.data(), "OMP\0", 4) != 0) {
        return Error("missing OMP signature");
    }
    MapFileLayout layout;
    layout.tail = container::listsEnd(d);
    // the header list is parsed to the tail first, since the main list that
    // bounds it is only found from it
    std::optional<List> header = container::parseList(d, Span{kMapHeadSize, layout.tail});
    if (!header) {
        return Error("the map header list is malformed");
    }
    std::optional<List> main = findMainList(d, *header, layout.tail);
    if (!main) {
        return Error("the main list of the map was not found");
    }
    header = container::parseList(d, Span{kMapHeadSize, main->headerOffset});
    if (!header) {
        return Error("the map header list runs into the main list");
    }
    layout.header = std::move(*header);
    layout.main = std::move(*main);
    return layout;
}

Result<Bytes> writeMapFile(const MapFileLayout& layout, ByteSpan file)
{
    if (layout.header.headerOffset != kMapHeadSize || layout.header.bounds.end != layout.main.headerOffset ||
        layout.main.bounds.end != layout.tail || layout.tail > file.size()) {
        return Error("the lists of the map layout do not follow each other from the head to the tail");
    }
    Result<Bytes> header = container::writeList(layout.header, file);
    if (!header) {
        return header.error();
    }
    Result<Bytes> main = container::writeList(layout.main, file);
    if (!main) {
        return main.error();
    }
    ByteWriter out;
    out.bytes(file.subspan(0, static_cast<size_t>(kMapHeadSize)));
    out.bytes(*header);
    out.bytes(*main);
    out.bytes(file.subspan(static_cast<size_t>(layout.tail)));
    return out.take();
}

} // namespace th::map
