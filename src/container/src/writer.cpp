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

/// The index the edit works at in the last list of the chain: the entry of
/// the last step for a replacement, the index given for the rest.
struct ChainEdit
{
    EntryEdit edit;
    size_t index = 0;
};

/// Every list of the chain is a parsed list of `file`, names an entry it has
/// (an insertion may name the end of the last list), and lies in the entry
/// the list before it names: from a few bytes into it (the class bytes of a
/// record) to its end.
Status checkChain(ByteSpan file, std::span<const ChainStep> chain, const ChainEdit& at)
{
    if (chain.empty()) {
        return Error("an edit needs the list that holds the entry");
    }
    for (size_t k = 0; k < chain.size(); ++k) {
        const List& list = chain[k].list;
        if (Status status = checkParsedList(list, file); !status) {
            return status;
        }
        const bool last = k + 1 == chain.size();
        const size_t index = last ? at.index : chain[k].entry;
        const size_t limit =
            last && at.edit.kind == EntryEditKind::Insert ? list.entries.size() + 1 : list.entries.size();
        if (index >= limit) {
            return Error(str::format("list at byte {}: no entry {} among its {}", list.headerOffset, index,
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

/// A list whose entries are numbered in order from 0 or from 1, the way every
/// wrapped record list of the game's files numbers its records: the id of an
/// entry is its place, and an entry that comes or goes moves the numbers of
/// the ones behind it.
bool numberedInOrder(const List& list)
{
    if (list.entries.empty() || list.entries.front().id > 1) {
        return false;
    }
    const u32 first = list.entries.front().id;
    for (size_t i = 0; i < list.entries.size(); ++i) {
        if (list.entries[i].id != first + i) {
            return false;
        }
    }
    return true;
}

/// The header of a list of the chain once its entry `index` holds `newSize`
/// bytes, and what that does to the list.
struct LaidOutList
{
    Bytes header;
    ListChange change;
};

/// The header of a list whose entries are given by id and size, in order,
/// laid out by the game's rule: a byte pair exactly when the id is below 128
/// and the offset below 256, the big header exactly when one entry is wide.
/// `laid` comes back with the entries at their relative offsets.
Result<Bytes> layOutByRule(List& laid, std::string_view what)
{
    size_t bytePairs = 0;
    u64 offset = 0;
    laid.headerOffset = 0;
    laid.dataBase = 0;
    for (Entry& e : laid.entries) {
        const u64 size = e.size();
        if (offset > 0x7FFFFFFFu) {
            return Error(str::format("{}: entry {} would start {} bytes into the data, past what an i32 pair holds",
                                     what, e.id, offset));
        }
        e.data.offset = offset;
        e.data.end = offset + size;
        e.wide = !fitsBytePair(e.id, offset);
        bytePairs += e.wide ? 0 : 1;
        offset += size;
    }
    if (bytePairs > 127) {
        return Error(str::format("{}: {} entries fit a byte pair, more than the 127 a type byte counts; no file of "
                                 "the game shows what its writer does then",
                                 what, bytePairs));
    }
    const size_t widePairs = laid.entries.size() - bytePairs;
    laid.type = static_cast<u8>(widePairs > 0 ? 128 + bytePairs : bytePairs);
    laid.bounds = Span{0, offset};
    return listHeaderBytes(laid);
}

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
    change.oldCount = list.entries.size();
    change.newCount = list.entries.size();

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
        laid.entries[index].data.end = laid.entries[index].data.offset + newSize;
        for (size_t i = index + 1; i < laid.entries.size(); ++i) {
            // the entry starts at or behind the end of the replaced one, so
            // taking the old size off first cannot wrap
            laid.entries[i].data.offset = laid.entries[i].data.offset - oldSize + newSize;
            laid.entries[i].data.end = laid.entries[i].data.end - oldSize + newSize;
        }
        for (Entry& e : laid.entries) {
            e.data.offset -= list.dataBase;
            e.data.end -= list.dataBase;
        }
        Result<Bytes> header = layOutByRule(laid, str::format("list at byte {}", list.headerOffset));
        if (!header) {
            return header.error();
        }
        for (size_t i = 0; i < laid.entries.size(); ++i) {
            change.formChanged = change.formChanged || laid.entries[i].wide != list.entries[i].wide;
        }
        change.newWide = wideCount(laid);
        change.newType = laid.type;
        change.formChanged = change.formChanged || laid.type != list.type;
        change.relaid = true;
        out.header = std::move(*header);
    }
    change.newSize = out.header.size() + (list.bounds.end - list.dataBase) - oldSize + newSize;
    return out;
}

/// The header of the last list of the chain with an entry put in or taken
/// out: always laid out by the rule, since the count of its entries changed.
Result<LaidOutList> layOutEdited(const List& list, const ChainEdit& at)
{
    const EntryEdit& edit = at.edit;
    const std::string what = str::format("list at byte {}", list.headerOffset);
    LaidOutList out;
    ListChange& change = out.change;
    change.headerOffset = list.headerOffset;
    change.oldSize = list.bounds.end - list.headerOffset;
    change.oldType = list.type;
    change.oldWide = wideCount(list);
    change.oldCount = list.entries.size();
    change.relaid = true;

    const bool numbered = numberedInOrder(list);
    List laid;
    laid.entries.reserve(list.entries.size() + 1);
    // the surviving entries keep their stored section for the comparison of
    // the form below (-1 marks the new entry, which has none); the rule sets
    // it afresh
    std::vector<int> storedWide;
    for (size_t i = 0; i < list.entries.size(); ++i) {
        const Entry& e = list.entries[i];
        if (edit.kind == EntryEditKind::Insert && i == at.index) {
            laid.entries.push_back(Entry{edit.id, Span{0, edit.bytes.size()}, false});
            storedWide.push_back(-1);
        }
        if (edit.kind == EntryEditKind::Remove && i == at.index) {
            continue;
        }
        laid.entries.push_back(Entry{e.id, Span{0, e.size()}, false});
        storedWide.push_back(e.wide ? 1 : 0);
    }
    if (edit.kind == EntryEditKind::Insert && at.index == list.entries.size()) {
        laid.entries.push_back(Entry{edit.id, Span{0, edit.bytes.size()}, false});
        storedWide.push_back(-1);
    }
    if (numbered) {
        const u32 first = list.entries.front().id;
        if (edit.kind == EntryEditKind::Insert && edit.id != first + at.index) {
            return Error(str::format("{}: its entries are numbered in order from {}, so the entry at place {} is {}, "
                                     "not {}",
                                     what, first, at.index, first + at.index, edit.id));
        }
        for (size_t i = 0; i < laid.entries.size(); ++i) {
            const u32 number = first + static_cast<u32>(i);
            // the entries behind the place of the edit take new numbers; an
            // entry put at the end or taken from it moves none
            change.renumbered = change.renumbered || (storedWide[i] >= 0 && laid.entries[i].id != number);
            laid.entries[i].id = number;
        }
    } else if (edit.kind == EntryEditKind::Insert) {
        for (const Entry& e : list.entries) {
            if (e.id == edit.id) {
                return Error(str::format("{}: it already holds an entry {}", what, edit.id));
            }
        }
    }
    Result<Bytes> header = layOutByRule(laid, what);
    if (!header) {
        return header.error();
    }
    change.newCount = laid.entries.size();
    change.newWide = wideCount(laid);
    change.newType = laid.type;
    change.formChanged = laid.type != list.type;
    for (size_t i = 0; i < laid.entries.size(); ++i) {
        change.formChanged = change.formChanged || (storedWide[i] >= 0 && laid.entries[i].wide != (storedWide[i] == 1));
    }
    change.newSize = header->size() + laid.bounds.end;
    out.header = std::move(*header);
    return out;
}

/// The new headers of the chain, worked out from the edited entry upwards:
/// the size of each list decides the size of the entry that holds it.
struct ReplacementPlan
{
    std::vector<Bytes> headers;
    std::vector<ListChange> lists;
};

Result<ReplacementPlan> planEdit(std::span<const ChainStep> chain, const ChainEdit& at)
{
    ReplacementPlan plan;
    plan.headers.resize(chain.size());
    plan.lists.resize(chain.size());
    u64 size = 0;
    for (size_t k = chain.size(); k-- > 0;) {
        const bool last = k + 1 == chain.size();
        Result<LaidOutList> laid =
            last && at.edit.kind != EntryEditKind::Replace
                ? layOutEdited(chain[k].list, at)
                : layOut(chain[k].list, last ? at.index : chain[k].entry, last ? at.edit.bytes.size() : size);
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

/// The top list of the chain with the edit applied, written in one pass:
/// down the chain the bytes in front of each entry, the new bytes, then up
/// the chain the bytes behind each one. In the last list the new bytes go
/// where the replaced entry was, where the removed one was (nothing), or in
/// front of the entry at the insertion index.
void appendEdit(ByteWriter& out, ByteSpan file, std::span<const ChainStep> chain, const ReplacementPlan& plan,
                const ChainEdit& at)
{
    const List& last = chain.back().list;
    u64 front = 0;
    u64 back = 0;
    if (at.edit.kind == EntryEditKind::Insert) {
        front = at.index < last.entries.size() ? last.entries[at.index].data.offset : last.bounds.end;
        back = front;
    } else {
        front = last.entries[at.index].data.offset;
        back = last.entries[at.index].data.end;
    }
    for (size_t k = 0; k < chain.size(); ++k) {
        const List& list = chain[k].list;
        if (k > 0) {
            // the class bytes of a record, or nothing for a plain list
            copyRange(out, file, chain[k - 1].list.entries[chain[k - 1].entry].data.offset, list.headerOffset);
        }
        out.bytes(plan.headers[k]);
        copyRange(out, file, list.dataBase, k + 1 < chain.size() ? list.entries[chain[k].entry].data.offset : front);
    }
    if (at.edit.kind != EntryEditKind::Remove) {
        out.bytes(at.edit.bytes);
    }
    for (size_t k = chain.size(); k-- > 0;) {
        const List& list = chain[k].list;
        copyRange(out, file, k + 1 < chain.size() ? list.entries[chain[k].entry].data.end : back, list.bounds.end);
    }
}

ChainEdit chainEditOf(std::span<const ChainStep> chain, const EntryEdit& edit, size_t index)
{
    ChainEdit at;
    at.edit = edit;
    at.index = edit.kind == EntryEditKind::Replace && !chain.empty() ? chain.back().entry : index;
    return at;
}

Result<EntryReplacement> editList(ByteSpan file, std::span<const ChainStep> chain, const ChainEdit& at)
{
    if (Status status = checkChain(file, chain, at); !status) {
        return status.error();
    }
    Result<ReplacementPlan> plan = planEdit(chain, at);
    if (!plan) {
        return plan.error();
    }
    ByteWriter out;
    appendEdit(out, file, chain, *plan, at);
    return EntryReplacement{out.take(), std::move(plan->lists)};
}

Result<EntryReplacement> editPackList(ByteSpan pack, std::span<const ChainStep> chain, const ChainEdit& at)
{
    if (pack.size() < PackHeader::kSize || chain.empty() || chain[0].list.headerOffset != PackHeader::kSize ||
        chain[0].list.bounds.end != listsEnd(pack)) {
        return Error("the chain of an edit in a pack starts at the top list, from its header to its tail");
    }
    if (Status status = checkChain(pack, chain, at); !status) {
        return status.error();
    }
    Result<ReplacementPlan> plan = planEdit(chain, at);
    if (!plan) {
        return plan.error();
    }
    const u64 payload = plan->lists[0].newSize;
    if (payload > 0xFFFFFFFFu) {
        return Error("the pack is too large for its payload size field");
    }
    ByteWriter out;
    appendPackHeader(out, pack, static_cast<u32>(payload));
    appendEdit(out, pack, chain, *plan, at);
    copyRange(out, pack, chain[0].list.bounds.end, pack.size());
    return EntryReplacement{out.take(), std::move(plan->lists)};
}

Result<EntryReplacement> editBareList(ByteSpan file, std::span<const ChainStep> chain, const ChainEdit& at)
{
    if (chain.empty() || chain[0].list.headerOffset != 0 || chain[0].list.bounds.end != file.size()) {
        return Error("a bare list runs from the first byte of its file to the last");
    }
    return editList(file, chain, at);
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

Result<EntryReplacement> editEntry(ByteSpan file, std::span<const ChainStep> chain, const EntryEdit& edit)
{
    return editList(file, chain, chainEditOf(chain, edit, chain.empty() ? 0 : chain.back().entry));
}

Result<EntryReplacement> editEntryInPack(ByteSpan pack, std::span<const ChainStep> chain, const EntryEdit& edit)
{
    return editPackList(pack, chain, chainEditOf(chain, edit, chain.empty() ? 0 : chain.back().entry));
}

Result<EntryReplacement> editEntryInBareList(ByteSpan file, std::span<const ChainStep> chain, const EntryEdit& edit)
{
    return editBareList(file, chain, chainEditOf(chain, edit, chain.empty() ? 0 : chain.back().entry));
}

Result<EntryReplacement> replaceEntry(ByteSpan file, std::span<const ChainStep> chain, ByteSpan entryBytes)
{
    return editEntry(file, chain, EntryEdit{EntryEditKind::Replace, 0, entryBytes});
}

Result<EntryReplacement> replaceEntryInPack(ByteSpan pack, std::span<const ChainStep> chain, ByteSpan entryBytes)
{
    return editEntryInPack(pack, chain, EntryEdit{EntryEditKind::Replace, 0, entryBytes});
}

Result<EntryReplacement> replaceEntryInBareList(ByteSpan file, std::span<const ChainStep> chain, ByteSpan entryBytes)
{
    return editEntryInBareList(file, chain, EntryEdit{EntryEditKind::Replace, 0, entryBytes});
}

Result<EntryReplacement> insertEntry(ByteSpan file, std::span<const ChainStep> chain, size_t index, u32 id,
                                     ByteSpan bytes)
{
    return editList(file, chain, chainEditOf(chain, EntryEdit{EntryEditKind::Insert, id, bytes}, index));
}

Result<EntryReplacement> insertEntryInPack(ByteSpan pack, std::span<const ChainStep> chain, size_t index, u32 id,
                                           ByteSpan bytes)
{
    return editPackList(pack, chain, chainEditOf(chain, EntryEdit{EntryEditKind::Insert, id, bytes}, index));
}

Result<EntryReplacement> insertEntryInBareList(ByteSpan file, std::span<const ChainStep> chain, size_t index, u32 id,
                                               ByteSpan bytes)
{
    return editBareList(file, chain, chainEditOf(chain, EntryEdit{EntryEditKind::Insert, id, bytes}, index));
}

Result<EntryReplacement> removeEntry(ByteSpan file, std::span<const ChainStep> chain, size_t index)
{
    return editList(file, chain, chainEditOf(chain, EntryEdit{EntryEditKind::Remove, 0, {}}, index));
}

Result<EntryReplacement> removeEntryInPack(ByteSpan pack, std::span<const ChainStep> chain, size_t index)
{
    return editPackList(pack, chain, chainEditOf(chain, EntryEdit{EntryEditKind::Remove, 0, {}}, index));
}

Result<EntryReplacement> removeEntryInBareList(ByteSpan file, std::span<const ChainStep> chain, size_t index)
{
    return editBareList(file, chain, chainEditOf(chain, EntryEdit{EntryEditKind::Remove, 0, {}}, index));
}

Result<Bytes> buildList(std::span<const NewListEntry> entries)
{
    List laid;
    laid.entries.reserve(entries.size());
    for (const NewListEntry& e : entries) {
        laid.entries.push_back(Entry{e.id, Span{0, e.bytes.size()}, false});
    }
    Result<Bytes> header = layOutByRule(laid, "a new list");
    if (!header) {
        return header.error();
    }
    ByteWriter out;
    out.bytes(*header);
    for (const NewListEntry& e : entries) {
        out.bytes(e.bytes);
    }
    return out.take();
}

} // namespace th::container
