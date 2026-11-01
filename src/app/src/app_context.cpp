#include "app_context.hpp"

#include "thumbnail_provider.hpp"

#include <th/audio/audio.hpp>
#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/export/text_exporter.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>
#include <th/map/map.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_objects.hpp>

#include <QElapsedTimer>
#include <QMetaObject>
#include <QSettings>
#include <QString>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <iterator>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = "cancelled";

/// The settings store of the running application. QSettings is the registry on
/// Windows; the keys are the ones app_settings names, so a value written by an
/// older build under "sound/volume" or "export/preset" still reads back.
class QtSettingsStore : public SettingsStore
{
public:
    [[nodiscard]] std::optional<std::string> get(std::string_view key) const override
    {
        const QVariant value = m_settings.value(QString::fromUtf8(key.data(), static_cast<qsizetype>(key.size())));
        if (!value.isValid()) {
            return std::nullopt;
        }
        return value.toString().toStdString();
    }

    void set(std::string_view key, std::string_view value) override
    {
        m_settings.setValue(QString::fromUtf8(key.data(), static_cast<qsizetype>(key.size())),
                            QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size())));
    }

private:
    mutable QSettings m_settings;
};

/// A key with no chunk that names an audio file. A loose .wav is no content
/// kind of the catalog, so such a key is opened from the path it carries
/// rather than looked up.
[[nodiscard]] bool namesSoundFile(const std::filesystem::path& file)
{
    const std::string extension = file::extension(file);
    return extension == "mp3" || extension == "wav";
}

[[nodiscard]] bool namesVideoFile(const std::filesystem::path& file)
{
    return file::extension(file) == "bik";
}

/// Template index cache of a project, beside the catalog cache. The path is
/// built here because the project file only knows the folder.
constexpr const char* kTemplateIndexCacheName = "templates.bin";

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

/// One Lua chunk of a file, addressed the way a script key spells it: the
/// selector is a record name on a map, a record chunk or name in a pack, or
/// the number of the chunk among the ones the file carries; `which` picks one
/// chunk of a record holding several.
struct FoundScript
{
    std::string name;
    std::string title;
    std::string storedSource;
    Bytes bytecode;
};

/// The chunks a record keeps: a pack holds byte code as a field of an entity
/// template, and the field id depends on the class of the record, so the
/// chunks are found in the bytes rather than looked up by field.
void addRecordChunks(ByteSpan bytes, const std::string& name, const std::string& title, std::vector<FoundScript>& out)
{
    for (const Span& span : script::findChunks(bytes)) {
        FoundScript found;
        found.name = name;
        found.title = title;
        const auto begin = bytes.begin() + static_cast<ptrdiff_t>(span.offset);
        found.bytecode.assign(begin, begin + static_cast<ptrdiff_t>(span.size()));
        out.push_back(std::move(found));
    }
}

/// The number a purely numeric selector stands for.
std::optional<u64> asIndex(const std::string& text)
{
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) {
        return std::nullopt;
    }
    try {
        return std::stoull(text);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

Result<FoundScript> findScript(const std::filesystem::path& path, const std::string& selector, size_t which)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    const std::optional<u64> index = asIndex(selector);
    const container::FileKind kind = container::detectFileKind(*data, data->size());
    std::vector<FoundScript> found;
    if (kind == container::FileKind::MapFile) {
        Result<map::Map> parsed = map::parseMap(*data, path);
        if (!parsed) {
            return parsed.error();
        }
        for (size_t i = 0; i < parsed->scripts.size(); ++i) {
            map::ScriptEntry& entry = parsed->scripts[i];
            const bool wanted = (!selector.empty() && str::iequals(entry.name, selector)) || (index && *index == i);
            if (entry.bytecode.empty() || !wanted) {
                continue;
            }
            FoundScript one;
            one.name = entry.name;
            one.storedSource = std::move(entry.source);
            one.bytecode = std::move(entry.bytecode);
            found.push_back(std::move(one));
        }
    } else if (kind == container::FileKind::ResourcePack) {
        Result<container::Pack> opened = container::Pack::open(path);
        if (!opened) {
            return opened.error();
        }
        // a campaign record of the system pack is addressed by the field path
        // that reaches it, since it carries no chunk of its own
        if (const std::optional<project::PackScriptRecord> at = project::findPackScriptRecord(*opened, selector)) {
            const ByteSpan record =
                opened->bytes().subspan(static_cast<size_t>(at->span.offset), static_cast<size_t>(at->span.size()));
            for (const project::RecordChunk& held : project::recordChunks(record)) {
                FoundScript one;
                one.name = selector;
                one.title = at->name;
                one.storedSource = held.stored;
                const auto begin = record.begin() + static_cast<ptrdiff_t>(held.span.offset);
                one.bytecode.assign(begin, begin + static_cast<ptrdiff_t>(held.span.size()));
                found.push_back(std::move(one));
            }
        }
        for (const container::Entry& item : opened->topList().entries) {
            for (const container::AssetRecord& record : opened->recordsOf(item.id)) {
                if (str::iequals(record.chunk, selector) ||
                    (!record.name.empty() && str::iequals(record.name, selector))) {
                    addRecordChunks(opened->recordBytes(record), record.chunk, record.name, found);
                }
            }
        }
    }
    if (found.empty()) {
        // a loose byte code file, the quest file, or a name nothing carried:
        // the chunks of the raw bytes, addressed by number
        std::vector<FoundScript> all;
        addRecordChunks(*data, file::toUtf8(path.filename()), {}, all);
        if (selector.empty() && all.size() == 1) {
            found.push_back(std::move(all.front()));
        } else if (index && *index < all.size()) {
            found.push_back(std::move(all[static_cast<size_t>(*index)]));
        }
    }
    if (found.empty()) {
        return Error("no script " + (selector.empty() ? std::string("in ") + file::toUtf8(path) : selector) + " in " +
                     file::toUtf8(path));
    }
    if (which >= found.size()) {
        return Error("chunk " + std::to_string(which) + " of " + selector + ": the record carries " +
                     std::to_string(found.size()));
    }
    return std::move(found[which]);
}

/// The pack cache of the application seen as the opener the object builder of
/// a map asks for. The cache hands out shared pointers, so a pack stays alive
/// as long as the builder holds it, even when the cache evicts its own entry.
class CachePacks final : public render::PackOpener
{
public:
    explicit CachePacks(project::PackCache& cache) : m_cache(cache) {}

    [[nodiscard]] Result<std::shared_ptr<const container::Pack>> open(const std::filesystem::path& file) override
    {
        return m_cache.open(file);
    }

private:
    project::PackCache& m_cache;
};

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

    m_exporters = exporter::defaultExporters();
    m_thumbnails = std::make_unique<ThumbnailProvider>(*this);

    m_settingsStore = std::make_unique<QtSettingsStore>();
    StoredSettings stored = fromStore(*m_settingsStore);
    for (const std::string& problem : stored.problems) {
        log::warning("app", "stored setting taken as the default: {}", problem);
    }
    m_settings = std::move(stored.settings);
    log::setMinimumLevel(m_settings.logLevel);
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

void AppContext::applySettings(const AppSettings& settings, bool persist)
{
    AppSettings edited = settings;
    for (const std::string& key : clampSettings(edited)) {
        log::warning("app", "setting out of range, corrected: {}", key);
    }
    m_settings = std::move(edited);
    if (persist) {
        toStore(m_settings, *m_settingsStore);
    }
    // the level is process wide rather than a property of any widget, so it is
    // set here and not by whoever draws the settings
    log::setMinimumLevel(m_settings.logLevel);
    emit settingsChanged();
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
    closeMap();
    // the window has asked about unsaved edits before it comes here; the map
    // is closed first, so nothing reads it again from the original
    discardAllEdits();
    cancelJob(m_saveJob);
    m_saveJob = 0;
    m_saveSlot.reset();
    closeTexture();
    closeSound();
    closeAction();
    closeVideo();
    closeText();
    closeScript();
    closeXml();
    cancelJob(m_catalogJob);
    m_catalogJob = 0;
    m_catalogSlot.reset();
    m_selectedRef.reset();
    m_catalog.reset();
    closeMaterial(); // after the selection, so nothing reopens it
    {
        const std::lock_guard lock(m_indexMutex);
        m_indexCatalog.reset();
        m_chunkIndex.reset();
    }
    {
        const std::lock_guard lock(m_animationIndexMutex);
        m_animationIndexCatalog.reset();
        m_animationIndex.reset();
    }
    {
        const std::lock_guard lock(m_templateIndexMutex);
        m_templateIndexCatalog.reset();
        m_templateIndex.reset();
    }
    m_packs.clear();
    if (m_project) {
        m_project.reset();
        emit projectClosed();
    }
}

void AppContext::openText()
{
    if (!m_project || m_text || m_textJob != 0) {
        return; // read once per project
    }
    const std::filesystem::path root = m_project->gameRoot;
    auto slot = std::make_shared<TextSlot>();
    m_textSlot = slot;
    m_textJob = runTracked(QStringLiteral("Reading the string tables"), [root, slot](const JobProgress& progress,
                                                                                     const CancelToken& cancel) {
        auto data = std::make_shared<TextData>();
        Result<text::LocalizationIndex> strings = text::LocalizationIndex::build(
            root, std::nullopt, [&progress, &cancel](float fraction, const std::string& what) {
                if (!cancel.cancelled()) {
                    progress(fraction * 0.95f, what);
                }
            });
        if (cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }
        if (!strings) {
            return Status(strings.error());
        }
        data->strings = std::move(*strings);
        progress(0.97f, "reading the quests");
        Result<std::vector<quest::Quest>> quests = quest::loadQuests(root / file::fromUtf8(kQuestFile));
        if (!quests) {
            return Status(quests.error());
        }
        data->quests = std::move(*quests);
        slot->text = std::move(data);
        progress(1.0f, "done");
        return Status::success();
    });
}

void AppContext::closeText()
{
    cancelJob(m_textJob);
    m_textJob = 0;
    m_textSlot.reset();
    cancelJob(m_textRefreshJob);
    m_textRefreshJob = 0;
    m_textRefreshSlot.reset();
    m_textStale.clear();
    if (m_text) {
        m_text.reset();
        emit textClosed();
    }
}

void AppContext::adoptText(quint64 id)
{
    m_textJob = 0;
    const std::shared_ptr<TextSlot> slot = std::move(m_textSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->text) {
        emit textFailed(info->message.empty() ? QStringLiteral("the string tables produced nothing")
                                              : QString::fromStdString(info->message));
        return;
    }
    m_text = slot->text;
    emit textOpened();
    // the tables were read from the installation: a file edited meanwhile is
    // read again from its session
    for (const EditSessions::Session& session : m_edits.sessions()) {
        if (session) {
            const std::string file = file::toUtf8(session->relativePath());
            if (holdsTables(file)) {
                refreshText(file);
            }
        }
    }
}

std::string AppContext::tableFile(const text::StringTable& table) const
{
    return editKey(table.path);
}

bool AppContext::holdsTables(const std::string& file) const
{
    if (!m_text) {
        return false;
    }
    const std::vector<text::StringTable>& tables = m_text->strings.tables();
    return std::any_of(tables.begin(), tables.end(),
                       [&](const text::StringTable& table) { return str::iequals(tableFile(table), file); });
}

void AppContext::refreshText(const std::string& file)
{
    m_textStale.insert(file);
    startTextRefresh();
}

void AppContext::startTextRefresh()
{
    if (m_textRefreshJob != 0 || m_textStale.empty() || !m_text || !m_project) {
        return;
    }
    auto slot = std::make_shared<TextRefreshSlot>();
    slot->base = m_text;
    slot->files.assign(m_textStale.begin(), m_textStale.end());
    m_textStale.clear();
    std::vector<std::tuple<std::string, EditSessions::Session, std::filesystem::path>> files;
    for (const std::string& file : slot->files) {
        files.emplace_back(file, m_edits.find(file), m_project->gameRoot / file::fromUtf8(file));
    }
    m_textRefreshSlot = slot;
    // a copy of the tables of the installation and a parse of the edited
    // ones: work for a worker, not for the interface thread
    m_textRefreshJob = runTracked(QStringLiteral("Reading the edited string tables"),
                                  [slot, files](const JobProgress& progress, const CancelToken& cancel) {
                                      auto data = std::make_shared<TextData>(*slot->base);
                                      for (size_t i = 0; i < files.size(); ++i) {
                                          if (cancel.cancelled()) {
                                              return Status(Error(kCancelledMessage));
                                          }
                                          const auto& [file, session, path] = files[i];
                                          progress(static_cast<float>(i) / static_cast<float>(files.size()), file);
                                          Result<std::vector<text::StringTable>> tables =
                                              EditSessions::tablesOf(session, path, file::fromUtf8(file));
                                          if (!tables) {
                                              return Status(Error(file + ": " + tables.error().message));
                                          }
                                          data->strings.replaceTables(path, std::move(*tables));
                                      }
                                      slot->text = std::move(data);
                                      progress(1.0f, "done");
                                      return Status::success();
                                  });
}

void AppContext::adoptTextRefresh(quint64 id)
{
    m_textRefreshJob = 0;
    const std::shared_ptr<TextRefreshSlot> slot = std::move(m_textRefreshSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (info && info->state == JobState::Finished && slot && slot->text) {
        if (m_text == slot->base) {
            m_text = slot->text;
            QStringList files;
            for (const std::string& file : slot->files) {
                files << QString::fromStdString(file);
            }
            log::info("text", "the tables of {} read again from the edits",
                      files.join(QStringLiteral(", ")).toStdString());
            emit textEdited(files);
        } else if (m_text) {
            // the tables were read again from the installation meanwhile
            m_textStale.insert(slot->files.begin(), slot->files.end());
        }
    } else if (info && info->state == JobState::Failed) {
        log::error("text", "the edited string tables do not read: {}", info->message);
    }
    startTextRefresh();
}

void AppContext::openAsset(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (isScriptRef(ref)) {
        // no catalog entry to resolve: a Lua chunk is a field of a record, not
        // a record of its own; a map's own script still needs the map open,
        // for Mentions and the Map panel to have something to show against.
        // The chunk opens once the map job lands, not before it, so the map
        // does not steal the centre widget back from the script afterwards.
        if (file::extension(ref.file) == "omp") {
            AssetRef mapRef;
            mapRef.kind = AssetKind::Map;
            mapRef.file = ref.file;
            m_pendingScriptRef = ref;
            openMap(mapRef);
            return;
        }
        openScript(ref);
        return;
    }
    if (isXmlRef(ref)) {
        // an XML block is a field of the pack itself, not a record either
        openXml(ref);
        return;
    }
    const project::AssetEntry* entry = m_catalog ? m_catalog->find(ref) : nullptr;
    if (entry == nullptr && ref.chunk.empty() && namesSoundFile(ref.file)) {
        openSound(ref); // a loose audio file, catalogued or not
        return;
    }
    if (entry == nullptr && ref.chunk.empty() && namesVideoFile(ref.file)) {
        openVideo(ref); // the same for a video outside the folders of the game
        return;
    }
    if (entry == nullptr) {
        // no kind to report against, so there is no one document's failed
        // signal for this - the status bar, the log and the toast all carry
        // the same line
        const QString message =
            QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString()));
        log::error("app", "no asset {} in the catalog", ref.toString());
        emit statusMessage(message, 8000);
        emit openFailed(message);
        return;
    }
    switch (entry->kind) {
    case AssetKind::Model: openModel(ref); return;
    case AssetKind::Texture: openTexture(ref); return;
    case AssetKind::Map: openMap(ref); return;
    case AssetKind::Sound:
    case AssetKind::Voice:
    case AssetKind::Speech: openSound(ref); return;
    case AssetKind::Video: openVideo(ref); return;
    case AssetKind::Action:
        // the inspector still describes the record while the document lists it
        select(entry);
        openAction(ref);
        return;
    default: break;
    }
    // a kind no document reads is still shown: the inspector describes the
    // record, which is what a link row of a template or an action leads to
    select(entry);
    emit statusMessage(QStringLiteral("%1 is a %2; no document reads that kind yet")
                           .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))),
                       8000);
}

void AppContext::openAssetWhenReady(const AssetRef& ref)
{
    // a whole pack is no asset of the catalog: --open names it for the edits
    // of --edit, and a document of its own (--lab, --document tables) shows it
    if (ref.chunk.empty() && ContentRoot::classify(ref.file) == ContentKind::ResourcePack) {
        log::info("app", "{} is opened as a whole for its edits, by no document of its own", file::toUtf8(ref.file));
        return;
    }
    if (m_catalog) {
        openAsset(ref);
        return;
    }
    m_pendingAssetRef = ref;
}

void AppContext::openModel(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (!m_project) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    if (!catalog) {
        m_pendingAssetRef = ref; // opened as soon as the catalog arrives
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

    closeMap(); // one viewport, one document: the map that was open lets go
    cancelJob(m_modelJob);
    cancelJob(m_matchJob); // the shared clips of the previous model are stale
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

void AppContext::closeModel()
{
    cancelJob(m_modelJob);
    m_modelJob = 0;
    m_modelSlot.reset();
    cancelJob(m_matchJob);
    m_matchJob = 0;
    m_matchSlot.reset();
    m_animationMatch.clear();
    m_pendingAssetRef.reset();
    m_pendingAnimation.clear();
    m_selectedPart = -1;
    m_pendingPart = -1;
    if (!m_modelScene) {
        return;
    }
    m_player.setModel(nullptr);
    m_modelScene.reset();
    m_modelRef.reset();
    emit modelClosed();
    emit playbackChanged(); // the frame timer of the viewport stops with it
    refreshMaterial();
}

void AppContext::openTexture(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (!m_project) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    if (!catalog) {
        m_pendingAssetRef = ref; // opened as soon as the catalog arrives
        return;
    }
    const project::AssetEntry* entry = catalog->find(ref);
    if (entry == nullptr) {
        emit textureFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry->kind != AssetKind::Texture) {
        emit textureFailed(
            QStringLiteral("%1 is a %2, not a picture")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    cancelJob(m_textureJob);
    auto slot = std::make_shared<TextureSlot>();
    slot->ref = catalog->refOf(*entry);
    m_textureSlot = slot;
    const std::filesystem::path path = entry->file;
    m_textureJob =
        runTracked(QStringLiteral("Opening %1").arg(QString::fromStdString(entry->name)),
                   [this, path, slot](const JobProgress& progress, const CancelToken& cancel) {
                       auto texture = std::make_shared<OpenTexture>();
                       if (slot->ref.chunk.empty()) {
                           // no chunk: a loose .dds beside the packs, the only place the
                           // installation keeps a real DDS file
                           progress(0.2f, "reading the file");
                           Result<Bytes> data = file::readAll(path);
                           if (!data) {
                               return Status(data.error());
                           }
                           if (cancel.cancelled()) {
                               return Status(Error(kCancelledMessage));
                           }
                           progress(0.6f, "decoding the levels");
                           Result<image::Image> decoded = image::decodeDds(*data, file::toUtf8(path.filename()));
                           if (!decoded) {
                               return Status(decoded.error());
                           }
                           texture->image = std::move(*decoded);
                       } else {
                           progress(0.2f, "reading the pack");
                           const Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(path);
                           if (!pack) {
                               return Status(pack.error());
                           }
                           if (cancel.cancelled()) {
                               return Status(Error(kCancelledMessage));
                           }
                           const container::AssetRecord* record = (*pack)->findRecord(slot->ref.chunk);
                           if (record == nullptr) {
                               return Status(Error("no record " + slot->ref.chunk + " in " + file::toUtf8(path)));
                           }
                           progress(0.6f, "decoding the levels");
                           Result<image::Image> decoded = image::loadTexture(*record, (*pack)->bytes());
                           if (!decoded) {
                               return Status(decoded.error());
                           }
                           texture->image = std::move(*decoded);
                           texture->recordClass = record->record.flagText();
                       }
                       slot->texture = std::move(texture);
                       progress(1.0f, "done");
                       return Status::success();
                   });
}

void AppContext::openSound(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (!m_project) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    const project::AssetEntry* entry = catalog ? catalog->find(ref) : nullptr;
    if (entry == nullptr && !(ref.chunk.empty() && namesSoundFile(ref.file))) {
        if (!catalog) {
            m_pendingAssetRef = ref; // opened as soon as the catalog arrives
            return;
        }
        emit soundFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry != nullptr && entry->kind != AssetKind::Sound && entry->kind != AssetKind::Voice &&
        entry->kind != AssetKind::Speech) {
        emit soundFailed(
            QStringLiteral("%1 is a %2, not a sound")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    cancelJob(m_soundJob);
    auto slot = std::make_shared<SoundSlot>();
    slot->ref = entry != nullptr ? catalog->refOf(*entry) : ref;
    m_soundSlot = slot;
    // the catalog stores absolute paths; a key handed in on the command line
    // may spell either one, so a relative path is resolved against the root
    std::filesystem::path path = entry != nullptr ? entry->file : ref.file;
    if (path.is_relative()) {
        path = m_project->gameRoot / path;
    }
    const std::string title = slot->ref.name.empty() ? file::toUtf8(path.filename()) : slot->ref.name;
    m_soundJob =
        runTracked(QStringLiteral("Opening %1").arg(QString::fromStdString(title)),
                   [this, path, title, slot](const JobProgress& progress, const CancelToken& cancel) {
                       auto open = std::make_shared<OpenSound>();
                       if (slot->ref.chunk.empty()) {
                           progress(0.2f, "reading the file");
                           Result<Bytes> data = file::readAll(path);
                           if (!data) {
                               return Status(data.error());
                           }
                           if (cancel.cancelled()) {
                               return Status(Error(kCancelledMessage));
                           }
                           open->byteSize = data->size();
                           open->container = audio::containerOf(ByteSpan(*data));
                           progress(0.5f, "decoding the samples");
                           Result<audio::AudioClip> decoded = audio::decode(ByteSpan(*data), title);
                           if (!decoded) {
                               return Status(decoded.error());
                           }
                           open->clip = std::move(*decoded);
                       } else {
                           progress(0.2f, "reading the pack");
                           const Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(path);
                           if (!pack) {
                               return Status(pack.error());
                           }
                           if (cancel.cancelled()) {
                               return Status(Error(kCancelledMessage));
                           }
                           const container::AssetRecord* record = (*pack)->findRecord(slot->ref.chunk);
                           if (record == nullptr) {
                               return Status(Error("no record " + slot->ref.chunk + " in " + file::toUtf8(path)));
                           }
                           const Result<audio::SoundEffect> effect = audio::soundEffectData(**pack, *record);
                           if (!effect) {
                               return Status(effect.error());
                           }
                           open->sourceName = effect->sourceName;
                           open->format = effect->format;
                           open->extra = effect->extra;
                           open->container = effect->container;
                           open->recordClass = record->record.flagText();
                           open->byteSize = effect->data.size();
                           progress(0.5f, "decoding the samples");
                           // the span views the pack buffer, which the cache keeps alive
                           // for the length of this call; the clip owns its samples
                           Result<audio::AudioClip> decoded =
                               audio::decode(effect->data, effect->name.empty() ? title : effect->name);
                           if (!decoded) {
                               return Status(decoded.error());
                           }
                           open->clip = std::move(*decoded);
                       }
                       slot->sound = std::move(open);
                       progress(1.0f, "done");
                       return Status::success();
                   });
}

void AppContext::closeSound()
{
    cancelJob(m_soundJob);
    m_soundJob = 0;
    m_soundSlot.reset();
    if (!m_sound) {
        return;
    }
    m_sound.reset();
    m_soundRef.reset();
    emit soundClosed();
}

void AppContext::adoptSound(quint64 id)
{
    m_soundJob = 0;
    const std::shared_ptr<SoundSlot> slot = std::move(m_soundSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->sound) {
        emit soundFailed(info->message.empty() ? QStringLiteral("the sound produced no samples")
                                               : QString::fromStdString(info->message));
        return;
    }
    m_sound = slot->sound;
    m_soundRef = slot->ref;
    emit soundOpened(QString::fromStdString(m_sound->clip.name));
}

void AppContext::openAction(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (!m_project) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    if (!catalog) {
        m_pendingAssetRef = ref; // opened as soon as the catalog arrives
        return;
    }
    const project::AssetEntry* entry = catalog->find(ref);
    if (entry == nullptr) {
        emit actionFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry->kind != AssetKind::Action) {
        emit actionFailed(
            QStringLiteral("%1 is a %2, not a sound action")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    cancelJob(m_actionJob);
    auto slot = std::make_shared<ActionSlot>();
    slot->ref = catalog->refOf(*entry);
    m_actionSlot = slot;
    const std::filesystem::path path = entry->file;
    const std::filesystem::path root = m_project->gameRoot;
    // an action is a record of a namespace item, not of the main list, so it
    // is read where the catalog found it rather than looked up by chunk
    container::AssetRecord record;
    record.span = Span{entry->offset, entry->offset + entry->size};
    record.chunk = entry->chunk;
    record.name = entry->name;
    m_actionJob = runTracked(
        QStringLiteral("Opening %1").arg(QString::fromStdString(entry->name)),
        [this, path, root, catalog, slot, record](const JobProgress& progress, const CancelToken& cancel) mutable {
            progress(0.1f, "reading the pack");
            const Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(path);
            if (!pack) {
                return Status(pack.error());
            }
            const std::optional<container::Record> parsed = container::parseRecord((*pack)->bytes(), record.span);
            if (!parsed) {
                return Status(Error("no record " + slot->ref.chunk + " in " + file::toUtf8(path)));
            }
            record.record = *parsed;
            Result<effect::Action> action = effect::parseAction((*pack)->bytes(), record);
            if (!action) {
                return Status(action.error());
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            progress(0.4f, "looking up the sounds");
            exporter::ActionResolver resolver;
            resolver.pack = pack->get();
            // built once per catalog; the sounds of half of the events lie in other packs
            const std::shared_ptr<const project::ChunkIndex> chunks = chunkIndexFor(catalog);
            resolver.chunks = chunks.get();
            resolver.gameRoot = root;
            auto open = std::make_shared<OpenAction>();
            open->rows = exporter::actionRows(*action, resolver);
            open->sounds.reserve(open->rows.size());
            for (exporter::ActionEventRow& row : open->rows) {
                std::optional<AssetRef> sound;
                if (row.sound.resolved) {
                    const AssetRef key =
                        AssetRef::makeRef(AssetKind::Sound, row.sound.path, row.soundChunk, row.soundName, root);
                    if (const project::AssetEntry* found = catalog->find(key)) {
                        sound = catalog->refOf(*found);
                    }
                }
                // a record the index names but the catalog does not list cannot be opened
                row.sound.resolved = sound.has_value();
                open->sounds.push_back(std::move(sound));
            }
            open->action = std::move(*action);
            slot->action = std::move(open);
            progress(1.0f, "done");
            return Status::success();
        });
}

void AppContext::closeAction()
{
    cancelJob(m_actionJob);
    m_actionJob = 0;
    m_actionSlot.reset();
    if (!m_action) {
        return;
    }
    m_action.reset();
    m_actionRef.reset();
    emit actionClosed();
}

void AppContext::adoptAction(quint64 id)
{
    m_actionJob = 0;
    const std::shared_ptr<ActionSlot> slot = std::move(m_actionSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->action) {
        emit actionFailed(info->message.empty() ? QStringLiteral("the action could not be read")
                                                : QString::fromStdString(info->message));
        return;
    }
    m_action = slot->action;
    m_actionRef = slot->ref;
    emit actionOpened(QString::fromStdString(m_action->action.name));
}

void AppContext::openVideo(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (!m_project) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    const project::AssetEntry* entry = catalog ? catalog->find(ref) : nullptr;
    if (entry == nullptr && !(ref.chunk.empty() && namesVideoFile(ref.file))) {
        if (!catalog) {
            m_pendingAssetRef = ref; // opened as soon as the catalog arrives
            return;
        }
        emit videoFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry != nullptr && entry->kind != AssetKind::Video) {
        emit videoFailed(
            QStringLiteral("%1 is a %2, not a video")
                .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }

    cancelJob(m_videoJob);
    auto slot = std::make_shared<VideoSlot>();
    slot->ref = entry != nullptr ? catalog->refOf(*entry) : ref;
    m_videoSlot = slot;
    std::filesystem::path path = entry != nullptr ? entry->file : ref.file;
    if (path.is_relative()) {
        path = m_project->gameRoot / path;
    }
    const std::string title = slot->ref.name.empty() ? file::toUtf8(path.filename()) : slot->ref.name;
    m_videoJob = runTracked(QStringLiteral("Opening %1").arg(QString::fromStdString(title)),
                            [path, slot](const JobProgress& progress, const CancelToken& cancel) {
                                progress(0.3f, "reading the streams");
                                Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(path);
                                if (!decoder) {
                                    return Status(decoder.error());
                                }
                                if (cancel.cancelled()) {
                                    return Status(Error(kCancelledMessage));
                                }
                                auto open = std::make_shared<OpenVideo>();
                                open->info = (*decoder)->info();
                                open->decoder = std::shared_ptr<video::VideoDecoder>(std::move(*decoder));
                                std::error_code code;
                                const std::uintmax_t size = std::filesystem::file_size(path, code);
                                open->byteSize = code ? 0 : static_cast<u64>(size);
                                slot->video = std::move(open);
                                progress(1.0f, "done");
                                return Status::success();
                            });
}

void AppContext::closeVideo()
{
    cancelJob(m_videoJob);
    m_videoJob = 0;
    m_videoSlot.reset();
    if (!m_video) {
        return;
    }
    m_video.reset();
    m_videoRef.reset();
    emit videoClosed();
}

void AppContext::adoptVideo(quint64 id)
{
    m_videoJob = 0;
    const std::shared_ptr<VideoSlot> slot = std::move(m_videoSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->video) {
        emit videoFailed(info->message.empty() ? QStringLiteral("the video did not open")
                                               : QString::fromStdString(info->message));
        return;
    }
    m_video = slot->video;
    m_videoRef = slot->ref;
    emit videoOpened(QString::fromStdString(m_videoRef->name.empty() ? file::toUtf8(m_videoRef->file.filename())
                                                                     : m_videoRef->name));
}

void AppContext::openMap(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (!m_project) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    if (!catalog) {
        m_pendingAssetRef = ref; // opened as soon as the catalog arrives
        return;
    }
    const project::AssetEntry* entry = catalog->find(ref);
    if (entry == nullptr) {
        emit mapFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    if (entry->kind != AssetKind::Map) {
        emit mapFailed(QStringLiteral("%1 is a %2, not a map")
                           .arg(QString::fromStdString(entry->name), QString::fromLatin1(assetKindName(entry->kind))));
        return;
    }
    // the session of the map that is open stays either way; the window asks
    // before another map takes its place while it holds unsaved edits
    const std::string key = editKey(entry->file);
    if (m_mapRef && editKey(m_mapRef->file) != key && m_mapLeaveGuard) {
        const EditSessions::Session open = m_edits.find(editKey(m_mapRef->file));
        if (open && open->dirty() && !m_mapLeaveGuard(catalog->refOf(*entry))) {
            return;
        }
    }
    const EditSessions::Session session = m_edits.find(key);
    startMapJob(*entry, session ? session->sharedBytes() : nullptr, false);
}

void AppContext::reloadMap(std::optional<EditSessions::MapSelection> selection)
{
    if (!m_mapRef || !m_catalog) {
        return;
    }
    const project::AssetEntry* entry = m_catalog->find(*m_mapRef);
    const EditSessions::Session session = m_edits.find(editKey(m_mapRef->file));
    if (entry == nullptr) {
        return;
    }
    startMapJob(*entry, session ? session->sharedBytes() : nullptr, true, std::move(selection));
}

void AppContext::startMapJob(const project::AssetEntry& entry, std::shared_ptr<const Bytes> bytes, bool reload,
                             std::optional<EditSessions::MapSelection> selection)
{
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    if (!m_project || !catalog) {
        return;
    }
    if (!reload) {
        closeModel(); // the viewport is shared, so the model that was open lets go
    }
    cancelJob(m_mapJob);
    auto slot = std::make_shared<MapSlot>();
    slot->ref = catalog->refOf(entry);
    slot->reload = reload;
    if (selection) {
        slot->selection = std::move(*selection);
    } else if (reload) {
        const map::Entity* current = mapEntity();
        slot->selection = EditSessions::MapSelection{m_selection, current != nullptr ? current->id : 0};
    }
    m_mapSlot = slot;
    const std::filesystem::path path = entry.file;
    const std::filesystem::path cacheFile = m_project->cacheDir / kTemplateIndexCacheName;
    m_mapJob = runTracked(
        QStringLiteral("%1 %2").arg(reload ? QStringLiteral("Reading again") : QStringLiteral("Opening"),
                                    QString::fromStdString(entry.name)),
        [this, catalog, path, cacheFile, slot, bytes](const JobProgress& progress, const CancelToken& cancel) {
            StageClock stages;
            progress(0.02f, "reading the map file");
            // an edited map is read from the bytes of its session, the file
            // on disk is the original
            std::shared_ptr<const Bytes> data = bytes;
            if (!data) {
                Result<Bytes> read = file::readAll(path);
                if (!read) {
                    return Status(read.error());
                }
                data = std::make_shared<const Bytes>(std::move(*read));
            }
            Result<map::Map> parsed = map::parseMap(*data, path);
            if (!parsed) {
                return Status(parsed.error());
            }
            slot->bytes = std::move(data);
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            stages.mark("read");
            progress(0.08f, "building the terrain");
            auto scene = std::make_shared<render::MapScene>(render::buildMapScene(*parsed));
            if (scene->tiles.empty()) {
                return Status(Error("no terrain in " + file::toUtf8(path)));
            }
            stages.mark("terrain");

            const Result<std::shared_ptr<const map::TemplateIndex>> templates = templateIndexFor(
                catalog, cacheFile,
                [&progress](float fraction, const std::string& message) { progress(0.1f + fraction * 0.3f, message); },
                cancel);
            if (!templates) {
                return Status(templates.error());
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            stages.mark("templates");
            const std::shared_ptr<const project::ChunkIndex> chunks = chunkIndexFor(catalog);
            stages.mark("chunk index");
            // built per job, so the packs it opens fall back to the cache and
            // its eviction as soon as the map is read
            const project::InstallationPacks source(*chunks, m_packs);
            CachePacks opener(m_packs);
            scene->objects = render::buildMapObjects(
                *parsed, **templates, opener, &source,
                [&progress](size_t done, size_t total) {
                    progress(0.45f + 0.5f * (total != 0 ? static_cast<float>(done) / static_cast<float>(total) : 1.0f),
                             std::to_string(done) + " of " + std::to_string(total) + " entities");
                },
                &cancel);
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            stages.mark("objects");
            progress(0.96f, "reading the terrain textures");
            // a set that cannot be read keeps the height ramp; the miss is
            // logged, not raised: the map is still worth showing
            if (Status status = render::buildTerrainTextures(*parsed, **templates, opener, *scene); !status) {
                log::warning("app", "terrain textures of {}: {}", parsed->mapId, status.error().message);
            }
            stages.mark("textures");
            // same rule for the lighting: a preset that cannot be read keeps
            // the default light of the scene
            if (Status status = render::buildMapEnvironment(*parsed, **templates, opener, *scene); !status) {
                log::warning("app", "environment of {}: {}", parsed->mapId, status.error().message);
            }
            stages.mark("environment");
            progress(0.97f, "sorting the markers");
            scene->markers = render::buildMapMarkers(*parsed, scene->objects);
            // every instance and every marker gets its own pick id, so a click
            // in the viewport names one entity of the file
            render::numberMapPicks(*scene);
            stages.mark("markers");

            progress(0.98f, "reading the scripts of the map");
            slot->scripts = std::make_shared<const map::MapScriptIndex>(map::MapScriptIndex::build(*parsed));
            scene->calls = map::buildScriptCalls(*parsed, *slot->scripts);
            stages.mark("scripts");
            const project::PackCache::Stats packs = m_packs.stats();
            log::info("map",
                      "{} read in {} ms: {} ({} entities, {} instances of {} models in {} batches; pack cache {} "
                      "MB after {} reads)",
                      parsed->mapId, stages.totalMs(), stages.text(), scene->objects.stats.entities,
                      scene->objects.instanceCount(), scene->objects.models.size(), scene->objects.batchCount(),
                      packs.totalBytes >> 20, packs.misses);
            slot->scene = std::move(scene);
            slot->map = std::make_shared<const map::Map>(std::move(*parsed));
            progress(1.0f, "done");
            return Status::success();
        });
}

void AppContext::closeMap()
{
    cancelJob(m_mapJob);
    m_mapJob = 0;
    m_mapSlot.reset();
    m_pendingScriptRef.reset();
    if (!m_mapScene) {
        return;
    }
    m_mapScene.reset();
    m_map.reset();
    m_mapBytes.reset();
    m_mapScripts.reset();
    m_mapRef.reset();
    selectMapEntity(0);
    selectCutscene({});
    emit mapClosed();
}

void AppContext::selectMapEntity(u32 pickId)
{
    // an id no longer in the table is the same as none: the map behind it was
    // replaced while the click was in flight
    const render::MapPick* pick = m_mapScene ? render::mapPickOf(*m_mapScene, pickId) : nullptr;
    if (pick != nullptr && !mapEntityShown(pick->entityId)) {
        reportHiddenEntity(pick->entityId);
        pick = nullptr;
    }
    const u32 wanted = pick != nullptr ? pickId : 0;
    std::vector<u32> selection;
    if (pick != nullptr) {
        selection.push_back(pick->entityId);
    }
    if (m_mapPick == wanted && m_selection == selection) {
        return;
    }
    m_mapPick = wanted;
    m_selection = std::move(selection);
    emit mapEntitySelected(m_mapPick);
}

u32 AppContext::pickOfEntity(u32 entityId) const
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

std::vector<const map::Entity*> AppContext::mapSelectionEntities() const
{
    std::vector<const map::Entity*> out;
    for (const u32 id : m_selection) {
        if (const map::Entity* entity = mapEntityById(id)) {
            out.push_back(entity);
        }
    }
    return out;
}

void AppContext::toggleMapSelection(u32 pickId)
{
    const render::MapPick* pick = m_mapScene ? render::mapPickOf(*m_mapScene, pickId) : nullptr;
    if (pick == nullptr) {
        return;
    }
    if (!mapEntityShown(pick->entityId)) {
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
        const render::MapPick* current = mapPick();
        if (current == nullptr || current->entityId == pick->entityId) {
            m_mapPick = m_selection.empty() ? 0 : pickOfEntity(m_selection.back());
        }
    }
    emit mapEntitySelected(m_mapPick);
}

void AppContext::extendMapSelection(u32 pickId)
{
    const render::MapPick* pick = m_mapScene ? render::mapPickOf(*m_mapScene, pickId) : nullptr;
    if (pick == nullptr) {
        return;
    }
    if (!mapEntityShown(pick->entityId)) {
        reportHiddenEntity(pick->entityId);
        return;
    }
    if (std::find(m_selection.begin(), m_selection.end(), pick->entityId) == m_selection.end()) {
        m_selection.push_back(pick->entityId);
    }
    m_mapPick = pickId;
    emit mapEntitySelected(m_mapPick);
}

void AppContext::selectMapEntities(const std::vector<u32>& ids, bool add, u32 current)
{
    if (!m_mapScene) {
        return;
    }
    const render::MapPick* before = mapPick();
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

void AppContext::restoreMapSelection(const EditSessions::MapSelection& selection)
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

void AppContext::setMapFilter(const render::MapFilter& filter)
{
    m_mapFilter = filter;
    if (!m_map || m_selection.empty()) {
        return;
    }
    const render::MapPick* pick = mapPick();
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

bool AppContext::mapEntityShown(u32 entityId) const
{
    const u32 one[] = {entityId};
    return m_map && !render::shownSelection(*m_map, m_mapFilter, one).ids.empty();
}

void AppContext::reportHiddenEntity(u32 entityId)
{
    emit statusMessage(QStringLiteral("entity %1 is hidden in the viewport and cannot be selected").arg(entityId),
                       5000);
}

const render::MapPick* AppContext::mapPick() const
{
    return m_mapScene ? render::mapPickOf(*m_mapScene, m_mapPick) : nullptr;
}

const map::Entity* AppContext::mapEntity() const
{
    const render::MapPick* pick = mapPick();
    if (pick == nullptr || !m_map || pick->group >= m_map->groups.size()) {
        return nullptr;
    }
    const map::EntityGroup& group = m_map->groups[pick->group];
    return pick->entity < group.entities.size() ? &group.entities[pick->entity] : nullptr;
}

const map::ObjectTemplate* AppContext::mapTemplate() const
{
    const render::MapPick* pick = mapPick();
    if (pick == nullptr || pick->templateId == render::kNoTemplateId) {
        return nullptr;
    }
    const std::lock_guard<std::mutex> lock(m_templateIndexMutex);
    return m_templateIndex ? m_templateIndex->find(pick->templateId) : nullptr;
}

AssetRef AppContext::mapModelRef() const
{
    const render::MapPick* pick = mapPick();
    if (pick == nullptr || pick->model < 0 || !m_mapScene || !m_project || !m_catalog) {
        return {};
    }
    const std::vector<render::MapModel>& models = m_mapScene->objects.models;
    if (static_cast<size_t>(pick->model) >= models.size()) {
        return {};
    }
    const render::MapModel& model = models[static_cast<size_t>(pick->model)];
    const AssetRef key = AssetRef::makeRef(AssetKind::Model, model.pack, model.chunk, model.name, m_project->gameRoot);
    const project::AssetEntry* entry = m_catalog->find(key);
    return entry != nullptr ? m_catalog->refOf(*entry) : AssetRef{};
}

void AppContext::selectMapEntityById(u32 entityId)
{
    if (!m_mapScene) {
        return;
    }
    // a pick id is a copy on screen, so the first copy of that record is the
    // one a name resolves to
    if (const u32 pick = pickOfEntity(entityId); pick != 0) {
        selectMapEntity(pick);
        return;
    }
    emit statusMessage(QStringLiteral("entity %1 stands nowhere on this map").arg(entityId), 5000);
}

const map::Entity* AppContext::mapEntityById(u32 entityId) const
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

namespace {

/// "x,y,z" with nine significant digits, the form valueText() gives a float
/// field and the session reads back to the same bits.
std::string positionText(const Vec3& position)
{
    char text[96];
    std::snprintf(text, sizeof text, "%.9g,%.9g,%.9g", static_cast<double>(position.x), static_cast<double>(position.y),
                  static_cast<double>(position.z));
    return text;
}

} // namespace

void AppContext::applyMapEdit(lab::EditRequest request)
{
    if (!m_mapRef) {
        return;
    }
    applyEdit(m_mapRef->file, std::move(request));
}

void AppContext::moveMapEntity(u32 entityId, const Vec3& position)
{
    lab::EditRequest request;
    request.locator = lab::EditLocator::ofEntity(entityId);
    request.field = "20"; // fields 22 and 23 follow it in the session
    request.value.text = positionText(position);
    applyMapEdit(std::move(request));
}

void AppContext::copyMapEntity(u32 entityId, const Vec3& position)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Copy;
    request.locator = lab::EditLocator::ofEntity(entityId);
    request.position = positionText(position);
    applyMapEdit(std::move(request));
}

void AppContext::removeMapEntity(u32 entityId)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Remove;
    request.locator = lab::EditLocator::ofEntity(entityId);
    applyMapEdit(std::move(request));
}

namespace {

/// "3 entities", "1 entity".
std::string entityCount(size_t count)
{
    return count == 1 ? std::string("1 entity") : str::format("{} entities", count);
}

} // namespace

void AppContext::applyMapBatch(std::string label, std::vector<lab::EditRequest> requests)
{
    if (!m_mapRef || requests.empty()) {
        return;
    }
    applyEditBatch(m_mapRef->file, std::move(label), std::move(requests));
}

void AppContext::moveMapEntities(const std::vector<std::pair<u32, Vec3>>& moves)
{
    if (moves.size() == 1) {
        moveMapEntity(moves.front().first, moves.front().second);
        return;
    }
    std::vector<lab::EditRequest> requests;
    for (const auto& [id, position] : moves) {
        lab::EditRequest request;
        request.locator = lab::EditLocator::ofEntity(id);
        request.field = "20";
        request.value.text = positionText(position);
        requests.push_back(std::move(request));
    }
    applyMapBatch("move of " + entityCount(moves.size()), std::move(requests));
}

void AppContext::copyMapEntities(const std::vector<std::pair<u32, Vec3>>& copies)
{
    if (copies.size() == 1) {
        copyMapEntity(copies.front().first, copies.front().second);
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
    applyMapBatch("copy of " + entityCount(copies.size()), std::move(requests));
}

void AppContext::removeMapEntities(const std::vector<u32>& entityIds)
{
    if (entityIds.size() == 1) {
        removeMapEntity(entityIds.front());
        return;
    }
    std::vector<lab::EditRequest> requests;
    for (const u32 id : entityIds) {
        lab::EditRequest request;
        request.kind = lab::EditRequest::Kind::Remove;
        request.locator = lab::EditLocator::ofEntity(id);
        requests.push_back(std::move(request));
    }
    applyMapBatch("removal of " + entityCount(entityIds.size()), std::move(requests));
}

void AppContext::turnMapEntities(const std::vector<EntityTurn>& turns, const std::string& label)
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
        applyMapEdit(std::move(requests.front()));
        return;
    }
    applyMapBatch(label, std::move(requests));
}

void AppContext::addMapEntity(u32 templateId, const Vec3& position, const std::string& group)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Add;
    request.locator = lab::EditLocator::ofGroup(group.empty() ? std::string(map::kBaseGroupName) : group);
    request.templateId = templateId;
    request.position = positionText(position);
    applyMapEdit(std::move(request));
}

std::string AppContext::selectedEntityGroup() const
{
    const render::MapPick* pick = mapPick();
    if (pick == nullptr || !m_map || pick->group >= m_map->groups.size()) {
        return map::kBaseGroupName;
    }
    return m_map->groups[pick->group].name;
}

std::shared_ptr<const map::TemplateIndex> AppContext::templateIndex() const
{
    const std::lock_guard lock(m_templateIndexMutex);
    return m_templateIndex;
}

lab::TemplateLookup AppContext::templateLookup() const
{
    // the index is immutable once built, so the worker reads it without the lock
    const std::shared_ptr<const map::TemplateIndex> index = templateIndex();
    if (!index) {
        return {};
    }
    return [index](u32 id) -> std::optional<lab::TemplateFacts> {
        const map::ObjectTemplate* found = index->find(id);
        if (found == nullptr) {
            return std::nullopt;
        }
        lab::TemplateFacts facts;
        facts.id = found->id;
        facts.flag = found->flag;
        facts.name = found->name;
        return facts;
    };
}

u32 AppContext::unseededSourceOf(u32 templateId) const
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

std::vector<map::EntityReference> AppContext::mapReferencesTo(u32 entityId) const
{
    if (!m_map || !m_mapScripts) {
        return {};
    }
    return map::referencesTo(*m_map, *m_mapScripts, entityId);
}

void AppContext::selectCutscene(const CutsceneSelection& selection)
{
    CutsceneSelection wanted = selection;
    const size_t bodies = m_map ? m_map->cutsceneBodies.size() : 0;
    if (wanted.body < 0 || static_cast<size_t>(wanted.body) >= bodies) {
        wanted = {};
    } else {
        const map::CutsceneBody& body = m_map->cutsceneBodies[static_cast<size_t>(wanted.body)];
        if (wanted.track < 0 || static_cast<size_t>(wanted.track) >= body.tracks.size()) {
            wanted.track = -1;
            wanted.event = -1;
        } else {
            const map::CutsceneTrack& track = body.tracks[static_cast<size_t>(wanted.track)];
            if (wanted.event < 0 || static_cast<size_t>(wanted.event) >= track.events.size()) {
                wanted.event = -1;
            }
        }
    }
    if (wanted == m_cutscene) {
        return;
    }
    m_cutscene = wanted;
    emit cutsceneSelected();
}

const map::CutsceneBody* AppContext::cutsceneBody() const
{
    if (!m_map || m_cutscene.body < 0 || static_cast<size_t>(m_cutscene.body) >= m_map->cutsceneBodies.size()) {
        return nullptr;
    }
    return &m_map->cutsceneBodies[static_cast<size_t>(m_cutscene.body)];
}

const map::CutsceneTrack* AppContext::cutsceneTrack() const
{
    const map::CutsceneBody* body = cutsceneBody();
    if (body == nullptr || m_cutscene.track < 0 || static_cast<size_t>(m_cutscene.track) >= body->tracks.size()) {
        return nullptr;
    }
    return &body->tracks[static_cast<size_t>(m_cutscene.track)];
}

const map::CutsceneEvent* AppContext::cutsceneEvent() const
{
    const map::CutsceneTrack* track = cutsceneTrack();
    if (track == nullptr || m_cutscene.event < 0 || static_cast<size_t>(m_cutscene.event) >= track->events.size()) {
        return nullptr;
    }
    return &track->events[static_cast<size_t>(m_cutscene.event)];
}

std::vector<u32> AppContext::cutsceneBodyCameras() const
{
    std::vector<u32> ids;
    const map::CutsceneBody* body = cutsceneBody();
    if (body == nullptr) {
        return ids;
    }
    if (body->cameraId != 0) {
        ids.push_back(body->cameraId);
    }
    for (const map::CutsceneTrack& track : body->tracks) {
        for (const map::CutsceneEvent& event : track.events) {
            if (event.cameraId != 0 && std::find(ids.begin(), ids.end(), event.cameraId) == ids.end()) {
                ids.push_back(event.cameraId);
            }
        }
    }
    return ids;
}

exporter::CutsceneContext AppContext::cutsceneContext() const
{
    exporter::CutsceneContext context;
    context.map = m_map.get();
    if (m_text) {
        context.strings = &m_text->strings;
        context.language = m_text->strings.language();
    }
    if (m_project) {
        context.gameRoot = m_project->gameRoot;
    }
    return context;
}

bool AppContext::isScriptRef(const AssetRef& ref)
{
    return ref.chunk.rfind(std::string(kScriptChunkPrefix), 0) == 0;
}

AssetRef AppContext::scriptRef(const std::filesystem::path& file, std::string_view selector)
{
    AssetRef ref;
    ref.kind = AssetKind::Script;
    ref.file = file;
    ref.chunk = std::string(kScriptChunkPrefix) + std::string(selector);
    ref.name = std::string(selector);
    return ref;
}

void AppContext::openScript(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (!m_project) {
        return;
    }
    std::string selector = ref.chunk.substr(kScriptChunkPrefix.size());
    size_t which = 0;
    if (const size_t hash = selector.rfind('#'); hash != std::string::npos) {
        if (const std::optional<u64> number = asIndex(selector.substr(hash + 1))) {
            which = static_cast<size_t>(*number);
            selector.resize(hash);
        }
    }
    cancelJob(m_scriptJob);
    auto slot = std::make_shared<ScriptSlot>();
    m_scriptSlot = slot;
    const std::filesystem::path path = m_project->gameRoot / ref.file;
    m_scriptJob = runTracked(
        QStringLiteral("Opening %1").arg(QString::fromStdString(selector.empty() ? ref.toString() : selector)),
        [path, ref, selector, which, slot](const JobProgress& progress, const CancelToken& cancel) {
            progress(0.1f, "reading the chunk");
            Result<FoundScript> found = findScript(path, selector, which);
            if (!found) {
                return Status(found.error());
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            Result<script::LuaChunk> chunk = script::parseChunk(found->bytecode);
            if (!chunk) {
                return Status(chunk.error());
            }
            auto open = std::make_shared<OpenScript>();
            open->ref = ref;
            open->name = std::move(found->name);
            open->title = std::move(found->title);
            open->storedSource = std::move(found->storedSource);
            progress(0.5f, "listing the byte code");
            open->listing = script::disassemble(*chunk);
            progress(0.7f, "rebuilding the source");
            // the two records the decompiler refuses are named in the note of
            // the format; the document shows the listing and says why
            if (Result<std::string> source = script::decompile(*chunk)) {
                open->source = std::move(*source);
            } else {
                open->sourceError = source.error().message;
            }
            open->chunk = std::move(*chunk);
            slot->script = std::move(open);
            progress(1.0f, "done");
            return Status::success();
        });
}

void AppContext::closeScript()
{
    cancelJob(m_scriptJob);
    m_scriptJob = 0;
    m_scriptSlot.reset();
    if (!m_script) {
        return;
    }
    m_script.reset();
    emit scriptClosed();
}

void AppContext::adoptScript(quint64 id)
{
    m_scriptJob = 0;
    const std::shared_ptr<ScriptSlot> slot = std::move(m_scriptSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->script) {
        emit scriptFailed(info->message.empty() ? QStringLiteral("the script produced nothing")
                                                : QString::fromStdString(info->message));
        return;
    }
    m_script = slot->script;
    emit scriptOpened(QString::fromStdString(m_script->name));
}

bool AppContext::isXmlRef(const AssetRef& ref)
{
    const std::string prefix(kXmlChunkPrefix);
    return ref.chunk == prefix || ref.chunk.rfind(prefix + ":", 0) == 0;
}

void AppContext::openXml(const AssetRef& ref)
{
    m_pendingAssetRef.reset();
    if (!m_project) {
        return;
    }
    u32 item = container::packItem::kEditorXml;
    if (const size_t colon = ref.chunk.find(':'); colon != std::string::npos) {
        if (const std::optional<u64> number = asIndex(ref.chunk.substr(colon + 1))) {
            item = static_cast<u32>(*number);
        }
    }
    cancelJob(m_xmlJob);
    auto slot = std::make_shared<XmlSlot>();
    m_xmlSlot = slot;
    const std::filesystem::path path = m_project->gameRoot / ref.file;
    m_xmlJob = runTracked(
        QStringLiteral("Opening %1").arg(QString::fromStdString(ref.name.empty() ? ref.toString() : ref.name)),
        [this, path, ref, item, slot](const JobProgress& progress, const CancelToken& cancel) {
            progress(0.2f, "reading the pack");
            const Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(path);
            if (!pack) {
                return Status(pack.error());
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            auto open = std::make_shared<OpenXml>();
            open->ref = ref;
            open->block = readXmlBlock(**pack, item);
            if (!open->block.present) {
                return Status(Error("no item " + std::to_string(item) + " in " + file::toUtf8(path.filename())));
            }
            slot->xml = std::move(open);
            progress(1.0f, "done");
            return Status::success();
        });
}

void AppContext::closeXml()
{
    cancelJob(m_xmlJob);
    m_xmlJob = 0;
    m_xmlSlot.reset();
    if (!m_xml) {
        return;
    }
    m_xml.reset();
    emit xmlClosed();
}

void AppContext::adoptXml(quint64 id)
{
    m_xmlJob = 0;
    const std::shared_ptr<XmlSlot> slot = std::move(m_xmlSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->xml) {
        emit xmlFailed(info->message.empty() ? QStringLiteral("the XML block produced nothing")
                                             : QString::fromStdString(info->message));
        return;
    }
    m_xml = slot->xml;
    emit xmlOpened(QString::fromStdString(m_xml->ref.name.empty() ? m_xml->ref.toString() : m_xml->ref.name));
}

void AppContext::adoptMap(quint64 id)
{
    m_mapJob = 0;
    const std::shared_ptr<MapSlot> slot = std::move(m_mapSlot);
    // held across both outcomes below: a script the caller asked for opens
    // either way, even when the map itself failed to come up
    const std::optional<AssetRef> pendingScript = std::exchange(m_pendingScriptRef, std::nullopt);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->scene) {
        emit mapFailed(info->message.empty() ? QStringLiteral("the map produced nothing")
                                             : QString::fromStdString(info->message));
        if (pendingScript) {
            openScript(*pendingScript);
        }
        return;
    }
    m_mapScene = slot->scene;
    m_map = slot->map;
    m_mapBytes = slot->bytes;
    m_mapScripts = slot->scripts;
    m_mapRef = slot->ref;
    m_mapPick = 0; // the ids of the map before name nothing here
    if (slot->reload) {
        // the same file read again after an edit: the entities selected before
        // are found by their ids, which the edit left where they were
        emit mapReloaded();
        restoreMapSelection(slot->selection);
    } else {
        m_selection.clear();
        // the group switches and the hidden ids belong to the map before; the
        // Map panel hands over the ones of this map when it has read them
        m_mapFilter.groups.clear();
        m_mapFilter.hiddenEntities.clear();
        emit mapOpened(QString::fromStdString(m_mapRef->name));
        emit mapEntitySelected(0);
    }
    if (pendingScript) {
        openScript(*pendingScript);
    }
}

void AppContext::closeTexture()
{
    cancelJob(m_textureJob);
    m_textureJob = 0;
    m_textureSlot.reset();
    if (!m_texture) {
        return;
    }
    m_texture.reset();
    m_textureRef.reset();
    emit textureClosed();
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
    refreshMaterial();
}

void AppContext::selectPartWhenOpened(int index)
{
    if (m_modelScene) {
        selectPart(index);
        return;
    }
    m_pendingPart = index;
}

void AppContext::refreshMaterial()
{
    // a material picked in the browser is the more explicit ask, so it wins
    // over the part the viewport or the part list highlights
    if (const project::AssetEntry* asset = selected(); asset != nullptr && asset->kind == AssetKind::Material) {
        openMaterial(asset->chunk, asset->file);
        return;
    }
    if (m_modelScene && m_selectedPart >= 0 && m_selectedPart < static_cast<int>(m_modelScene->parts.size())) {
        const std::string& chunk = m_modelScene->parts[m_selectedPart].materialChunk;
        if (!chunk.empty()) {
            openMaterial(chunk, {});
            return;
        }
    }
    closeMaterial();
}

void AppContext::openMaterial(const std::string& chunk, const std::filesystem::path& packFile)
{
    if (m_materialChunk == chunk && (m_material || m_materialJob != 0)) {
        return; // the same record is already shown, or already on its way
    }
    closeMaterial();
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    if (!catalog || !m_project) {
        return;
    }
    m_materialChunk = chunk;
    const std::filesystem::path root = m_project->gameRoot;
    auto slot = std::make_shared<MaterialSlot>();
    m_materialSlot = slot;
    m_materialJob = runTracked(
        QStringLiteral("Reading material %1").arg(QString::fromStdString(chunk)),
        [this, catalog, chunk, packFile, root, slot](const JobProgress& progress, const CancelToken& cancel) {
            progress(0.1f, "locating the chunks of the installation");
            const std::shared_ptr<const project::ChunkIndex> index = chunkIndexFor(catalog);
            std::filesystem::path file = packFile;
            if (file.empty()) {
                const std::filesystem::path* found = index->file(chunk);
                if (found == nullptr) {
                    return Status(Error("no pack of the installation holds " + chunk));
                }
                file = *found;
            }
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            progress(0.4f, "reading the pack");
            const Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(file);
            if (!pack) {
                return Status(pack.error());
            }
            progress(0.7f, "resolving the texture slots");
            const project::InstallationPacks source(*index, m_packs);
            const geometry::GeometryLoader loader(**pack, &source);
            Result<geometry::Material> parsed = loader.loadMaterial(chunk);
            if (!parsed) {
                return Status(parsed.error());
            }

            auto open = std::make_shared<OpenMaterial>();
            open->ref = AssetRef::makeRef(AssetKind::Material, file, chunk, parsed->name, root);
            if (const project::AssetEntry* entry = catalog->find(open->ref); entry != nullptr) {
                open->ref = catalog->refOf(*entry);
            }
            open->slotRefs.resize(parsed->textures.size());
            for (size_t i = 0; i < parsed->textures.size(); ++i) {
                const geometry::TextureSlot& texture = parsed->textures[i];
                if (!texture.resolved) {
                    continue;
                }
                const std::filesystem::path* held = index->file(texture.chunk);
                if (held == nullptr) {
                    continue;
                }
                const AssetRef key = AssetRef::makeRef(AssetKind::Texture, *held, texture.chunk, texture.name, root);
                if (const project::AssetEntry* entry = catalog->find(key); entry != nullptr) {
                    open->slotRefs[i] = catalog->refOf(*entry);
                }
            }
            open->material = std::move(*parsed);
            slot->material = std::move(open);
            progress(1.0f, "done");
            return Status::success();
        });
}

void AppContext::closeMaterial()
{
    cancelJob(m_materialJob);
    m_materialJob = 0;
    m_materialSlot.reset();
    cancelJob(m_materialThumbnailJob);
    m_materialThumbnailJob = 0;
    m_materialThumbnailSlot.reset();
    m_materialChunk.clear();
    m_materialThumbnails.clear();
    if (!m_material) {
        return;
    }
    m_material.reset();
    emit materialChanged();
}

void AppContext::adoptMaterial(quint64 id)
{
    m_materialJob = 0;
    const std::shared_ptr<MaterialSlot> slot = std::move(m_materialSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->material) {
        // a material the packs do not hold is data, not a broken document
        log::warning("app", "material {}: {}", m_materialChunk, info->message);
        emit statusMessage(QString::fromStdString(info->message), 8000);
        m_materialChunk.clear();
        return;
    }
    m_material = slot->material;
    m_materialThumbnails.assign(m_material->material.textures.size(), TextureFrame{});
    emit materialChanged();
    readMaterialThumbnails();
}

void AppContext::readMaterialThumbnails()
{
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    if (!m_material || !catalog) {
        return;
    }
    const bool anything = std::any_of(m_material->slotRefs.begin(), m_material->slotRefs.end(),
                                      [](const AssetRef& ref) { return !ref.file.empty(); });
    if (!anything) {
        return;
    }
    auto slot = std::make_shared<MaterialThumbnailSlot>();
    slot->material = m_material;
    slot->frames.resize(m_material->material.textures.size());
    m_materialThumbnailSlot = slot;
    m_materialThumbnailJob =
        runTracked(QStringLiteral("Slot thumbnails of %1").arg(QString::fromStdString(m_material->material.name)),
                   [this, catalog, slot](const JobProgress& progress, const CancelToken& cancel) {
                       const size_t count = slot->frames.size();
                       for (size_t i = 0; i < count; ++i) {
                           if (cancel.cancelled()) {
                               return Status(Error(kCancelledMessage));
                           }
                           progress(static_cast<float>(i) / static_cast<float>(count), "decoding the top level");
                           const AssetRef& ref = slot->material->slotRefs[i];
                           if (ref.file.empty()) {
                               continue;
                           }
                           const project::AssetEntry* entry = catalog->find(ref);
                           if (entry == nullptr) {
                               continue;
                           }
                           const Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(entry->file);
                           if (!pack) {
                               continue;
                           }
                           const container::AssetRecord* record = (*pack)->findRecord(ref.chunk);
                           if (record == nullptr) {
                               continue;
                           }
                           Result<image::Image> picture = image::loadTexture(*record, (*pack)->bytes());
                           if (!picture) {
                               log::warning("app", "slot {}: {}", ref.chunk, picture.error().message);
                               continue;
                           }
                           // the same composer the texture document draws with,
                           // so a cut out map shows its board here as well
                           Result<TextureFrame> frame = composeTextureFrame(*picture, 0, 0, TextureChannels::Rgb);
                           if (!frame) {
                               continue;
                           }
                           slot->frames[i] = scaleFrame(*frame, kMaterialThumbnailSize);
                       }
                       progress(1.0f, "done");
                       return Status::success();
                   });
}

void AppContext::adoptMaterialThumbnails(quint64 id)
{
    m_materialThumbnailJob = 0;
    const std::shared_ptr<MaterialThumbnailSlot> slot = std::move(m_materialThumbnailSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state != JobState::Finished || !slot || slot->material != m_material) {
        return;
    }
    m_materialThumbnails = std::move(slot->frames);
    emit materialThumbnailsChanged();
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
    if (const auto edit = m_editJobs.find(id); edit != m_editJobs.end()) {
        const std::string file = edit->second;
        m_editJobs.erase(edit);
        adoptEdit(file, id);
        return;
    }
    if (id == m_saveJob) {
        adoptSave(id);
        return;
    }
    if (id == m_modelJob) {
        adoptModel(id);
        return;
    }
    if (id == m_textureJob) {
        adoptTexture(id);
        return;
    }
    if (id == m_videoJob) {
        adoptVideo(id);
        return;
    }
    if (id == m_soundJob) {
        adoptSound(id);
        return;
    }
    if (id == m_actionJob) {
        adoptAction(id);
        return;
    }
    if (id == m_mapJob) {
        adoptMap(id);
        return;
    }
    if (id == m_textJob) {
        adoptText(id);
        return;
    }
    if (id == m_textRefreshJob) {
        adoptTextRefresh(id);
        return;
    }
    if (id == m_scriptJob) {
        adoptScript(id);
        return;
    }
    if (id == m_xmlJob) {
        adoptXml(id);
        return;
    }
    if (id == m_matchJob) {
        adoptSharedAnimations(id);
        return;
    }
    if (id == m_materialJob) {
        adoptMaterial(id);
        return;
    }
    if (id == m_materialThumbnailJob) {
        adoptMaterialThumbnails(id);
        return;
    }
    if (id == m_exportJob) {
        adoptExport(id);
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
    // the record's own clips; the shared ones the match job appends carry a share
    m_animationMatch.assign(m_modelScene->animations.size(), -1.0f);
    m_player.setModel(m_modelScene);
    emit modelOpened(QString::fromStdString(m_modelRef->name));
    emit playbackChanged();
    matchSharedAnimations();
    if (m_pendingPart >= 0) {
        selectPart(std::exchange(m_pendingPart, -1));
    } else {
        refreshMaterial(); // the parts of the previous model are gone
    }

    if (m_pendingAnimation.empty()) {
        return;
    }
    // the panels have rebuilt their lists by now, so the clip lands on a row
    const int index = m_player.findClip(m_pendingAnimation);
    if (index >= 0) {
        m_pendingAnimation.clear();
        selectAnimation(index);
        setPlaying(true);
        return;
    }
    if (m_matchJob != 0) {
        return; // the name may be a shared clip; adoptSharedAnimations() retries
    }
    const std::string wanted = std::exchange(m_pendingAnimation, std::string());
    emit modelFailed(QStringLiteral("no animation %1 in %2")
                         .arg(QString::fromStdString(wanted), QString::fromStdString(m_modelRef->name)));
}

void AppContext::adoptTexture(quint64 id)
{
    m_textureJob = 0;
    const std::shared_ptr<TextureSlot> slot = std::move(m_textureSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->texture) {
        emit textureFailed(info->message.empty() ? QStringLiteral("the picture produced nothing")
                                                 : QString::fromStdString(info->message));
        return;
    }
    m_texture = slot->texture;
    m_textureRef = slot->ref;
    emit textureOpened(QString::fromStdString(m_textureRef->name));
}

void AppContext::exportAssets(std::vector<AssetRef> assets, exporter::ExportOptions options,
                              exporter::ExportLayout layout, bool installationText)
{
    if ((assets.empty() && !installationText) || options.outputDir.empty() || !m_project) {
        return;
    }
    cancelJob(m_exportJob);
    auto slot = std::make_shared<ExportSlot>();
    m_exportSlot = slot;
    exporter::ExportRequest request;
    request.assets = std::move(assets);
    request.options = std::move(options);
    request.layout = layout;
    const auto count = static_cast<qulonglong>(request.assets.size());
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    const std::filesystem::path gameRoot = m_project->gameRoot;
    const std::filesystem::path cacheFile = m_project->cacheDir / kTemplateIndexCacheName;
    const bool needsTemplates = std::any_of(request.assets.begin(), request.assets.end(),
                                            [](const AssetRef& asset) { return asset.kind == AssetKind::Map; });
    m_exportJob = runTracked(
        installationText ? QStringLiteral("Exporting the text of the installation")
                         : QStringLiteral("Exporting %1 assets").arg(count),
        [this, request = std::move(request), catalog, gameRoot, cacheFile, needsTemplates, slot,
         installationText](const JobProgress& progress, const CancelToken& cancel) mutable {
            exporter::ExportContext context;
            context.gameRoot = gameRoot;
            context.packs = &m_packs;
            context.catalog = catalog.get();
            // the application already builds and caches this index to open a
            // map of its own; sharing it here is what keeps a map export from
            // the browser or File -> Export from indexing the installation a
            // second time (the export side already hands a shared index
            // straight back - see ExportContext::templateIndex())
            if (needsTemplates && catalog) {
                const Result<std::shared_ptr<const map::TemplateIndex>> templates = templateIndexFor(
                    catalog, cacheFile,
                    [&progress](float /*fraction*/, const std::string& message) { progress(0.0f, message); }, cancel);
                if (templates) {
                    context.templates = *templates;
                }
            }
            if (installationText) {
                Result<std::vector<AssetRef>> text = exporter::textAssets(context);
                if (!text) {
                    return Status(text.error());
                }
                request.assets.insert(request.assets.end(), std::make_move_iterator(text->begin()),
                                      std::make_move_iterator(text->end()));
            }
            Result<exporter::ExportReport> report = exporter::exportAssets(
                request, m_exporters, context,
                [&progress](const th::JobProgress& step) { progress(step.fraction, step.message); }, &cancel);
            if (!report) {
                return Status(report.error());
            }
            slot->report = std::make_shared<exporter::ExportReport>(std::move(*report));
            return Status::success();
        });
}

void AppContext::exportAssetWhenReady(const AssetRef& ref, exporter::ExportOptions options,
                                      exporter::ExportLayout layout)
{
    if (m_catalog) {
        const project::AssetEntry* entry = m_catalog->find(ref);
        if (entry == nullptr) {
            emit exportFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
            return;
        }
        exportAssets({m_catalog->refOf(*entry)}, std::move(options), layout);
        return;
    }
    m_pendingExportRef = ref;
    m_pendingExportOptions = std::move(options);
    m_pendingExportLayout = layout;
}

void AppContext::adoptExport(quint64 id)
{
    m_exportJob = 0;
    const std::shared_ptr<ExportSlot> slot = std::move(m_exportSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info) {
        return;
    }
    if (info->state == JobState::Cancelled) {
        emit statusMessage(QStringLiteral("Export stopped"), 6000);
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->report) {
        emit statusMessage(info->message.empty()
                               ? QStringLiteral("The export produced nothing")
                               : QStringLiteral("Export failed: %1").arg(QString::fromStdString(info->message)),
                           10000);
        emit exportFailed(info->message.empty() ? QStringLiteral("the export produced nothing")
                                                : QString::fromStdString(info->message));
        return;
    }
    m_exportReport = slot->report;
    const exporter::ExportTotals& totals = m_exportReport->totals;
    emit statusMessage(QStringLiteral("Exported %1 of %2 assets (%3 failed, %4 skipped) - %5")
                           .arg(static_cast<qulonglong>(totals.ok))
                           .arg(static_cast<qulonglong>(totals.assets))
                           .arg(static_cast<qulonglong>(totals.failed))
                           .arg(static_cast<qulonglong>(totals.skipped))
                           .arg(QString::fromStdString(file::toUtf8(m_exportReport->reportFile()))),
                       15000);
    emit exportFinished();
}

void AppContext::matchSharedAnimations()
{
    if (!m_modelScene || m_modelScene->skeleton() == nullptr || !m_catalog || !m_project) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_catalog;
    const std::filesystem::path cacheFile = m_project->animationIndexCacheFile();
    auto slot = std::make_shared<MatchSlot>();
    slot->scene = m_modelScene;
    m_matchSlot = slot;
    m_matchJob = runTracked(QStringLiteral("Matching shared animations"), [this, catalog, cacheFile,
                                                                           slot](const JobProgress& progress,
                                                                                 const CancelToken& cancel) {
        // the index pass owns the first stretch of the bar, reading the
        // matched clips the rest
        const Result<std::shared_ptr<const project::AnimationIndex>> index = animationIndexFor(
            catalog, cacheFile,
            [&progress](float fraction, const std::string& message) { progress(fraction * 0.7f, message); }, cancel);
        if (!index) {
            return Status(index.error());
        }
        if (cancel.cancelled()) {
            return Status(Error(kCancelledMessage));
        }

        const geometry::Skeleton* skeleton = slot->scene->skeleton();
        const std::vector<project::AnimationMatch> matches = (*index)->match(*skeleton);
        std::unordered_set<std::string> own;
        for (const std::shared_ptr<const geometry::Animation>& clip : slot->scene->animations) {
            own.insert(clip->chunk);
        }

        // one loader per pack the candidates come from; the pack pointer a
        // loader keeps has to stay alive alongside it
        struct OpenPack
        {
            std::shared_ptr<const container::Pack> pack;
            std::unique_ptr<geometry::GeometryLoader> loader;
        };
        std::unordered_map<u32, OpenPack> loaders;

        size_t done = 0;
        for (const project::AnimationMatch& matched : matches) {
            if (cancel.cancelled()) {
                return Status(Error(kCancelledMessage));
            }
            ++done;
            const project::AnimationSignature& sig = (*index)->clips()[matched.clip];
            if (own.count(sig.chunk) != 0) {
                continue; // the model names this clip itself
            }
            auto opened = loaders.find(sig.file);
            if (opened == loaders.end()) {
                OpenPack entry;
                const std::filesystem::path& file = (*index)->files()[sig.file];
                Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(file);
                if (pack) {
                    entry.pack = *pack;
                    entry.loader = std::make_unique<geometry::GeometryLoader>(*entry.pack);
                } else {
                    log::warning("animations", "{}: {}", file.string(), pack.error().message);
                }
                opened = loaders.emplace(sig.file, std::move(entry)).first;
            }
            if (!opened->second.loader) {
                continue;
            }
            Result<geometry::Animation> clip = opened->second.loader->loadAnimation(sig.chunk);
            if (!clip) {
                log::warning("animations", "{}: {}", sig.chunk, clip.error().message);
                continue;
            }
            slot->clips.push_back(std::make_shared<const geometry::Animation>(std::move(*clip)));
            slot->share.push_back(matched.share);
            progress(0.7f + 0.3f * static_cast<float>(done) / static_cast<float>(matches.size()), sig.name);
        }
        progress(1.0f, "done");
        return Status::success();
    });
}

void AppContext::adoptSharedAnimations(quint64 id)
{
    m_matchJob = 0;
    const std::shared_ptr<MatchSlot> slot = std::move(m_matchSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (!info || info->state == JobState::Cancelled || !slot || !m_modelScene || slot->scene != m_modelScene) {
        return; // the model this matching ran for is closed or replaced
    }
    if (info->state == JobState::Failed) {
        emit statusMessage(
            QStringLiteral("Matching shared animations failed: %1").arg(QString::fromStdString(info->message)), 8000);
    } else if (!slot->clips.empty()) {
        for (size_t i = 0; i < slot->clips.size(); ++i) {
            m_modelScene->animations.push_back(slot->clips[i]);
            m_animationMatch.push_back(slot->share[i]);
        }
        emit sharedAnimationsAdded();
    }

    if (m_pendingAnimation.empty()) {
        return;
    }
    // --play waited for the shared list; the name either landed on a row now
    // or is in no clip this model can play
    const std::string wanted = std::exchange(m_pendingAnimation, std::string());
    const int index = m_player.findClip(wanted);
    if (index < 0) {
        emit modelFailed(QStringLiteral("no animation %1 in %2")
                             .arg(QString::fromStdString(wanted),
                                  QString::fromStdString(m_modelRef ? m_modelRef->name : std::string())));
        return;
    }
    selectAnimation(index);
    setPlaying(true);
}

Result<std::shared_ptr<const project::AnimationIndex>>
AppContext::animationIndexFor(const std::shared_ptr<const project::Catalog>& catalog,
                              const std::filesystem::path& cacheFile, const JobProgress& progress,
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
AppContext::templateIndexFor(const std::shared_ptr<const project::Catalog>& catalog,
                             const std::filesystem::path& cacheFile, const JobProgress& progress,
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
    if (m_pendingAssetRef) {
        const AssetRef pending = *m_pendingAssetRef;
        m_pendingAssetRef.reset();
        openAsset(pending);
    }
    if (m_pendingExportRef) {
        const AssetRef ref = *m_pendingExportRef;
        exporter::ExportOptions options = std::move(m_pendingExportOptions);
        const exporter::ExportLayout layout = m_pendingExportLayout;
        m_pendingExportRef.reset();
        exportAssetWhenReady(ref, std::move(options), layout);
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
    refreshMaterial();
}

std::string AppContext::editKey(const std::filesystem::path& file) const
{
    if (file.is_absolute() && m_project) {
        return file::toUtf8(file.lexically_relative(m_project->gameRoot));
    }
    return file::toUtf8(file);
}

EditSessions::Session AppContext::editSession(const std::filesystem::path& file) const
{
    return m_edits.find(editKey(file));
}

bool AppContext::editBusy() const
{
    if (m_saveJob != 0) {
        return true;
    }
    return std::any_of(m_editQueues.begin(), m_editQueues.end(),
                       [](const auto& entry) { return entry.second.job != 0 || !entry.second.waiting.empty(); });
}

void AppContext::applyEdit(const std::filesystem::path& file, lab::EditRequest request)
{
    if (!m_project) {
        return;
    }
    queueEdit(editKey(file), EditOp{EditSessions::StepKind::Apply, std::move(request)});
}

void AppContext::applyEditBatch(const std::filesystem::path& file, std::string label,
                                std::vector<lab::EditRequest> requests)
{
    if (!m_project || requests.empty()) {
        return;
    }
    EditOp op;
    op.kind = EditSessions::StepKind::Apply;
    op.label = std::move(label);
    op.batch = std::move(requests);
    queueEdit(editKey(file), std::move(op));
}

void AppContext::undoEdit(const std::string& file)
{
    queueEdit(file, EditOp{EditSessions::StepKind::Undo, {}});
}

void AppContext::redoEdit(const std::string& file)
{
    queueEdit(file, EditOp{EditSessions::StepKind::Redo, {}});
}

void AppContext::queueEdit(const std::string& file, EditOp op)
{
    if (!m_project || file.empty()) {
        return;
    }
    m_editQueues[file].waiting.push_back(std::move(op));
    startNextEdit(file);
}

void AppContext::startNextEdit(const std::string& file)
{
    const auto found = m_editQueues.find(file);
    // a save reads the sessions, so the steps wait for it to end
    if (found == m_editQueues.end() || found->second.job != 0 || found->second.waiting.empty() || m_saveJob != 0 ||
        !m_project) {
        return;
    }
    EditQueue& queue = found->second;
    const EditOp op = std::move(queue.waiting.front());
    queue.waiting.pop_front();
    auto slot = std::make_shared<EditSlot>();
    slot->kind = op.kind;
    slot->request = op.request;
    slot->batch = op.batch;
    queue.slot = slot;
    // a step of the open map is parsed here as well, so the scene can follow
    // it in place: the parse is a few milliseconds, the build of a scene reads
    // every model of the map again
    const bool openMap = m_mapRef && editKey(m_mapRef->file) == file;
    const EditSessions::Session base = m_edits.find(file);
    const std::filesystem::path relative = file::fromUtf8(file);
    const std::filesystem::path path = m_project->gameRoot / relative;
    const lab::TemplateLookup lookup = templateLookup();
    const QString verb = op.kind == EditSessions::StepKind::Apply  ? QStringLiteral("Editing")
                         : op.kind == EditSessions::StepKind::Undo ? QStringLiteral("Undoing an edit of")
                                                                   : QStringLiteral("Redoing an edit of");
    // the bytes of a 50 MB pack are copied by every edit, which is why the
    // step runs here and not on the interface thread
    queue.job = runTracked(
        QStringLiteral("%1 %2").arg(verb, QString::fromStdString(file::toUtf8(relative.filename()))),
        [base, path, relative, op, slot, openMap, lookup](const JobProgress& progress, const CancelToken&) {
            progress(0.1f, "setting the field");
            Result<EditSessions::StepResult> result =
                EditSessions::step(base, path, relative, op.kind, op.request, lookup, op.label, op.batch);
            if (!result) {
                return Status(result.error());
            }
            // a new entity is parsed as well: the scene follows it in place
            // when it holds the model already
            const bool added = !result->edit.isBatch() && result->edit.request.kind == lab::EditRequest::Kind::Add;
            if (openMap && (EditSessions::mapStepsOf(result->edit, op.kind) || added)) {
                progress(0.6f, "reading the map");
                const std::shared_ptr<const Bytes>& bytes = result->session.sharedBytes();
                // a map that does not parse is read again
                // the long way, which reports why
                if (Result<map::Map> parsed = map::parseMap(*bytes, path); parsed) {
                    auto scripts = std::make_shared<const map::MapScriptIndex>(map::MapScriptIndex::build(*parsed));
                    slot->calls = map::buildScriptCalls(*parsed, *scripts);
                    slot->scripts = std::move(scripts);
                    slot->map = std::make_shared<const map::Map>(std::move(*parsed));
                    slot->bytes = bytes;
                }
            }
            slot->result = std::move(*result);
            progress(1.0f, "done");
            return Status::success();
        });
    m_editJobs[queue.job] = file;
}

void AppContext::adoptEdit(const std::string& file, quint64 id)
{
    const auto found = m_editQueues.find(file);
    if (found == m_editQueues.end() || found->second.job != id) {
        return; // the edits of the file were discarded meanwhile
    }
    EditQueue& queue = found->second;
    const std::shared_ptr<EditSlot> slot = std::move(queue.slot);
    queue.job = 0;
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    const QString key = QString::fromStdString(file);
    if (!info || info->state == JobState::Cancelled) {
        startNextEdit(file);
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->result) {
        const QString message =
            info->message.empty() ? QStringLiteral("the edit produced nothing") : QString::fromStdString(info->message);
        log::error("edit", "{}: {}", file, message.toStdString());
        // a move the viewport showed ahead of the session goes back to where
        // the file has the entity, every entity of a batch
        if (slot && m_mapScene && m_mapRef && editKey(m_mapRef->file) == file) {
            bool placed = false;
            for (const lab::EditRequest& request :
                 slot->batch.empty() ? std::vector<lab::EditRequest>{slot->request} : slot->batch) {
                if (request.locator.kind != lab::EditLocator::Kind::Entity) {
                    continue;
                }
                if (const map::Entity* entity = mapEntityById(request.locator.entity)) {
                    render::placeMapEntity(*m_mapScene, *entity);
                    placed = true;
                }
            }
            if (placed) {
                emit mapPatched();
            }
        }
        emit editFailed(key, message);
        if (slot && slot->kind != EditSessions::StepKind::Apply) {
            // the undo stack moved before the session refused: it is built
            // again from what the sessions hold
            emit editHistoryReset();
        }
        startNextEdit(file);
        return;
    }
    EditSessions::StepResult& result = *slot->result;
    const QString label = QString::fromStdString(result.edit.label());
    std::optional<std::vector<EditSessions::MapStep>> mapSteps = EditSessions::mapStepsOf(result.edit, slot->kind);
    m_edits.adopt(file, std::make_shared<const lab::EditSession>(std::move(result.session)), slot->kind);
    switch (slot->kind) {
    case EditSessions::StepKind::Apply:
        if (result.edit.isBatch()) {
            log::info("edit", "{}: {}, {} requests", file, result.edit.label(), result.edit.parts.size());
            for (const lab::SessionEdit& part : result.edit.parts) {
                log::info("edit", "{}:   {} {} -> {}", file, part.label(), part.result.oldValue, part.result.newValue);
            }
        } else {
            log::info("edit", "{}: {} {} -> {}", file, result.edit.label(), result.edit.result.oldValue,
                      result.edit.result.newValue);
        }
        // the derived fields the edit left as stored go to the Console
        for (const std::string& warning : result.edit.result.warnings) {
            log::warning("edit", "{}: {}", file, warning);
        }
        emit editApplied(key, label);
        break;
    case EditSessions::StepKind::Undo:
        log::info("edit", "{}: undone {}", file, result.edit.label());
        emit editUndone(key, label);
        break;
    case EditSessions::StepKind::Redo:
        log::info("edit", "{}: redone {}", file, result.edit.label());
        emit editRedone(key, label);
        break;
    }
    emit editsChanged(key);
    if (m_mapRef && editKey(m_mapRef->file) == file) {
        const lab::EditRequest& request = result.edit.request;
        const bool added = !result.edit.isBatch() && request.kind == lab::EditRequest::Kind::Add &&
                           slot->kind != EditSessions::StepKind::Undo;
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
        const map::Entity* current = mapEntity();
        const EditSessions::MapSelection selection = EditSessions::selectionAfter(
            result.edit, slot->kind, EditSessions::MapSelection{m_selection, current != nullptr ? current->id : 0});
        if (!mapSteps || !patchMap(*slot, *mapSteps, selection)) {
            reloadMap(selection);
        }
    }
    // the string tables of the file follow the session: the grid, the quests
    // and the lines of the inspector read the new text
    if (holdsTables(file)) {
        refreshText(file);
    }
    startNextEdit(file);
}

bool AppContext::patchMap(EditSlot& slot, const std::vector<EditSessions::MapStep>& steps,
                          const EditSessions::MapSelection& selection)
{
    // a map job on its way reads bytes older than this step, so the scene it
    // brings has to be read again anyway
    if (!slot.map || !m_mapScene || !m_map || m_mapJob != 0 || steps.empty()) {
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
    if (!render::updateMapScene(*m_mapScene, *slot.map, updates)) {
        log::info("edit", "the scene of the map cannot follow the step in place; reading it again");
        return false;
    }
    m_mapScene->calls = std::move(slot.calls);
    m_map = std::move(slot.map);
    m_mapBytes = std::move(slot.bytes);
    m_mapScripts = std::move(slot.scripts);
    log::info("edit", "scene updated in place in {} ms ({} {})", clock.elapsed(), updates.size(),
              updates.size() == 1 ? "change" : "changes");
    m_mapPick = 0; // the pick ids were numbered again
    emit mapPatched();
    restoreMapSelection(selection);
    return true;
}

void AppContext::saveEditsAsMod(const std::filesystem::path& folder)
{
    if (!m_project) {
        return;
    }
    if (m_saveJob != 0) {
        emit editsSaveFailed(QStringLiteral("a save is already under way"));
        return;
    }
    if (std::any_of(m_editQueues.begin(), m_editQueues.end(),
                    [](const auto& entry) { return entry.second.job != 0 || !entry.second.waiting.empty(); })) {
        emit editsSaveFailed(QStringLiteral("an edit is still being applied; save once it is done"));
        return;
    }
    const std::filesystem::path gameRoot = m_project->gameRoot;
    if (file::liesUnder(folder, gameRoot)) {
        emit editsSaveFailed(
            QStringLiteral("%1 lies inside the game folder %2; the tool never writes into the game, "
                           "so the mod goes elsewhere and is carried in by hand")
                .arg(QString::fromStdString(file::toUtf8(folder)), QString::fromStdString(file::toUtf8(gameRoot))));
        return;
    }
    auto slot = std::make_shared<SaveSlot>();
    slot->folder = folder;
    for (const std::string& file : m_edits.dirtyFiles()) {
        slot->sessions.emplace_back(file, m_edits.find(file));
    }
    if (slot->sessions.empty()) {
        emit editsSaveFailed(QStringLiteral("no edited file holds edits a mod folder does not hold already"));
        return;
    }
    m_saveSlot = slot;
    m_saveJob = runTracked(QStringLiteral("Saving a mod folder"),
                           [slot, gameRoot](const JobProgress& progress, const CancelToken& cancel) {
                               for (size_t i = 0; i < slot->sessions.size(); ++i) {
                                   if (cancel.cancelled()) {
                                       return Status(Error(kCancelledMessage));
                                   }
                                   const auto& [file, session] = slot->sessions[i];
                                   progress(static_cast<float>(i) / static_cast<float>(slot->sessions.size()), file);
                                   Result<lab::SavedMod> saved = lab::saveAsMod(*session, slot->folder, gameRoot);
                                   if (!saved) {
                                       return Status(saved.error());
                                   }
                                   slot->saved.push_back(std::move(*saved));
                               }
                               progress(1.0f, "done");
                               return Status::success();
                           });
}

void AppContext::adoptSave(quint64 id)
{
    m_saveJob = 0;
    const std::shared_ptr<SaveSlot> slot = std::move(m_saveSlot);
    const std::optional<JobInfo> info = m_jobRegistry.find(id);
    if (info && info->state == JobState::Finished && slot && slot->saved.size() == slot->sessions.size()) {
        QStringList files;
        for (size_t i = 0; i < slot->sessions.size(); ++i) {
            // a session the save read is the one the file still holds: no step
            // runs while a save does
            if (m_edits.find(slot->sessions[i].first) == slot->sessions[i].second) {
                m_edits.markSaved(slot->sessions[i].first);
            }
            files << QString::fromStdString(file::toUtf8(slot->saved[i].file.lexically_relative(slot->folder)));
        }
        log::info("edit", "saved {} edited files into {}", files.size(), file::toUtf8(slot->folder));
        emit editsChanged(QString());
        emit editsSaved(files, QString::fromStdString(file::toUtf8(slot->folder)));
    } else if (info && info->state != JobState::Cancelled) {
        const QString message =
            info->message.empty() ? QStringLiteral("the save wrote nothing") : QString::fromStdString(info->message);
        log::error("edit", "save as a mod folder: {}", message.toStdString());
        emit editsSaveFailed(message);
    }
    // the steps asked for while the save ran
    std::vector<std::string> waiting;
    for (const auto& [file, queue] : m_editQueues) {
        if (!queue.waiting.empty()) {
            waiting.push_back(file);
        }
    }
    for (const std::string& file : waiting) {
        startNextEdit(file);
    }
}

void AppContext::discardEdits(const std::string& file)
{
    if (const auto found = m_editQueues.find(file); found != m_editQueues.end()) {
        cancelJob(found->second.job);
        m_editQueues.erase(found);
    }
    if (!m_edits.find(file)) {
        return;
    }
    m_edits.discard(file);
    log::info("edit", "{}: the edits were discarded", file);
    emit editHistoryReset();
    emit editsChanged(QString::fromStdString(file));
    if (m_mapRef && editKey(m_mapRef->file) == file) {
        reloadMap();
    }
    if (holdsTables(file)) {
        refreshText(file);
    }
}

void AppContext::discardAllEdits()
{
    for (auto& [file, queue] : m_editQueues) {
        cancelJob(queue.job);
    }
    m_editQueues.clear();
    m_editJobs.clear();
    if (m_edits.empty()) {
        return;
    }
    const bool mapEdited = m_mapRef && m_edits.find(editKey(m_mapRef->file)) != nullptr;
    std::vector<std::string> files;
    for (const EditSessions::Session& session : m_edits.sessions()) {
        if (session) {
            files.push_back(file::toUtf8(session->relativePath()));
        }
    }
    m_edits.clear();
    for (const std::string& file : files) {
        if (holdsTables(file)) {
            refreshText(file);
        }
    }
    emit editHistoryReset();
    emit editsChanged(QString());
    if (mapEdited) {
        reloadMap();
    }
}

} // namespace th::app
