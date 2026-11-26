#include "app_context.hpp"

#include "thumbnail_provider.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>

#include <QSettings>
#include <QString>

#include <utility>

namespace th::app {
namespace {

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

} // namespace

AppContext::AppContext(QObject* parent)
    : QObject(parent), m_project(m_jobs), m_edits(m_jobs, m_project), m_model(m_jobs, m_project),
      m_media(m_jobs, m_project), m_window(m_jobs, m_project, m_edits), m_sources(m_jobs, m_project),
      m_text(m_jobs, m_project, m_edits), m_map(m_jobs, m_project, m_edits), m_cutscenes(m_project, m_map, m_text),
      m_exports(m_jobs, m_project)
{
    // the parts heard every job before the panels do: each connected to the
    // job signals when it was built, ahead of the forwards below
    wireParts();
    forwardProjectSignals();
    forwardDocumentSignals();
    forwardMapSignals();
    forwardEditSignals();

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
    // its worker thread reads through the pack cache, so it goes first
    m_thumbnails.reset();
    m_jobs.stopAll();
}

void AppContext::wireParts()
{
    // one viewport, one document: a model and a map each let the other go,
    // kept while its tab is out of sight
    connect(&m_model, &ModelPart::viewportWanted, &m_map, &MapPart::park);
    connect(&m_map, &MapPart::viewportWanted, &m_model, &ModelPart::park);
    // the pick of a cutscene goes with its map, before the panels hear that
    // the map closed
    connect(&m_map, &MapPart::mapClosed, &m_cutscenes, [this]() { m_cutscenes.select({}); });
    connect(&m_map, &MapPart::scriptDue, &m_sources, &SourcePart::openScript);
    // a step of a session: the scene of the open map follows it, then the
    // string tables of the file do
    connect(&m_edits, &EditsPart::stepRefused, &m_map, &MapPart::followRefusal);
    connect(&m_edits, &EditsPart::stepLanded, &m_map, &MapPart::followStep);
    connect(&m_edits, &EditsPart::sessionDropped, &m_map, &MapPart::followDiscard);
    connect(&m_edits, &EditsPart::bytesChanged, &m_text, &TextPart::followFile);
    // a script of an edited file is read from its session, and read again after a step
    m_sources.setSessionBytes([this](const std::filesystem::path& file) {
        const EditSessions::Session session = m_edits.session(file);
        return session ? session->sharedBytes() : std::shared_ptr<const Bytes>();
    });
    connect(&m_edits, &EditsPart::bytesChanged, &m_sources, &SourcePart::followFile);
    // a pack whose session holds new pictures is read with them (EditsPart
    // shows it in the pack cache): the open picture and the slot thumbnails
    // of the open material are read again
    connect(&m_edits, &EditsPart::bytesChanged, &m_media, &MediaPart::followFile);
    connect(&m_edits, &EditsPart::bytesChanged, &m_model, &ModelPart::followFile);
    connect(&m_project, &ProjectPart::catalogAdopted, this, &AppContext::openWhatWaited);
    // a kept scene stands only while what it was built from stands: a step of
    // its file or of a pack it drew (an undo across files too), a refusal, a
    // discard and a change of the pictures of such a pack end it
    const auto endKept = [this](const std::string& file) { m_project.kept().dropFile(file); };
    connect(&m_edits, &EditsPart::bytesChanged, this, endKept);
    connect(&m_edits, &EditsPart::sessionDropped, this, endKept);
    connect(&m_edits, &EditsPart::picturesChanged, this, endKept);
    connect(&m_edits, &EditsPart::stepRefused, this,
            [endKept](const std::string& file, const std::vector<lab::EditRequest>&) { endKept(file); });
}

void AppContext::forwardProjectSignals()
{
    connect(&m_jobs, &JobsPart::jobStarted, this, &AppContext::jobStarted);
    connect(&m_jobs, &JobsPart::jobUpdated, this, &AppContext::jobUpdated);
    connect(&m_jobs, &JobsPart::jobFinished, this, &AppContext::jobFinished);
    connect(&m_project, &ProjectPart::projectOpened, this, &AppContext::projectOpened);
    connect(&m_project, &ProjectPart::projectClosed, this, &AppContext::projectClosed);
    connect(&m_project, &ProjectPart::catalogProgress, this, &AppContext::catalogProgress);
    connect(&m_project, &ProjectPart::catalogReady, this, &AppContext::catalogReady);
    connect(&m_project, &ProjectPart::catalogFailed, this, &AppContext::catalogFailed);
    connect(&m_project, &ProjectPart::catalogCancelled, this, &AppContext::catalogCancelled);
    connect(&m_project, &ProjectPart::selectionChanged, this, &AppContext::selectionChanged);
    connect(&m_exports, &ExportsPart::exportFinished, this, &AppContext::exportFinished);
    connect(&m_exports, &ExportsPart::exportFailed, this, &AppContext::exportFailed);
    connect(&m_exports, &ExportsPart::statusMessage, this, &AppContext::statusMessage);
}

void AppContext::forwardDocumentSignals()
{
    connect(&m_model, &ModelPart::modelOpened, this, &AppContext::modelOpened);
    connect(&m_model, &ModelPart::modelReread, this, &AppContext::modelReread);
    connect(&m_model, &ModelPart::modelOpened, this, &AppContext::modelShown);
    connect(&m_model, &ModelPart::modelReread, this, &AppContext::modelShown);
    connect(&m_edits, &EditsPart::picturesChanged, this,
            [this](const std::string& file) { emit picturesChanged(QString::fromStdString(file)); });
    connect(&m_model, &ModelPart::modelClosed, this, &AppContext::modelClosed);
    connect(&m_model, &ModelPart::modelFailed, this, &AppContext::modelFailed);
    connect(&m_model, &ModelPart::modelCancelled, this, &AppContext::viewportReadCancelled);
    connect(&m_model, &ModelPart::modelPartVisibilityChanged, this, &AppContext::modelPartVisibilityChanged);
    connect(&m_model, &ModelPart::modelPartSelected, this, &AppContext::modelPartSelected);
    connect(&m_model, &ModelPart::materialChanged, this, &AppContext::materialChanged);
    connect(&m_model, &ModelPart::materialThumbnailsChanged, this, &AppContext::materialThumbnailsChanged);
    connect(&m_model, &ModelPart::sharedAnimationsAdded, this, &AppContext::sharedAnimationsAdded);
    connect(&m_model, &ModelPart::animationSelected, this, &AppContext::animationSelected);
    connect(&m_model, &ModelPart::playbackChanged, this, &AppContext::playbackChanged);
    connect(&m_model, &ModelPart::playbackTimeChanged, this, &AppContext::playbackTimeChanged);
    connect(&m_model, &ModelPart::statusMessage, this, &AppContext::statusMessage);
    connect(&m_media, &MediaPart::textureOpened, this, &AppContext::textureOpened);
    connect(&m_media, &MediaPart::textureReread, this, &AppContext::textureReread);
    connect(&m_media, &MediaPart::textureClosed, this, &AppContext::textureClosed);
    connect(&m_media, &MediaPart::textureFailed, this, &AppContext::textureFailed);
    connect(&m_media, &MediaPart::soundOpened, this, &AppContext::soundOpened);
    connect(&m_media, &MediaPart::soundClosed, this, &AppContext::soundClosed);
    connect(&m_media, &MediaPart::soundFailed, this, &AppContext::soundFailed);
    connect(&m_media, &MediaPart::actionOpened, this, &AppContext::actionOpened);
    connect(&m_media, &MediaPart::actionClosed, this, &AppContext::actionClosed);
    connect(&m_media, &MediaPart::actionFailed, this, &AppContext::actionFailed);
    connect(&m_media, &MediaPart::videoOpened, this, &AppContext::videoOpened);
    connect(&m_media, &MediaPart::videoClosed, this, &AppContext::videoClosed);
    connect(&m_media, &MediaPart::videoFailed, this, &AppContext::videoFailed);
    connect(&m_window, &WindowPart::windowOpened, this, &AppContext::windowOpened);
    connect(&m_window, &WindowPart::windowReread, this, &AppContext::windowReread);
    connect(&m_window, &WindowPart::windowClosed, this, &AppContext::windowClosed);
    connect(&m_window, &WindowPart::windowFailed, this, &AppContext::windowFailed);
    connect(&m_sources, &SourcePart::scriptOpened, this, &AppContext::scriptOpened);
    connect(&m_sources, &SourcePart::scriptClosed, this, &AppContext::scriptClosed);
    connect(&m_sources, &SourcePart::scriptFailed, this, &AppContext::scriptFailed);
    connect(&m_sources, &SourcePart::xmlOpened, this, &AppContext::xmlOpened);
    connect(&m_sources, &SourcePart::xmlClosed, this, &AppContext::xmlClosed);
    connect(&m_sources, &SourcePart::xmlFailed, this, &AppContext::xmlFailed);
    connect(&m_text, &TextPart::textOpened, this, &AppContext::textOpened);
    connect(&m_text, &TextPart::textClosed, this, &AppContext::textClosed);
    connect(&m_text, &TextPart::textFailed, this, &AppContext::textFailed);
    connect(&m_text, &TextPart::textEdited, this, &AppContext::textEdited);
    forwardLeavingSignals();
}

void AppContext::forwardLeavingSignals()
{
    // each with the key of the document that leaves, read before the part lets it go
    const auto leaving = [this](Viewer viewer, const std::optional<AssetRef>& ref) {
        if (ref) {
            emit documentLeaving(viewer, *ref);
        }
    };
    connect(&m_model, &ModelPart::modelLeaving, this, [this, leaving]() { leaving(Viewer::Viewport, m_model.ref()); });
    connect(&m_map, &MapPart::mapLeaving, this, [this, leaving]() { leaving(Viewer::Viewport, m_map.ref()); });
    connect(&m_media, &MediaPart::textureLeaving, this,
            [this, leaving]() { leaving(Viewer::Texture, m_media.textureRef()); });
    connect(&m_media, &MediaPart::soundLeaving, this,
            [this, leaving]() { leaving(Viewer::Sound, m_media.soundRef()); });
    connect(&m_media, &MediaPart::actionLeaving, this,
            [this, leaving]() { leaving(Viewer::Sound, m_media.actionRef()); });
    connect(&m_media, &MediaPart::videoLeaving, this,
            [this, leaving]() { leaving(Viewer::Video, m_media.videoRef()); });
    connect(&m_window, &WindowPart::windowLeaving, this,
            [this, leaving]() { leaving(Viewer::Window, m_window.windowRef()); });
    connect(&m_sources, &SourcePart::scriptLeaving, this, [this, leaving]() {
        leaving(Viewer::Script, m_sources.script() ? std::optional<AssetRef>(m_sources.script()->ref) : std::nullopt);
    });
    connect(&m_sources, &SourcePart::xmlLeaving, this, [this, leaving]() {
        leaving(Viewer::Xml, m_sources.xml() ? std::optional<AssetRef>(m_sources.xml()->ref) : std::nullopt);
    });
}

void AppContext::forwardMapSignals()
{
    connect(&m_map, &MapPart::mapOpened, this, &AppContext::mapOpened);
    connect(&m_map, &MapPart::mapClosed, this, &AppContext::mapClosed);
    connect(&m_map, &MapPart::mapFailed, this, &AppContext::mapFailed);
    connect(&m_map, &MapPart::mapCancelled, this, &AppContext::viewportReadCancelled);
    connect(&m_map, &MapPart::mapEntitySelected, this, &AppContext::mapEntitySelected);
    connect(&m_map, &MapPart::mapReloaded, this, &AppContext::mapReloaded);
    connect(&m_map, &MapPart::mapPatched, this, &AppContext::mapPatched);
    connect(&m_map, &MapPart::statusMessage, this, &AppContext::statusMessage);
    connect(&m_cutscenes, &CutscenePart::cutsceneSelected, this, &AppContext::cutsceneSelected);
}

void AppContext::forwardEditSignals()
{
    connect(&m_edits, &EditsPart::editApplied, this, &AppContext::editApplied);
    connect(&m_edits, &EditsPart::editUndone, this, &AppContext::editUndone);
    connect(&m_edits, &EditsPart::editRedone, this, &AppContext::editRedone);
    connect(&m_edits, &EditsPart::editFailed, this, &AppContext::editFailed);
    connect(&m_edits, &EditsPart::editsChanged, this, &AppContext::editsChanged);
    connect(&m_edits, &EditsPart::editHistoryReset, this, &AppContext::editHistoryReset);
    connect(&m_edits, &EditsPart::editsSaved, this, &AppContext::editsSaved);
    connect(&m_edits, &EditsPart::editsSaveFailed, this, &AppContext::editsSaveFailed);
}

void AppContext::openProject(const project::ProjectFile& project)
{
    closeProject();
    m_project.open(project);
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

void AppContext::closeProject()
{
    // parked rather than closed: their scenes go with the kept ones, a side an
    // event, not in the event that closes the window
    m_model.park();
    m_map.park();
    // the window has asked about unsaved edits before it comes here; the map
    // is closed first, so nothing reads it again from the original
    m_edits.discardAll();
    m_edits.cancelSave();
    m_media.closeTexture();
    m_media.closeSound();
    m_media.closeAction();
    m_media.closeVideo();
    m_window.closeWindow();
    m_text.close();
    m_sources.closeScript();
    m_sources.closeXml();
    m_project.dropCatalog();
    m_model.closeMaterial(); // after the selection, so nothing reopens it
    m_project.close();
}

bool AppContext::routed(const AssetRef& ref, TabUse use) const
{
    return !m_openRouter || m_openRouter(ref, use);
}

void AppContext::openAsset(const AssetRef& ref)
{
    openAssetAs(ref, TabUse::Preview);
}

void AppContext::openAssetAs(const AssetRef& ref, TabUse use)
{
    if (routed(ref, use)) {
        readAsset(ref);
    }
}

void AppContext::openScript(const AssetRef& ref, TabUse use)
{
    if (routed(ref, use)) {
        m_sources.openScript(ref);
    }
}

void AppContext::cancelOpen(Viewer viewer)
{
    switch (viewer) {
    case Viewer::Viewport:
        m_map.cancelOpen();
        m_model.cancelOpen();
        break;
    case Viewer::Texture: m_media.cancelTexture(); break;
    case Viewer::Sound:
        m_media.cancelSound();
        m_media.cancelAction();
        break;
    case Viewer::Video: m_media.cancelVideo(); break;
    case Viewer::Window: m_window.cancelWindow(); break;
    case Viewer::Script: m_sources.cancelScript(); break;
    case Viewer::Xml: m_sources.cancelXml(); break;
    }
}

void AppContext::readAsset(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    if (readSource(ref)) {
        return;
    }
    const project::AssetEntry* entry = m_project.catalog() ? m_project.catalog()->find(ref) : nullptr;
    if (entry == nullptr && ref.chunk.empty() && MediaPart::namesSoundFile(ref.file)) {
        m_media.openSound(ref); // a loose audio file, catalogued or not
        return;
    }
    if (entry == nullptr && ref.chunk.empty() && MediaPart::namesVideoFile(ref.file)) {
        m_media.openVideo(ref); // the same for a video outside the folders of the game
        return;
    }
    if (entry == nullptr && !ref.chunk.empty() && ref.kind == AssetKind::Texture) {
        m_media.openTexture(ref); // a texture added by an edit session, which the catalog does not list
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
    readEntry(*entry, ref);
}

bool AppContext::readSource(const AssetRef& ref)
{
    if (isScriptRef(ref)) {
        // no catalog entry to resolve: a Lua chunk is a field of a record, not
        // a record of its own; a map's own script still needs the map open,
        // for Mentions and the Map panel to have something to show against.
        // The chunk opens once the map job lands, not before it, so the map
        // does not steal the centre widget back from the script afterwards.
        // The map that is open already is not read again.
        const std::optional<AssetRef>& open = m_map.ref();
        if (file::extension(ref.file) == "omp" && !(open && open->file == ref.file)) {
            AssetRef mapRef;
            mapRef.kind = AssetKind::Map;
            mapRef.file = ref.file;
            m_map.openForScript(mapRef, ref);
            return true;
        }
        m_sources.openScript(ref);
        return true;
    }
    if (isXmlRef(ref)) {
        // an XML block is a field of the pack itself, not a record either
        m_sources.openXml(ref);
        return true;
    }
    return false;
}

void AppContext::readEntry(const project::AssetEntry& entry, const AssetRef& ref)
{
    switch (entry.kind) {
    case AssetKind::Model: m_model.open(ref); return;
    case AssetKind::Texture: m_media.openTexture(ref); return;
    case AssetKind::Map: m_map.open(ref); return;
    case AssetKind::Sound:
    case AssetKind::Voice:
    case AssetKind::Speech: m_media.openSound(ref); return;
    case AssetKind::Video: m_media.openVideo(ref); return;
    case AssetKind::Layout: m_window.openWindow(ref); return;
    case AssetKind::Action:
        // the inspector still describes the record while the document lists it
        select(&entry);
        m_media.openAction(ref);
        return;
    default: break;
    }
    // a kind no document reads is still shown: the inspector describes the
    // record, which is what a link row of a template or an action leads to
    select(&entry);
    emit statusMessage(QStringLiteral("%1 is a %2; no document reads that kind yet")
                           .arg(QString::fromStdString(entry.name), QString::fromLatin1(assetKindName(entry.kind))),
                       8000);
}

void AppContext::openAssetToPlay(const AssetRef& ref, TabUse use)
{
    const project::AssetEntry* entry = m_project.catalog() ? m_project.catalog()->find(ref) : nullptr;
    const bool clip = entry != nullptr ? entry->kind == AssetKind::Sound || entry->kind == AssetKind::Voice ||
                                             entry->kind == AssetKind::Speech
                                       : ref.chunk.empty() && MediaPart::namesSoundFile(ref.file);
    if (!routed(ref, use)) {
        if (clip) {
            emit replayWanted();
        }
        return;
    }
    if (clip) {
        emit playWanted();
    }
    readAsset(ref);
}

void AppContext::openAssetsWhenReady(std::vector<AssetRef> refs)
{
    // a whole pack is no asset of the catalog: --open names it for the edits
    // of --edit, and a document of its own (--lab, --document tables) shows it
    std::erase_if(refs, [](const AssetRef& ref) {
        const bool pack = ref.chunk.empty() && ContentRoot::classify(ref.file) == ContentKind::ResourcePack;
        if (pack) {
            log::info("app", "{} is opened as a whole for its edits, by no document of its own",
                      file::toUtf8(ref.file));
        }
        return pack;
    });
    for (const AssetRef& ref : refs) {
        m_project.holdForCatalog(ref);
    }
    if (m_project.catalog()) {
        openWhatWaited();
    }
}

void AppContext::openWhatWaited()
{
    // the ones before the last wait in tabs of their own, read when they come
    // to the front; the last one opens in front
    const std::vector<AssetRef> held = m_project.takeHeldAssets();
    for (size_t i = 0; i < held.size(); ++i) {
        openAssetAs(held[i], i + 1 < held.size() ? TabUse::Parked : TabUse::Kept);
    }
    m_exports.exportHeld();
}

void AppContext::select(const project::AssetEntry* asset)
{
    if (m_project.select(asset)) {
        m_model.refreshMaterial();
    }
}

} // namespace th::app
