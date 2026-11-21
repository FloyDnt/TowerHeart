#include <th/container/pack.hpp>
#include <th/core/byte_reader.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_scripts.hpp>

#include <algorithm>
#include <chrono>
#include <system_error>
#include <unordered_map>

namespace th::project {

namespace {

/// Everything one content file contributes to the catalog. Both the fresh scan
/// and the cache produce it, so the two paths stay interchangeable.
struct FileScan
{
    std::vector<AssetEntry> assets;
    std::vector<PackSummary> packs; // one for a readable pack, none otherwise
    std::vector<std::string> warnings;
};

FileScan scanContentFile(const ContentFile& cf)
{
    FileScan out;
    if (cf.kind != ContentKind::ResourcePack) {
        AssetEntry entry;
        entry.file = cf.path;
        entry.name = file::toUtf8(cf.path.filename());
        entry.size = cf.size;
        entry.expansion = cf.expansion;
        entry.kind = classifyContentFile(cf);
        out.assets.push_back(std::move(entry));
        return out;
    }

    Result<container::Pack> pack = container::Pack::open(cf.path);
    if (!pack) {
        out.warnings.push_back(file::toUtf8(cf.relative) + ": " + pack.error().message);
        return out;
    }
    PackSummary summary;
    summary.file = cf.path;
    summary.title = pack->header().title;
    summary.packId = pack->header().packId;
    summary.version = pack->header().version;
    summary.fileSize = cf.size;
    for (const container::Entry& e : pack->topList().entries) {
        summary.topLevelItems.push_back(e.id);
    }

    const bool voicePack = file::extension(cf.path) == "pvp";
    for (const container::AssetRecord& record : pack->assetRecords()) {
        AssetEntry entry;
        entry.kind = classifyRecord(record.record.flag);
        if (entry.kind == AssetKind::Sound && voicePack) {
            entry.kind = AssetKind::Voice;
        }
        entry.name = record.name.empty() ? record.chunk : record.name;
        entry.chunk = record.chunk;
        entry.file = cf.path;
        entry.packId = summary.packId;
        entry.flag = record.record.flag;
        entry.offset = record.span.offset;
        entry.size = record.span.size();
        entry.expansion = cf.expansion;
        ++summary.classHistogram[record.record.flagText()];
        ++summary.recordCount;
        out.assets.push_back(std::move(entry));
    }

    // every top level item that is not one of the five known ones is a namespace
    // holding templates, effects and editor objects; Pack::recordsOf() walks its
    // branch 21 and skips branch 30, which lists editor folders rather than assets
    std::vector<u32> namespaces;
    for (const u32 id : summary.topLevelItems) {
        const bool known = id == container::packItem::kTag || id == container::packItem::kPackId ||
                           id == container::packItem::kTitle || id == container::packItem::kRecords ||
                           id == container::packItem::kEditorXml;
        if (!known && std::find(namespaces.begin(), namespaces.end(), id) == namespaces.end()) {
            namespaces.push_back(id);
        }
    }
    for (const u32 id : namespaces) {
        for (const container::AssetRecord& record : pack->recordsOf(id)) {
            AssetEntry entry;
            entry.kind = classifyNamespaceRecord(record.record.flag);
            entry.name = record.name.empty() ? record.chunk : record.name;
            entry.chunk = record.chunk;
            entry.file = cf.path;
            entry.packId = summary.packId;
            // field 22 is the global id; templates keep the id of the pack that
            // created them when they are copied around, so it is stored as is
            if (const container::Entry* global = record.record.list.find(22)) {
                try {
                    entry.globalId = container::readU32(pack->bytes(), *global);
                } catch (const ReadError&) {
                    entry.globalId = 0;
                }
            }
            entry.flag = record.record.flag;
            entry.offset = record.span.offset;
            entry.size = record.span.size();
            entry.expansion = cf.expansion;
            out.assets.push_back(std::move(entry));
        }
    }
    // byte code a pack keeps outside both walks above: the campaign item of
    // the system pack holds the buyables of the tower, the debug commands and
    // a copy of the quest file, and each of those records carries a chunk of
    // its own. The chunk key is the field path that leads to the record
    for (const PackScriptRecord& record : packScriptRecords(*pack)) {
        AssetEntry entry;
        entry.kind = AssetKind::Script;
        entry.name = record.name.empty() ? record.path : record.name;
        entry.chunk = scriptChunkKey(record.path);
        entry.file = cf.path;
        entry.packId = summary.packId;
        entry.flag = record.flag;
        entry.offset = record.span.offset;
        entry.size = record.span.size();
        entry.expansion = cf.expansion;
        out.assets.push_back(std::move(entry));
    }
    out.packs.push_back(std::move(summary));
    return out;
}

constexpr u8 kCacheMagic[4] = {'T', 'H', 'C', 'D'};

struct CachedFile
{
    u64 size = 0;
    u64 mtime = 0;
    FileScan scan;
};

using CacheMap = std::unordered_map<std::string, CachedFile>;

/// Loads the cache written by a previous run. Damage of any kind answers with
/// an empty map: the caller then pays for a full scan, which is always correct.
bool readCache(const std::filesystem::path& path, CacheMap& out)
{
    Result<Bytes> raw = file::readAll(path);
    if (!raw) {
        return false;
    }
    std::vector<std::string> names;
    std::vector<CachedFile> files;
    try {
        ByteReader r(*raw);
        for (const u8 c : kCacheMagic) {
            if (r.u8v() != c) {
                return false;
            }
        }
        if (r.u32v() != kCatalogCacheVersion) {
            return false;
        }

        const u32 fileCount = r.u32v();
        names.resize(fileCount);
        files.resize(fileCount);
        for (u32 i = 0; i < fileCount; ++i) {
            names[i] = r.lengthString();
            files[i].size = r.u64v();
            files[i].mtime = r.u64v();
        }

        const u32 packCount = r.u32v();
        for (u32 i = 0; i < packCount; ++i) {
            const u32 owner = r.u32v();
            if (owner >= fileCount) {
                return false;
            }
            PackSummary summary;
            summary.title = r.lengthString();
            summary.packId = r.u32v();
            summary.version = r.u16v();
            summary.fileSize = r.u64v();
            summary.recordCount = static_cast<size_t>(r.u64v());
            const u32 classes = r.u32v();
            for (u32 c = 0; c < classes; ++c) {
                const std::string flagText = r.lengthString();
                summary.classHistogram[flagText] = static_cast<size_t>(r.u64v());
            }
            const u32 items = r.u32v();
            summary.topLevelItems.reserve(items);
            for (u32 t = 0; t < items; ++t) {
                summary.topLevelItems.push_back(r.u32v());
            }
            files[owner].scan.packs.push_back(std::move(summary));
        }

        const u32 assetCount = r.u32v();
        for (u32 i = 0; i < assetCount; ++i) {
            const u32 owner = r.u32v();
            if (owner >= fileCount) {
                return false;
            }
            const u8 kind = r.u8v();
            if (kind > static_cast<u8>(AssetKind::Unknown)) {
                return false;
            }
            AssetEntry entry;
            entry.kind = static_cast<AssetKind>(kind);
            entry.name = r.lengthString();
            entry.chunk = r.lengthString();
            entry.packId = r.u32v();
            entry.globalId = r.u32v();
            for (u8& b : entry.flag) {
                b = r.u8v();
            }
            entry.offset = r.u64v();
            entry.size = r.u64v();
            entry.expansion = r.u8v() != 0;
            files[owner].scan.assets.push_back(std::move(entry));
        }

        const u32 warningCount = r.u32v();
        for (u32 i = 0; i < warningCount; ++i) {
            const u32 owner = r.u32v();
            if (owner >= fileCount) {
                return false;
            }
            files[owner].scan.warnings.push_back(r.lengthString());
        }
    } catch (const ReadError&) {
        return false;
    }

    out.reserve(files.size());
    for (size_t i = 0; i < files.size(); ++i) {
        out.emplace(std::move(names[i]), std::move(files[i]));
    }
    return true;
}

/// Writes the cache through a temporary file so a run that dies halfway leaves
/// the previous cache intact instead of a half written one.
Status writeCache(const std::filesystem::path& path, const std::vector<ContentFile>& files,
                  const std::vector<FileScan>& scans)
{
    ByteWriter w;
    w.bytes(kCacheMagic, sizeof(kCacheMagic));
    w.u32v(kCatalogCacheVersion);

    w.u32v(static_cast<u32>(files.size()));
    for (size_t i = 0; i < files.size(); ++i) {
        w.lengthString(file::toUtf8(files[i].relative));
        w.u64v(files[i].size);
        w.u64v(files[i].mtime);
    }

    size_t packCount = 0;
    size_t assetCount = 0;
    size_t warningCount = 0;
    for (const FileScan& scan : scans) {
        packCount += scan.packs.size();
        assetCount += scan.assets.size();
        warningCount += scan.warnings.size();
    }

    w.u32v(static_cast<u32>(packCount));
    for (size_t i = 0; i < scans.size(); ++i) {
        for (const PackSummary& summary : scans[i].packs) {
            w.u32v(static_cast<u32>(i));
            w.lengthString(summary.title);
            w.u32v(summary.packId);
            w.u16v(summary.version);
            w.u64v(summary.fileSize);
            w.u64v(summary.recordCount);
            w.u32v(static_cast<u32>(summary.classHistogram.size()));
            for (const auto& [flagText, count] : summary.classHistogram) {
                w.lengthString(flagText);
                w.u64v(count);
            }
            w.u32v(static_cast<u32>(summary.topLevelItems.size()));
            for (const u32 id : summary.topLevelItems) {
                w.u32v(id);
            }
        }
    }

    w.u32v(static_cast<u32>(assetCount));
    for (size_t i = 0; i < scans.size(); ++i) {
        for (const AssetEntry& entry : scans[i].assets) {
            w.u32v(static_cast<u32>(i));
            w.u8v(static_cast<u8>(entry.kind));
            w.lengthString(entry.name);
            w.lengthString(entry.chunk);
            w.u32v(entry.packId);
            w.u32v(entry.globalId);
            w.bytes(entry.flag.data(), entry.flag.size());
            w.u64v(entry.offset);
            w.u64v(entry.size);
            w.u8v(entry.expansion ? 1 : 0);
        }
    }

    w.u32v(static_cast<u32>(warningCount));
    for (size_t i = 0; i < scans.size(); ++i) {
        for (const std::string& warning : scans[i].warnings) {
            w.u32v(static_cast<u32>(i));
            w.lengthString(warning);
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

AssetKind classifyRecord(const std::array<u8, 4>& flag)
{
    // main asset list classes (third byte 65 = asset namespace, 161 = audio)
    if (flag[2] == 65 && flag[3] == 0) {
        if (flag[1] == 6) {
            return AssetKind::Material;
        }
        if (flag[1] == 0) {
            switch (flag[0]) {
            case 53: return AssetKind::Mesh;
            case 75: return AssetKind::Model;
            case 5: return AssetKind::Animation;
            case 61:  // TX textures
            case 153: // reflection maps
            case 152: // IMG icons
            case 118: // IMG interface
            case 119: return AssetKind::Texture;
            case 2: // vertex shaders
            case 3: // pixel shaders
            case 187: return AssetKind::Shader;
            default: break;
            }
        }
    }
    if (flag[0] == 0 && flag[1] == 0 && flag[2] == 161 && flag[3] == 0) {
        return AssetKind::Sound;
    }
    return AssetKind::Unknown;
}

AssetKind classifyContentFile(const ContentFile& file)
{
    switch (file.kind) {
    case ContentKind::Map: return AssetKind::Map;
    case ContentKind::Video: return AssetKind::Video;
    case ContentKind::Speech: return AssetKind::Speech;
    case ContentKind::Font: return AssetKind::Font;
    case ContentKind::Localisation:
    case ContentKind::Quests: return AssetKind::Text;
    case ContentKind::LooseTexture: return AssetKind::Texture;
    // a bare .env file is the field list of an environment preset without the
    // record around it, and the preset records of the packs are editor objects
    case ContentKind::Environment: return AssetKind::Editor;
    case ContentKind::AmbientLight: {
        // the .8ld files directly under Language/ and Language/Apps/ are the
        // enciphered subtitle tables of the scenes, the ones the localization
        // index reads; every other .8ld (amBXData/) is a peripheral lighting
        // script under the same cipher
        const std::string folder = str::toLower(file::toUtf8(file.relative.parent_path()));
        return folder == "language" || folder == "language/apps" ? AssetKind::Text : AssetKind::Peripheral;
    }
    // lightset<n>.dta and diffuse1.clr are packs of the console build through
    // its compressor, diffuse2..6.clr small PC packs of an older build and the
    // textureset<n>.map tables mangled copies of the console particle map; no
    // binary of the installation names any of them. With Retail.dta, the ini
    // files and the installer script they are not data the game reads.
    case ContentKind::Config: return AssetKind::Unknown;
    default: return AssetKind::Unknown;
    }
}

AssetKind classifyNamespaceRecord(const std::array<u8, 4>& flag)
{
    // third byte 70 = object template (its second byte is the family), 115 = effect
    if (flag[2] == 70) {
        return AssetKind::Template;
    }
    if (flag[2] == 115) {
        return AssetKind::Effect;
    }
    if (flag[0] == 176 && flag[1] == 0 && flag[2] == 0 && flag[3] == 4) {
        return AssetKind::Action;
    }
    // the window layouts of the interface packs, item 39
    if (flag[0] == 35 && flag[1] == 0 && flag[2] == 113 && flag[3] == 0) {
        return AssetKind::Layout;
    }
    // environment presets, editor defaults and the rest of the editor objects
    return AssetKind::Editor;
}

Result<Catalog> Catalog::build(const ContentRoot& root, const Progress& progress, const CancelToken* cancel)
{
    if (!root.valid()) {
        return Error("not a game installation: " + file::toUtf8(root.path()));
    }
    Catalog catalog;
    catalog.m_root = root.path();
    catalog.m_files = root.scan();

    size_t done = 0;
    const size_t total = catalog.m_files.size();
    for (const ContentFile& cf : catalog.m_files) {
        if (cancel && cancel->cancelled()) {
            return Error("cancelled");
        }
        ++done;
        if (progress) {
            progress(done, total, file::toUtf8(cf.relative));
        }

        FileScan scan = scanContentFile(cf);
        catalog.m_assets.insert(catalog.m_assets.end(), std::make_move_iterator(scan.assets.begin()),
                                std::make_move_iterator(scan.assets.end()));
        catalog.m_packs.insert(catalog.m_packs.end(), std::make_move_iterator(scan.packs.begin()),
                               std::make_move_iterator(scan.packs.end()));
        catalog.m_warnings.insert(catalog.m_warnings.end(), std::make_move_iterator(scan.warnings.begin()),
                                  std::make_move_iterator(scan.warnings.end()));
    }
    catalog.m_cacheStats.scanned = total;
    catalog.buildIndex();

    log::info("catalog", "{} files, {} packs, {} assets", total, catalog.m_packs.size(), catalog.m_assets.size());
    return catalog;
}

Result<Catalog> Catalog::buildCached(const ContentRoot& root, const std::filesystem::path& cacheFile,
                                     const Progress& progress, const CancelToken* cancel)
{
    if (!root.valid()) {
        return Error("not a game installation: " + file::toUtf8(root.path()));
    }
    const auto started = std::chrono::steady_clock::now();
    Catalog catalog;
    catalog.m_root = root.path();
    catalog.m_files = root.scan();

    CacheMap cache;
    catalog.m_cacheStats.loaded = readCache(cacheFile, cache);

    const size_t total = catalog.m_files.size();
    std::vector<FileScan> scans(total);
    for (size_t i = 0; i < total; ++i) {
        const ContentFile& cf = catalog.m_files[i];
        if (cancel && cancel->cancelled()) {
            return Error("cancelled");
        }
        if (progress) {
            progress(i + 1, total, file::toUtf8(cf.relative));
        }

        // the stamp comes from the directory walk; a file whose size and write
        // time both still match cannot have changed since the cache was written
        const auto hit = cache.find(file::toUtf8(cf.relative));
        if (hit != cache.end() && hit->second.size == cf.size && hit->second.mtime == cf.mtime && cf.mtime != 0) {
            scans[i] = std::move(hit->second.scan);
            ++catalog.m_cacheStats.reused;
        } else {
            scans[i] = scanContentFile(cf);
            ++catalog.m_cacheStats.scanned;
        }
        // the cache stores paths relative to the root; the absolute one comes
        // from the scan so cached and freshly scanned entries look the same
        for (PackSummary& summary : scans[i].packs) {
            summary.file = cf.path;
        }
        for (AssetEntry& entry : scans[i].assets) {
            entry.file = cf.path;
        }
    }

    // nothing changed and nothing disappeared: the file on disk already holds this
    const bool cacheCurrent =
        catalog.m_cacheStats.loaded && catalog.m_cacheStats.scanned == 0 && cache.size() == catalog.m_cacheStats.reused;
    if (!cacheCurrent) {
        if (Status s = writeCache(cacheFile, catalog.m_files, scans); !s) {
            catalog.m_warnings.push_back("catalog cache: " + s.error().message);
        }
    }

    for (FileScan& scan : scans) {
        catalog.m_assets.insert(catalog.m_assets.end(), std::make_move_iterator(scan.assets.begin()),
                                std::make_move_iterator(scan.assets.end()));
        catalog.m_packs.insert(catalog.m_packs.end(), std::make_move_iterator(scan.packs.begin()),
                               std::make_move_iterator(scan.packs.end()));
        catalog.m_warnings.insert(catalog.m_warnings.end(), std::make_move_iterator(scan.warnings.begin()),
                                  std::make_move_iterator(scan.warnings.end()));
    }
    catalog.buildIndex();

    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    log::info("catalog", "{} files, {} packs, {} assets ({} files from the cache) in {} ms", total,
              catalog.m_packs.size(), catalog.m_assets.size(), catalog.m_cacheStats.reused, ms.count());
    return catalog;
}

AssetRef Catalog::refOf(const AssetEntry& entry) const
{
    return AssetRef::makeRef(entry.kind, entry.file, entry.chunk, entry.name, m_root);
}

const AssetEntry* Catalog::find(const AssetRef& ref) const
{
    const auto it = m_index.find(ref.toString());
    return it == m_index.end() ? nullptr : &m_assets[it->second];
}

void Catalog::buildIndex()
{
    m_index.clear();
    m_index.reserve(m_assets.size());
    for (size_t i = 0; i < m_assets.size(); ++i) {
        // emplace() keeps the first entry of a duplicate key; the rest stay
        // reachable through byKind()/search(), just not through find()
        m_index.emplace(refOf(m_assets[i]).toString(), i);
    }
}

std::vector<const AssetEntry*> Catalog::byKind(AssetKind kind) const
{
    std::vector<const AssetEntry*> out;
    for (const AssetEntry& a : m_assets) {
        if (a.kind == kind) {
            out.push_back(&a);
        }
    }
    return out;
}

std::vector<const AssetEntry*> Catalog::search(const std::string& text, AssetKind kind, bool anyKind) const
{
    const std::string needle = str::toLower(text);
    std::vector<const AssetEntry*> out;
    for (const AssetEntry& a : m_assets) {
        if (!anyKind && a.kind != kind) {
            continue;
        }
        if (needle.empty() || str::toLower(a.name).find(needle) != std::string::npos ||
            str::toLower(a.chunk).find(needle) != std::string::npos) {
            out.push_back(&a);
        }
    }
    return out;
}

std::map<AssetKind, size_t> Catalog::kindHistogram() const
{
    std::map<AssetKind, size_t> out;
    for (const AssetEntry& a : m_assets) {
        ++out[a.kind];
    }
    return out;
}

std::map<std::string, size_t> Catalog::unknownClassHistogram() const
{
    std::map<std::string, size_t> out;
    for (const AssetEntry& a : m_assets) {
        if (a.kind == AssetKind::Unknown && !a.chunk.empty()) {
            std::string key = "(" + std::to_string(a.flag[0]) + "," + std::to_string(a.flag[1]) + "," +
                              std::to_string(a.flag[2]) + "," + std::to_string(a.flag[3]) + ")";
            ++out[key];
        }
    }
    return out;
}

Result<Span> recordSpanIn(const container::Pack& pack, const AssetEntry& entry)
{
    // a script of the campaign item is keyed by the path to it, which reaches
    // it in any layout
    if (const std::string_view path = scriptChunkPath(entry.chunk); !path.empty()) {
        const Span span = packSpanAt(pack, path);
        if (span.empty()) {
            return Error(str::format("no record at {} in {}", path, file::toUtf8(pack.path().filename())));
        }
        return span;
    }
    if (entry.chunk.empty()) {
        return Error(str::format("the catalogue names {} by no chunk, so it is not found again in {}", entry.name,
                                 file::toUtf8(pack.path().filename())));
    }
    const std::optional<container::AssetRecord> found =
        container::recordAtOrByChunk(pack, Span{entry.offset, entry.offset + entry.size}, entry.chunk);
    if (!found) {
        return Error(str::format("no record {} in {}", entry.chunk, file::toUtf8(pack.path().filename())));
    }
    return found->span;
}

} // namespace th::project
