#include <th/container/list.hpp>
#include <th/core/byte_reader.hpp>
#include <th/core/strings.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <optional>
#include <string>

namespace th::project {

namespace {

/// Field ids of a script block: the source the editor kept, the size of the
/// byte code and the byte code itself.
constexpr u32 kStoredSource = 21;
constexpr u32 kByteCode = 23;

/// Fields a name is read from, in the order they are tried: the records of
/// the campaign carry it in 2, the debug commands in 21 - the field the main
/// asset list uses for a display name.
constexpr u32 kNameFields[] = {2, 21};

/// How deep a chunk may sit below a top level item. The branches of the
/// system pack reach six levels; the bound only keeps a damaged file from
/// walking forever.
constexpr int kMaxDepth = 16;

/// What a span holds, read the way the structure of these files is read
/// everywhere: a list first, a record when the bytes are none of one.
struct Level
{
    container::List list;
    std::array<u8, 4> flag{};
    bool record = false;
    bool valid = false;
};

Level levelAt(ByteSpan file, Span span)
{
    Level level;
    if (std::optional<container::List> list = container::parseList(file, span); list && !list->empty()) {
        level.list = std::move(*list);
        level.valid = true;
        return level;
    }
    if (span.size() > 5) {
        if (std::optional<container::Record> parsed = container::parseRecord(file, span);
            parsed && !parsed->list.empty()) {
            level.flag = parsed->flag;
            level.list = std::move(parsed->list);
            level.record = true;
            level.valid = true;
        }
    }
    return level;
}

/// The source of a script block: an i32 line count and that many length
/// prefixed lines, joined with newlines. The same shape a map record uses.
std::string storedSource(ByteSpan file, const container::Entry& entry)
{
    std::string out;
    try {
        ByteReader r = container::readerFor(file, entry);
        const i32 lines = r.i32v();
        if (lines < 0) {
            return {};
        }
        for (i32 i = 0; i < lines; ++i) {
            const i32 length = r.i32v();
            if (length < 0) {
                break;
            }
            const ByteSpan raw = r.bytes(static_cast<u64>(length));
            if (i != 0) {
                out += '\n';
            }
            out += str::utf8FromFileBytes(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()));
        }
    } catch (const ReadError&) {
        return out; // a source cut short is still worth what was read
    }
    return out;
}

/// The deepest record holding `offset`, and the field path down to it.
struct Owner
{
    std::string path;
    std::array<u8, 4> flag{};
    Span span;
    bool found = false;
};

Owner ownerOf(ByteSpan file, Span item, u32 itemId, u64 offset)
{
    Owner owner;
    std::string path = std::to_string(itemId);
    Span span = item;
    for (int depth = 0; depth < kMaxDepth; ++depth) {
        const Level level = levelAt(file, span);
        if (!level.valid) {
            break;
        }
        if (level.record) {
            owner = Owner{path, level.flag, span, true};
        }
        const container::Entry* next = nullptr;
        for (const container::Entry& entry : level.list.entries) {
            if (entry.data.contains(offset)) {
                next = &entry;
                break;
            }
        }
        if (next == nullptr) {
            break;
        }
        path += "/" + std::to_string(next->id);
        span = next->data;
    }
    return owner;
}

std::string nameOf(ByteSpan file, const container::List& list)
{
    for (const u32 id : kNameFields) {
        const container::Entry* entry = list.find(id);
        if (entry == nullptr || entry->size() < 5) {
            continue;
        }
        try {
            std::string name = container::readLengthString(file, *entry);
            if (!name.empty()) {
                return name;
            }
        } catch (const ReadError&) {
            // a field of another shape carries no name; try the next one
        }
    }
    return {};
}

} // namespace

std::vector<RecordChunk> recordChunks(ByteSpan record)
{
    std::vector<RecordChunk> out;
    for (const Span& found : script::findChunks(record)) {
        RecordChunk chunk;
        chunk.span = found;
        // down to the block the chunk sits in: the path of fields inside the
        // record names it, and field 21 of that block keeps the source
        Span node{0, record.size()};
        std::string path;
        for (int depth = 0; depth < kMaxDepth; ++depth) {
            const Level level = levelAt(record, node);
            if (!level.valid) {
                break;
            }
            const container::Entry* next = nullptr;
            for (const container::Entry& entry : level.list.entries) {
                if (entry.data.contains(found.offset)) {
                    next = &entry;
                    break;
                }
            }
            if (next == nullptr) {
                break;
            }
            if (next->id == kByteCode) {
                if (const container::Entry* source = level.list.find(kStoredSource); source != nullptr) {
                    chunk.stored = storedSource(record, *source);
                    chunk.storedSpan = source->data;
                }
                // the span of findChunks runs to the next signature; the field
                // says where the byte code really ends
                chunk.span.end = std::min(chunk.span.end, next->data.end);
                break;
            }
            if (!path.empty()) {
                path += '/';
            }
            path += std::to_string(next->id);
            node = next->data;
        }
        chunk.path = std::move(path);
        out.push_back(std::move(chunk));
    }
    return out;
}

std::vector<PackScriptRecord> packScriptRecords(const container::Pack& pack)
{
    std::vector<PackScriptRecord> out;
    const ByteSpan bytes = pack.bytes();
    for (const container::Entry& item : pack.topList().entries) {
        // the records of the main list and of the namespaces are assets of
        // their own already; only a branch the record walk misses is looked at
        if (item.id == container::packItem::kRecords || !pack.recordsOf(item.id).empty()) {
            continue;
        }
        const ByteSpan branch =
            bytes.subspan(static_cast<size_t>(item.data.offset), static_cast<size_t>(item.data.size()));
        for (const Span& chunk : script::findChunks(branch)) {
            const u64 offset = item.data.offset + chunk.offset;
            const Owner owner = ownerOf(bytes, item.data, item.id, offset);
            if (!owner.found) {
                continue;
            }
            const auto same = std::find_if(out.begin(), out.end(),
                                           [&](const PackScriptRecord& record) { return record.path == owner.path; });
            if (same != out.end()) {
                ++same->chunks;
                continue;
            }
            PackScriptRecord record;
            record.path = owner.path;
            record.flag = owner.flag;
            record.span = owner.span;
            record.chunks = 1;
            if (const std::optional<container::Record> parsed = container::parseRecord(bytes, owner.span)) {
                record.name = nameOf(bytes, parsed->list);
            }
            out.push_back(std::move(record));
        }
    }
    return out;
}

std::optional<PackScriptRecord> packScriptRecordAt(const container::Pack& pack, std::string_view path)
{
    const Span span = packSpanAt(pack, path);
    if (span.empty()) {
        return std::nullopt;
    }
    const std::optional<container::Record> parsed = container::parseRecord(pack.bytes(), span);
    if (!parsed || parsed->list.empty()) {
        return std::nullopt;
    }
    PackScriptRecord record;
    record.path = std::string(path);
    record.flag = parsed->flag;
    record.name = nameOf(pack.bytes(), parsed->list);
    record.span = span;
    record.chunks =
        script::findChunks(pack.bytes().subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size())))
            .size();
    return record;
}

std::optional<PackScriptRecord> findPackScriptRecord(const container::Pack& pack, std::string_view selector)
{
    if (selector.empty()) {
        return std::nullopt;
    }
    if (std::optional<PackScriptRecord> byPath = packScriptRecordAt(pack, selector)) {
        return byPath;
    }
    for (PackScriptRecord& record : packScriptRecords(pack)) {
        if (str::iequals(record.name, selector)) {
            return std::move(record);
        }
    }
    return std::nullopt;
}

std::string scriptChunkKey(std::string_view path)
{
    return std::string(kScriptChunkPrefix) + std::string(path);
}

std::string_view scriptChunkPath(std::string_view chunk)
{
    return chunk.starts_with(kScriptChunkPrefix) ? chunk.substr(kScriptChunkPrefix.size()) : std::string_view{};
}

Span packSpanAt(const container::Pack& pack, std::string_view path)
{
    const ByteSpan bytes = pack.bytes();
    Span span{0, bytes.size()};
    const container::List* list = &pack.topList();
    std::optional<container::List> held;
    size_t position = 0;
    while (position <= path.size()) {
        const size_t slash = path.find('/', position);
        const std::string_view segment = path.substr(position, slash - position);
        if (segment.empty() || segment.find_first_not_of("0123456789") != std::string_view::npos) {
            return {};
        }
        u32 id = 0;
        for (const char c : segment) {
            id = id * 10 + static_cast<u32>(c - '0');
        }
        const container::Entry* entry = list->find(id);
        if (entry == nullptr) {
            return {};
        }
        span = entry->data;
        if (slash == std::string_view::npos) {
            return span;
        }
        position = slash + 1;
        Level level = levelAt(bytes, span);
        if (!level.valid) {
            return {};
        }
        held = std::move(level.list);
        list = &*held;
    }
    return {};
}

} // namespace th::project
