#include <th/container/writer.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <cstring>

namespace th::container {

namespace {

/// Size of the header the type byte and the entries describe: one byte,
/// then two per byte pair; a big list adds the i32 count and eight per wide
/// entry.
u64 headerSize(const List& list, size_t bytePairs, size_t widePairs)
{
    if (list.type < 128) {
        return 1 + 2 * bytePairs;
    }
    return 1 + 4 + 2 * bytePairs + 8 * widePairs;
}

size_t wideCount(const List& list)
{
    return static_cast<size_t>(
        std::count_if(list.entries.begin(), list.entries.end(), [](const Entry& e) { return e.wide; }));
}

/// The bytes from `from` to `to` of a file whose bounds were checked.
void copyRange(ByteWriter& out, ByteSpan file, u64 from, u64 to)
{
    out.bytes(file.subspan(static_cast<size_t>(from), static_cast<size_t>(to - from)));
}

/// The 176 byte header of a pack with the payload size set to `payload`.
void appendPackHeader(ByteWriter& out, ByteSpan file, u32 payload)
{
    out.bytes(file.subspan(0, 12));
    out.u32v(payload);
    out.bytes(file.subspan(16, PackHeader::kSize - 16));
}

/// Whether `list` describes bytes of `file` the way the parser leaves a list:
/// the header the type byte and the entries name, then the entries in offset
/// order inside the data, each running to the next and the last to the end.
Status checkParsedList(const List& list, ByteSpan file)
{
    if (list.headerOffset >= list.dataBase || list.dataBase > list.bounds.end || list.bounds.end > file.size()) {
        return Error(
            str::format("list at byte {}: its bounds leave the file of {} bytes", list.headerOffset, file.size()));
    }
    const size_t wide = wideCount(list);
    if (list.dataBase - list.headerOffset != headerSize(list, list.entries.size() - wide, wide)) {
        return Error(str::format("list at byte {}: the stored header does not hold its entries", list.headerOffset));
    }
    for (size_t i = 0; i < list.entries.size(); ++i) {
        const Entry& e = list.entries[i];
        const u64 end = i + 1 < list.entries.size() ? list.entries[i + 1].data.offset : list.bounds.end;
        if (e.data.offset < list.dataBase || e.data.offset > e.data.end || e.data.end != end) {
            return Error(str::format("list at byte {}: entry {} does not run from its offset to the next entry",
                                     list.headerOffset, e.id));
        }
    }
    return Status::success();
}

/// Every list of the chain is a parsed list of `file`, names an entry it has,
/// and lies in the entry the list before it names: from a few bytes into it
/// (the class bytes of a record) to its end.
Status checkChain(ByteSpan file, std::span<const ChainStep> chain)
{
    if (chain.empty()) {
        return Error("an edit needs the list that holds the entry");
    }
    for (size_t k = 0; k < chain.size(); ++k) {
        const List& list = chain[k].list;
        if (Status status = checkParsedList(list, file); !status) {
            return status;
        }
        if (chain[k].entry >= list.entries.size()) {
            return Error(str::format("list at byte {}: no entry {} among its {}", list.headerOffset, chain[k].entry,
                                     list.entries.size()));
        }
        if (k > 0) {
            const List& outer = chain[k - 1].list;
            const Entry& holder = outer.entries[chain[k - 1].entry];
            if (list.headerOffset < holder.data.offset || list.bounds.end != holder.data.end) {
                return Error(str::format("list at byte {} does not sit in entry {} of the list at byte {}",
                                         list.headerOffset, holder.id, outer.headerOffset));
            }
        }
    }
    return Status::success();
}

/// The header of a list of the chain once its entry `index` holds `newSize`
/// bytes, and what that does to the list.
struct LaidOutList
{
    Bytes header;
    ListChange change;
};

Result<LaidOutList> layOut(const List& list, size_t index, u64 newSize)
{
    const u64 oldSize = list.entries[index].size();
    LaidOutList out;
    ListChange& change = out.change;
    change.headerOffset = list.headerOffset;
    change.oldSize = list.bounds.end - list.headerOffset;
    change.oldType = list.type;
    change.oldWide = wideCount(list);
    change.newType = list.type;
    change.newWide = change.oldWide;

    // the offsets move only behind the replaced entry, and only when its size
    // changes; a list whose offsets stay is written in the form it had
    const bool moved = newSize != oldSize && index + 1 < list.entries.size();
    if (!moved) {
        Result<Bytes> header = listHeaderBytes(list);
        if (!header) {
            return header.error();
        }
        out.header = std::move(*header);
    } else {
        List laid = list;
        size_t bytePairs = 0;
        for (size_t i = 0; i < laid.entries.size(); ++i) {
            Entry& e = laid.entries[i];
            if (i > index) {
                // the entry starts at or behind the end of the replaced one,
                // so taking the old size off first cannot wrap
                e.data.offset = e.data.offset - oldSize + newSize;
            }
            const u64 offset = e.data.offset - laid.dataBase;
            if (offset > 0x7FFFFFFFu) {
                return Error(str::format("list at byte {}: entry {} would start {} bytes into the data, past what "
                                         "an i32 pair holds",
                                         list.headerOffset, e.id, offset));
            }
            // the rule of the game's writer: a byte pair exactly when the id
            // is below 128 and the offset below 256
            e.wide = !fitsBytePair(e.id, offset);
            bytePairs += e.wide ? 0 : 1;
            change.formChanged = change.formChanged || e.wide != list.entries[i].wide;
        }
        if (bytePairs > 127) {
            return Error(str::format("list at byte {}: {} entries fit a byte pair, more than the 127 a type byte "
                                     "counts; no file of the game shows what its writer does then",
                                     list.headerOffset, bytePairs));
        }
        change.newWide = laid.entries.size() - bytePairs;
        laid.type = static_cast<u8>(change.newWide > 0 ? 128 + bytePairs : bytePairs);
        change.newType = laid.type;
        change.formChanged = change.formChanged || laid.type != list.type;
        change.relaid = true;
        Result<Bytes> header = listHeaderBytes(laid);
        if (!header) {
            return header.error();
        }
        out.header = std::move(*header);
    }
    change.newSize = out.header.size() + (list.bounds.end - list.dataBase) - oldSize + newSize;
    return out;
}

/// The new headers of the chain, worked out from the replaced entry upwards:
/// the size of each list decides the size of the entry that holds it.
struct ReplacementPlan
{
    std::vector<Bytes> headers;
    std::vector<ListChange> lists;
};

Result<ReplacementPlan> planReplacement(std::span<const ChainStep> chain, u64 entrySize)
{
    ReplacementPlan plan;
    plan.headers.resize(chain.size());
    plan.lists.resize(chain.size());
    u64 size = entrySize;
    for (size_t k = chain.size(); k-- > 0;) {
        Result<LaidOutList> laid = layOut(chain[k].list, chain[k].entry, size);
        if (!laid) {
            return laid.error();
        }
        plan.headers[k] = std::move(laid->header);
        plan.lists[k] = laid->change;
        if (k > 0) {
            const Entry& holder = chain[k - 1].list.entries[chain[k - 1].entry];
            size = (chain[k].list.headerOffset - holder.data.offset) + plan.lists[k].newSize;
        }
    }
    return plan;
}

/// The top list of the chain with the entry replaced, written in one pass:
/// down the chain the bytes in front of each entry, the entry, then up the
/// chain the bytes behind each one.
void appendReplacement(ByteWriter& out, ByteSpan file, std::span<const ChainStep> chain, const ReplacementPlan& plan,
                       ByteSpan entryBytes)
{
    for (size_t k = 0; k < chain.size(); ++k) {
        const List& list = chain[k].list;
        if (k > 0) {
            // the class bytes of a record, or nothing for a plain list
            copyRange(out, file, chain[k - 1].list.entries[chain[k - 1].entry].data.offset, list.headerOffset);
        }
        out.bytes(plan.headers[k]);
        copyRange(out, file, list.dataBase, list.entries[chain[k].entry].data.offset);
    }
    out.bytes(entryBytes);
    for (size_t k = chain.size(); k-- > 0;) {
        const List& list = chain[k].list;
        copyRange(out, file, list.entries[chain[k].entry].data.end, list.bounds.end);
    }
}

} // namespace

Status appendListHeader(ByteWriter& out, const List& list)
{
    size_t bytePairs = 0;
    size_t widePairs = 0;
    for (const Entry& e : list.entries) {
        if (e.data.offset < list.dataBase) {
            return Error(
                str::format("list at byte {}: entry {} starts before the data of the list", list.headerOffset, e.id));
        }
        const u64 offset = e.data.offset - list.dataBase;
        if (e.wide) {
            if (list.type < 128) {
                return Error(str::format("list at byte {}: entry {} is wide in a small list", list.headerOffset, e.id));
            }
            if (e.id > 0x7FFFFFFFu || offset > 0x7FFFFFFFu) {
                return Error(str::format("list at byte {}: entry {} at offset {} does not fit the i32 pairs",
                                         list.headerOffset, e.id, offset));
            }
            ++widePairs;
        } else {
            if (e.id > 0xFF || offset > 0xFF) {
                return Error(str::format("list at byte {}: entry {} at offset {} does not fit a byte pair",
                                         list.headerOffset, e.id, offset));
            }
            ++bytePairs;
        }
    }
    const size_t counted = list.type < 128 ? list.type : list.type - 128u;
    if (bytePairs != counted) {
        return Error(str::format("list at byte {}: the type byte {} counts {} byte pairs, the entries hold {}",
                                 list.headerOffset, list.type, counted, bytePairs));
    }
    if (widePairs > 0x7FFFFFFFu) {
        return Error(str::format("list at byte {}: too many wide entries", list.headerOffset));
    }

    out.u8v(list.type);
    if (list.type >= 128) {
        out.i32v(static_cast<i32>(widePairs));
    }
    for (const Entry& e : list.entries) {
        if (!e.wide) {
            out.u8v(static_cast<u8>(e.id));
            out.u8v(static_cast<u8>(e.data.offset - list.dataBase));
        }
    }
    for (const Entry& e : list.entries) {
        if (e.wide) {
            out.i32v(static_cast<i32>(e.id));
            out.i32v(static_cast<i32>(e.data.offset - list.dataBase));
        }
    }
    return Status::success();
}

Result<Bytes> listHeaderBytes(const List& list)
{
    ByteWriter out;
    if (Status status = appendListHeader(out, list); !status) {
        return status.error();
    }
    return out.take();
}

Result<Bytes> writeList(const List& list, ByteSpan file)
{
    // the data of the list is the file from the end of its stored header to
    // the end of its bounds; both have to lie inside the file
    if (list.headerOffset > list.dataBase || list.dataBase > list.bounds.end || list.bounds.end > file.size()) {
        return Error(
            str::format("list at byte {}: its bounds leave the file of {} bytes", list.headerOffset, file.size()));
    }
    size_t bytePairs = 0;
    size_t widePairs = 0;
    for (const Entry& e : list.entries) {
        bytePairs += e.wide ? 0 : 1;
        widePairs += e.wide ? 1 : 0;
    }
    if (list.dataBase - list.headerOffset != headerSize(list, bytePairs, widePairs)) {
        return Error(str::format("list at byte {}: the stored header is {} bytes, the entries need {}",
                                 list.headerOffset, list.dataBase - list.headerOffset,
                                 headerSize(list, bytePairs, widePairs)));
    }
    ByteWriter out;
    if (Status status = appendListHeader(out, list); !status) {
        return status.error();
    }
    out.bytes(file.subspan(static_cast<size_t>(list.dataBase), static_cast<size_t>(list.bounds.end - list.dataBase)));
    return out.take();
}

Result<Bytes> writePack(const Pack& pack)
{
    const ByteSpan file = pack.bytes();
    const List& top = pack.topList();
    if (file.size() < PackHeader::kSize || top.headerOffset != PackHeader::kSize || top.bounds.end != listsEnd(file)) {
        return Error("the top list of the pack does not run from its header to its tail");
    }
    Result<Bytes> list = writeList(top, file);
    if (!list) {
        return list.error();
    }
    const u64 tailSize = file.size() - top.bounds.end;
    if (list->size() > 0xFFFFFFFFu) {
        return Error("the pack is too large for its payload size field");
    }

    ByteWriter out;
    // the header as stored, with the payload size recomputed from what is
    // being written: the size of the top list, which is the size of the file
    // without the header and the tail
    appendPackHeader(out, file, static_cast<u32>(list->size()));
    out.bytes(*list);
    out.bytes(file.subspan(static_cast<size_t>(top.bounds.end), static_cast<size_t>(tailSize)));
    return out.take();
}

Result<Bytes> writeBareList(const List& list, ByteSpan file)
{
    if (list.headerOffset != 0 || list.bounds.end != file.size()) {
        return Error("a bare list runs from the first byte of its file to the last");
    }
    return writeList(list, file);
}

Result<EntryReplacement> replaceEntry(ByteSpan file, std::span<const ChainStep> chain, ByteSpan entryBytes)
{
    if (Status status = checkChain(file, chain); !status) {
        return status.error();
    }
    Result<ReplacementPlan> plan = planReplacement(chain, entryBytes.size());
    if (!plan) {
        return plan.error();
    }
    ByteWriter out;
    appendReplacement(out, file, chain, *plan, entryBytes);
    return EntryReplacement{out.take(), std::move(plan->lists)};
}

Result<EntryReplacement> replaceEntryInPack(ByteSpan pack, std::span<const ChainStep> chain, ByteSpan entryBytes)
{
    if (pack.size() < PackHeader::kSize || chain.empty() || chain[0].list.headerOffset != PackHeader::kSize ||
        chain[0].list.bounds.end != listsEnd(pack)) {
        return Error("the chain of an edit in a pack starts at the top list, from its header to its tail");
    }
    if (Status status = checkChain(pack, chain); !status) {
        return status.error();
    }
    Result<ReplacementPlan> plan = planReplacement(chain, entryBytes.size());
    if (!plan) {
        return plan.error();
    }
    const u64 payload = plan->lists[0].newSize;
    if (payload > 0xFFFFFFFFu) {
        return Error("the pack is too large for its payload size field");
    }
    ByteWriter out;
    appendPackHeader(out, pack, static_cast<u32>(payload));
    appendReplacement(out, pack, chain, *plan, entryBytes);
    copyRange(out, pack, chain[0].list.bounds.end, pack.size());
    return EntryReplacement{out.take(), std::move(plan->lists)};
}

Result<EntryReplacement> replaceEntryInBareList(ByteSpan file, std::span<const ChainStep> chain, ByteSpan entryBytes)
{
    if (chain.empty() || chain[0].list.headerOffset != 0 || chain[0].list.bounds.end != file.size()) {
        return Error("a bare list runs from the first byte of its file to the last");
    }
    return replaceEntry(file, chain, entryBytes);
}

} // namespace th::container
