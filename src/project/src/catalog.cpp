#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/project/catalog.hpp>

#include <algorithm>

namespace th::project {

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

Result<Catalog> Catalog::build(const ContentRoot& root, const Progress& progress, const CancelToken* cancel)
{
    if (!root.valid()) {
        return Error("not a game installation: " + file::toUtf8(root.path()));
    }
    Catalog catalog;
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

        if (cf.kind != ContentKind::ResourcePack) {
            AssetEntry entry;
            entry.file = cf.path;
            entry.name = file::toUtf8(cf.path.filename());
            entry.size = cf.size;
            entry.expansion = cf.expansion;
            switch (cf.kind) {
            case ContentKind::Map: entry.kind = AssetKind::Map; break;
            case ContentKind::Video: entry.kind = AssetKind::Video; break;
            case ContentKind::Speech: entry.kind = AssetKind::Speech; break;
            case ContentKind::Font: entry.kind = AssetKind::Font; break;
            case ContentKind::Localisation:
            case ContentKind::Quests: entry.kind = AssetKind::Text; break;
            case ContentKind::LooseTexture: entry.kind = AssetKind::Texture; break;
            default: entry.kind = AssetKind::Unknown; break;
            }
            catalog.m_assets.push_back(std::move(entry));
            continue;
        }

        Result<container::Pack> pack = container::Pack::open(cf.path);
        if (!pack) {
            catalog.m_warnings.push_back(file::toUtf8(cf.relative) + ": " + pack.error().message);
            continue;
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
            catalog.m_assets.push_back(std::move(entry));
        }
        catalog.m_packs.push_back(std::move(summary));
    }

    log::info("catalog", "{} files, {} packs, {} assets", total, catalog.m_packs.size(), catalog.m_assets.size());
    return catalog;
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

} // namespace th::project
