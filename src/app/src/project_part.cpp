#include "project_part.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>

#include <QElapsedTimer>
#include <QTimer>

#include <vector>

namespace th::app {

ProjectPart::ProjectPart(JobsPart& jobs, QObject* parent) : QObject(parent), m_jobs(jobs)
{
    connect(&m_jobs, &JobsPart::jobUpdated, this, &ProjectPart::onJobUpdated);
    connect(&m_jobs, &JobsPart::jobFinished, this, &ProjectPart::onJobFinished);
    // a kept scene that goes is freed in an event of its own, one an event
    m_kept.setRelease([this]() { QTimer::singleShot(0, this, &ProjectPart::releaseKept); });
}

namespace {

/// The budget of the kept scenes a project sets.
KeptBudget keptBudgetOf(const project::ProjectSettings& settings)
{
    return KeptBudget{u64{settings.keptScenesPrivateMb} << 20, u64{settings.keptScenesVideoMb} << 20};
}

} // namespace

void ProjectPart::open(const project::ProjectFile& project)
{
    m_project = project;
    project::touchRecentProject(project);
    m_packs.setLimitBytes(static_cast<u64>(project.settings.packCacheLimitMb) * 1024 * 1024);
    m_kept.setBudget(keptBudgetOf(project.settings));
    emit projectOpened(QString::fromStdString(project.name));

    const ContentRoot root = project.contentRoot();
    const std::filesystem::path cacheFile = project.catalogCacheFile();
    const bool useCache = project.settings.useCatalogCache;
    auto slot = std::make_shared<CatalogSlot>();
    m_catalogSlot = slot;
    m_catalogJob = m_jobs.runTracked(
        QStringLiteral("Building catalog"),
        [root, cacheFile, useCache, slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
            auto report = [&progress](size_t done, size_t total, const std::string& current) {
                progress(total ? static_cast<float>(done) / static_cast<float>(total) : 1.0f, current);
            };
            Result<project::Catalog> result = useCache ? project::Catalog::buildCached(root, cacheFile, report, &cancel)
                                                       : project::Catalog::build(root, report, &cancel);
            if (!result) {
                return Status(result.error());
            }
            slot->catalog = std::make_shared<project::Catalog>(std::move(*result));
            return Status::success();
        });
}

void ProjectPart::dropKept()
{
    m_kept.dropAllLater();
}

void ProjectPart::releaseKept()
{
    QElapsedTimer clock;
    clock.start();
    const bool more = m_kept.releaseOne();
    if (const qint64 ms = clock.elapsed(); ms >= 50) {
        log::info("kept", "a side of a kept scene freed in {} ms", ms);
    }
    if (more) {
        QTimer::singleShot(0, this, &ProjectPart::releaseKept);
    }
}

void ProjectPart::freeLater(std::shared_ptr<const void> held)
{
    if (!held) {
        return;
    }
    m_later.push_back(std::move(held));
    if (m_later.size() == 1) {
        QTimer::singleShot(0, this, &ProjectPart::releaseLater);
    }
}

void ProjectPart::releaseLater()
{
    if (m_later.empty()) {
        return;
    }
    m_later.erase(m_later.begin());
    if (!m_later.empty()) {
        QTimer::singleShot(0, this, &ProjectPart::releaseLater);
    }
}

void ProjectPart::applySettings(const project::ProjectFile& project)
{
    if (!m_project) {
        return;
    }
    m_project = project;
    m_packs.setLimitBytes(static_cast<u64>(project.settings.packCacheLimitMb) * 1024 * 1024);
    m_kept.setBudget(keptBudgetOf(project.settings));
}

void ProjectPart::dropCatalog()
{
    m_jobs.cancel(m_catalogJob);
    m_catalogJob = 0;
    m_catalogSlot.reset();
    m_selectedRef.reset();
    m_catalog.reset();
}

void ProjectPart::close()
{
    dropKept();
    // the indexes and the packs go in events of their own, the close of the
    // window holds none of them
    {
        const std::lock_guard lock(m_indexMutex);
        freeLater(std::move(m_indexCatalog));
        freeLater(std::move(m_chunkIndex));
    }
    {
        const std::lock_guard lock(m_animationIndexMutex);
        freeLater(std::move(m_animationIndexCatalog));
        freeLater(std::move(m_animationIndex));
    }
    {
        const std::lock_guard lock(m_templateIndexMutex);
        freeLater(std::move(m_templateIndexCatalog));
        freeLater(std::move(m_templateIndex));
    }
    freeLater(std::make_shared<const std::vector<std::shared_ptr<const container::Pack>>>(m_packs.release()));
    if (m_project) {
        m_project.reset();
        emit projectClosed();
    }
}

void ProjectPart::onJobUpdated(quint64 id)
{
    if (id != m_catalogJob) {
        return;
    }
    if (const std::optional<JobInfo> info = m_jobs.registry().find(id)) {
        emit catalogProgress(static_cast<int>(info->fraction * 100.0f), QString::fromStdString(info->message));
    }
}

void ProjectPart::onJobFinished(quint64 id)
{
    if (id != m_catalogJob) {
        return;
    }
    m_catalogJob = 0;
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    const std::shared_ptr<CatalogSlot> slot = std::move(m_catalogSlot);
    if (!info) {
        return;
    }
    switch (info->state) {
    case JobState::Cancelled:
        // a stopped indexing is a choice, not a failure: no error dialog
        log::info("catalog", "indexing cancelled");
        emit catalogCancelled();
        return;
    case JobState::Failed: emit catalogFailed(QString::fromStdString(info->message)); return;
    default: break;
    }
    if (!slot || !slot->catalog) {
        emit catalogFailed(QStringLiteral("the catalog build produced nothing"));
        return;
    }
    adoptCatalog(slot->catalog);
}

void ProjectPart::adoptCatalog(std::shared_ptr<project::Catalog> catalog)
{
    m_catalog = std::move(catalog);
    // a file the scan could not open is left out of the catalog: each warning
    // names one, cold and from the cache alike
    for (const std::string& warning : m_catalog->warnings()) {
        log::warning("catalog", "{}", warning);
    }
    emit catalogReady();
    if (m_selectedRef) {
        // the same key still resolves after the rebuild, or the asset is gone
        // and the selection drops
        const project::AssetEntry* resolved = m_catalog->find(*m_selectedRef);
        if (!resolved) {
            m_selectedRef.reset();
        }
        emit selectionChanged(resolved);
    }
    emit catalogAdopted();
}

const project::AssetEntry* ProjectPart::selected() const
{
    return m_catalog && m_selectedRef ? m_catalog->find(*m_selectedRef) : nullptr;
}

bool ProjectPart::select(const project::AssetEntry* asset)
{
    std::optional<AssetRef> ref;
    if (asset && m_catalog) {
        ref = m_catalog->refOf(*asset);
    }
    if (m_selectedRef == ref) {
        return false;
    }
    m_selectedRef = std::move(ref);
    emit selectionChanged(asset);
    return true;
}

std::string ProjectPart::editKey(const std::filesystem::path& file) const
{
    if (file.is_absolute() && m_project) {
        return file::toUtf8(file.lexically_relative(m_project->gameRoot));
    }
    return file::toUtf8(file);
}

std::shared_ptr<const project::ChunkIndex>
ProjectPart::chunkIndexFor(const std::shared_ptr<const project::Catalog>& catalog)
{
    const std::lock_guard lock(m_indexMutex);
    if (m_indexCatalog != catalog) {
        m_chunkIndex = std::make_shared<project::ChunkIndex>(project::ChunkIndex::build(*catalog));
        m_indexCatalog = catalog;
    }
    return m_chunkIndex;
}

Result<std::shared_ptr<const project::AnimationIndex>>
ProjectPart::animationIndexFor(const std::shared_ptr<const project::Catalog>& catalog,
                               const std::filesystem::path& cacheFile, const JobsPart::JobProgress& progress,
                               const CancelToken& cancel)
{
    const std::lock_guard lock(m_animationIndexMutex);
    if (m_animationIndexCatalog == catalog && m_animationIndex) {
        return m_animationIndex;
    }
    Result<project::AnimationIndex> built = project::AnimationIndex::buildCached(
        *catalog, m_packs, cacheFile,
        [&progress](size_t done, size_t total, const std::string& current) {
            progress(total != 0 ? static_cast<float>(done) / static_cast<float>(total) : 1.0f, current);
        },
        &cancel);
    if (!built) {
        return built.error();
    }
    m_animationIndex = std::make_shared<const project::AnimationIndex>(std::move(*built));
    m_animationIndexCatalog = catalog;
    return m_animationIndex;
}

Result<std::shared_ptr<const map::TemplateIndex>>
ProjectPart::templateIndexFor(const std::shared_ptr<const project::Catalog>& catalog,
                              const std::filesystem::path& cacheFile, const JobsPart::JobProgress& progress,
                              const CancelToken& cancel)
{
    const std::lock_guard lock(m_templateIndexMutex);
    if (m_templateIndexCatalog == catalog && m_templateIndex) {
        return m_templateIndex;
    }
    std::vector<ContentFile> packs;
    for (const ContentFile& content : catalog->files()) {
        if (content.kind == ContentKind::ResourcePack) {
            packs.push_back(content);
        }
    }
    Result<map::TemplateIndex> built = map::TemplateIndex::buildCached(
        packs, cacheFile,
        [&progress](size_t done, size_t total, const std::string& current) {
            progress(total != 0 ? static_cast<float>(done) / static_cast<float>(total) : 1.0f, current);
        },
        &cancel);
    if (!built) {
        return built.error();
    }
    m_templateIndex = std::make_shared<const map::TemplateIndex>(std::move(*built));
    m_templateIndexCatalog = catalog;
    return m_templateIndex;
}

std::shared_ptr<const map::TemplateIndex> ProjectPart::templateIndex() const
{
    const std::lock_guard lock(m_templateIndexMutex);
    return m_templateIndex;
}

} // namespace th::app
