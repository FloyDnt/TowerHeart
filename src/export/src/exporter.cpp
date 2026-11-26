#include <th/core/content_root.hpp>
#include <th/core/fence.hpp>
#include <th/core/file.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/exporter.hpp>
#include <th/export/image_exporter.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_exporter.hpp>
#include <th/export/model_exporter.hpp>
#include <th/export/raw_exporter.hpp>
#include <th/export/script_exporter.hpp>
#include <th/export/sound_exporter.hpp>
#include <th/export/text_exporter.hpp>
#include <th/export/video_exporter.hpp>

namespace th::exporter {

const char* exportLayoutName(ExportLayout layout)
{
    switch (layout) {
    case ExportLayout::Mirror: return "mirror";
    case ExportLayout::Flat: return "flat";
    }
    return "mirror";
}

ExportLayout exportLayoutFromName(std::string_view name)
{
    return name == "flat" ? ExportLayout::Flat : ExportLayout::Mirror;
}

std::filesystem::path ExportTarget::file(std::string_view extension) const
{
    std::string name = baseName;
    if (!extension.empty()) {
        if (extension.front() != '.') {
            name += '.';
        }
        name += extension;
    }
    return directory / file::fromUtf8(name);
}

std::filesystem::path ExportContext::resolve(const AssetRef& asset) const
{
    if (asset.file.is_absolute()) {
        return asset.file;
    }
    return gameRoot / asset.file;
}

Result<std::shared_ptr<const container::Pack>> ExportContext::openPack(const std::filesystem::path& path) const
{
    if (packs != nullptr) {
        return packs->open(path);
    }
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return pack.error();
    }
    return std::shared_ptr<const container::Pack>(std::make_shared<container::Pack>(std::move(*pack)));
}

const project::ChunkIndex* ExportContext::chunkIndex() const
{
    if (catalog == nullptr) {
        return nullptr;
    }
    const std::lock_guard lock(m_index->mutex);
    if (m_index->builtFrom != catalog) {
        m_index->index = std::make_shared<const project::ChunkIndex>(project::ChunkIndex::build(*catalog));
        m_index->builtFrom = catalog;
    }
    return m_index->index.get();
}

Result<std::shared_ptr<const project::AnimationIndex>> ExportContext::animationIndex() const
{
    if (catalog == nullptr) {
        return Error("shared clips need the catalog of an installation, and this export runs without one");
    }
    const std::lock_guard lock(m_index->mutex);
    if (m_index->animationsFrom != catalog) {
        project::PackCache* cache = packs;
        if (cache == nullptr) {
            if (!m_index->ownPacks) {
                m_index->ownPacks = std::make_unique<project::PackCache>();
            }
            cache = m_index->ownPacks.get();
        }
        Result<project::AnimationIndex> built = project::AnimationIndex::build(*catalog, *cache);
        if (!built) {
            return built.error();
        }
        m_index->animations = std::make_shared<const project::AnimationIndex>(std::move(*built));
        m_index->animationsFrom = catalog;
    }
    return m_index->animations;
}

Result<std::shared_ptr<const map::TemplateIndex>> ExportContext::templateIndex() const
{
    if (templates) {
        return templates;
    }
    if (catalog == nullptr) {
        return Error("the templates of an installation need its catalog, and this export runs without one");
    }
    const std::lock_guard lock(m_index->mutex);
    if (m_index->templatesFrom != catalog) {
        std::vector<ContentFile> files;
        for (const ContentFile& content : catalog->files()) {
            if (content.kind == ContentKind::ResourcePack) {
                files.push_back(content);
            }
        }
        // a cold pass reads every pack of the installation, so the index is
        // kept between runs the way the map command of the command line tool
        // keeps its own, checked against the size and the time of every pack
        const std::optional<std::filesystem::path> cacheFile = file::indexFile("th_export", "templates.bin");
        Result<map::TemplateIndex> built =
            cacheFile ? map::TemplateIndex::buildCached(files, *cacheFile) : map::TemplateIndex::build(files);
        if (!built) {
            return built.error();
        }
        m_index->templates = std::make_shared<const map::TemplateIndex>(std::move(*built));
        m_index->templatesFrom = catalog;
    }
    return m_index->templates;
}

Result<std::shared_ptr<const text::LocalizationIndex>> ExportContext::localizationIndex() const
{
    if (gameRoot.empty()) {
        return Error("the string tables of an installation need its root, and this export runs without one");
    }
    const std::lock_guard lock(m_index->mutex);
    if (m_index->stringsFrom != gameRoot) {
        // English on purpose rather than what Language.dat names: every
        // language of a row goes out, so the column the index would read of
        // its own accord plays no part, and an installation without a
        // Language.dat still has its tables
        Result<text::LocalizationIndex> built = text::LocalizationIndex::build(gameRoot, text::Language::English);
        if (!built) {
            return built.error();
        }
        m_index->strings = std::make_shared<const text::LocalizationIndex>(std::move(*built));
        m_index->stringsFrom = gameRoot;
    }
    return m_index->strings;
}

void ExporterRegistry::add(std::unique_ptr<IExporter> exporter)
{
    m_exporters.push_back(std::move(exporter));
}

std::vector<IExporter*> ExporterRegistry::exportersFor(AssetKind kind) const
{
    std::vector<IExporter*> out;
    for (const auto& e : m_exporters) {
        if (e->accepts(kind)) {
            out.push_back(e.get());
        }
    }
    return out;
}

std::vector<IExporter*> ExporterRegistry::exportersFor(const AssetRef& asset) const
{
    std::vector<IExporter*> out;
    for (const auto& e : m_exporters) {
        if (e->accepts(asset)) {
            out.push_back(e.get());
        }
    }
    return out;
}

IExporter* ExporterRegistry::find(std::string_view name) const
{
    for (const auto& e : m_exporters) {
        if (e->name() == name) {
            return e.get();
        }
    }
    return nullptr;
}

ExporterRegistry defaultExporters()
{
    ExporterRegistry registry;
    registry.add(std::make_unique<RawExporter>());
    registry.add(std::make_unique<ImageExporter>());
    registry.add(std::make_unique<ModelExporter>());
    registry.add(std::make_unique<SoundExporter>());
    registry.add(std::make_unique<VideoExporter>());
    registry.add(std::make_unique<MapExporter>());
    registry.add(std::make_unique<ScriptExporter>());
    registry.add(std::make_unique<TextExporter>());
    registry.add(std::make_unique<LayoutExporter>());
    registry.add(std::make_unique<ActionExporter>());
    return registry;
}

} // namespace th::exporter
