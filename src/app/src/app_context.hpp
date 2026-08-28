#pragma once

#include "job_registry.hpp"

#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/project.hpp>

#include <QObject>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace th::app {

class ThumbnailProvider;

/// Shared state of the running application: the open project, its catalog
/// and the worker pool. Panels observe it through signals instead of
/// talking to each other.
class AppContext : public QObject
{
    Q_OBJECT
public:
    /// Progress sink handed to a tracked job body: fraction 0..1 and a short
    /// message. Safe to call from the worker thread the body runs on.
    using JobProgress = std::function<void(float fraction, const std::string& message)>;

    /// Body of a tracked job. An error ends the job as failed, except for the
    /// literal "cancelled", which ends it the same way a flagged token does.
    using JobBody = std::function<Status(const JobProgress& progress, const CancelToken& cancel)>;

    explicit AppContext(QObject* parent = nullptr);
    ~AppContext() override;

    [[nodiscard]] JobSystem& jobs() { return m_jobs; }

    /// Long running work the user can watch and stop.
    [[nodiscard]] JobRegistry& jobRegistry() { return m_jobRegistry; }

    /// Runs the body on the worker pool and publishes it in the registry.
    /// Returns the job id; the job signals below carry the same id.
    u64 runTracked(const QString& title, JobBody body);
    void cancelJob(u64 id);

    /// Resource packs opened by the panels. Shared so that stepping through the
    /// records of one pack reads the file once.
    [[nodiscard]] project::PackCache& packs() { return m_packs; }
    [[nodiscard]] const std::optional<project::ProjectFile>& project() const { return m_project; }
    [[nodiscard]] const project::Catalog* catalog() const { return m_catalog.get(); }

    /// The catalog as a shared owner, for background work that has to keep it
    /// alive across a rebuild on the UI thread.
    [[nodiscard]] std::shared_ptr<const project::Catalog> sharedCatalog() const { return m_catalog; }

    /// Rendered thumbnails of model assets.
    [[nodiscard]] ThumbnailProvider& thumbnails() { return *m_thumbnails; }

    /// Opens the project and starts indexing the installation in the background.
    void openProject(const project::ProjectFile& project);
    void closeProject();

    /// Applies settings edited in the Project Settings dialog: replaces the
    /// stored project (already saved to disk by the dialog) and applies the
    /// pack cache limit immediately. Does not rebuild the catalog; a changed
    /// useCatalogCache takes effect the next time the project is opened.
    void applyProjectSettings(const project::ProjectFile& project);

    /// Asset the user selected anywhere in the UI (browser, tree, viewport).
    /// Stored as a stable key, not a pointer into the catalog: a catalog
    /// rebuild reallocates its asset vector, so a raw pointer would dangle.
    void select(const project::AssetEntry* asset);
    [[nodiscard]] const project::AssetEntry* selected() const;

signals:
    void projectOpened(const QString& name);
    void projectClosed();
    void catalogProgress(int percent, const QString& current);
    void catalogReady();
    void catalogFailed(const QString& message);
    void catalogCancelled();
    void selectionChanged(const th::project::AssetEntry* asset);
    void statusMessage(const QString& message, int timeoutMs);

    /// Emitted on the UI thread, whichever thread reported the change.
    void jobStarted(quint64 id);
    void jobUpdated(quint64 id);
    void jobFinished(quint64 id);

private:
    /// Result slot of the catalog job: written by the worker before it reports
    /// the job finished, read on the UI thread after that report arrives.
    struct CatalogSlot
    {
        std::shared_ptr<project::Catalog> catalog;
    };

    void onJobUpdated(quint64 id);
    void onJobFinished(quint64 id);
    void adoptCatalog(std::shared_ptr<project::Catalog> catalog);

    JobSystem m_jobs;
    JobRegistry m_jobRegistry;
    project::PackCache m_packs;
    // its worker thread reads through m_packs, so it stands after the cache
    // and the destructor lets it go before anything else
    std::unique_ptr<ThumbnailProvider> m_thumbnails;
    std::optional<project::ProjectFile> m_project;
    std::shared_ptr<project::Catalog> m_catalog;
    std::optional<th::AssetRef> m_selectedRef;
    std::shared_ptr<CatalogSlot> m_catalogSlot;
    u64 m_catalogJob = 0;
};

} // namespace th::app
