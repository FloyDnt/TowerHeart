#pragma once

#include "app_settings.hpp"
#include "cutscene_part.hpp"
#include "document_state.hpp"
#include "document_tabs.hpp"
#include "edits_part.hpp"
#include "exports_part.hpp"
#include "jobs_part.hpp"
#include "map_part.hpp"
#include "media_part.hpp"
#include "model_part.hpp"
#include "project_part.hpp"
#include "source_part.hpp"
#include "text_part.hpp"
#include "window_part.hpp"

#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace th::app {

class ThumbnailProvider;

/// Shared state of the running application: the open project, its catalog,
/// the documents and the worker pool. Panels observe it through signals instead
/// of talking to each other. The work is done by its parts, one job each (the
/// project and its catalog, the jobs, the edit sessions, the model, map, text,
/// cutscene, media and source documents, the exports); the context owns them,
/// keeps the settings, wires the parts to each other, forwards their signals
/// and routes an asset to the document that reads it.
class AppContext : public QObject
{
    Q_OBJECT
public:
    using JobProgress = JobsPart::JobProgress;
    using JobBody = JobsPart::JobBody;
    using OpenTexture = MediaPart::OpenTexture;
    using OpenSound = MediaPart::OpenSound;
    using OpenAction = MediaPart::OpenAction;
    using OpenVideo = MediaPart::OpenVideo;
    using OpenScript = SourcePart::OpenScript;
    using OpenXml = SourcePart::OpenXml;
    using OpenMaterial = ModelPart::OpenMaterial;
    using TextData = TextPart::TextData;
    using CutsceneSelection = CutscenePart::CutsceneSelection;
    using EntityTurn = MapPart::EntityTurn;
    /// Asked before an asset opened anywhere (a panel, a link, a switch) is
    /// read: how the tabs of the window take it, and whether it is to be read
    /// at all - false when its viewer still holds it, or when it is parked in
    /// a tab of its own and read once that tab comes to the front.
    using OpenRouter = std::function<bool(const AssetRef& ref, TabUse use)>;

    static constexpr std::string_view kScriptChunkPrefix = SourcePart::kScriptChunkPrefix;
    static constexpr std::string_view kXmlChunkPrefix = SourcePart::kXmlChunkPrefix;
    static constexpr const char* kQuestFile = TextPart::kQuestFile;

    explicit AppContext(QObject* parent = nullptr);
    ~AppContext() override;

    // --- jobs (JobsPart) ---
    [[nodiscard]] JobSystem& jobs() { return m_jobs.jobs(); }
    [[nodiscard]] JobRegistry& jobRegistry() { return m_jobs.registry(); }
    u64 runTracked(const QString& title, JobBody body) { return m_jobs.runTracked(title, std::move(body)); }
    void cancelJob(u64 id) { m_jobs.cancel(id); }

    // --- the project and its catalog (ProjectPart) ---
    [[nodiscard]] project::PackCache& packs() { return m_project.packs(); }
    [[nodiscard]] const std::optional<project::ProjectFile>& project() const { return m_project.file(); }
    [[nodiscard]] const project::Catalog* catalog() const { return m_project.catalog(); }
    [[nodiscard]] std::shared_ptr<const project::Catalog> sharedCatalog() const { return m_project.sharedCatalog(); }
    /// Rendered thumbnails of model assets.
    [[nodiscard]] ThumbnailProvider& thumbnails() { return *m_thumbnails; }

    /// Opens the project and starts indexing the installation in the background.
    void openProject(const project::ProjectFile& project);
    void closeProject();

    /// Settings of the application: the viewport defaults, the volume, the
    /// fields of the export dialog and the log level. One owner, so a panel
    /// reads a value instead of reaching into the store on its own.
    [[nodiscard]] const AppSettings& settings() const { return m_settings; }
    /// Puts `settings` in force: clamps them, writes them to the store when
    /// `persist` (the --settings switch applies for the session alone and
    /// leaves the store untouched), sets the minimum log level and reports
    /// settingsChanged() so the viewport, the documents and the menus follow.
    void applySettings(const AppSettings& settings, bool persist);
    /// Applies settings edited in the Project Settings dialog: replaces the
    /// stored project (already saved to disk by the dialog) and applies the
    /// pack cache limit immediately. Does not rebuild the catalog; a changed
    /// useCatalogCache takes effect the next time the project is opened.
    void applyProjectSettings(const project::ProjectFile& project) { m_project.applySettings(project); }

    /// The window takes every open through its tabs (see OpenRouter); without
    /// a router every open is read.
    void setOpenRouter(OpenRouter router) { m_openRouter = std::move(router); }
    /// Opens whichever document fits the asset that key names, through the
    /// router, as browsing does: the preview tab.
    void openAsset(const AssetRef& ref);
    /// The same, the tabs taking it as `use` says.
    void openAssetAs(const AssetRef& ref, TabUse use);
    /// Reads the asset into the document that fits it, asking no router: the
    /// viewport for a model, the texture document for a picture. A script
    /// chunk of a map file raises the map first, so Mentions and the Map panel
    /// have something to show against, unless that map is open already. An
    /// asset of a kind no document reads yet only says so in the status bar.
    void readAsset(const AssetRef& ref);
    /// The same, held back until there is a catalog to resolve the key
    /// against. Entry point of the --open switch and of the deep links to come.
    void openAssetsWhenReady(std::vector<AssetRef> refs);
    /// openAsset for a double click: a sound, a voice line or a speech clip
    /// also plays once it is read (playWanted reaches the sound document
    /// before the open); every other open stays silent.
    /// A sound the router shows without a read (its tab holds it) plays again
    /// from its start (replayWanted).
    void openAssetToPlay(const AssetRef& ref, TabUse use = TabUse::Preview);

    /// Asset the user selected anywhere in the UI (browser, tree, viewport);
    /// the Material section follows it.
    void select(const project::AssetEntry* asset);
    [[nodiscard]] const project::AssetEntry* selected() const { return m_project.selected(); }

    // --- the model document (ModelPart) ---
    [[nodiscard]] const std::shared_ptr<render::ModelScene>& modelScene() const { return m_model.scene(); }
    [[nodiscard]] const std::optional<AssetRef>& modelRef() const { return m_model.ref(); }
    void closeModel() { m_model.close(); }
    /// The model or the map the viewport holds drew a picture of `file`.
    [[nodiscard]] bool viewportDrewPicturesOf(const std::string& file) const
    {
        return m_model.drewPicturesOf(file) || m_map.drewPicturesOf(file);
    }
    /// The model or the map the viewport holds was built from `file`: a
    /// picture it drew or a pack of its record. New pictures there read it
    /// again, so that what is in view stands for every pack of its record.
    [[nodiscard]] bool viewportReadsPack(const std::string& file) const
    {
        return m_model.readsPack(file) || m_map.readsPack(file);
    }
    /// A model or a map is on its way to the viewport.
    [[nodiscard]] bool viewportReading() const { return m_model.reading() || m_map.reading(); }
    /// The scenes of the documents of the viewport whose tabs are out of sight.
    [[nodiscard]] SceneKeeper& keptScenes() { return m_project.kept(); }
    /// What the document the viewport holds was built from stands now; true
    /// when it holds none.
    [[nodiscard]] bool viewportSourcesStand() const
    {
        if (m_map.scene()) {
            return m_map.sourcesStandNow();
        }
        return !m_model.scene() || m_model.sourcesStandNow();
    }
    /// The packs the build of the model in view opened itself, before the
    /// packs of its shared clips joined its record; empty for a map.
    [[nodiscard]] std::vector<std::string> viewportBuiltPackFiles() const
    {
        return m_model.scene() && !m_map.scene() ? m_model.builtPackFiles() : std::vector<std::string>{};
    }
    /// The index of the clips of the installation, once a match built it.
    [[nodiscard]] std::shared_ptr<const project::AnimationIndex> animationIndexHeld()
    {
        return m_project.heldAnimationIndex();
    }
    /// The record of the document the viewport holds; empty when it holds none.
    [[nodiscard]] KeptSources viewportSources() const
    {
        if (m_map.scene()) {
            return m_map.sources();
        }
        return m_model.scene() ? m_model.sources() : KeptSources{};
    }
    /// Whether `record` stands now for the document the viewport holds, as
    /// viewportSourcesStand() asks of its own record.
    [[nodiscard]] bool viewportRecordStands(const KeptSources& record) const
    {
        return m_map.scene() ? m_map.standsNow(record) : m_model.standsNow(record);
    }
    /// How long the document the viewport holds took to read and to build.
    [[nodiscard]] ReadTimes viewportReadTimes() const
    {
        return m_map.scene() ? m_map.readTimes() : m_model.readTimes();
    }
    /// Reads the model or the map the viewport holds again where it stands.
    void readViewportAgain()
    {
        if (m_map.ref()) {
            m_map.readAgain();
        } else {
            m_model.readAgain();
        }
    }
    void setPartVisible(int index, bool visible) { m_model.setPartVisible(index, visible); }
    void selectPart(int index) { m_model.selectPart(index); }
    [[nodiscard]] int selectedPart() const { return m_model.selectedPart(); }
    void selectPartWhenOpened(int index) { m_model.selectPartWhenOpened(index); }
    void viewModelWhenOpened(const ModelState& state) { m_model.viewWhenOpened(state); }
    [[nodiscard]] ModelState modelView() const { return m_model.view(); }
    [[nodiscard]] const std::shared_ptr<const OpenMaterial>& material() const { return m_model.material(); }
    [[nodiscard]] const std::vector<TextureFrame>& materialThumbnails() const { return m_model.materialThumbnails(); }
    [[nodiscard]] const render::AnimationPlayer& player() const { return m_model.player(); }
    [[nodiscard]] const std::vector<float>& animationMatches() const { return m_model.animationMatches(); }
    [[nodiscard]] bool matchingAnimations() const { return m_model.matchingAnimations(); }
    void selectAnimation(int index) { m_model.selectAnimation(index); }
    void setPlaying(bool playing) { m_model.setPlaying(playing); }
    void setLooping(bool looping) { m_model.setLooping(looping); }
    void setPlaybackSpeed(float speed) { m_model.setPlaybackSpeed(speed); }
    void seekFrame(int frame) { m_model.seekFrame(frame); }
    void advancePlayback(u64 dtUs) { m_model.advancePlayback(dtUs); }
    void playAnimationWhenOpened(const QString& name) { m_model.playAnimationWhenOpened(name); }

    // --- the map document (MapPart) ---
    void openMap(const AssetRef& ref) { m_map.open(ref); }
    void closeMap() { m_map.close(); }
    [[nodiscard]] const std::shared_ptr<const map::Map>& mapFile() const { return m_map.file(); }
    [[nodiscard]] const std::shared_ptr<render::MapScene>& mapScene() const { return m_map.scene(); }
    [[nodiscard]] const std::optional<AssetRef>& mapRef() const { return m_map.ref(); }
    [[nodiscard]] const std::shared_ptr<const Bytes>& mapBytes() const { return m_map.bytes(); }
    [[nodiscard]] const std::shared_ptr<const map::MapScriptIndex>& mapScripts() const { return m_map.scripts(); }
    void selectMapEntity(u32 pickId) { m_map.selectEntity(pickId); }
    [[nodiscard]] const std::vector<u32>& mapSelection() const { return m_map.selection(); }
    [[nodiscard]] std::vector<const map::Entity*> mapSelectionEntities() const { return m_map.selectionEntities(); }
    void toggleMapSelection(u32 pickId) { m_map.toggleSelection(pickId); }
    void extendMapSelection(u32 pickId) { m_map.extendSelection(pickId); }
    void selectMapEntities(const std::vector<u32>& ids, bool add, u32 current = 0)
    {
        m_map.selectEntities(ids, add, current);
    }
    void setMapFilter(const render::MapFilter& filter) { m_map.setFilter(filter); }
    void setMapViewState(int state) { m_map.setViewState(state); }
    void setMapStateWhenOpened(int state) { m_map.setStateWhenOpened(state); }
    void setMapViewStage(const std::vector<std::string>& scripts) { m_map.setViewStage(scripts); }
    void setMapStageWhenOpened(std::vector<std::string> scripts) { m_map.setStageWhenOpened(std::move(scripts)); }
    void setMapViewInts(const map::MetaInts& ints) { m_map.setViewInts(ints); }
    /// The helper boxes of the models drawn in the map and the model viewer
    /// (View > Helper Boxes), and kept in an export from the window.
    void setHelperBoxes(bool shown)
    {
        if (shown != m_helperBoxes) {
            m_project.dropKept(); // every kept scene was built under the other switch
        }
        m_helperBoxes = shown;
        m_map.setHelperBoxes(shown);
        m_model.setHelperBoxes(shown);
    }
    void setMapIntsWhenOpened(map::MetaInts ints) { m_map.setIntsWhenOpened(std::move(ints)); }
    [[nodiscard]] const render::MapPick* mapPick() const { return m_map.pick(); }
    [[nodiscard]] const map::Entity* mapEntity() const { return m_map.entity(); }
    [[nodiscard]] const map::ObjectTemplate* mapTemplate() const { return m_map.entityTemplate(); }
    [[nodiscard]] AssetRef mapModelRef() const { return m_map.modelRef(); }
    void selectMapEntityById(u32 entityId) { m_map.selectEntityById(entityId); }
    [[nodiscard]] u32 pickOfEntity(u32 entityId) const { return m_map.pickOfEntity(entityId); }
    [[nodiscard]] const map::Entity* mapEntityById(u32 entityId) const { return m_map.entityById(entityId); }
    void moveMapEntities(std::span<const render::EntityMove> moves) { m_map.moveEntities(moves); }
    void copyMapEntities(const std::vector<std::pair<u32, Vec3>>& copies) { m_map.copyEntities(copies); }
    void removeMapEntities(const std::vector<u32>& entityIds) { m_map.removeEntities(entityIds); }
    void turnMapEntities(const std::vector<EntityTurn>& turns, const std::string& label)
    {
        m_map.turnEntities(turns, label);
    }
    void addMapEntity(u32 templateId, const Vec3& position, const std::string& group)
    {
        m_map.addEntity(templateId, position, group);
    }
    [[nodiscard]] std::string selectedEntityGroup() const { return m_map.selectedEntityGroup(); }
    [[nodiscard]] std::shared_ptr<const map::TemplateIndex> templateIndex() const { return m_project.templateIndex(); }
    [[nodiscard]] std::vector<map::EntityReference> mapReferencesTo(u32 entityId) const
    {
        return m_map.referencesTo(entityId);
    }

    // --- the cutscene of the open map (CutscenePart) ---
    void selectCutscene(const CutsceneSelection& selection) { m_cutscenes.select(selection); }
    [[nodiscard]] const CutsceneSelection& cutsceneSelection() const { return m_cutscenes.selection(); }
    [[nodiscard]] const map::CutsceneBody* cutsceneBody() const { return m_cutscenes.body(); }
    [[nodiscard]] const map::CutsceneEvent* cutsceneEvent() const { return m_cutscenes.event(); }
    [[nodiscard]] std::vector<u32> cutsceneBodyCameras() const { return m_cutscenes.bodyCameras(); }
    [[nodiscard]] exporter::CutsceneContext cutsceneContext() const { return m_cutscenes.context(); }

    // --- the script and XML documents (SourcePart) ---
    [[nodiscard]] static bool isScriptRef(const AssetRef& ref) { return SourcePart::isScriptRef(ref); }
    [[nodiscard]] static AssetRef scriptRef(const std::filesystem::path& file, std::string_view selector)
    {
        return SourcePart::scriptRef(file, selector);
    }
    /// The selector the listing gives the chunk a walk leads to on the open
    /// map, as its session holds it (SourcePart::mapSelector).
    [[nodiscard]] std::string mapScriptSelector(const std::string& walk) const
    {
        return SourcePart::mapSelector(m_map.bytes(), walk);
    }
    [[nodiscard]] static bool isXmlRef(const AssetRef& ref) { return SourcePart::isXmlRef(ref); }
    /// Opens one Lua chunk through the router, the map it may belong to left as
    /// it is.
    void openScript(const AssetRef& ref, TabUse use = TabUse::Preview);
    void closeScript() { m_sources.closeScript(); }
    [[nodiscard]] const std::shared_ptr<const OpenScript>& script() const { return m_sources.script(); }
    void openXml(const AssetRef& ref) { m_sources.openXml(ref); }
    void closeXml() { m_sources.closeXml(); }
    [[nodiscard]] const std::shared_ptr<const OpenXml>& xml() const { return m_sources.xml(); }

    // --- the picture, sound, action and video documents (MediaPart) ---
    void openTexture(const AssetRef& ref) { m_media.openTexture(ref); }
    void closeTexture() { m_media.closeTexture(); }
    [[nodiscard]] const std::shared_ptr<const OpenTexture>& texture() const { return m_media.texture(); }
    [[nodiscard]] const std::optional<AssetRef>& textureRef() const { return m_media.textureRef(); }
    void openSound(const AssetRef& ref) { m_media.openSound(ref); }
    void closeSound() { m_media.closeSound(); }
    [[nodiscard]] const std::shared_ptr<const OpenSound>& sound() const { return m_media.sound(); }
    [[nodiscard]] const std::optional<AssetRef>& soundRef() const { return m_media.soundRef(); }
    void openAction(const AssetRef& ref) { m_media.openAction(ref); }
    void closeAction() { m_media.closeAction(); }
    [[nodiscard]] const std::shared_ptr<const OpenAction>& action() const { return m_media.action(); }
    [[nodiscard]] const std::optional<AssetRef>& actionRef() const { return m_media.actionRef(); }
    void openVideo(const AssetRef& ref) { m_media.openVideo(ref); }
    void closeVideo() { m_media.closeVideo(); }
    [[nodiscard]] const std::shared_ptr<const OpenVideo>& video() const { return m_media.video(); }
    [[nodiscard]] const std::optional<AssetRef>& videoRef() const { return m_media.videoRef(); }

    // --- the window document (WindowPart) ---
    void closeWindow() { m_window.closeWindow(); }
    [[nodiscard]] const std::shared_ptr<const OpenWindow>& window() const { return m_window.window(); }
    [[nodiscard]] const std::optional<AssetRef>& windowRef() const { return m_window.windowRef(); }

    // --- the string tables and the quests (TextPart) ---
    void openText() { m_text.open(); }
    [[nodiscard]] const std::shared_ptr<const TextData>& textData() const { return m_text.data(); }
    [[nodiscard]] std::string tableFile(const text::StringTable& table) const { return m_text.tableFile(table); }
    [[nodiscard]] bool textLoading() const { return m_text.loading(); }

    // --- exports (ExportsPart) ---
    /// The structure state, the stage and the meta ints a map goes out with.
    static void withMapView(exporter::ExportOptions& options, const MapView& view)
    {
        options.mapStructureState = view.state;
        options.mapStage = view.stage;
        options.mapInts = view.ints;
    }
    /// A map exported alone goes out as its tab shows it: the structure state,
    /// the stage and its meta ints of the open map.
    void exportAssets(std::vector<AssetRef> assets, exporter::ExportOptions options,
                      exporter::ExportLayout layout = exporter::ExportLayout::Mirror, bool installationText = false)
    {
        if (assets.size() == 1) {
            if (const std::optional<MapView> view = m_map.viewOf(assets.front())) {
                withMapView(options, *view);
            }
        }
        options.helperBoxes = m_helperBoxes;
        m_exports.exportAssets(std::move(assets), std::move(options), layout, installationText);
    }
    /// The same for the asset of --export, the map as it is open or as the
    /// switches ask the map of --open to show.
    void exportAssetWhenReady(const AssetRef& ref, exporter::ExportOptions options,
                              exporter::ExportLayout layout = exporter::ExportLayout::Mirror)
    {
        withMapView(options, m_map.viewOf(ref).value_or(m_map.viewWhenOpened()));
        options.helperBoxes = m_helperBoxes;
        m_exports.exportWhenReady(ref, std::move(options), layout);
    }
    [[nodiscard]] const exporter::ExporterRegistry& exporters() const { return m_exports.exporters(); }
    [[nodiscard]] const std::shared_ptr<const exporter::ExportReport>& exportReport() const
    {
        return m_exports.report();
    }

    // --- edits (EditsPart) ---
    [[nodiscard]] std::string editKey(const std::filesystem::path& file) const { return m_project.editKey(file); }
    [[nodiscard]] const EditSessions& edits() const { return m_edits.sessions(); }
    [[nodiscard]] EditSessions::Session editSession(const std::filesystem::path& file) const
    {
        return m_edits.session(file);
    }
    [[nodiscard]] bool editBusy() const { return m_edits.busy(); }
    void applyEdit(const std::filesystem::path& file, lab::EditRequest request)
    {
        m_edits.apply(file, std::move(request));
    }
    /// The requests applied to the file as one step named `label`.
    void applyEditBatch(const std::filesystem::path& file, std::string label, std::vector<lab::EditRequest> requests)
    {
        m_edits.applyBatch(file, std::move(label), std::move(requests));
    }
    void undoEdit(const std::string& file) { m_edits.undo(file); }
    void redoEdit(const std::string& file) { m_edits.redo(file); }
    void saveEditsAsMod(const std::filesystem::path& folder) { m_edits.saveAsMod(folder); }
    void discardEdits(const std::string& file) { m_edits.discard(file); }
    void discardAllEdits() { m_edits.discardAll(); }

    /// Drops the document a viewer is reading, if one is on its way: what the
    /// viewer shows stays.
    void cancelOpen(Viewer viewer);

signals:
    void projectOpened(const QString& name);
    void projectClosed();
    void catalogProgress(int percent, const QString& current);
    void catalogReady();
    void catalogFailed(const QString& message);
    void catalogCancelled();
    void selectionChanged(const th::project::AssetEntry* asset);
    void statusMessage(const QString& message, int timeoutMs);

    /// openAsset() found no asset the key names - the same text
    /// statusMessage() already carries for the status bar and the log, here
    /// for the toast that shows it too.
    void openFailed(const QString& message);

    /// settings() holds new values; every reader applies what it is in charge of.
    void settingsChanged();

    void modelOpened(const QString& name);
    void modelReread();
    /// A model came into the viewport: opened, or the open one read again.
    void modelShown();
    /// The pictures the window shows for that pack changed (EditsPart).
    void picturesChanged(const QString& file);
    void modelClosed();
    void modelFailed(const QString& message);
    void modelPartVisibilityChanged(int index, bool visible);
    void modelPartSelected(int index);

    /// The inspected material changed; null material() means there is none.
    void materialChanged();
    /// Slot thumbnails arrived for the material that is already shown.
    void materialThumbnailsChanged();

    void textureOpened(const QString& name);
    /// The open picture read again after a step of the session of its pack.
    void textureReread();
    void textureClosed();
    void textureFailed(const QString& message);
    void windowOpened(const QString& name);
    /// The open window read again after a step of an interface pack it is read from.
    void windowReread(const QString& name);
    void windowClosed();
    void windowFailed(const QString& message);

    void soundOpened(const QString& name);
    /// The next sound read is to play at once (openAssetToPlay).
    void playWanted();
    /// The sound that is open is to play again from its start: it was opened
    /// to play and the router showed it without a read.
    void replayWanted();
    void soundClosed();
    void soundFailed(const QString& message);

    void actionOpened(const QString& name);
    void actionClosed();
    void actionFailed(const QString& message);

    void videoOpened(const QString& name);
    void videoClosed();
    void videoFailed(const QString& message);

    /// The string tables and the quests are read and textData() holds them.
    void textOpened();
    void textClosed();
    void textFailed(const QString& message);
    /// The tables of these files were read again from their sessions after a
    /// step, an undo or a discard: textData() holds the new rows.
    void textEdited(const QStringList& files);

    void mapOpened(const QString& name);
    void mapClosed();
    void mapFailed(const QString& message);
    /// The read of a map or a model that was to be opened was cancelled.
    void viewportReadCancelled(const QString& name);
    /// The document `ref` names is about to leave `viewer`: it closes, or
    /// another document of that viewer replaces it. What the viewer shows is
    /// still that document.
    void documentLeaving(th::app::Viewer viewer, const th::AssetRef& ref);
    /// The selection of the map changed (mapSelection()); `pickId` names the
    /// current entity, zero when nothing is selected.
    void mapEntitySelected(unsigned pickId);

    /// The Cutscenes panel picked another body, track or event of the open
    /// map; the inspector and the viewport follow it.
    void cutsceneSelected();

    /// The script document holds a new chunk.
    void scriptOpened(const QString& name);
    void scriptClosed();
    void scriptFailed(const QString& message);

    /// An export finished; the report says what came of it.
    void exportFinished();
    /// An export failed; "Export stopped" (the user cancelled it) is neither
    /// this nor exportFinished() and stays a status bar line only.
    void exportFailed(const QString& message);

    /// The XML document holds a new block.
    void xmlOpened(const QString& name);
    void xmlClosed();
    void xmlFailed(const QString& message);

    /// Shared clips matched to the skeleton were appended to the open model's
    /// list; the panels showing that list rebuild it.
    void sharedAnimationsAdded();

    /// The clip changed: index in ModelScene::animations, -1 for the rest pose.
    void animationSelected(int index);
    /// Play, pause, loop or speed changed.
    void playbackChanged();
    /// The clock moved and the palettes hold a new pose.
    void playbackTimeChanged();

    /// An edit of `file` (its key) was applied, taken back or applied again;
    /// `label` names it, "position of PQ_BLOCKER_01".
    void editApplied(const QString& file, const QString& label);
    void editUndone(const QString& file, const QString& label);
    void editRedone(const QString& file, const QString& label);
    /// A step of `file` was refused; the session is as it was.
    void editFailed(const QString& file, const QString& message);
    /// The session of `file` changed (empty: every session), or its dirty mark
    /// did; the title, the menus and the inspector follow.
    void editsChanged(const QString& file);
    /// A session went away: the undo stack is built again from edits().history().
    void editHistoryReset();
    /// A save wrote these files (paths under the folder) and their recipes.
    void editsSaved(const QStringList& files, const QString& folder);
    void editsSaveFailed(const QString& message);
    /// The open map was parsed again from the bytes of its session after an
    /// edit: the scene is new, the camera and the switches of the window stay,
    /// and the selected entity is selected again by its id.
    void mapReloaded();
    /// The scene of the open map followed a step of its session in place
    /// (render::updateMapScene): the same scene object with a few matrices
    /// and lists changed, the parsed file and its bytes new. The viewport
    /// fills its buffers again; the selection follows as mapEntitySelected().
    void mapPatched();

    /// Emitted on the UI thread, whichever thread reported the change.
    void jobStarted(quint64 id);
    void jobUpdated(quint64 id);
    void jobFinished(quint64 id);

private:
    /// The parts that follow each other: a document taking the viewport closes
    /// the other one, the cutscene pick goes with its map, the map and the
    /// tables follow the steps of the sessions, an asset held for the catalog
    /// opens once it is in.
    void wireParts();
    /// The signals of the parts, forwarded as the context's own.
    void forwardProjectSignals();
    void forwardDocumentSignals();
    void forwardMapSignals();
    void forwardEditSignals();
    /// The documents about to leave their viewers, as documentLeaving().
    void forwardLeavingSignals();
    /// What waited for the catalog: the asset of --open, then the export of
    /// --export.
    void openWhatWaited();
    /// readAsset() of a script chunk or an XML block, which no catalog names;
    /// false for any other key.
    bool readSource(const AssetRef& ref);
    /// readAsset() of an asset of the catalog: the document of its kind.
    void readEntry(const project::AssetEntry& entry, const AssetRef& ref);
    /// The router's answer, true without a router.
    [[nodiscard]] bool routed(const AssetRef& ref, TabUse use) const;

    // the jobs first: every other part runs its work there, and it goes last
    JobsPart m_jobs;
    ProjectPart m_project;
    EditsPart m_edits;
    ModelPart m_model;
    MediaPart m_media;
    WindowPart m_window;
    SourcePart m_sources;
    TextPart m_text;
    MapPart m_map;
    /// View > Helper Boxes (setHelperBoxes).
    bool m_helperBoxes = false;
    CutscenePart m_cutscenes;
    ExportsPart m_exports;
    AppSettings m_settings;
    // QSettings behind the interface app_settings declares; the constructor
    // reads it once and applySettings() writes it back when asked to
    std::unique_ptr<SettingsStore> m_settingsStore;
    // its worker thread reads through the pack cache of the project part, so
    // the destructor lets it go before anything else
    std::unique_ptr<ThumbnailProvider> m_thumbnails;
    OpenRouter m_openRouter;
};

} // namespace th::app
