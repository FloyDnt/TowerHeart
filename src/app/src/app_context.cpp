#include "app_context.hpp"

#include "thumbnail_provider.hpp"

#include <th/core/log.hpp>

#include <QMetaObject>
#include <QString>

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
    cancelJob(m_catalogJob);
    m_catalogJob = 0;
    m_catalogSlot.reset();
    m_selectedRef.reset();
    m_catalog.reset();
    m_packs.clear();
    if (m_project) {
        m_project.reset();
        emit projectClosed();
    }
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
