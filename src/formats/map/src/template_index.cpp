#include <th/container/pack.hpp>
#include <th/core/byte_reader.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/map/template_index.hpp>

#include <algorithm>
#include <optional>
#include <set>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace th::map {

namespace {

using container::AssetRecord;
using container::Entry;
using container::List;

/// Fields of a template record. The record shares its first fields with the
/// map entities; the rest depends on the family.
namespace templateField {
inline constexpr u32 kChunk = 20;
inline constexpr u32 kName = 21;
inline constexpr u32 kGlobalId = 22;
inline constexpr u32 kItemModel = 30;
inline constexpr u32 kModel = 31;
inline constexpr u32 kViewDistance = 33;
inline constexpr u32 kFadeDistance = 34;
inline constexpr u32 kScaleMin = 36;
inline constexpr u32 kScaleMax = 37;
inline constexpr u32 kStructureModel = 50;
inline constexpr u32 kSpawnerModel = 67;
inline constexpr u32 kStates = 70;     // structures, props: the entries 40 to 47 and 60
inline constexpr u32 kFirstState = 40; // state n is the entry 40 + n
inline constexpr u32 kStateModel = 42; // of an entry: {20 chunk, 21 name}
inline constexpr u32 kLightBlock = 70; // point lights: the light block
} // namespace templateField

/// The class of a point light template.
inline constexpr std::array<u8, 4> kPointLightTemplateClass = {7, 33, 70, 0};

/// Third flag byte of a template record. The other records of the namespace
/// items (effects, editor side actions) carry other values.
inline constexpr u8 kTemplateFlag = 70;

/// The fields that may name the drawable record, most specific first: items
/// keep it in 30, spawners in 67, structures in 50, everything else in 31
/// with 30 as a fallback. Logic templates name no model at all. A zero ends
/// the list.
std::array<u32, 2> modelFieldsOf(EntityFamily family)
{
    switch (family) {
    case EntityFamily::Item: return {templateField::kItemModel, 0};
    case EntityFamily::Spawner: return {templateField::kSpawnerModel, 0};
    case EntityFamily::Structure: return {templateField::kStructureModel, 0};
    case EntityFamily::LightOrZone:
    case EntityFamily::DestructibleProp: return {templateField::kModel, templateField::kItemModel};
    case EntityFamily::Object: return {templateField::kModel, 0};
    default: return {0, 0};
    }
}

/// 33/34 are distances and 36/37 a random scale range only in these two
/// families; the same field ids hold small integers elsewhere (a structure
/// stores 0x101 in 33, an item stores it in 36).
bool carriesDistances(EntityFamily family)
{
    return family == EntityFamily::Object || family == EntityFamily::DestructibleProp;
}

/// A template names its drawable record as "[<namespace>]OBJ\<index>"; only
/// those records of the main asset list are worth indexing by chunk here.
bool isModelChunk(const std::string& chunk)
{
    return chunk.find("]OBJ\\") != std::string::npos;
}

std::string stringField(ByteSpan data, const List& list, u32 id)
{
    const Entry* e = list.find(id);
    if (!e) {
        return {};
    }
    try {
        return container::readLengthString(data, *e);
    } catch (const ReadError&) {
        return {};
    }
}

std::optional<f32> floatField(ByteSpan data, const List& list, u32 id)
{
    const Entry* e = list.find(id);
    if (!e || e->size() != 4) {
        return std::nullopt;
    }
    try {
        return container::readF32(data, *e);
    } catch (const ReadError&) {
        return std::nullopt;
    }
}

/// What one pack contributes. Both the fresh pass and the cache produce it,
/// so the two paths stay interchangeable.
struct PackScan
{
    u32 packId = 0;
    size_t namespaceRecords = 0;
    size_t templateRecords = 0;            // of those, the ones flagged as templates
    std::vector<ObjectTemplate> templates; // in pack order, sourceFile filled by the caller
    std::vector<std::string> modelChunks;  // drawable records of the main asset list
};

void readModel(ByteSpan data, const List& fields, ObjectTemplate& out)
{
    for (const u32 field : modelFieldsOf(out.family())) {
        if (field == 0) {
            break;
        }
        const Entry* e = fields.find(field);
        if (!e) {
            continue;
        }
        std::optional<List> sub = container::parseList(data, *e);
        if (!sub) {
            continue;
        }
        std::string chunk = stringField(data, *sub, templateField::kChunk);
        if (chunk.empty() || chunk.front() != '[') {
            continue;
        }
        out.modelChunk = std::move(chunk);
        out.modelName = stringField(data, *sub, templateField::kName);
        return;
    }
}

/// Field 42 of the entry of one state, when the entry is a list holding one.
TemplateState stateLink(ByteSpan data, const Entry& state)
{
    TemplateState out;
    const std::optional<List> fields = container::parseList(data, state);
    const Entry* link = fields ? fields->find(templateField::kStateModel) : nullptr;
    if (link == nullptr) {
        return out;
    }
    // one zero byte when the state names no model
    const std::optional<List> sub = container::parseList(data, *link);
    if (!sub) {
        return out;
    }
    out.chunk = stringField(data, *sub, templateField::kChunk);
    if (!out.chunk.empty() && out.chunk.front() != '[') {
        out.chunk.clear();
    }
    out.name = stringField(data, *sub, templateField::kName);
    return out;
}

void readDistances(ByteSpan data, const List& fields, ObjectTemplate& out)
{
    if (!carriesDistances(out.family())) {
        return;
    }
    out.viewDistance = floatField(data, fields, templateField::kViewDistance).value_or(0.0f);
    out.fadeDistance = floatField(data, fields, templateField::kFadeDistance).value_or(0.0f);
    // both ends or neither: a lone end, and the 0 the editor leaves behind,
    // say nothing about the range
    const std::optional<f32> min = floatField(data, fields, templateField::kScaleMin);
    const std::optional<f32> max = floatField(data, fields, templateField::kScaleMax);
    if (min && max && *min > 0 && *max >= *min) {
        out.scaleMin = *min;
        out.scaleMax = *max;
    }
}

/// The template a namespace record of class (x,y,70,z) is; none for one
/// without a global id.
std::optional<ObjectTemplate> templateOf(ByteSpan data, const AssetRecord& record)
{
    const List& fields = record.record.list;
    const Entry* idField = fields.find(templateField::kGlobalId);
    if (!idField || idField->size() < 4) {
        return std::nullopt;
    }
    ObjectTemplate entry;
    try {
        entry.id = container::readU32(data, *idField);
    } catch (const ReadError&) {
        return std::nullopt;
    }
    entry.flag = record.record.flag;
    entry.chunk = record.chunk;
    entry.name = record.name;
    readModel(data, fields, entry);
    readDistances(data, fields, entry);
    if (entry.family() == EntityFamily::Structure || entry.family() == EntityFamily::DestructibleProp) {
        entry.states = readTemplateStates(data, fields);
    }
    if (const Entry* block = fields.find(templateField::kLightBlock);
        block != nullptr && entry.flag == kPointLightTemplateClass) {
        const ByteSpan bytes = data.subspan(static_cast<size_t>(block->offset()), static_cast<size_t>(block->size()));
        entry.lightBlock.assign(bytes.begin(), bytes.end());
    }
    return entry;
}

/// Reads the namespace records and the drawable chunks of one pack. A pack
/// that fails to open is logged and contributes nothing; it was readable when
/// the caller listed it, so this is a change on disk, not a reason to fail.
PackScan scanPack(const std::filesystem::path& file)
{
    PackScan out;
    Result<container::Pack> pack = container::Pack::open(file);
    if (!pack) {
        log::warning("templates", "{}: {}", file::toUtf8(file), pack.error().message);
        return out;
    }
    out.packId = pack->header().packId;
    const ByteSpan data = pack->bytes();

    std::vector<u32> namespaces;
    for (const Entry& item : pack->topList().entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kRecords ||
            item.id == container::packItem::kEditorXml) {
            continue;
        }
        if (std::find(namespaces.begin(), namespaces.end(), item.id) == namespaces.end()) {
            namespaces.push_back(item.id);
        }
    }

    for (const u32 item : namespaces) {
        for (const AssetRecord& record : pack->recordsOf(item)) {
            ++out.namespaceRecords;
            if (record.record.flag[2] != kTemplateFlag) {
                continue;
            }
            ++out.templateRecords;
            if (std::optional<ObjectTemplate> entry = templateOf(data, record)) {
                out.templates.push_back(std::move(*entry));
            }
        }
    }

    for (const AssetRecord& record : pack->assetRecords()) {
        if (isModelChunk(record.chunk)) {
            out.modelChunks.push_back(record.chunk);
        }
    }
    return out;
}

constexpr u8 kCacheMagic[4] = {'T', 'H', 'T', 'I'};

struct CachedFile
{
    u64 size = 0;
    u64 mtime = 0;
    PackScan scan;
};

using CacheMap = std::unordered_map<std::string, CachedFile>;

/// One template of the cache, the fields in the order writeCachedTemplate puts
/// them. False for a count of states no template stores.
bool readCachedTemplate(ByteReader& r, ObjectTemplate& entry)
{
    entry.id = r.u32v();
    for (u8& flag : entry.flag) {
        flag = r.u8v();
    }
    entry.chunk = r.lengthString();
    entry.name = r.lengthString();
    entry.modelChunk = r.lengthString();
    entry.modelName = r.lengthString();
    entry.viewDistance = r.f32v();
    entry.fadeDistance = r.f32v();
    entry.scaleMin = r.f32v();
    entry.scaleMax = r.f32v();
    const u8 states = r.u8v();
    if (states != 0 && states != kTemplateStateCount) {
        return false;
    }
    entry.states.resize(states);
    for (TemplateState& state : entry.states) {
        state.chunk = r.lengthString();
        state.name = r.lengthString();
    }
    const ByteSpan block = r.bytes(r.u32v());
    entry.lightBlock.assign(block.begin(), block.end());
    return true;
}

void writeCachedTemplate(ByteWriter& w, const ObjectTemplate& entry)
{
    w.u32v(entry.id);
    w.bytes(entry.flag.data(), entry.flag.size());
    w.lengthString(entry.chunk);
    w.lengthString(entry.name);
    w.lengthString(entry.modelChunk);
    w.lengthString(entry.modelName);
    w.f32v(entry.viewDistance);
    w.f32v(entry.fadeDistance);
    w.f32v(entry.scaleMin);
    w.f32v(entry.scaleMax);
    w.u8v(static_cast<u8>(entry.states.size()));
    for (const TemplateState& state : entry.states) {
        w.lengthString(state.chunk);
        w.lengthString(state.name);
    }
    w.u32v(static_cast<u32>(entry.lightBlock.size()));
    w.bytes(ByteSpan(entry.lightBlock));
}

/// Loads the cache written by a previous run. Damage of any kind answers with
/// an empty map: the caller then pays for a full pass, which is always correct.
bool readCache(const std::filesystem::path& path, CacheMap& out)
{
    Result<Bytes> raw = file::readAll(path);
    if (!raw) {
        return false;
    }
    CacheMap files;
    try {
        ByteReader r(*raw);
        for (const u8 c : kCacheMagic) {
            if (r.u8v() != c) {
                return false;
            }
        }
        if (r.u32v() != kTemplateIndexCacheVersion) {
            return false;
        }

        const u32 fileCount = r.u32v();
        for (u32 i = 0; i < fileCount; ++i) {
            std::string name = r.lengthString();
            CachedFile cached;
            cached.size = r.u64v();
            cached.mtime = r.u64v();
            cached.scan.packId = r.u32v();
            cached.scan.namespaceRecords = static_cast<size_t>(r.u32v());
            cached.scan.templateRecords = static_cast<size_t>(r.u32v());

            const u32 templateCount = r.u32v();
            cached.scan.templates.reserve(std::min<size_t>(templateCount, 4096));
            for (u32 t = 0; t < templateCount; ++t) {
                ObjectTemplate entry;
                if (!readCachedTemplate(r, entry)) {
                    return false;
                }
                cached.scan.templates.push_back(std::move(entry));
            }

            const u32 chunkCount = r.u32v();
            cached.scan.modelChunks.reserve(std::min<size_t>(chunkCount, 4096));
            for (u32 c = 0; c < chunkCount; ++c) {
                cached.scan.modelChunks.push_back(r.lengthString());
            }
            files.emplace(std::move(name), std::move(cached));
        }
    } catch (const ReadError&) {
        return false;
    }
    out = std::move(files);
    return true;
}

/// Writes the cache through a temporary file so a run that dies halfway leaves
/// the previous cache intact instead of a half written one.
Status writeCache(const std::filesystem::path& path, const std::vector<const ContentFile*>& files,
                  const std::vector<PackScan>& scans)
{
    ByteWriter w;
    w.bytes(kCacheMagic, sizeof(kCacheMagic));
    w.u32v(kTemplateIndexCacheVersion);

    w.u32v(static_cast<u32>(files.size()));
    for (size_t i = 0; i < files.size(); ++i) {
        w.lengthString(file::toUtf8(files[i]->relative));
        w.u64v(files[i]->size);
        w.u64v(files[i]->mtime);
        w.u32v(scans[i].packId);
        w.u32v(static_cast<u32>(scans[i].namespaceRecords));
        w.u32v(static_cast<u32>(scans[i].templateRecords));

        w.u32v(static_cast<u32>(scans[i].templates.size()));
        for (const ObjectTemplate& entry : scans[i].templates) {
            writeCachedTemplate(w, entry);
        }

        w.u32v(static_cast<u32>(scans[i].modelChunks.size()));
        for (const std::string& chunk : scans[i].modelChunks) {
            w.lengthString(chunk);
        }
    }

    if (Status s = file::ensureDirectory(path.parent_path()); !s) {
        return s;
    }
    std::filesystem::path temp = path;
    temp += ".tmp";
    if (Status s = file::writeAll(temp, w.buffer()); !s) {
        return s;
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return Error("cannot replace " + file::toUtf8(path) + ": " + ec.message());
    }
    return Status::success();
}

} // namespace

std::vector<TemplateState> readTemplateStates(ByteSpan data, const List& fields)
{
    const Entry* field = fields.find(templateField::kStates);
    const std::optional<List> list = field ? container::parseList(data, *field) : std::nullopt;
    if (!list) {
        return {};
    }
    std::vector<TemplateState> states(kTemplateStateCount);
    bool listed = false;
    for (size_t n = 0; n < kTemplateStateCount; ++n) {
        const Entry* state = list->find(templateField::kFirstState + static_cast<u32>(n));
        if (state != nullptr) {
            states[n] = stateLink(data, *state);
            listed = true;
        }
    }
    // the other structure classes keep other lists in 70 ({1 -> ...}, {20, 21})
    return listed ? states : std::vector<TemplateState>{};
}

std::string stateModel(const ObjectTemplate& tpl, int state)
{
    if (state < 0 || static_cast<size_t>(state) >= tpl.states.size()) {
        return {};
    }
    const std::string& own = tpl.states[static_cast<size_t>(state)].chunk;
    const std::string& chunk = own.empty() ? tpl.modelChunk : own;
    return chunk == kStateStandIn ? std::string() : chunk;
}

bool listsStates(const ObjectTemplate& tpl)
{
    if (tpl.family() != EntityFamily::DestructibleProp) {
        return tpl.hasStates();
    }
    return std::any_of(tpl.states.begin(), tpl.states.end(),
                       [](const TemplateState& state) { return !state.chunk.empty() || !state.name.empty(); });
}

const ObjectTemplate* TemplateIndex::find(u32 id) const
{
    auto it = m_templates.find(id);
    return it == m_templates.end() ? nullptr : &it->second;
}

void TemplateIndex::takeTemplates(std::vector<ObjectTemplate>& templates, const std::filesystem::path& path,
                                  std::set<u32>& duplicated, std::set<u32>& disagreed)
{
    for (ObjectTemplate& entry : templates) {
        const u32 id = entry.id;
        const std::string model = entry.modelChunk;
        entry.sourceFile = path;
        const auto [kept, inserted] = m_templates.try_emplace(id, std::move(entry));
        if (inserted) {
            continue;
        }
        // a copy of a template an earlier pack already provided; the copies
        // often point at the pack's own copy of the geometry, which is why
        // the disagreement is counted rather than resolved here
        ++m_stats.duplicateRecords;
        duplicated.insert(id);
        if (kept->second.modelChunk != model) {
            disagreed.insert(id);
        }
        if (kept->second.flag != entry.flag) {
            m_otherClasses[id].push_back(std::move(entry));
        }
    }
}

std::vector<const ObjectTemplate*> TemplateIndex::otherClassesOf(u32 id) const
{
    std::vector<const ObjectTemplate*> out;
    const auto it = m_otherClasses.find(id);
    if (it != m_otherClasses.end()) {
        for (const ObjectTemplate& record : it->second) {
            out.push_back(&record);
        }
    }
    return out;
}

const std::vector<std::filesystem::path>& TemplateIndex::modelPacksOf(const std::string& chunk) const
{
    static const std::vector<std::filesystem::path> none;
    auto it = m_modelPacks.find(chunk);
    return it == m_modelPacks.end() ? none : it->second;
}

Result<TemplateIndex> TemplateIndex::build(const std::vector<ContentFile>& packs, const Progress& progress,
                                           const CancelToken* cancel)
{
    return buildImpl(packs, nullptr, progress, cancel);
}

Result<TemplateIndex> TemplateIndex::buildCached(const std::vector<ContentFile>& packs,
                                                 const std::filesystem::path& cacheFile, const Progress& progress,
                                                 const CancelToken* cancel)
{
    return buildImpl(packs, &cacheFile, progress, cancel);
}

Result<TemplateIndex> TemplateIndex::buildImpl(const std::vector<ContentFile>& packs,
                                               const std::filesystem::path* cacheFile, const Progress& progress,
                                               const CancelToken* cancel)
{
    // sorted by path so a global id, a model chunk or a pack id stored by
    // several packs is taken from the same one every run
    std::vector<const ContentFile*> files;
    files.reserve(packs.size());
    for (const ContentFile& pack : packs) {
        files.push_back(&pack);
    }
    std::sort(files.begin(), files.end(), [](const ContentFile* a, const ContentFile* b) { return a->path < b->path; });

    TemplateIndex index;
    CacheMap cache;
    if (cacheFile != nullptr) {
        index.m_cacheStats.loaded = readCache(*cacheFile, cache);
    }

    const size_t total = files.size();
    std::vector<PackScan> scans(total);
    for (size_t i = 0; i < total; ++i) {
        const ContentFile& cf = *files[i];
        if (cancel && cancel->cancelled()) {
            return Error("cancelled");
        }
        if (progress) {
            progress(i + 1, total, file::toUtf8(cf.relative));
        }

        // a file whose size and write time both still match the cached ones
        // cannot have changed since the cache was written
        const auto hit = cache.find(file::toUtf8(cf.relative));
        if (hit != cache.end() && hit->second.size == cf.size && hit->second.mtime == cf.mtime && cf.mtime != 0) {
            scans[i] = std::move(hit->second.scan);
            ++index.m_cacheStats.reused;
        } else {
            scans[i] = scanPack(cf.path);
            ++index.m_cacheStats.scanned;
        }
    }

    if (cacheFile != nullptr) {
        // nothing changed and nothing disappeared: the file on disk already holds this
        const bool cacheCurrent =
            index.m_cacheStats.loaded && index.m_cacheStats.scanned == 0 && cache.size() == index.m_cacheStats.reused;
        if (!cacheCurrent) {
            if (Status s = writeCache(*cacheFile, files, scans); !s) {
                log::warning("templates", "index cache: {}", s.error().message);
            }
        }
    }

    index.m_files.reserve(total);
    for (const ContentFile* cf : files) {
        index.m_files.push_back(cf->path);
    }

    std::set<u32> duplicated;
    std::set<u32> disagreed;
    for (size_t i = 0; i < total; ++i) {
        const std::filesystem::path& path = index.m_files[i];
        index.m_stats.namespaceRecords += scans[i].namespaceRecords;
        index.m_stats.templateRecords += scans[i].templateRecords;
        if (!index.m_packFiles.emplace(scans[i].packId, path).second) {
            ++index.m_stats.packIdCollisions;
        }
        index.takeTemplates(scans[i].templates, path, duplicated, disagreed);
    }
    index.m_stats.duplicateIds = duplicated.size();
    index.m_stats.modelDisagreements = disagreed.size();

    // every drawable record, not only the chunks the surviving templates name:
    // a copy that lost the dedup, and the lower detail levels a template lists
    // beside its model, are looked up by the same call
    for (size_t i = 0; i < total; ++i) {
        const std::filesystem::path& path = index.m_files[i];
        index.m_stats.modelRecords += scans[i].modelChunks.size();
        for (const std::string& chunk : scans[i].modelChunks) {
            std::vector<std::filesystem::path>& holders = index.m_modelPacks[chunk];
            if (holders.empty() || holders.back() != path) {
                holders.push_back(path);
            }
        }
    }

    log::info("templates", "{} templates of {} records in {} packs, {} of their model chunks found",
              index.m_templates.size(), index.m_stats.templateRecords, total, index.m_modelPacks.size());
    return index;
}

} // namespace th::map
