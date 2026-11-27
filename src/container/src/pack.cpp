#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/core/fence.hpp>
#include <th/core/file.hpp>

#include <algorithm>
#include <cstring>
#include <map>

namespace th::container {

bool hasFileTail(ByteSpan file)
{
    if (file.size() < FileTail::kSize) {
        return false;
    }
    u32 first = 0;
    u32 second = 0;
    std::memcpy(&first, file.data() + file.size() - FileTail::kSize, sizeof(first));
    std::memcpy(&second, file.data() + file.size() - FileTail::kSize + sizeof(first), sizeof(second));
    return first == FileTail::kFirstMarker && second == FileTail::kSecondMarker;
}

u64 listsEnd(ByteSpan file)
{
    return hasFileTail(file) ? file.size() - FileTail::kSize : file.size();
}

Result<Pack> Pack::open(const std::filesystem::path& path)
{
    // the one place a file is mapped; a fenced run maps none outside its folders
    if (Status fenced = file::mayRead(path); !fenced) {
        return fenced.error();
    }
    Result<file::MappedFile> mapped = file::MappedFile::open(path);
    if (!mapped) {
        return mapped.error();
    }
    // a pack through the console compressor opens as the pack inside it,
    // which has to be built in memory; the mapping of the file goes away
    if (isPackedPack(mapped->bytes())) {
        Result<Bytes> unpacked = unpackPack(mapped->bytes());
        if (!unpacked) {
            return unpacked.error();
        }
        return fromMemory(std::move(*unpacked), path);
    }
    Pack pack;
    pack.m_path = path;
    pack.m_mapped = std::move(*mapped);
    pack.m_view = pack.m_mapped.bytes();
    if (Status status = pack.parseHeader(); !status) {
        return status.error();
    }
    return pack;
}

Result<Pack> Pack::fromMemory(Bytes data, std::filesystem::path path)
{
    if (isPackedPack(data)) {
        Result<Bytes> unpacked = unpackPack(data);
        if (!unpacked) {
            return unpacked.error();
        }
        data = std::move(*unpacked);
    }
    Pack pack;
    pack.m_path = std::move(path);
    pack.m_owned = std::move(data);
    pack.m_view = pack.m_owned;
    if (Status status = pack.parseHeader(); !status) {
        return status.error();
    }
    return pack;
}

Status Pack::parseHeader()
{
    if (m_view.size() < PackHeader::kSize + 1) {
        return Error("file is too small to be a resource pack");
    }
    try {
        ByteReader r(m_view);
        if (r.fixedString(4) != "RPK") {
            return Error("missing RPK signature");
        }
        m_header.version = r.u16v();
        m_header.tag = r.u16v();
        m_header.packId = r.u32v();
        m_header.payloadSize = r.u32v();
        r.seek(PackHeader::kTitleOffset);
        m_header.title = r.fixedString(PackHeader::kTitleSize);
    } catch (const ReadError& e) {
        return Error(std::string("bad pack header: ") + e.what());
    }

    // the top list ends where the tail starts; a pack built in memory without
    // a tail runs to its end
    std::optional<List> top = parseList(m_view, Span{PackHeader::kSize, listsEnd(m_view)});
    if (!top) {
        return Error("the top level list of the pack is malformed");
    }
    m_top = std::move(*top);
    return Status::success();
}

std::vector<AssetRecord> recordsInItem(ByteSpan file, const Entry& item)
{
    std::vector<AssetRecord> out;
    std::optional<List> outer = parseList(file, item);
    if (!outer) {
        return out;
    }
    // item 26 -> list { [1] -> list of records }
    // namespaces -> list { 20 number, 21 -> list { [1] -> list of records }, 30 ... }
    if (outer->has(20) && outer->has(21)) {
        const Entry* records = outer->find(21);
        outer = parseList(file, *records);
        if (!outer) {
            return out;
        }
    } else if (item.id != packItem::kRecords) {
        // other top level items (tables, editor data) are not record namespaces
        return out;
    }
    for (const Entry& wrapper : outer->entries) {
        std::optional<List> records = parseList(file, wrapper);
        if (!records) {
            continue;
        }
        out.reserve(out.size() + records->size());
        for (const Entry& e : records->entries) {
            std::optional<Record> record = parseRecord(file, e);
            if (!record) {
                continue;
            }
            AssetRecord ar;
            ar.span = e.data;
            try {
                if (const Entry* chunk = record->list.find(20)) {
                    ar.chunk = readLengthString(file, *chunk);
                }
                if (const Entry* name = record->list.find(21)) {
                    ar.name = readLengthString(file, *name);
                }
            } catch (const ReadError&) {
                // records without string fields (raw data blocks) are still listed
            }
            ar.record = std::move(*record);
            out.push_back(std::move(ar));
        }
    }
    return out;
}

std::vector<AssetRecord> Pack::recordsIn(const Entry& entry) const
{
    return recordsInItem(m_view, entry);
}

const std::vector<AssetRecord>& Pack::assetRecords() const
{
    return cachedRecordsOf(packItem::kRecords);
}

const std::vector<AssetRecord>& Pack::recordsOf(u32 itemId) const
{
    return cachedRecordsOf(itemId);
}

const std::vector<AssetRecord>& Pack::cachedRecordsOf(u32 itemId) const
{
    std::lock_guard<std::mutex> lock(m_cache->mutex);
    return recordsLocked(itemId);
}

// m_cache->mutex must be held. Entries are only ever added, never changed, so
// the returned reference stays valid after the lock is released.
const std::vector<AssetRecord>& Pack::recordsLocked(u32 itemId) const
{
    auto cached = m_cache->records.find(itemId);
    if (cached != m_cache->records.end()) {
        return cached->second;
    }
    std::vector<AssetRecord> out;
    for (const Entry* entry : m_top.findAll(itemId)) {
        std::vector<AssetRecord> part = recordsIn(*entry);
        out.insert(out.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
    }
    return m_cache->records.emplace(itemId, std::move(out)).first->second;
}

const AssetRecord* Pack::findRecord(std::string_view chunk) const
{
    std::lock_guard<std::mutex> lock(m_cache->mutex);
    const std::vector<AssetRecord>& records = recordsLocked(packItem::kRecords);
    if (!m_cache->chunkIndex) {
        std::unordered_map<std::string, size_t> index;
        index.reserve(records.size());
        for (size_t i = 0; i < records.size(); ++i) {
            if (!records[i].chunk.empty()) {
                index.emplace(records[i].chunk, i);
            }
        }
        m_cache->chunkIndex = std::move(index);
    }
    auto found = m_cache->chunkIndex->find(std::string(chunk));
    if (found == m_cache->chunkIndex->end()) {
        return nullptr;
    }
    return &records[found->second];
}

ByteSpan Pack::recordBytes(const AssetRecord& record) const
{
    const Span& span = record.span;
    if (span.offset > span.end || span.end > m_view.size()) {
        throw ReadError("record span outside the pack buffer");
    }
    return bytes().subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size()));
}

std::vector<std::pair<std::string, size_t>> Pack::recordHistogram() const
{
    std::map<std::string, size_t> counts;
    for (const AssetRecord& ar : assetRecords()) {
        ++counts[ar.record.flagText()];
    }
    std::vector<std::pair<std::string, size_t>> out(counts.begin(), counts.end());
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    return out;
}

std::optional<AssetRecord> recordAtOrByChunk(const Pack& pack, Span span, std::string_view chunk)
{
    const ByteSpan file = pack.bytes();
    const std::optional<Record> stored =
        span.end <= file.size() && span.size() > 4 ? parseRecord(file, span) : std::nullopt;
    const Entry* field = stored ? stored->list.find(20) : nullptr;
    // whatever lies at a stale span now may hold no text in its field 20
    try {
        if (field != nullptr && readLengthString(file, *field) == chunk) {
            const Entry* name = stored->list.find(21);
            return AssetRecord{*stored, std::string(chunk), name ? readLengthString(file, *name) : std::string(), span};
        }
    } catch (const ReadError&) {
    }
    for (const Entry& item : pack.topList().entries) {
        for (AssetRecord& record : recordsInItem(file, item)) {
            if (record.chunk == chunk) {
                return std::move(record);
            }
        }
    }
    return std::nullopt;
}

} // namespace th::container
