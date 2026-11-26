#include "map_part.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>
#include <th/map/stage.hpp>
#include <th/project/installation_packs.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_objects.hpp>

#include <QElapsedTimer>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <unordered_set>
#include <utility>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = JobsPart::kCancelledMessage;

/// Wall time of the stages of one job, written as one log line at its end:
/// "read 120, terrain 80, ..." in milliseconds, in the order they ran.
class StageClock
{
public:
    void mark(const char* stage)
    {
        const auto now = std::chrono::steady_clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_last).count();
        m_last = now;
        if (!m_text.empty()) {
            m_text += ", ";
        }
        m_text += std::string(stage) + " " + std::to_string(ms);
    }

    [[nodiscard]] long long totalMs() const
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(m_last - m_start).count();
    }

    [[nodiscard]] const std::string& text() const { return m_text; }

private:
    std::chrono::steady_clock::time_point m_start = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point m_last = m_start;
    std::string m_text;
};

/// The pack cache of the application seen as the opener the object builder of
/// a map asks for. The cache hands out shared pointers, so a pack stays alive
/// as long as the builder holds it, even when the cache evicts its own entry.
class CachePacks final : public render::PackOpener
{
public:
    CachePacks(project::PackCache& cache, project::SourceStamps& stamps) : m_cache(cache), m_stamps(stamps) {}

    [[nodiscard]] Result<std::shared_ptr<const container::Pack>> open(const std::filesystem::path& file) override
    {
        return m_cache.open(file, &m_stamps);
    }

private:
    project::PackCache& m_cache;
    project::SourceStamps& m_stamps;
};

/// "x,y,z" with nine significant digits, the form valueText() gives a float
/// field and the session reads back to the same bits.
std::string positionText(const Vec3& position)
{
    char text[96];
    std::snprintf(text, sizeof text, "%.9g,%.9g,%.9g", static_cast<double>(position.x), static_cast<double>(position.y),
                  static_cast<double>(position.z));
    return text;
}

/// "3 entities", "1 entity".
std::string entityCount(size_t count)
{
    return count == 1 ? std::string("1 entity") : str::format("{} entities", count);
}

/// The switches a map scene was built under, as the text a kept one is
/// compared by.
std::string shapeOf(const MapView& view, bool helperBoxes)
{
    std::string stage;
    for (const std::string& script : view.stage) {
        stage += (stage.empty() ? "" : ",") + script;
    }
    return str::format("state {}; stage {}; ints {}; helper boxes {}", view.state, stage, map::metaIntsText(view.ints),
                       helperBoxes ? "shown" : "hidden");
}

/// A document that lands past what it was built from is read again at most
/// this many times in a row: a source whose stamp cannot be read (a file that
/// is there, its time unknown) never stands, and would read it for good.
constexpr int kReadsAgain = 2;

} // namespace

/// The work of one map job on the worker: the file (or the bytes of its
/// session) parsed and built into a scene stage by stage, each stage timed
/// for the log line at its end.
class MapPart::SceneBuild
{
public:
    /// `cacheFile` is the template index cache of the project, named on the UI
    /// thread when the job starts.
    SceneBuild(ProjectPart& project, std::filesystem::path cacheFile, const JobsPart::JobProgress& progress,
               const CancelToken& cancel)
        : m_project(project), m_cacheFile(std::move(cacheFile)), m_progress(progress), m_cancel(cancel)
    {}

    /// The job over `bytes` (the file at `path` when null), its outcome in `slot`.
    Status run(const std::shared_ptr<const project::Catalog>& catalog, const std::filesystem::path& path,
               const std::shared_ptr<const Bytes>& bytes, MapSlot& slot)
    {
        m_progress(0.02f, "reading the map file");
        Result<map::Map> parsed = read(path, bytes, slot);
        if (!parsed) {
            return Status(parsed.error());
        }
        if (m_cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }
        m_stages.mark("read");
        slot.times.readMs = static_cast<double>(m_stages.totalMs());
        m_progress(0.08f, "building the terrain");
        auto scene = std::make_shared<render::MapScene>(render::buildMapScene(*parsed));
        if (scene->tiles.empty()) {
            return Status(Error("no terrain in " + file::toUtf8(path)));
        }
        scene->objects.state = slot.state;         // the state the objects are built in
        scene->objects.stage.scripts = slot.stage; // and the stage, read in placeObjects
        scene->objects.stage.ints = slot.ints;
        scene->objects.helperBoxes = slot.helperBoxes;
        m_stages.mark("terrain");
        if (Status placed = placeObjects(catalog, *parsed, *scene); !placed) {
            return placed;
        }
        slot.sources.packs = m_stamps.take(); // every pack the scene was built from, as it was opened
        m_progress(0.98f, "reading the scripts of the map");
        slot.scripts = std::make_shared<const map::MapScriptIndex>(map::MapScriptIndex::build(*parsed));
        scene->calls = map::buildScriptCalls(*parsed, *slot.scripts);
        m_stages.mark("scripts");
        const project::PackCache::Stats packs = m_project.packs().stats();
        log::info("map",
                  "{} read in {} ms: {} ({} entities, {} instances of {} models in {} batches; pack cache {} "
                  "MB after {} reads)",
                  parsed->mapId, m_stages.totalMs(), m_stages.text(), scene->objects.stats.entities,
                  scene->objects.instanceCount(), scene->objects.models.size(), scene->objects.batchCount(),
                  packs.totalBytes >> 20, packs.misses);
        slot.scene = std::move(scene);
        slot.map = std::make_shared<const map::Map>(std::move(*parsed));
        slot.times.buildMs = static_cast<double>(m_stages.totalMs()) - slot.times.readMs;
        m_progress(1.0f, "done");
        return Status::success();
    }

private:
    /// The parsed file; the bytes it was parsed from go into the slot.
    Result<map::Map> read(const std::filesystem::path& path, const std::shared_ptr<const Bytes>& bytes, MapSlot& slot)
    {
        // an edited map is read from the bytes of its session, the file
        // on disk is the original; the stamp of the file is taken before it
        // is read
        std::shared_ptr<const Bytes> data = bytes;
        slot.sources.document = data ? project::bytesStamp(path, data) : project::fileStamp(path);
        if (!data) {
            Result<Bytes> read = file::readAll(path);
            if (!read) {
                return read.error();
            }
            data = std::make_shared<const Bytes>(std::move(*read));
        }
        Result<map::Map> parsed = map::parseMap(*data, path);
        if (!parsed) {
            return parsed.error();
        }
        slot.bytes = std::move(data);
        return parsed;
    }

    /// The templates, the objects of the entities, the terrain textures, the
    /// lighting and the markers of the scene.
    Status placeObjects(const std::shared_ptr<const project::Catalog>& catalog, const map::Map& parsed,
                        render::MapScene& scene)
    {
        const Result<std::shared_ptr<const map::TemplateIndex>> templates = m_project.templateIndexFor(
            catalog, m_cacheFile,
            [this](float fraction, const std::string& message) { m_progress(0.1f + fraction * 0.3f, message); },
            m_cancel);
        if (!templates) {
            return Status(templates.error());
        }
        if (m_cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }
        m_stages.mark("templates");
        const std::shared_ptr<const project::ChunkIndex> chunks = m_project.chunkIndexFor(catalog);
        m_stages.mark("chunk index");
        // built per job, so the packs it opens fall back to the cache and
        // its eviction as soon as the map is read
        const project::InstallationPacks source(*chunks, m_project.packs(), &m_stamps);
        CachePacks opener(m_project.packs(), m_stamps);
        render::MapObjectOptions options;
        options.source = &source;
        options.progress = [this](size_t done, size_t total) {
            m_progress(0.45f + 0.5f * (total != 0 ? static_cast<float>(done) / static_cast<float>(total) : 1.0f),
                       std::to_string(done) + " of " + std::to_string(total) + " entities");
        };
        options.cancel = &m_cancel;
        options.state = scene.objects.state;
        options.helperBoxes = scene.objects.helperBoxes;
        const map::MetaInts ints = scene.objects.stage.ints;
        options.stage = stageOf(parsed, scene.objects.stage.scripts, ints);
        options.stage.ints = ints;
        scene.objects = render::buildMapObjects(parsed, **templates, opener, options);
        scene.objects.stateCounts = map::structureStateCounts(parsed, **templates);
        scene.objects.stageScripts = map::stageScripts(parsed, ints);
        scene.objects.metaIntsRead = metaIntsRead(parsed, ints);
        if (m_cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }
        m_stages.mark("objects");
        dress(parsed, **templates, opener, scene);
        return Status::success();
    }

    /// The states the scripts of a stage give the pieces; a stage refused (a
    /// script the map lacks, or one that is no stage) is logged and draws none.
    static map::StageStates stageOf(const map::Map& parsed, const std::vector<std::string>& scripts,
                                    const map::MetaInts& ints)
    {
        if (scripts.empty()) {
            return {};
        }
        Result<map::StageStates> stage = map::stageStates(parsed, scripts, ints);
        if (!stage) {
            log::warning("app", "stage of {}: {}", parsed.mapId, stage.error().message);
            return {};
        }
        log::info("app",
                  "stage of {}: {} pieces set, {} sites read at run time, {} pieces the map lacks; meta ints {}, {} "
                  "sites undecided",
                  parsed.mapId, stage->pieces.size(), stage->unfolded.size(), stage->missing.size(),
                  ints.empty() ? std::string("none") : map::metaIntsText(ints), stage->undecided.size());
        return std::move(*stage);
    }

    /// The meta ints the scripts that set states read by a constant name: what
    /// the Map panel offers to give.
    static std::set<std::string> metaIntsRead(const map::Map& parsed, const map::MetaInts& ints)
    {
        std::set<std::string> out;
        for (const map::ScriptStates& script : map::scriptStates(parsed, ints)) {
            out.insert(script.ints.begin(), script.ints.end());
        }
        return out;
    }

    /// The terrain textures, the lighting and the markers: what does not read
    /// is logged, not raised, the map is still worth showing.
    void dress(const map::Map& parsed, const map::TemplateIndex& templates, render::PackOpener& opener,
               render::MapScene& scene)
    {
        m_progress(0.96f, "reading the terrain textures");
        // a set that cannot be read keeps the height ramp
        if (Status status = render::buildTerrainTextures(parsed, templates, opener, scene); !status) {
            log::warning("app", "terrain textures of {}: {}", parsed.mapId, status.error().message);
        }
        m_stages.mark("textures");
        // same rule for the lighting: a preset that cannot be read keeps
        // the default light of the scene
        if (Status status = render::buildMapEnvironment(parsed, templates, opener, scene); !status) {
            log::warning("app", "environment of {}: {}", parsed.mapId, status.error().message);
        }
        m_stages.mark("environment");
        m_progress(0.97f, "sorting the markers");
        scene.markers = render::buildMapMarkers(parsed, scene.objects);
        // every instance and every marker gets its own pick id, so a click
        // in the viewport names one entity of the file
        render::numberMapPicks(scene);
        m_stages.mark("markers");
    }

    ProjectPart& m_project;
    std::filesystem::path m_cacheFile;
    const JobsPart::JobProgress& m_progress;
    const CancelToken& m_cancel;
    StageClock m_stages;
    project::SourceStamps m_stamps;
};

MapPart::MapPart(JobsPart& jobs, ProjectPart& project, EditsPart& edits, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project), m_edits(edits)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &MapPart::onJobFinished);
}

void MapPart::onJobFinished(quint64 id)
{
    if (id == m_mapJob) {
        adoptMap(id);
    }
}

bool MapPart::holdsFile(const std::string& file) const
{
    return m_mapRef && m_project.editKey(m_mapRef->file) == file;
}

void MapPart::open(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    if (!m_project.file()) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    if (!catalog) {
        m_project.holdForCatalog(ref); // opened as soon as the catalog arrives
        return;
    }
    const project::AssetEntry* entry = catalog->find(ref);
    if (entry == nullptr || entry->kind != AssetKind::Map) {
        m_openState = 0; // asked for the map that does not open
        m_openStage.clear();
        m_openInts.clear();
    }
    if (entry == nullptr) {
        emit mapFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry->kind != AssetKind::Map) {
        emit mapFailed(QStringLiteral("%1 is a %2, not a map")
                           .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }
    if (openKept(*entry)) {
        return;
    }
    // the session of the map that is open stays when another map takes its
    // place, and an edited map opens again from the bytes of its session
    const EditSessions::Session session = m_edits.sessions().find(m_project.editKey(entry->file));
    startMapJob(*entry, session ? session->sharedBytes() : nullptr, false);
}

void MapPart::openForScript(const AssetRef& ref, const AssetRef& script)
{
    m_pendingScriptRef = script;
    open(ref);
}

void MapPart::reloadMap(std::optional<EditSessions::MapSelection> selection)
{
    if (!m_mapRef || !m_project.catalog()) {
        return;
    }
    const project::AssetEntry* entry = m_project.catalog()->find(*m_mapRef);
    const EditSessions::Session session = m_edits.sessions().find(m_project.editKey(m_mapRef->file));
    if (entry == nullptr) {
        return;
    }
    startMapJob(*entry, session ? session->sharedBytes() : nullptr, true, std::move(selection));
}

bool MapPart::drewPicturesOf(const std::string& file) const
{
    if (!m_mapScene) {
        return false;
    }
    const std::vector<std::filesystem::path>& drawn = m_mapScene->objects.pictureFiles;
    const bool models = std::any_of(drawn.begin(), drawn.end(),
                                    [&](const std::filesystem::path& path) { return m_project.editKey(path) == file; });
    return models || (!m_mapScene->terrain.pack.empty() && m_project.editKey(m_mapScene->terrain.pack) == file);
}

bool MapPart::readsPack(const std::string& file) const
{
    const std::vector<std::string>& packs = m_sources.packFiles;
    return drewPicturesOf(file) || (m_mapScene && std::find(packs.begin(), packs.end(), file) != packs.end());
}

void MapPart::setViewState(int state)
{
    if (m_mapScene && m_view.askState(state)) {
        reloadMap();
    }
}

void MapPart::setViewStage(const std::vector<std::string>& scripts)
{
    if (m_mapScene && m_view.askStage(scripts)) {
        reloadMap();
    }
}

std::optional<MapView> MapPart::viewOf(const AssetRef& ref) const
{
    if (!m_mapScene || !m_mapRef || !(*m_mapRef == ref)) {
        return std::nullopt;
    }
    const render::MapObjects& objects = m_mapScene->objects;
    return MapView{objects.state, objects.stage.scripts, objects.stage.ints};
}

void MapPart::setHelperBoxes(bool shown)
{
    if (shown != m_helperBoxes) {
        m_helperBoxes = shown;
        if (m_mapScene) {
            reloadMap();
        }
    }
}

void MapPart::setViewInts(const map::MetaInts& ints)
{
    if (m_mapScene && m_view.askInts(ints)) {
        reloadMap();
    }
}

void MapPart::startMapJob(const project::AssetEntry& entry, std::shared_ptr<const Bytes> bytes, bool reload,
                          std::optional<EditSessions::MapSelection> selection)
{
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    if (!m_project.file() || !catalog) {
        return;
    }
    if (!reload) {
        emit viewportWanted(); // the viewport is shared, so the model that was open lets go
        // the map in view goes now, kept, rather than when the new one lands:
        // nothing of it is shown, picked or edited under the line of the read
        leaveForRead();
    }
    m_jobs.cancel(m_mapJob);
    auto slot = std::make_shared<MapSlot>();
    slot->ref = catalog->refOf(entry);
    slot->reload = reload;
    // a map opens in state 0, or in the one it was left in
    slot->state = reload ? m_view.asked().state : std::exchange(m_openState, 0);
    slot->stage = reload ? m_view.asked().stage : std::exchange(m_openStage, {});
    slot->ints = reload ? m_view.asked().ints : std::exchange(m_openInts, {});
    slot->helperBoxes = m_helperBoxes;
    slot->ticket = m_view.reading();
    if (selection) {
        slot->selection = std::move(*selection);
    } else if (reload) {
        const map::Entity* current = entity();
        slot->selection = EditSessions::MapSelection{m_selection, current != nullptr ? current->id : 0};
    }
    m_mapSlot = slot;
    const std::filesystem::path path = entry.file;
    const std::filesystem::path cacheFile = m_project.file()->cacheDir / kTemplateIndexCacheName;
    m_mapJob = m_jobs.runTracked(
        QStringLiteral("%1 %2").arg(reload ? QStringLiteral("Reading again") : QStringLiteral("Opening"),
                                    QString::fromStdString(entry.name)),
        [this, catalog, path, cacheFile, slot, bytes](const JobsPart::JobProgress& progress,
                                                      const CancelToken& cancel) {
            return SceneBuild(m_project, cacheFile, progress, cancel).run(catalog, path, bytes, *slot);
        });
}

void MapPart::cancelOpen()
{
    m_jobs.cancel(m_mapJob);
    m_mapJob = 0;
    m_mapSlot.reset();
    m_pendingScriptRef.reset();
    m_openState = 0;
    m_openStage.clear();
    m_openInts.clear();
    resetAsks();
}

void MapPart::resetAsks()
{
    if (m_mapScene) {
        m_view.shown(
            MapView{m_mapScene->objects.state, m_mapScene->objects.stage.scripts, m_mapScene->objects.stage.ints});
    }
}

void MapPart::close()
{
    cancelOpen();
    if (!m_mapScene) {
        return;
    }
    emit mapLeaving();
    letGo();
}

void MapPart::park()
{
    cancelOpen();
    if (!m_mapScene) {
        return;
    }
    emit mapLeaving();
    keepOpenMap();
    letGo();
}

void MapPart::leaveForRead()
{
    if (!m_mapScene) {
        return;
    }
    QElapsedTimer clock;
    clock.start();
    const std::string name = m_mapRef ? m_mapRef->name : std::string();
    emit mapLeaving();
    keepOpenMap();
    letGo(); // the panels let it go with it
    log::info("map", "{} let go for a read in {} ms", name, clock.elapsed());
}

void MapPart::letGo()
{
    m_mapScene.reset();
    m_map.reset();
    m_mapBytes.reset();
    m_mapScripts.reset();
    m_mapRef.reset();
    m_edits.setOpenMap({});
    selectEntity(0);
    // the Cutscenes part takes its selection down on this signal, before the
    // panels hear it
    emit mapClosed();
}

KeptSources MapPart::sourcesNow(const KeptSources& kept, std::string shape) const
{
    const EditSessions::Session session = m_edits.sessions().find(kept.file);
    return restamped(kept, m_project.packs(),
                     Restamp{session ? session->sharedBytes() : nullptr, false, std::move(shape)});
}

std::string MapPart::shownShape() const
{
    const render::MapObjects& objects = m_mapScene->objects;
    return shapeOf(MapView{objects.state, objects.stage.scripts, objects.stage.ints}, m_helperBoxes);
}

bool MapPart::sourcesStandNow() const
{
    return m_mapScene && standsNow(m_sources);
}

bool MapPart::standsNow(const KeptSources& record) const
{
    return m_mapScene && sourcesStand(record, sourcesNow(record, shownShape()));
}

void MapPart::keepOpenMap()
{
    if (!m_mapScene || !m_mapRef || !m_mapBytes) {
        return;
    }
    // a scene already past what it was built from (a read again was on its
    // way) is let go here rather than kept to be refused
    if (!sourcesStandNow()) {
        log::info("map", "{} is not kept: what it was built from changed", m_mapRef->name);
        return;
    }
    // the file, and the map parsed from it, about as large again (1 to 5 MB
    // measured against files of 2)
    const u64 bytes = render::privateBytesOf(*m_mapScene) + 2 * m_mapBytes->size();
    const KeptOffer offer{m_mapRef->toString(), m_sources, m_mapScene.get(), bytes};
    m_project.kept().keep(offer, std::make_unique<KeptMap>(MapDocument{m_map, m_mapBytes, m_mapScene, m_mapScripts,
                                                                       *m_mapRef, m_readTimes, m_sources}));
}

bool MapPart::openKept(const project::AssetEntry& entry)
{
    const AssetRef ref = m_project.sharedCatalog()->refOf(entry);
    const std::string shape = shapeOf(MapView{m_openState, m_openStage, m_openInts}, m_helperBoxes);
    QElapsedTimer compared;
    compared.start();
    const std::unique_ptr<KeptDocument> taken = m_project.kept().take(
        ref.toString(), [this, &shape](const KeptSources& kept) { return sourcesNow(kept, shape); });
    auto* kept = dynamic_cast<KeptMap*>(taken.get());
    if (kept == nullptr) {
        return false;
    }
    emit viewportWanted(); // the model that was open lets go
    m_jobs.cancel(m_mapJob);
    m_mapJob = 0;
    m_mapSlot.reset();
    m_openState = 0;
    m_openStage.clear();
    m_openInts.clear();
    const std::optional<AssetRef> pendingScript = std::exchange(m_pendingScriptRef, std::nullopt);
    if (m_mapScene) {
        emit mapLeaving();
        keepOpenMap();
    }
    const size_t sources = kept->document.sources.packs.size() + 1;
    const qint64 comparedUs = compared.nsecsElapsed() / 1000;
    takeMap(std::move(kept->document));
    m_readTimes = ReadTimes{0.0, 0.0, true}; // nothing was read
    log::info("map", "{} back as it was left, without a read; {} sources compared in {} us", ref.name, sources,
              comparedUs);
    showOpened();
    if (pendingScript) {
        emit scriptDue(*pendingScript);
    }
    return true;
}

void MapPart::takeMap(MapDocument document)
{
    m_mapScene = std::move(document.scene);
    resetAsks(); // what it draws is what was asked last
    m_map = std::move(document.map);
    m_mapBytes = std::move(document.bytes);
    m_mapScripts = std::move(document.scripts);
    m_mapRef = std::move(document.ref);
    m_readTimes = document.times;
    m_sources = std::move(document.sources);
    m_edits.setOpenMap(m_project.editKey(m_mapRef->file));
    m_mapPick = 0; // the ids of the map before name nothing here
}

void MapPart::showOpened()
{
    m_selection.clear();
    // the group switches and the hidden ids belong to the map before; the
    // Map panel hands over the ones of this map when it has read them
    m_mapFilter.groups.clear();
    m_mapFilter.hiddenEntities.clear();
    emit mapOpened(QString::fromStdString(m_mapRef->name));
    emit mapEntitySelected(0);
}

void MapPart::adoptMap(quint64 id)
{
    m_mapJob = 0;
    const std::shared_ptr<MapSlot> slot = std::move(m_mapSlot);
    // held across both outcomes below: a script the caller asked for opens
    // either way, even when the map itself failed to come up
    const std::optional<AssetRef> pendingScript = std::exchange(m_pendingScriptRef, std::nullopt);
    if (slot && !m_view.latest(slot->ticket)) {
        return; // a reading an ask came after
    }
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        resetAsks();
        if (slot && !slot->reload) {
            emit mapCancelled(QString::fromStdString(slot->ref.name)); // its tab waits for nothing now
        }
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->scene) {
        resetAsks();
        emit mapFailed(info->message.empty() ? QStringLiteral("the map produced nothing")
                                             : QString::fromStdString(info->message));
        if (pendingScript) {
            emit scriptDue(*pendingScript);
        }
        return;
    }
    KeptSources sources = recordOf(*slot);
    if (readAgainIfPast(slot, sources, pendingScript)) {
        return;
    }
    if (!slot->reload && m_mapScene) {
        emit mapLeaving();
        keepOpenMap();
    }
    takeMap(
        MapDocument{slot->map, slot->bytes, slot->scene, slot->scripts, slot->ref, slot->times, std::move(sources)});
    if (slot->reload) {
        // the same file read again after an edit: the entities selected before
        // are found by their ids, which the edit left where they were
        emit mapReloaded();
        restoreSelection(slot->selection);
    } else {
        showOpened();
    }
    if (pendingScript) {
        emit scriptDue(*pendingScript);
    }
}

KeptSources MapPart::recordOf(MapSlot& slot) const
{
    KeptSources sources = std::move(slot.sources);
    sources.file = m_project.editKey(slot.ref.file);
    const render::MapObjects& objects = slot.scene->objects;
    sources.shape = shapeOf(MapView{objects.state, objects.stage.scripts, objects.stage.ints}, objects.helperBoxes);
    for (const project::SourceStamp& pack : sources.packs) {
        sources.packFiles.push_back(m_project.editKey(file::fromUtf8(pack.path)));
    }
    return sources;
}

bool MapPart::readAgainIfPast(const std::shared_ptr<MapSlot>& slot, const KeptSources& record,
                              const std::optional<AssetRef>& pendingScript)
{
    // what a read would be built from now: the session of now, the packs as
    // the cache hands them out, the switches of now over the view it was asked
    const render::MapObjects& objects = slot->scene->objects;
    const std::string shape = shapeOf(MapView{objects.state, objects.stage.scripts, objects.stage.ints}, m_helperBoxes);
    if (slot->rereads >= kReadsAgain || sourcesStand(record, sourcesNow(record, shape))) {
        return false;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    const project::AssetEntry* entry = catalog ? catalog->find(slot->ref) : nullptr;
    if (entry == nullptr) {
        return false;
    }
    log::info("map", "{} landed past what it was built from: read again", slot->ref.name);
    m_pendingScriptRef = pendingScript;
    if (!slot->reload) {
        m_openState = slot->state;
        m_openStage = slot->stage;
        m_openInts = slot->ints;
    }
    const EditSessions::Session session = m_edits.sessions().find(record.file);
    startMapJob(*entry, session ? session->sharedBytes() : nullptr, slot->reload,
                slot->reload ? std::optional(slot->selection) : std::nullopt);
    if (m_mapSlot) {
        m_mapSlot->rereads = slot->rereads + 1;
    }
    return true;
}

void MapPart::selectEntity(u32 pickId)
{
    // an id no longer in the table is the same as none: the map behind it was
    // replaced while the click was in flight
    const render::MapPick* pick = m_mapScene ? render::mapPickOf(*m_mapScene, pickId) : nullptr;
    const u32 entityId = pick != nullptr ? pick->entityId : 0;
    // a hidden entity is said in the status bar and leaves the selection
    const render::SelectionClick click = clickOn(entityId);
    if (click == render::SelectionClick::Leave) {
        reportHiddenEntity(entityId);
        return;
    }
    const u32 wanted = click == render::SelectionClick::Replace ? pickId : 0;
    std::vector<u32> selection;
    if (wanted != 0) {
        selection.push_back(entityId);
    }
    if (m_mapPick == wanted && m_selection == selection) {
        return;
    }
    m_mapPick = wanted;
    m_selection = std::move(selection);
    emit mapEntitySelected(m_mapPick);
}

u32 MapPart::pickOfEntity(u32 entityId) const
{
    if (!m_mapScene || entityId == 0) {
        return 0;
    }
    for (size_t i = 0; i < m_mapScene->picks.size(); ++i) {
        if (m_mapScene->picks[i].entityId == entityId) {
            return static_cast<u32>(i) + 1;
        }
    }
    return 0;
}

std::vector<const map::Entity*> MapPart::selectionEntities() const
{
    std::vector<const map::Entity*> out;
    for (const u32 id : m_selection) {
        if (const map::Entity* entity = entityById(id)) {
            out.push_back(entity);
        }
    }
    return out;
}

void MapPart::toggleSelection(u32 pickId)
{
    const render::MapPick* pick = m_mapScene ? render::mapPickOf(*m_mapScene, pickId) : nullptr;
    if (pick == nullptr) {
        return;
    }
    if (clickOn(pick->entityId) == render::SelectionClick::Leave) {
        reportHiddenEntity(pick->entityId);
        return;
    }
    const auto found = std::find(m_selection.begin(), m_selection.end(), pick->entityId);
    if (found == m_selection.end()) {
        m_selection.push_back(pick->entityId);
        m_mapPick = pickId;
    } else {
        m_selection.erase(found);
        // the one added last becomes the current one
        const render::MapPick* current = this->pick();
        if (current == nullptr || current->entityId == pick->entityId) {
            m_mapPick = m_selection.empty() ? 0 : pickOfEntity(m_selection.back());
        }
    }
    emit mapEntitySelected(m_mapPick);
}

void MapPart::extendSelection(u32 pickId)
{
    const render::MapPick* pick = m_mapScene ? render::mapPickOf(*m_mapScene, pickId) : nullptr;
    if (pick == nullptr) {
        return;
    }
    if (clickOn(pick->entityId) == render::SelectionClick::Leave) {
        reportHiddenEntity(pick->entityId);
        return;
    }
    if (std::find(m_selection.begin(), m_selection.end(), pick->entityId) == m_selection.end()) {
        m_selection.push_back(pick->entityId);
    }
    m_mapPick = pickId;
    emit mapEntitySelected(m_mapPick);
}

void MapPart::selectEntities(const std::vector<u32>& ids, bool add, u32 current)
{
    if (!m_mapScene) {
        return;
    }
    const render::MapPick* before = pick();
    const u32 beforeId = before != nullptr ? before->entityId : 0;
    std::vector<u32> selection = add ? m_selection : std::vector<u32>{};
    // a group of the Outliner selects thousands at once: the ids on screen
    // and the ones taken are looked up by hash, not by a walk per id
    std::unordered_set<u32> onScreen;
    onScreen.reserve(m_mapScene->picks.size());
    for (const render::MapPick& pick : m_mapScene->picks) {
        onScreen.insert(pick.entityId);
    }
    std::unordered_set<u32> taken(selection.begin(), selection.end());
    const render::ShownSelection shown =
        m_map ? render::shownSelection(*m_map, m_mapFilter, ids) : render::ShownSelection{};
    for (const u32 id : shown.ids) {
        if (id != 0 && onScreen.contains(id) && taken.insert(id).second) {
            selection.push_back(id);
        }
    }
    const auto holds = [&selection](u32 id) {
        return id != 0 && std::find(selection.begin(), selection.end(), id) != selection.end();
    };
    const u32 wanted = holds(current)      ? current
                       : holds(beforeId)   ? beforeId
                       : selection.empty() ? 0
                                           : selection.front();
    m_selection = std::move(selection);
    m_mapPick = pickOfEntity(wanted);
    emit mapEntitySelected(m_mapPick);
}

void MapPart::restoreSelection(const EditSessions::MapSelection& selection)
{
    std::vector<u32> onScreen;
    for (const u32 id : selection.ids) {
        if (pickOfEntity(id) != 0 && std::find(onScreen.begin(), onScreen.end(), id) == onScreen.end()) {
            onScreen.push_back(id);
        }
    }
    render::ShownSelection kept =
        m_map ? render::shownSelection(*m_map, m_mapFilter, onScreen, selection.current) : render::ShownSelection{};
    m_selection = std::move(kept.ids);
    m_mapPick = pickOfEntity(kept.current);
    emit mapEntitySelected(m_mapPick);
}

void MapPart::setFilter(const render::MapFilter& filter)
{
    m_mapFilter = filter;
    if (!m_map || m_selection.empty()) {
        return;
    }
    const render::MapPick* pick = this->pick();
    const u32 current = pick != nullptr ? pick->entityId : 0;
    render::ShownSelection kept = render::shownSelection(*m_map, m_mapFilter, m_selection, current);
    if (kept.ids == m_selection) {
        return;
    }
    m_selection = std::move(kept.ids);
    if (kept.current != current) {
        m_mapPick = pickOfEntity(kept.current);
    }
    emit mapEntitySelected(m_mapPick);
}

render::SelectionClick MapPart::clickOn(u32 entityId) const
{
    if (!m_map) {
        return entityId == 0 ? render::SelectionClick::Clear : render::SelectionClick::Leave;
    }
    return render::selectionClick(*m_map, m_mapFilter, entityId);
}

void MapPart::reportHiddenEntity(u32 entityId)
{
    emit statusMessage(QStringLiteral("entity %1 is hidden in the viewport and cannot be selected").arg(entityId),
                       5000);
}

const render::MapPick* MapPart::pick() const
{
    return m_mapScene ? render::mapPickOf(*m_mapScene, m_mapPick) : nullptr;
}

const map::Entity* MapPart::entity() const
{
    const render::MapPick* pick = this->pick();
    if (pick == nullptr || !m_map || pick->group >= m_map->groups.size()) {
        return nullptr;
    }
    const map::EntityGroup& group = m_map->groups[pick->group];
    return pick->entity < group.entities.size() ? &group.entities[pick->entity] : nullptr;
}

const map::ObjectTemplate* MapPart::entityTemplate() const
{
    const render::MapPick* pick = this->pick();
    if (pick == nullptr || pick->templateId == render::kNoTemplateId) {
        return nullptr;
    }
    const std::shared_ptr<const map::TemplateIndex> index = m_project.templateIndex();
    return index ? index->find(pick->templateId) : nullptr;
}

AssetRef MapPart::modelRef() const
{
    const render::MapPick* pick = this->pick();
    const project::Catalog* catalog = m_project.catalog();
    if (pick == nullptr || pick->model < 0 || !m_mapScene || !m_project.file() || catalog == nullptr) {
        return {};
    }
    const std::vector<render::MapModel>& models = m_mapScene->objects.models;
    if (static_cast<size_t>(pick->model) >= models.size()) {
        return {};
    }
    const render::MapModel& model = models[static_cast<size_t>(pick->model)];
    const AssetRef key =
        AssetRef::makeRef(AssetKind::Model, model.pack, model.chunk, model.name, m_project.file()->gameRoot);
    const project::AssetEntry* entry = catalog->find(key);
    return entry != nullptr ? catalog->refOf(*entry) : AssetRef{};
}

void MapPart::selectEntityById(u32 entityId)
{
    if (!m_mapScene) {
        return;
    }
    // a pick id is a copy on screen, so the first copy of that record is the
    // one a name resolves to
    if (const u32 pick = pickOfEntity(entityId); pick != 0) {
        selectEntity(pick);
        return;
    }
    emit statusMessage(QStringLiteral("entity %1 stands nowhere on this map").arg(entityId), 5000);
}

const map::Entity* MapPart::entityById(u32 entityId) const
{
    if (!m_map) {
        return nullptr;
    }
    for (const map::EntityGroup& group : m_map->groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id == entityId) {
                return &entity;
            }
        }
    }
    return nullptr;
}

void MapPart::applyEdit(lab::EditRequest request)
{
    if (!m_mapRef) {
        return;
    }
    m_edits.apply(m_mapRef->file, std::move(request));
}

void MapPart::moveEntity(u32 entityId, const Vec3& position)
{
    lab::EditRequest request;
    request.locator = lab::EditLocator::ofEntity(entityId);
    request.field = "20"; // fields 22 and 23 follow it in the session
    request.value.text = positionText(position);
    applyEdit(std::move(request));
}

void MapPart::copyEntity(u32 entityId, const Vec3& position)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Copy;
    request.locator = lab::EditLocator::ofEntity(entityId);
    request.position = positionText(position);
    applyEdit(std::move(request));
}

void MapPart::removeEntity(u32 entityId)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Remove;
    request.locator = lab::EditLocator::ofEntity(entityId);
    applyEdit(std::move(request));
}

void MapPart::applyBatch(std::string label, std::vector<lab::EditRequest> requests)
{
    if (!m_mapRef || requests.empty()) {
        return;
    }
    m_edits.applyBatch(m_mapRef->file, std::move(label), std::move(requests));
}

void MapPart::moveEntities(std::span<const render::EntityMove> asked)
{
    const std::vector<render::EntityMove> moves = render::changingMoves(asked);
    if (moves.size() == 1) {
        const glm::vec3& to = moves.front().to;
        moveEntity(moves.front().entityId, Vec3{to.x, to.y, to.z});
        return;
    }
    std::vector<lab::EditRequest> requests;
    for (const render::EntityMove& move : moves) {
        lab::EditRequest request;
        request.locator = lab::EditLocator::ofEntity(move.entityId);
        request.field = "20";
        request.value.text = positionText(Vec3{move.to.x, move.to.y, move.to.z});
        requests.push_back(std::move(request));
    }
    applyBatch("move of " + entityCount(moves.size()), std::move(requests));
}

void MapPart::copyEntities(const std::vector<std::pair<u32, Vec3>>& copies)
{
    if (copies.size() == 1) {
        copyEntity(copies.front().first, copies.front().second);
        return;
    }
    std::vector<lab::EditRequest> requests;
    for (const auto& [id, position] : copies) {
        lab::EditRequest request;
        request.kind = lab::EditRequest::Kind::Copy;
        request.locator = lab::EditLocator::ofEntity(id);
        request.position = positionText(position);
        requests.push_back(std::move(request));
    }
    applyBatch("copy of " + entityCount(copies.size()), std::move(requests));
}

void MapPart::removeEntities(const std::vector<u32>& entityIds)
{
    if (entityIds.size() == 1) {
        removeEntity(entityIds.front());
        return;
    }
    std::vector<lab::EditRequest> requests;
    for (const u32 id : entityIds) {
        lab::EditRequest request;
        request.kind = lab::EditRequest::Kind::Remove;
        request.locator = lab::EditLocator::ofEntity(id);
        requests.push_back(std::move(request));
    }
    applyBatch("removal of " + entityCount(entityIds.size()), std::move(requests));
}

void MapPart::turnEntities(const std::vector<EntityTurn>& turns, const std::string& label)
{
    std::vector<lab::EditRequest> requests;
    for (const EntityTurn& turn : turns) {
        if (turn.position) {
            lab::EditRequest move;
            move.locator = lab::EditLocator::ofEntity(turn.entity);
            move.field = "20";
            move.value.text = positionText(*turn.position);
            requests.push_back(std::move(move));
        }
        lab::EditRequest rotate;
        rotate.locator = lab::EditLocator::ofEntity(turn.entity);
        rotate.field = "21";
        rotate.value.text = render::rotationValueText(turn.rotation);
        requests.push_back(std::move(rotate));
    }
    if (requests.size() == 1) {
        applyEdit(std::move(requests.front()));
        return;
    }
    applyBatch(label, std::move(requests));
}

void MapPart::addEntity(u32 templateId, const Vec3& position, const std::string& group)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Add;
    request.locator = lab::EditLocator::ofGroup(group.empty() ? std::string(map::kBaseGroupName) : group);
    request.templateId = templateId;
    request.position = positionText(position);
    applyEdit(std::move(request));
}

std::string MapPart::selectedEntityGroup() const
{
    const render::MapPick* pick = this->pick();
    if (pick == nullptr || !m_map || pick->group >= m_map->groups.size()) {
        return map::kBaseGroupName;
    }
    return m_map->groups[pick->group].name;
}

u32 MapPart::unseededSourceOf(u32 templateId) const
{
    if (!m_mapScene) {
        return 0;
    }
    for (const render::MapModel& model : m_mapScene->objects.models) {
        for (const render::MapInstance& instance : model.instances) {
            if (instance.templateId == templateId && !instance.seeded) {
                return instance.entityId;
            }
        }
    }
    return 0;
}

std::vector<map::EntityReference> MapPart::referencesTo(u32 entityId) const
{
    if (!m_map || !m_mapScripts) {
        return {};
    }
    return map::referencesTo(*m_map, *m_mapScripts, entityId);
}

void MapPart::followRefusal(const std::string& file, const std::vector<lab::EditRequest>& requests)
{
    // a move the viewport showed ahead of the session goes back to where
    // the file has the entity, every entity of a batch
    if (!m_mapScene || !holdsFile(file)) {
        return;
    }
    bool placed = false;
    for (const lab::EditRequest& request : requests) {
        if (request.locator.kind != lab::EditLocator::Kind::Entity) {
            continue;
        }
        if (const map::Entity* entity = entityById(request.locator.entity)) {
            render::placeMapEntity(*m_mapScene, *entity);
            placed = true;
        }
    }
    if (placed) {
        emit mapPatched();
    }
}

void MapPart::followStep(const std::string& file, const lab::SessionEdit& edit, EditSessions::StepKind kind,
                         const std::shared_ptr<EditsPart::StepMap>& parsed)
{
    if (!holdsFile(file)) {
        return;
    }
    std::optional<std::vector<EditSessions::MapStep>> mapSteps = EditSessions::mapStepsOf(edit, kind);
    const lab::EditRequest& request = edit.request;
    const bool added =
        !edit.isBatch() && request.kind == lab::EditRequest::Kind::Add && kind != EditSessions::StepKind::Undo;
    // a new entity from a template: the scene copies the instances of an
    // entity of the same template standing at its plain scale; without
    // one the map is read again, which loads the model
    if (added && !mapSteps) {
        if (const u32 source = unseededSourceOf(request.templateId); source != 0) {
            mapSteps = std::vector<EditSessions::MapStep>{
                EditSessions::MapStep{EditSessions::MapStep::Kind::Add, request.newId, source}};
        }
    }
    // the selection stays by ids; the copies of selected entities and a
    // new entity take it over, an entity taken out gives it up
    const map::Entity* current = entity();
    const EditSessions::MapSelection selection = EditSessions::selectionAfter(
        edit, kind, EditSessions::MapSelection{m_selection, current != nullptr ? current->id : 0});
    if (!mapSteps || !patchMap(*parsed, *mapSteps, selection)) {
        reloadMap(selection);
    }
}

void MapPart::followDiscard(const std::string& file)
{
    if (holdsFile(file)) {
        reloadMap();
    }
}

bool MapPart::patchMap(EditsPart::StepMap& parsed, const std::vector<EditSessions::MapStep>& steps,
                       const EditSessions::MapSelection& selection)
{
    // a map job on its way reads bytes older than this step, so the scene it
    // brings has to be read again anyway
    if (!parsed.map || !m_mapScene || !m_map || m_mapJob != 0 || steps.empty()) {
        return false;
    }
    std::vector<render::MapEntityUpdate> updates;
    updates.reserve(steps.size());
    for (const EditSessions::MapStep& step : steps) {
        render::MapEntityChange change = render::MapEntityChange::Moved;
        switch (step.kind) {
        case EditSessions::MapStep::Kind::Move: change = render::MapEntityChange::Moved; break;
        case EditSessions::MapStep::Kind::Add: change = render::MapEntityChange::Added; break;
        case EditSessions::MapStep::Kind::Remove: change = render::MapEntityChange::Removed; break;
        }
        updates.push_back(render::MapEntityUpdate{change, step.entity, step.source});
    }
    QElapsedTimer clock;
    clock.start();
    if (!render::updateMapScene(*m_mapScene, *parsed.map, updates)) {
        log::info("edit", "the scene of the map cannot follow the step in place; reading it again");
        return false;
    }
    m_mapScene->calls = std::move(parsed.calls);
    m_map = std::move(parsed.map);
    m_mapBytes = std::move(parsed.bytes);
    m_mapScripts = std::move(parsed.scripts);
    // the scene is now built from the bytes of the session after the step
    m_sources.document = project::bytesStamp(file::fromUtf8(m_sources.document.path), m_mapBytes);
    log::info("edit", "scene updated in place in {} ms ({} {})", clock.elapsed(), updates.size(),
              updates.size() == 1 ? "change" : "changes");
    m_mapPick = 0; // the pick ids were numbered again
    emit mapPatched();
    restoreSelection(selection);
    return true;
}

} // namespace th::app
