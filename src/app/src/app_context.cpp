#include "app_context.hpp"

#include "thumbnail_provider.hpp"

#include <th/core/log.hpp>
#include <th/project/installation_packs.hpp>

#include <QMetaObject>
#include <QString>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <utility>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = "cancelled";

} // namespace

AppContext::AppContext(QObject* parent) : QObject(parent)
{
    connect(this, &AppContext::jobUpdated, this, &AppContext::onJobUpdated);
    connect(this, &AppContext::jobFinished, this, &AppContext::onJobFinished);

    m_jobRegistry.setListener([this](JobRegistry::Event event, u64 id) {
        // reported from the worker thread: hop to the UI thread before any
        // panel gets to touch a widget
        QMetaObject::invokeMethod(
            this,
            [this, event, id]() {
                switch (event) {
                case JobRegistry::Event::Started: emit jobStarted(id); break;
                case JobRegistry::Event::Updated: emit jobUpdated(id); break;
                case JobRegistry::Event::Finished: emit jobFinished(id); break;
                }
            },
            Qt::QueuedConnection);
    });

    m_thumbnails = std::make_unique<ThumbnailProvider>(*this);
}

AppContext::~AppContext()
{
    // its worker thread reads through the pack cache below, so it goes first
    m_thumbnails.reset();
    m_jobRegistry.cancelAll();
    m_jobs.waitIdle();
    m_jobRegistry.setListener(nullptr);
}

u64 AppContext::runTracked(const QString& title, JobBody body)
{
    auto cancel = std::make_shared<CancelToken>();
    const u64 id = m_jobRegistry.add(title.toStdString(), cancel);
    // the token is not handed to submit(): a job dropped before it starts never
    // runs its body, and the registry would keep a row that never ends
    m_jobs.submit([this, id, cancel, body = std::move(body)]() {
        JobState state = JobState::Finished;
        std::string message;
        try {
            const JobProgress progress = [this, id](float fraction, const std::string& text) {
                m_jobRegistry.update(id, fraction, text);
            };
            if (Status status = body(progress, *cancel); !status) {
                state = JobState::Failed;
                message = status.error().message;
            }
        } catch (const std::exception& e) {
            state = JobState::Failed;
            message = e.what();
        }
        if (cancel->cancelled() || message == kCancelledMessage) {
            state = JobState::Cancelled;
            message = kCancelledMessage;
        }
        m_jobRegistry.finish(id, state, message);
    });
    return id;
}

void AppContext::cancelJob(u64 id)
{
    if (id != 0) {
        m_jobRegistry.cancel(id);
    }
}

void AppContext::openProject(const project::ProjectFile& project)
{
    closeProject();
    m_project = project;
    project::touchRecentProject(project);
    m_packs.setLimitBytes(static_cast<u64>(project.settings.packCacheLimitMb) * 1024 * 1024);
    emit projectOpened(QString::fromStdString(project.name));

    const ContentRoot root = project.contentRoot();
    const std::filesystem::path cacheFile = project.catalogCacheFile();
    const bool useCache = project.settings.useCatalogCache;
    auto slot = std::make_shared<CatalogSlot>();
    m_catalogSlot = slot;
    m_catalogJob =
        runTracked(QStringLiteral("Building catalog"), [root, cacheFile, useCache, slot](const JobProgress& progress,
                                                                                         const CancelToken& cancel) {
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

void AppContext::applyProjectSettings(const project::ProjectFile& project)
{
    if (!m_project) {
        return;
    }
    m_project = project;
    m_packs.setLimitBytes(static_cast<u64>(project.settings.packCacheLimitMb) * 1024 * 1024);
}

void AppContext::closeProject()
{
    closeModel();
    cancelJob(m_catalogJob);
    m_catalogJob = 0;
    m_catalogSlot.reset();
    m_selectedRef.reset();
    m_catalog.reset();
    {
        const std::lock_guard lock(m_indexMutex);
        m_indexCatalog.reset();
        m_chunkIndex.reset();
    }
    m_packs.clear();
    if (m_project) {
        m_project.reset();
        emit projectClosed();
    }
}

void AppContext::openModel(const AssetRef& ref)
{
    m_pendingModelRef.reset();
    if (!m_project) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    if (!catalog) {
        m_pendingModelRef = ref; // opened as soon as the catalog arrives
        return;
    }
    const project::AssetEntry* entry = catalog->find(ref);
    if (entry == nullptr) {
        emit modelFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry->kind != AssetKind::Model) {
        emit modelFailed(
            QStringLiteral("%1 is a %2, not a model")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    cancelJob(m_modelJob);
    auto slot = std::make_shared<ModelSlot>();
    slot->ref = catalog->refOf(*entry);
    m_modelSlot = slot;
    const std::filesystem::path packFile = entry->file;
    m_modelJob = runTracked(QStringLiteral("Opening %1").arg(QString::fromStdString(entry->name)),
                            [this, catalog, packFile, slot](const JobProgress& progress, const CancelToken& cancel) {
                                progress(0.05f, "reading the pack");
                                const Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(packFile);
                                if (!pack) {
                                    return Status(pack.error());
                                }
                                if (cancel.cancelled()) {
                                    return Status(Error(kCancelledMessage));
                                }
                                progress(0.25f, "locating the chunks of the installation");
                                const std::shared_ptr<const project::ChunkIndex> index = chunkIndexFor(catalog);
                                if (cancel.cancelled()) {
                                    return Status(Error(kCancelledMessage));
                                }
                                progress(0.5f, "reading meshes, materials, textures and clips");
                                // built per job, so the packs it opens fall back to the cache and
                                // its eviction as soon as the model is read
                                const project::InstallationPacks source(*index, m_packs);
                                Result<render::ModelScene> built =
                                    render::loadModelScene(**pack, slot->ref.chunk, &source);
                                if (!built) {
                                    return Status(built.error());
                                }
                                slot->scene = std::make_shared<render::ModelScene>(std::move(*built));
                                progress(1.0f, "done");
                                return Status::success();
                            });
}

void AppContext::openModelWhenReady(const AssetRef& ref)
{
    if (m_catalog) {
        openModel(ref);
        return;
    }
    m_pendingModelRef = ref;
}

void AppContext::closeModel()
{
    cancelJob(m_modelJob);
    m_modelJob = 0;
    m_modelSlot.reset();
    m_pendingModelRef.reset();
    m_pendingAnimation.clear();
    m_selectedPart = -1;
    if (!m_modelScene) {
        return;
    }
    m_player.setModel(nullptr);
    m_modelScene.reset();
    m_modelRef.reset();
    emit modelClosed();
    emit playbackChanged(); // the frame timer of the viewport stops with it
}

void AppContext::selectAnimation(int index)
{
    if (m_player.selectedClip() == index) {
        return;
    }
    m_player.selectClip(index);
    emit animationSelected(m_player.selectedClip());
    emit playbackChanged();
    emit playbackTimeChanged();
}

void AppContext::setPlaying(bool playing)
{
    if (m_player.playing() == playing) {
        return;
    }
    const u64 before = m_player.timeUs();
    m_player.setPlaying(playing);
    emit playbackChanged();
    if (m_player.timeUs() != before) {
        // pressing play at the end of a clip that does not loop rewinds it
        emit playbackTimeChanged();
    }
}

void AppContext::setLooping(bool looping)
{
    if (m_player.looping() == looping) {
        return;
    }
    m_player.setLooping(looping);
    emit playbackChanged();
}

void AppContext::setPlaybackSpeed(float speed)
{
    if (m_player.speed() == speed) {
        return;
    }
    m_player.setSpeed(speed);
    emit playbackChanged();
}

void AppContext::seekFrame(int frame)
{
    if (m_player.seekFrame(static_cast<u32>(std::max(frame, 0)))) {
        emit playbackTimeChanged();
    }
}

void AppContext::advancePlayback(u64 dtUs)
{
    const bool wasPlaying = m_player.playing();
    if (m_player.advance(dtUs)) {
        emit playbackTimeChanged();
    }
    if (m_player.playing() != wasPlaying) {
        // the end of a clip that does not loop stops the clock by itself
        emit playbackChanged();
    }
}

void AppContext::playAnimationWhenOpened(const QString& name)
{
    m_pendingAnimation = name.toStdString();
}

void AppContext::setPartVisible(int index, bool visible)
{
    if (!m_modelScene || index < 0 || index >= static_cast<int>(m_modelScene->parts.size())) {
        return;
    }
    render::ModelPart& part = m_modelScene->parts[static_cast<size_t>(index)];
    if (part.visible == visible) {
        return;
    }
    part.visible = visible;
    emit modelPartVisibilityChanged(index, visible);
}

void AppContext::selectPart(int index)
{
    if (!m_modelScene || index < 0 || index >= static_cast<int>(m_modelScene->parts.size())) {
        index = -1;
    }
    if (m_selectedPart == index) {
        return;
    }
    m_selectedPart = index;
    emit modelPartSelected(index);
}

std::shared_ptr<const project::ChunkIndex>
AppContext::chunkIndexFor(const std::shared_ptr<const project::Catalog>& catalog)
{
    const std::lock_guard lock(m_indexMutex);
    if (m_indexCatalog != catalog) {
        m_chunkIndex = std::make_shared<project::ChunkIndex>(project::ChunkIndex::build(*catalog));
        m_indexCatalog = catalog;
    }
    return m_chunkIndex;
}

void AppContext::onJobUpdated(quint64 id)
{
    if (id != m_catalogJob) {
        return;
    }
    if (const std::optional<JobInfo> info = m_jobRegistry.find(id)) {
        emit catalogProgress(static_cast<int>(info->fraction * 100.0f), QString::fromStdString(info->message));
    }
}

void AppContext::onJobFinished(quint64 id)
{
    if (id == m_modelJob) {
        adoptModel(id);
        return;
    }
    if (id != m_catalogJob) {
        return;
    }
    m_catalogJob = 0;
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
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

void AppContext::adoptModel(quint64 id)
{
    m_modelJob = 0;
    const std::shared_ptr<ModelSlot> slot = std::move(m_modelSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->scene) {
        emit modelFailed(info->message.empty() ? QStringLiteral("the model produced nothing")
                                               : QString::fromStdString(info->message));
        return;
    }
    m_modelScene = slot->scene;
    m_modelRef = slot->ref;
    m_selectedPart = -1;
    m_player.setModel(m_modelScene);
    emit modelOpened(QString::fromStdString(m_modelRef->name));
    emit playbackChanged();

    if (m_pendingAnimation.empty()) {
        return;
    }
    // the panels have rebuilt their lists by now, so the clip lands on a row
    const std::string wanted = std::exchange(m_pendingAnimation, std::string());
    const int index = m_player.findClip(wanted);
    if (index < 0) {
        emit modelFailed(QStringLiteral("no animation %1 in %2")
                             .arg(QString::fromStdString(wanted), QString::fromStdString(m_modelRef->name)));
        return;
    }
    selectAnimation(index);
    setPlaying(true);
}

void AppContext::adoptCatalog(std::shared_ptr<project::Catalog> catalog)
{
    m_catalog = std::move(catalog);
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
    if (m_pendingModelRef) {
        const AssetRef pending = *m_pendingModelRef;
        m_pendingModelRef.reset();
        openModel(pending);
    }
}

const project::AssetEntry* AppContext::selected() const
{
    return m_catalog && m_selectedRef ? m_catalog->find(*m_selectedRef) : nullptr;
}

void AppContext::select(const project::AssetEntry* asset)
{
    std::optional<AssetRef> ref;
    if (asset && m_catalog) {
        ref = m_catalog->refOf(*asset);
    }
    if (m_selectedRef == ref) {
        return;
    }
    m_selectedRef = std::move(ref);
    emit selectionChanged(asset);
}

} // namespace th::app
