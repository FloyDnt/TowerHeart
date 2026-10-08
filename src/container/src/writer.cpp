#include <th/container/writer.hpp>
#include <th/core/strings.hpp>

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
    out.bytes(file.subspan(0, 12));
    out.u32v(static_cast<u32>(list->size()));
    out.bytes(file.subspan(16, PackHeader::kSize - 16));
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

} // namespace th::container
