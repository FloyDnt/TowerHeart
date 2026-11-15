#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/address.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_scripts.hpp>

#include <algorithm>

namespace th::lab {

namespace {

/// Parses the record in `span` when the bytes hold one; a range that is not a
/// record (a whole file, an arbitrary window) simply carries no record.
void attachRecord(Target& target)
{
    if (target.span.size() > 5) {
        target.record = container::parseRecord(target.bytes(), target.span);
        if (target.record && target.record->list.empty()) {
            target.record.reset();
        }
    }
}

std::filesystem::path underRoot(const std::filesystem::path& root, const std::filesystem::path& relative)
{
    return relative.is_absolute() ? relative : root / relative;
}

} // namespace

std::optional<container::AssetRecord> recordByChunk(ByteSpan pack, const container::List& top, std::string_view chunk)
{
    const auto search = [&](const container::Entry& item) -> std::optional<container::AssetRecord> {
        for (container::AssetRecord& record : container::recordsInItem(pack, item)) {
            if (record.chunk == chunk) {
                return std::move(record);
            }
        }
        return std::nullopt;
    };
    for (const container::Entry* item : top.findAll(container::packItem::kRecords)) {
        if (std::optional<container::AssetRecord> found = search(*item)) {
            return found;
        }
    }
    // every top level item but the five with a meaning of their own
    for (const container::Entry& item : top.entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kRecords ||
            item.id == container::packItem::kEditorXml) {
            continue;
        }
        if (std::optional<container::AssetRecord> found = search(item)) {
            return found;
        }
    }
    return std::nullopt;
}

std::optional<container::AssetRecord> recordOfKey(const container::Pack& pack, std::string_view chunk)
{
    const std::string_view path = project::scriptChunkPath(chunk);
    if (path.empty()) {
        return recordByChunk(pack.bytes(), pack.topList(), chunk);
    }
    const std::optional<project::PackScriptRecord> script = project::packScriptRecordAt(pack, path);
    if (!script) {
        return std::nullopt;
    }
    container::AssetRecord out;
    out.record = container::parseRecord(pack.bytes(), script->span).value_or(container::Record{});
    out.chunk = std::string(chunk);
    out.name = script->name;
    out.span = script->span;
    return out;
}

std::string Target::label() const
{
    const std::string name = file::toUtf8(address.file.filename());
    if (!address.chunk.empty()) {
        return name + "|" + address.chunk;
    }
    return name + "@" + std::to_string(span.offset);
}

std::string Target::flagText() const
{
    return record ? record->flagText() : std::string();
}

Result<RecordAddress> addressOf(const project::Catalog& catalog, const AssetRef& ref)
{
    const project::AssetEntry* entry = catalog.find(ref);
    if (!entry) {
        return Error("no asset of the catalog carries the key " + ref.toString());
    }
    RecordAddress address;
    address.file = entry->file;
    address.chunk = entry->chunk;
    address.name = entry->name;
    address.span = Span{entry->offset, entry->offset + entry->size};
    return address;
}

Result<Target> open(const RecordAddress& address)
{
    Result<Bytes> data = file::readAll(address.file);
    if (!data) {
        return data.error();
    }
    Target target;
    target.address = address;
    target.data = std::move(*data);
    target.span = address.span;
    if (target.span.end == 0 || target.span.end > target.data.size()) {
        target.span.end = target.data.size();
    }
    attachRecord(target);
    return target;
}

Result<Target> openKey(const std::filesystem::path& root, std::string_view key)
{
    const AssetRef ref = AssetRef::fromString(key);
    const std::filesystem::path path = underRoot(root, ref.file);
    if (ref.chunk.empty()) {
        return openFile(path, std::nullopt, std::nullopt);
    }

    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    if (container::isPackedPack(*data)) {
        Result<Bytes> unpacked = container::unpackPack(*data);
        if (!unpacked) {
            return unpacked.error();
        }
        data = std::move(*unpacked);
    }
    // the pack takes the buffer over, so the target keeps its own copy of it;
    // one copy costs less than reading the file a second time
    Bytes own = *data;
    Result<container::Pack> pack = container::Pack::fromMemory(std::move(*data), path);
    if (!pack) {
        return pack.error();
    }
    const std::optional<container::AssetRecord> record = recordOfKey(*pack, ref.chunk);
    if (!record) {
        return Error("no record with the chunk " + ref.chunk + " in " + file::toUtf8(path.filename()));
    }

    Target target;
    target.address.file = path;
    target.address.chunk = record->chunk;
    target.address.name = record->name;
    target.address.span = record->span;
    target.data = std::move(own);
    target.span = record->span;
    attachRecord(target);
    return target;
}

Result<Target> openFile(const std::filesystem::path& path, std::optional<u64> offset, std::optional<u64> end)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    // a pack through the console compressor is read as the pack inside it;
    // offsets and the end then count in those bytes
    if (container::isPackedPack(*data)) {
        Result<Bytes> unpacked = container::unpackPack(*data);
        if (!unpacked) {
            return unpacked.error();
        }
        data = std::move(*unpacked);
    }
    Target target;
    target.address.file = path;
    target.data = std::move(*data);
    target.span.offset = offset.value_or(0);
    target.span.end = end.value_or(target.data.size());
    if (target.span.offset > target.data.size()) {
        return Error(str::format("offset {} is past the end of {} ({} bytes)", target.span.offset,
                                 file::toUtf8(path.filename()), target.data.size()));
    }
    target.span.end = std::min<u64>(target.span.end, target.data.size());
    target.address.span = target.span;
    // a whole file is not a record; a window the caller cut out may well be one
    if (offset || end) {
        attachRecord(target);
    }
    return target;
}

} // namespace th::lab
