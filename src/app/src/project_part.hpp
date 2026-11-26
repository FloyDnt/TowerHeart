#pragma once

#include "jobs_part.hpp"
#include "scene_keeper.hpp"

#include <th/core/asset.hpp>
#include <th/core/result.hpp>
#include <th/map/template_index.hpp>
#include <th/project/animation_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/project.hpp>

#include <QObject>
#include <QString>

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace th::app {

/// Template index cache of a project, beside the catalog cache. The path is
/// built here because the project file only knows the folder.
inline constexpr const char* kTemplateIndexCacheName = "templates.bin";

/// The open project and the catalog of its installation: the resource packs
/// the documents share, the catalog job, the asset the UI selected, the key of
/// an asset that waits for the catalog, and the indexes built once per catalog
/// (chunks, animations, templates). A part of AppContext.
class ProjectPart : public QObject
{
    Q_OBJECT
public:
    explicit ProjectPart(JobsPart& jobs, QObject* parent = nullptr);

    /// Resource packs opened by the panels. Shared so that stepping through the
    /// records of one pack reads the file once.
    [[nodiscard]] project::PackCache& packs() { return m_packs; }
    /// The scenes of the documents of the viewport whose tabs are out of
    /// sight, within the budget of the project; emptied with the project.
    [[nodiscard]] SceneKeeper& kept() { return m_kept; }
    /// Drops every kept scene; they are freed one an event (releaseKept()).
    void dropKept();
    /// The project file while a project is open.
    [[nodiscard]] const std::optional<project::ProjectFile>& file() const { return m_project; }
    [[nodiscard]] const project::Catalog* catalog() const { return m_catalog.get(); }
    /// The catalog as a shared owner, for background work that has to keep it
    /// alive across a rebuild on the UI thread.
    [[nodiscard]] std::shared_ptr<const project::Catalog> sharedCatalog() const { return m_catalog; }

    /// Takes the project and starts indexing its installation in the
    /// background; the context has closed the one before.
    void open(const project::ProjectFile& project);
    /// Replaces the stored project (already saved to disk by the dialog) and
    /// applies the pack cache limit immediately. Does not rebuild the catalog.
    void applySettings(const project::ProjectFile& project);
    /// The catalog job stops; the selection and the catalog go.
    void dropCatalog();
    /// The indexes and the packs go with the project: projectClosed().
    void close();

    /// Asset the user selected anywhere in the UI (browser, tree, viewport).
    /// Stored as a stable key, not a pointer into the catalog: a catalog
    /// rebuild reallocates its asset vector, so a raw pointer would dangle.
    /// True when the selection changed (selectionChanged() went out).
    bool select(const project::AssetEntry* asset);
    [[nodiscard]] const project::AssetEntry* selected() const;

    /// The keys of the assets to open as soon as there is a catalog to resolve
    /// them against, in the order asked: the --open switches of a run, or the
    /// one asset a part was asked for before the catalog came (a part drops
    /// what was held before it holds its own).
    void holdForCatalog(const AssetRef& ref) { m_heldAssets.push_back(ref); }
    void dropHeldAsset() { m_heldAssets.clear(); }
    [[nodiscard]] std::vector<AssetRef> takeHeldAssets() { return std::exchange(m_heldAssets, {}); }

    /// The key of a file among the edit sessions: its path below the game root,
    /// with forward slashes. `file` is absolute (an entry of the catalog) or
    /// already relative (the file of an AssetRef).
    [[nodiscard]] std::string editKey(const std::filesystem::path& file) const;

    /// Chunk index of that catalog, built once and kept until the catalog is
    /// replaced. Called from worker threads, hence the lock.
    [[nodiscard]] std::shared_ptr<const project::ChunkIndex>
    chunkIndexFor(const std::shared_ptr<const project::Catalog>& catalog);

    /// Animation index of that catalog, built (through its disk cache) once
    /// and kept until the catalog is replaced. Called from worker threads;
    /// its own lock, because a cold build reads every animation pack and would
    /// hold the chunk index away from a model being opened meanwhile.
    [[nodiscard]] Result<std::shared_ptr<const project::AnimationIndex>>
    animationIndexFor(const std::shared_ptr<const project::Catalog>& catalog, const std::filesystem::path& cacheFile,
                      const JobsPart::JobProgress& progress, const CancelToken& cancel);
    /// The index of the clips as the last animationIndexFor() left it; null
    /// before one was built.
    [[nodiscard]] std::shared_ptr<const project::AnimationIndex> heldAnimationIndex()
    {
        const std::lock_guard lock(m_animationIndexMutex);
        return m_animationIndex;
    }

    /// Template index of that catalog, built (through its disk cache) once and
    /// kept until the catalog is replaced. Its own lock, for the same reason
    /// the animation index has one: a cold build reads every pack.
    [[nodiscard]] Result<std::shared_ptr<const map::TemplateIndex>>
    templateIndexFor(const std::shared_ptr<const project::Catalog>& catalog, const std::filesystem::path& cacheFile,
                     const JobsPart::JobProgress& progress, const CancelToken& cancel);

    /// The template index of the open project, built with the first map; null
    /// before that.
    [[nodiscard]] std::shared_ptr<const map::TemplateIndex> templateIndex() const;

signals:
    void projectOpened(const QString& name);
    void projectClosed();
    void catalogProgress(int percent, const QString& current);
    void catalogReady();
    void catalogFailed(const QString& message);
    void catalogCancelled();
    void selectionChanged(const th::project::AssetEntry* asset);
    /// The catalog is in and the selection resolved against it: what waited
    /// for a catalog goes on now.
    void catalogAdopted();

private:
    /// Frees one kept scene that went and comes back for the next in an
    /// event of its own.
    void releaseKept();
    /// Frees what the close of the project left, one piece an event: the
    /// indexes and the packs take 15 to 30 ms each.
    void freeLater(std::shared_ptr<const void> held);
    void releaseLater();
    /// Result slot of the catalog job: written by the worker before it reports
    /// the job finished, read on the UI thread after that report arrives.
    struct CatalogSlot
    {
        std::shared_ptr<project::Catalog> catalog;
    };

    void onJobUpdated(quint64 id);
    void onJobFinished(quint64 id);
    void adoptCatalog(std::shared_ptr<project::Catalog> catalog);

    JobsPart& m_jobs;
    project::PackCache m_packs;
    SceneKeeper m_kept;
    std::optional<project::ProjectFile> m_project;
    std::shared_ptr<project::Catalog> m_catalog;
    std::optional<th::AssetRef> m_selectedRef;
    std::shared_ptr<CatalogSlot> m_catalogSlot;
    u64 m_catalogJob = 0;
    std::vector<AssetRef> m_heldAssets;
    std::mutex m_indexMutex;
    std::shared_ptr<const project::Catalog> m_indexCatalog;
    std::shared_ptr<const project::ChunkIndex> m_chunkIndex;
    std::mutex m_animationIndexMutex;
    std::shared_ptr<const project::Catalog> m_animationIndexCatalog;
    std::shared_ptr<const project::AnimationIndex> m_animationIndex;
    mutable std::mutex m_templateIndexMutex;
    std::shared_ptr<const project::Catalog> m_templateIndexCatalog;
    std::shared_ptr<const map::TemplateIndex> m_templateIndex;
    /// What the close of the project left to be freed (freeLater()).
    std::vector<std::shared_ptr<const void>> m_later;
};

} // namespace th::app
