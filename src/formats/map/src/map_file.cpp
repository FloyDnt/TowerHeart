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

namespace {

Status checkLayout(const MapFileLayout& layout, ByteSpan file)
{
    if (layout.header.headerOffset != kMapHeadSize || layout.header.bounds.end != layout.main.headerOffset ||
        layout.main.bounds.end != layout.tail || layout.tail > file.size()) {
        return Error("the lists of the map layout do not follow each other from the head to the tail");
    }
    return Status::success();
}

/// The head, the two lists as given, the tail.
Bytes mapOf(const MapFileLayout& layout, ByteSpan file, ByteSpan header, ByteSpan main)
{
    ByteWriter out;
    out.bytes(file.subspan(0, static_cast<size_t>(kMapHeadSize)));
    out.bytes(header);
    out.bytes(main);
    out.bytes(file.subspan(static_cast<size_t>(layout.tail)));
    return out.take();
}

} // namespace

Result<Bytes> writeMapFile(const MapFileLayout& layout, ByteSpan file)
{
    if (Status status = checkLayout(layout, file); !status) {
        return status.error();
    }
    Result<Bytes> header = container::writeList(layout.header, file);
    if (!header) {
        return header.error();
    }
    Result<Bytes> main = container::writeList(layout.main, file);
    if (!main) {
        return main.error();
    }
    return mapOf(layout, file, *header, *main);
}

namespace {

/// The edit on the list the chain starts at, which is the header list or the
/// main list, and the other list written back as the identity writer writes it.
Result<container::EntryReplacement> editMapList(ByteSpan file, std::span<const container::ChainStep> chain,
                                                const std::function<Result<container::EntryReplacement>()>& edit)
{
    Result<MapFileLayout> layout = readMapFileLayout(file);
    if (!layout) {
        return layout.error();
    }
    if (Status status = checkLayout(*layout, file); !status) {
        return status.error();
    }
    const auto isList = [&chain](const List& list) {
        return !chain.empty() && chain[0].list.headerOffset == list.headerOffset &&
               chain[0].list.bounds.end == list.bounds.end;
    };
    const bool inHeader = isList(layout->header);
    if (!inHeader && !isList(layout->main)) {
        return Error("the chain of an edit in a map starts at its header list or at its main list");
    }
    Result<container::EntryReplacement> replaced = edit();
    if (!replaced) {
        return replaced.error();
    }
    // the list the edit does not reach comes back the way the identity writer
    // writes it
    Result<Bytes> other = container::writeList(inHeader ? layout->main : layout->header, file);
    if (!other) {
        return other.error();
    }
    replaced->bytes =
        inHeader ? mapOf(*layout, file, replaced->bytes, *other) : mapOf(*layout, file, *other, replaced->bytes);
    return replaced;
}

} // namespace

Result<container::EntryReplacement> replaceEntryInMapFile(ByteSpan file, std::span<const container::ChainStep> chain,
                                                          ByteSpan entryBytes)
{
    return editMapList(file, chain, [&] { return container::replaceEntry(file, chain, entryBytes); });
}

Result<container::EntryReplacement> editEntryInMapFile(ByteSpan file, std::span<const container::ChainStep> chain,
                                                       const container::EntryEdit& edit)
{
    return editMapList(file, chain, [&] { return container::editEntry(file, chain, edit); });
}

Result<container::EntryReplacement> insertEntryInMapFile(ByteSpan file, std::span<const container::ChainStep> chain,
                                                         size_t index, u32 id, ByteSpan bytes)
{
    return editMapList(file, chain, [&] { return container::insertEntry(file, chain, index, id, bytes); });
}

Result<container::EntryReplacement> removeEntryInMapFile(ByteSpan file, std::span<const container::ChainStep> chain,
                                                         size_t index)
{
    return editMapList(file, chain, [&] { return container::removeEntry(file, chain, index); });
}

bool visitObjectGroups(
    ByteSpan file, const container::Entry& groups, const std::function<void(const container::Record& record)>& group,
    const std::function<void(const container::Record& record, const container::Entry& entry)>& entity)
{
    const std::optional<List> outer = container::parseList(file, groups);
    if (!outer) {
        return false;
    }
    for (const container::Entry* item20 : outer->findAll(20)) {
        const std::optional<List> wrapper = container::parseList(file, *item20);
        if (!wrapper) {
            continue;
        }
        for (const container::Entry& w : wrapper->entries) {
            const std::optional<List> records = container::parseList(file, w);
            if (!records) {
                continue;
            }
            for (const container::Entry& g : records->entries) {
                const std::optional<container::Record> record = container::parseRecord(file, g);
                if (!record) {
                    continue;
                }
                group(*record);
                const container::Entry* members = record->list.find(32);
                const std::optional<List> entityWrapper =
                    members != nullptr ? container::parseList(file, *members) : std::nullopt;
                if (!entityWrapper) {
                    continue;
                }
                for (const container::Entry& ew : entityWrapper->entries) {
                    const std::optional<List> entities = container::parseList(file, ew);
                    if (!entities) {
                        continue;
                    }
                    for (const container::Entry& e : entities->entries) {
                        if (const std::optional<container::Record> er = container::parseRecord(file, e)) {
                            entity(*er, e);
                        }
                    }
                }
            }
        }
    }
    return true;
}

std::vector<Span> entitySpans(ByteSpan file, const List& main, u32 id)
{
    std::vector<Span> out;
    for (const container::Entry* groups : main.findAll(21)) {
        visitObjectGroups(
            file, *groups, [](const container::Record&) {},
            [&](const container::Record& record, const container::Entry& entry) {
                const container::Entry* field = record.list.find(10);
                if (field != nullptr && field->size() == 4 && container::readU32(file, *field) == id) {
                    out.push_back(entry.data);
                }
            });
    }
    return out;
}

} // namespace th::map
