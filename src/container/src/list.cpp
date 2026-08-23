#include <th/container/list.hpp>

#include <algorithm>

namespace th::container {

namespace {

constexpr i32 kMaxEntries = 2'000'000; // sanity bound for the i32 count of big lists

} // namespace

const Entry* List::find(u32 id) const
{
    for (const Entry& e : entries) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

std::vector<const Entry*> List::findAll(u32 id) const
{
    std::vector<const Entry*> out;
    for (const Entry& e : entries) {
        if (e.id == id) {
            out.push_back(&e);
        }
    }
    return out;
}

std::string Record::flagText() const
{
    return "(" + std::to_string(flag[0]) + "," + std::to_string(flag[1]) + "," + std::to_string(flag[2]) + "," +
           std::to_string(flag[3]) + ")";
}

std::optional<List> parseList(ByteSpan file, Span span)
{
    // span.end may lie beyond the buffer when only the head of a file is loaded
    // (format detection); the header itself must be inside the buffer.
    if (span.offset >= span.end || span.offset >= file.size()) {
        return std::nullopt;
    }

    try {
        ByteReader r(file, span.offset);
        List list;
        list.type = r.u8v();
        list.headerOffset = span.offset;
        list.bounds = span;

        std::vector<std::pair<u32, i64>> raw;
        if (list.type >= 128) {
            const i32 count = r.i32v();
            if (count < 0 || count > kMaxEntries) {
                return std::nullopt;
            }
            const unsigned small = list.type - 128u;
            raw.reserve(small + static_cast<size_t>(count));
            for (unsigned i = 0; i < small; ++i) {
                const u8 id = r.u8v();
                const u8 off = r.u8v();
                raw.emplace_back(id, off);
            }
            for (i32 i = 0; i < count; ++i) {
                const i32 id = r.i32v();
                const i32 off = r.i32v();
                if (id < 0 || off < 0) {
                    return std::nullopt;
                }
                raw.emplace_back(static_cast<u32>(id), off);
            }
        } else {
            raw.reserve(list.type);
            for (unsigned i = 0; i < list.type; ++i) {
                const u8 id = r.u8v();
                const u8 off = r.u8v();
                raw.emplace_back(id, off);
            }
        }
        list.dataBase = r.tell();

        // offsets must be ascending and inside the span
        i64 previous = -1;
        for (const auto& [id, off] : raw) {
            if (off < previous) {
                return std::nullopt;
            }
            previous = off;
            if (list.dataBase + static_cast<u64>(off) > span.end) {
                return std::nullopt;
            }
        }

        list.entries.reserve(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) {
            Entry e;
            e.id = raw[i].first;
            e.data.offset = list.dataBase + static_cast<u64>(raw[i].second);
            e.data.end = i + 1 < raw.size() ? list.dataBase + static_cast<u64>(raw[i + 1].second) : span.end;
            list.entries.push_back(e);
        }
        return list;
    } catch (const ReadError&) {
        return std::nullopt;
    }
}

std::optional<Record> parseRecord(ByteSpan file, Span span)
{
    if (span.size() < 5 || span.offset + 5 > file.size()) {
        return std::nullopt;
    }
    Record record;
    for (size_t i = 0; i < 4; ++i) {
        record.flag[i] = file[static_cast<size_t>(span.offset) + i];
    }
    std::optional<List> list = parseList(file, Span{span.offset + 4, span.end});
    if (!list) {
        return std::nullopt;
    }
    record.list = std::move(*list);
    return record;
}

ByteReader readerFor(ByteSpan file, const Entry& entry)
{
    const u64 end = std::min<u64>(entry.data.end, file.size());
    const u64 begin = std::min<u64>(entry.data.offset, end);
    return ByteReader(file.subspan(static_cast<size_t>(begin), static_cast<size_t>(end - begin)));
}

std::string readLengthString(ByteSpan file, const Entry& entry)
{
    ByteReader r = readerFor(file, entry);
    return r.lengthString();
}

i32 readI32(ByteSpan file, const Entry& entry)
{
    ByteReader r = readerFor(file, entry);
    return r.i32v();
}

u32 readU32(ByteSpan file, const Entry& entry)
{
    ByteReader r = readerFor(file, entry);
    return r.u32v();
}

f32 readF32(ByteSpan file, const Entry& entry)
{
    ByteReader r = readerFor(file, entry);
    return r.f32v();
}

std::vector<f32> readF32Array(ByteSpan file, const Entry& entry)
{
    ByteReader r = readerFor(file, entry);
    std::vector<f32> out;
    out.reserve(static_cast<size_t>(r.size() / 4));
    while (r.remaining() >= 4) {
        out.push_back(r.f32v());
    }
    return out;
}

std::optional<List> parseList(ByteSpan file, const Entry& entry)
{
    return parseList(file, entry.data);
}

std::optional<Record> parseRecord(ByteSpan file, const Entry& entry)
{
    return parseRecord(file, entry.data);
}

} // namespace th::container
