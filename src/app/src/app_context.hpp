#pragma once

#include <th/core/job_system.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/project.hpp>

#include <QObject>

#include <memory>
#include <optional>

namespace th::app {

/// Shared state of the running application: the open project, its catalog
/// and the worker pool. Panels observe it through signals instead of
/// talking to each other.
class AppContext : public QObject
{
    Q_OBJECT
public:
    explicit AppContext(QObject* parent = nullptr);
    ~AppContext() override;

    [[nodiscard]] JobSystem& jobs() { return m_jobs; }

    /// Resource packs opened by the panels. Shared so that stepping through the
    /// records of one pack reads the file once.
    [[nodiscard]] project::PackCache& packs() { return m_packs; }
    [[nodiscard]] const std::optional<project::ProjectFile>& project() const { return m_project; }
    [[nodiscard]] const project::Catalog* catalog() const { return m_catalog.get(); }

    /// Opens the project and starts indexing the installation in the background.
    void openProject(const project::ProjectFile& project);
    void closeProject();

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
    void selectionChanged(const th::project::AssetEntry* asset);
    void statusMessage(const QString& message, int timeoutMs);

private:
    JobSystem m_jobs;
    project::PackCache m_packs;
    std::optional<project::ProjectFile> m_project;
    std::shared_ptr<project::Catalog> m_catalog;
    std::optional<th::AssetRef> m_selectedRef;
    std::shared_ptr<CancelToken> m_cancel;
};

} // namespace th::app
