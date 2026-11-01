#pragma once

#include "app_settings.hpp"
#include "edit_sessions.hpp"
#include "job_registry.hpp"
#include "material_view.hpp"
#include "xml_block.hpp"

#include <th/audio/audio.hpp>
#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/export/action_playback.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/image/image.hpp>
#include <th/map/references.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/project/animation_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/project/project.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/playback.hpp>
#include <th/script/lua50.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>
#include <th/video/video.hpp>

#include <QObject>
#include <QStringList>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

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
    void applyProjectSettings(const project::ProjectFile& project);

    /// The picture the texture document holds, plus what only the record
    /// around it knows.
    struct OpenTexture
    {
        image::Image image;
        std::string recordClass; // "(61,0,65,0)"; empty for a loose .dds
    };

    /// Opens whichever document fits the asset that key names: the viewport
    /// for a model, the texture document for a picture. A script chunk of a
    /// map file raises the map first, so Mentions and the Map panel have
    /// something to show against. An asset of a kind no document reads yet
    /// only says so in the status bar.
    void openAsset(const AssetRef& ref);

    /// The same, held back until there is a catalog to resolve the key
    /// against. Entry point of the --open switch and of the deep links to come.
    void openAssetWhenReady(const AssetRef& ref);

    /// Reads the model asset into a scene on the worker pool (a row in Jobs)
    /// and publishes it with modelOpened(); whoever owns an OpenGL context
    /// uploads it from there. A second call replaces the model that is open.
    void openModel(const AssetRef& ref);
    void closeModel();

    /// Reads the map file into a landscape on the worker pool (a row in Jobs)
    /// and publishes it with mapOpened(); the viewport uploads it from there.
    /// A map is a loose file, so the key of the asset carries no chunk.
    void openMap(const AssetRef& ref);
    void closeMap();

    /// The open map and its landscape, or null. The parsed file rides along:
    /// the entities of it belong to the tasks that place objects.
    [[nodiscard]] const std::shared_ptr<const map::Map>& mapFile() const { return m_map; }
    [[nodiscard]] const std::shared_ptr<render::MapScene>& mapScene() const { return m_mapScene; }
    [[nodiscard]] const std::optional<AssetRef>& mapRef() const { return m_mapRef; }

    /// Selects the entity a pick id of the open map names, and it alone; zero,
    /// an id the map does not carry, or an entity the filter hides selects
    /// nothing. Clicking the ground of a map ends up here with zero and takes
    /// the selection down.
    void selectMapEntity(u32 pickId);
    [[nodiscard]] u32 selectedMapEntity() const { return m_mapPick; }

    /// The selection of the open map: the ids of the entities selected, in the
    /// order they were added, and among them the current one, the one a pick
    /// id names (selectedMapEntity(): what the inspector shows and the gizmo
    /// stands on). Empty when nothing is selected. Every change of it is
    /// reported by mapEntitySelected().
    [[nodiscard]] const std::vector<u32>& mapSelection() const { return m_selection; }
    /// The records of the selection in the open map, in its order.
    [[nodiscard]] std::vector<const map::Entity*> mapSelectionEntities() const;
    /// Ctrl+click: the entity a pick id names joins the selection as the
    /// current one, or leaves it when it was in it (the current one then
    /// passes to the one added last). Zero or a hidden entity changes nothing.
    void toggleMapSelection(u32 pickId);
    /// Shift+click: the entity joins the selection, or stays in it, as the
    /// current one. Zero or a hidden entity changes nothing.
    void extendMapSelection(u32 pickId);
    /// The selection set to the entities with these ids that stand on the map
    /// and that the filter shows (`add` keeps the ones selected before),
    /// `current` the current one when it is among them, else the current one
    /// before, else the first. A box on the viewport, a group row of the
    /// Outliner and --select end up here.
    void selectMapEntities(const std::vector<u32>& ids, bool add, u32 current = 0);
    /// The switches of the Map panel, which the selection follows: an entity
    /// they leave out of the viewport (its family or group switched off, or
    /// hidden one by one) is never selected (render::shownSelection()). A
    /// switch that hides selected entities takes them out of the selection,
    /// the current one passing to the first shown one that stays.
    void setMapFilter(const render::MapFilter& filter);
    /// Where the selected entity stands among the batches, or null when
    /// nothing is selected.
    [[nodiscard]] const render::MapPick* mapPick() const;
    /// The record of the selected entity in the open map file, or null.
    [[nodiscard]] const map::Entity* mapEntity() const;
    /// The template that entity names, or null when no pack of the
    /// installation carries that global id.
    [[nodiscard]] const map::ObjectTemplate* mapTemplate() const;
    /// Key of the model record the selected entity draws, for opening it in
    /// the model viewer. The file is empty when the entity draws a marker or
    /// the catalog does not hold the record.
    [[nodiscard]] AssetRef mapModelRef() const;

    /// Which entities of the open map its own scripts name, both ways. Null
    /// until a map is open; rebuilt with every map.
    [[nodiscard]] const std::shared_ptr<const map::MapScriptIndex>& mapScripts() const { return m_mapScripts; }

    /// Selects the entity of the open map carrying that record id, the way a
    /// click in the viewport selects the one it hit. An id the map does not
    /// carry, or one no copy on screen stands for, selects nothing.
    void selectMapEntityById(u32 entityId);
    /// The pick id of the first copy on screen of that entity, 0 for none.
    [[nodiscard]] u32 pickOfEntity(u32 entityId) const;

    /// The record of the open map with that entity id, or null.
    [[nodiscard]] const map::Entity* mapEntityById(u32 entityId) const;

    /// Edits of the open map by entity, each one request of its session and
    /// one step of the Edit menu: field 20 set to `position` ("position of
    /// <name>"), field 21 set to `rotation` as the file stores it, x, y, z, w
    /// ("rotation of <name>"), a copy standing at `position` (the copy is
    /// selected once it is in), the entity taken out. The scene follows in
    /// place (updateMapScene) where it can.
    void moveMapEntity(u32 entityId, const Vec3& position);
    void rotateMapEntity(u32 entityId, const Quat& rotation);
    void copyMapEntity(u32 entityId, const Vec3& position);
    void removeMapEntity(u32 entityId);

    /// The same for several entities at once, each one batch of the session of
    /// the map (lab::EditSession::applyBatch()) and one step of the Edit menu:
    /// "move of 3 entities", "copy of 3 entities", "removal of 3 entities". One
    /// entity alone is the single request above. The copies are selected once
    /// they are in.
    void moveMapEntities(const std::vector<std::pair<u32, Vec3>>& moves);
    void copyMapEntities(const std::vector<std::pair<u32, Vec3>>& copies);
    void removeMapEntities(const std::vector<u32>& entityIds);
    /// One entity of a turn: its new rotation, and its new position when the
    /// turn carried it round a pivot.
    struct EntityTurn
    {
        u32 entity = 0;
        std::optional<Vec3> position;
        Quat rotation;
    };
    /// A turn of several entities, or of one about a pivot of its own: the
    /// positions on field 20 and the rotations on field 21, entity by entity,
    /// as one batch named `label` ("turn of 3 entities"); a single request
    /// when only one rotation changes.
    void turnMapEntities(const std::vector<EntityTurn>& turns, const std::string& label);
    /// Requests of the session of the open map as one batch named `label`.
    void applyMapBatch(std::string label, std::vector<lab::EditRequest> requests);
    /// A new entity from the template with that global id standing at
    /// `position` in the group named (BASE when empty): one add request of the
    /// session of the map; the new entity is selected once it is in. The scene
    /// copies the instances of an entity of the same template that stands at
    /// its plain scale, else the map is read again with the model.
    void addMapEntity(u32 templateId, const Vec3& position, const std::string& group);
    /// The name of the group of the selected entity of the open map; BASE
    /// when nothing is selected.
    [[nodiscard]] std::string selectedEntityGroup() const;
    /// The template index of the open project, built with the first map; null
    /// before that.
    [[nodiscard]] std::shared_ptr<const map::TemplateIndex> templateIndex() const;
    /// What in the open map refers to that entity, by id or by name: what a
    /// removal leaves dangling (map::referencesTo).
    [[nodiscard]] std::vector<map::EntityReference> mapReferencesTo(u32 entityId) const;

    /// What the Cutscenes panel has picked of the open map: a body of item
    /// 120, one of its tracks, and one event on that track. -1 stands for
    /// "none", so a body alone is a body with track and event at -1.
    struct CutsceneSelection
    {
        int body = -1;
        int track = -1;
        int event = -1;

        [[nodiscard]] bool operator==(const CutsceneSelection& other) const = default;
    };

    /// Picks a body, a track or an event of the open map; out of range parts
    /// are taken down to -1. The inspector shows what the event points at and
    /// the viewport frames the cameras of the body.
    void selectCutscene(const CutsceneSelection& selection);
    [[nodiscard]] const CutsceneSelection& cutsceneSelection() const { return m_cutscene; }
    /// The picked body, track and event of the open map, or null for each
    /// part the selection leaves out.
    [[nodiscard]] const map::CutsceneBody* cutsceneBody() const;
    [[nodiscard]] const map::CutsceneTrack* cutsceneTrack() const;
    [[nodiscard]] const map::CutsceneEvent* cutsceneEvent() const;
    /// The ids of the cameras the picked body cuts to, in the order its
    /// events name them, each id once; empty when no body is picked.
    [[nodiscard]] std::vector<u32> cutsceneBodyCameras() const;
    /// The map, the string tables (when they are read) and the installation a
    /// timeline is resolved against, for whoever shows one.
    [[nodiscard]] exporter::CutsceneContext cutsceneContext() const;

    /// Chunk half of the key of a script: "<file>|script:<selector>". A Lua
    /// chunk is no record of the catalog - a map keeps its scripts in records
    /// of item 25, which carry no chunk, and a pack keeps them inside the
    /// record of an entity template - so the key names the file plus the
    /// selector the CLI takes: a record name on a map, a record chunk or name
    /// in a pack, the field path of a campaign record of the system pack, or
    /// the number of the chunk among the ones the file carries. "#N" behind
    /// the selector picks one chunk of a record holding several.
    static constexpr std::string_view kScriptChunkPrefix = project::kScriptChunkPrefix;
    [[nodiscard]] static bool isScriptRef(const AssetRef& ref);
    /// Builds such a key. `file` is relative to the installation root.
    [[nodiscard]] static AssetRef scriptRef(const std::filesystem::path& file, std::string_view selector);

    /// One Lua chunk read for the script document, with everything the
    /// document shows of it.
    struct OpenScript
    {
        AssetRef ref;
        std::string name;         // record name, record chunk or file name
        std::string title;        // display name of the record, when it has one
        std::string storedSource; // field 21 of a map record; empty elsewhere
        script::LuaChunk chunk;
        std::string listing;
        std::string source;      // decompiled, empty when the decompiler refused
        std::string sourceError; // what it refused with
    };

    /// Reads the chunk that key names on the worker pool (a row in Jobs) and
    /// publishes it with scriptOpened(): the listing and the decompiled source
    /// are built there, not on the UI thread.
    void openScript(const AssetRef& ref);
    void closeScript();

    [[nodiscard]] const std::shared_ptr<const OpenScript>& script() const { return m_script; }

    /// Chunk half of the key of an XML block: "<file>|xml[:<item>]". Item 28
    /// of any pack (the XML its editor tables were built from) is the short
    /// form "xml"; the extra text items only System.psp carries - 82 quests,
    /// 83 tower messages, 84/85 tutorial mouse/gamepad, 90 credits - spell the
    /// item number, "xml:83". Like a script chunk this names no record of the
    /// catalog, so it is checked before the catalog is asked.
    static constexpr std::string_view kXmlChunkPrefix = "xml";
    [[nodiscard]] static bool isXmlRef(const AssetRef& ref);

    /// One editor XML block read for the XML document.
    struct OpenXml
    {
        AssetRef ref;
        XmlBlock block;
    };

    /// Reads the block that key names on the worker pool (a row in Jobs) and
    /// publishes it with xmlOpened(). An item present but not shaped like a
    /// block - 74 of the 192 packs carry item 28 as an empty list - opens as
    /// an empty template rather than failing; an item the pack does not carry
    /// at all fails.
    void openXml(const AssetRef& ref);
    void closeXml();

    [[nodiscard]] const std::shared_ptr<const OpenXml>& xml() const { return m_xml; }

    /// Reads the picture into an Image on the worker pool and publishes it
    /// with textureOpened(). Both a record of a picture class and a loose
    /// .dds file next to the packs land here.
    void openTexture(const AssetRef& ref);
    void closeTexture();

    /// The text side of the installation: every string table and the quest
    /// records. Both text documents read the same copy, which is why it is
    /// loaded once and not per document.
    struct TextData
    {
        text::LocalizationIndex strings;
        std::vector<quest::Quest> quests;
    };

    /// The quest records, relative to the installation root. The same bytes
    /// sit in the system pack as item 70.99; this file is the one the reader
    /// and the script keys name.
    static constexpr const char* kQuestFile = "Resources/System_Quests.spf";

    /// Reads the string tables and the quests on the worker pool (a row in
    /// Jobs) and publishes them with textOpened(). Reading them means opening
    /// every pack of the installation, so a second call while one is loaded or
    /// on its way does nothing.
    void openText();
    void closeText();

    /// The tables and quests, or null while they are not read yet. The tables
    /// of an edited file follow its session: after every step of it they are
    /// read again from the session bytes into a new copy (textEdited()).
    [[nodiscard]] const std::shared_ptr<const TextData>& textData() const { return m_text; }
    /// The file of a table as the sessions name it, its path below the game
    /// root ("Language/D1_MAIN.8ld").
    [[nodiscard]] std::string tableFile(const text::StringTable& table) const;
    /// A read is under way and textOpened() is still to come.
    [[nodiscard]] bool textLoading() const { return m_textJob != 0; }

    /// The open picture, or null. Shared: the document reads it while the
    /// next one is already being read on a worker.
    [[nodiscard]] const std::shared_ptr<const OpenTexture>& texture() const { return m_texture; }
    [[nodiscard]] const std::optional<AssetRef>& textureRef() const { return m_textureRef; }

    /// The decoded clip the sound document holds, plus what the record around
    /// it says. The record fields stay empty for a loose file, which carries
    /// nothing but the audio.
    struct OpenSound
    {
        audio::AudioClip clip;
        std::string sourceName; // field 100, the file the sound was imported from
        std::optional<i32> format;
        std::optional<i32> extra;
        audio::Container container = audio::Container::Unknown;
        std::string recordClass; // "(0,0,161,0)"; empty for a loose file
        u64 byteSize = 0;        // the stored audio file, before decoding
    };

    /// Decodes the sound into PCM on the worker pool (a row in Jobs) and
    /// publishes it with soundOpened(). A record of a pack and a loose
    /// .mp3 / .wav both land here; the longest clip of the installation runs
    /// 189 seconds, which is why the UI thread never does this.
    void openSound(const AssetRef& ref);
    void closeSound();

    /// The open sound, or null. Shared: the player reads its samples on the
    /// audio thread while the next one is already being decoded.
    [[nodiscard]] const std::shared_ptr<const OpenSound>& sound() const { return m_sound; }
    [[nodiscard]] const std::optional<AssetRef>& soundRef() const { return m_soundRef; }

    /// A sound action and the rows the player lists for it. A sound lies in
    /// the pack of the action for about half of the events of the game and in
    /// another pack for the rest, so each is looked up in the pack first and
    /// then in the chunk index of the installation.
    struct OpenAction
    {
        effect::Action action;
        std::vector<exporter::ActionEventRow> rows;
        /// The catalog key of the sound of each row; empty where the sound is
        /// not in the installation.
        std::vector<std::optional<AssetRef>> sounds;
    };

    /// Reads the action record on the worker pool (a row in Jobs) and
    /// publishes it with actionOpened(); the sound document lists it.
    void openAction(const AssetRef& ref);
    void closeAction();

    [[nodiscard]] const std::shared_ptr<const OpenAction>& action() const { return m_action; }
    [[nodiscard]] const std::optional<AssetRef>& actionRef() const { return m_actionRef; }

    /// The decoder of the open video and what the file says about itself.
    /// Unlike a clip this is not read again and again: the player takes the
    /// decoder onto its own thread and is the only thing that touches it.
    struct OpenVideo
    {
        std::shared_ptr<video::VideoDecoder> decoder;
        video::VideoInfo info;
        u64 byteSize = 0;
    };

    /// Opens the video on the worker pool (a row in Jobs) and publishes it
    /// with videoOpened(); opening reads the streams of the container, which
    /// is why the UI thread does not do it. Only a loose .bik lands here, the
    /// packs of the game carry no video.
    void openVideo(const AssetRef& ref);
    void closeVideo();

    [[nodiscard]] const std::shared_ptr<const OpenVideo>& video() const { return m_video; }
    [[nodiscard]] const std::optional<AssetRef>& videoRef() const { return m_videoRef; }

    /// The open model, or null. Shared: the panels read its parts, the
    /// viewport keeps the items it uploaded from them.
    [[nodiscard]] const std::shared_ptr<render::ModelScene>& modelScene() const { return m_modelScene; }
    [[nodiscard]] const std::optional<AssetRef>& modelRef() const { return m_modelRef; }

    /// Switches one part of the open model on or off.
    void setPartVisible(int index, bool visible);
    /// Highlights one part of the open model; -1 clears the highlight.
    void selectPart(int index);
    [[nodiscard]] int selectedPart() const { return m_selectedPart; }

    /// Selects part `index` as soon as a model is open, the way
    /// playAnimationWhenOpened() waits for one. Entry point of --part.
    void selectPartWhenOpened(int index);

    /// The material the inspector shows: the record with its texture slots
    /// resolved, plus the key of every slot a pack of the installation holds.
    struct OpenMaterial
    {
        geometry::Material material;
        AssetRef ref; // the material record itself
        /// Aligned with `material.textures`; an empty file means the slot
        /// names no asset of the catalog, which the game itself does.
        std::vector<AssetRef> slotRefs;
    };

    /// The material of the selected material asset, or of the selected model
    /// part; null when neither names one.
    [[nodiscard]] const std::shared_ptr<const OpenMaterial>& material() const { return m_material; }

    /// Top level of every texture slot, scaled to kMaterialThumbnailSize and
    /// aligned with material()->material.textures. Read in the background, so
    /// an entry stays empty until it arrives.
    [[nodiscard]] const std::vector<TextureFrame>& materialThumbnails() const { return m_materialThumbnails; }

    /// Playback of the open model: the clip, the clock and the bone palettes
    /// the viewport copies into its draw items every frame.
    [[nodiscard]] const render::AnimationPlayer& player() const { return m_player; }

    /// Match of every clip of the open model against its skeleton, aligned
    /// with ModelScene::animations: the share of tracks that found a bone for
    /// a shared clip, -1 for a clip the model names itself.
    [[nodiscard]] const std::vector<float>& animationMatches() const { return m_animationMatch; }
    /// Shared clips are still being matched and the timeline list may grow.
    [[nodiscard]] bool matchingAnimations() const { return m_matchJob != 0; }

    /// Binds clip `index` of the open model to its skeleton and rewinds;
    /// -1 goes back to the rest pose.
    void selectAnimation(int index);
    void setPlaying(bool playing);
    void setLooping(bool looping);
    void setPlaybackSpeed(float speed);
    void seekFrame(int frame);

    /// Moves the clock by that much wall time. The frame timer lives in the
    /// viewport, which owns the paint loop; this only turns time into a pose.
    void advancePlayback(u64 dtUs);

    /// Plays the clip of that name as soon as a model is open, the way
    /// openAssetWhenReady() waits for the catalog. Entry point of --play.
    void playAnimationWhenOpened(const QString& name);

    /// Writes the assets into `options.outputDir` on the worker pool (a row in
    /// Jobs, with progress and a cancel button). The exporters come from the
    /// registry below, the outcome reaches the status bar together with the
    /// path of report.json. A second call replaces the export that is running.
    ///
    /// When `assets` names a map, the job shares the application's own
    /// template index with the export instead of building a second one of the
    /// installation - the same index `openMap` already keeps cached.
    ///
    /// `installationText` adds the text of the installation - the string
    /// tables, the quests, the XML blocks of the packs - which is no record of
    /// the catalog and is listed by the job itself, since reading the tables
    /// of 192 packs is no work for the interface thread.
    void exportAssets(std::vector<AssetRef> assets, exporter::ExportOptions options,
                      exporter::ExportLayout layout = exporter::ExportLayout::Mirror, bool installationText = false);

    /// The same, for one asset named by a key rather than resolved already:
    /// held back until there is a catalog to resolve it against, the way
    /// openAssetWhenReady() holds an --open key. Entry point of the --export
    /// switch.
    void exportAssetWhenReady(const AssetRef& ref, exporter::ExportOptions options,
                              exporter::ExportLayout layout = exporter::ExportLayout::Mirror);

    /// The exporters this build carries, shared by every export.
    [[nodiscard]] const exporter::ExporterRegistry& exporters() const { return m_exporters; }

    /// The report of the last finished export, or null.
    [[nodiscard]] const std::shared_ptr<const exporter::ExportReport>& exportReport() const { return m_exportReport; }

    /// Asset the user selected anywhere in the UI (browser, tree, viewport).
    /// Stored as a stable key, not a pointer into the catalog: a catalog
    /// rebuild reallocates its asset vector, so a raw pointer would dangle.
    void select(const project::AssetEntry* asset);
    [[nodiscard]] const project::AssetEntry* selected() const;

    // --- edits ---
    //
    // An edited file is held by its edit session, created on the first edit
    // and kept until it is discarded or the project closes. A catalog offset
    // holds for the original file alone, so what reads an edited file reads
    // the bytes of its session, by record chunk or entity id: the inspector,
    // and the map document, which parses the session bytes again after every
    // edit of the map.

    /// The key of a file among the sessions: its path below the game root,
    /// with forward slashes. `file` is absolute (an entry of the catalog) or
    /// already relative (the file of an AssetRef).
    [[nodiscard]] std::string editKey(const std::filesystem::path& file) const;
    /// The sessions of the project.
    [[nodiscard]] const EditSessions& edits() const { return m_edits; }
    /// The session of the file, or null while it reads as installed.
    [[nodiscard]] EditSessions::Session editSession(const std::filesystem::path& file) const;
    /// An edit, undo or redo is on its way, or a save: the Edit menu waits.
    [[nodiscard]] bool editBusy() const;

    /// Applies the request to the file on a worker (a row in Jobs): the session
    /// is created on the first edit, the request resolved on the bytes it holds
    /// then. Steps of one file run one after another in the order asked; the
    /// outcome comes back as editApplied() or editFailed().
    void applyEdit(const std::filesystem::path& file, lab::EditRequest request);
    /// The requests applied to the file as one batch named `label`, one step
    /// of the Edit menu (lab::EditSession::applyBatch()).
    void applyEditBatch(const std::filesystem::path& file, std::string label, std::vector<lab::EditRequest> requests);
    /// Takes the last edit of the file back, or applies the one undone last
    /// again, the same way: editUndone() / editRedone() or editFailed().
    void undoEdit(const std::string& file);
    void redoEdit(const std::string& file);

    /// Writes every dirty session into `folder` in the layout of the game, a
    /// recipe beside each file, on a worker: editsSaved() or editsSaveFailed().
    /// Refused while an edit is on its way, and for a folder inside the game.
    void saveEditsAsMod(const std::filesystem::path& folder);
    /// The edits of one file, or of every file, go; the files read as
    /// installed again and the undo stack is rebuilt (editHistoryReset()).
    void discardEdits(const std::string& file);
    void discardAllEdits();

    /// Asked before the open map gives way to another map while its session
    /// holds edits no mod folder holds; true lets the other map open. The
    /// window answers with a dialog: save, discard or stay.
    using MapLeaveGuard = std::function<bool(const AssetRef& next)>;
    void setMapLeaveGuard(MapLeaveGuard guard) { m_mapLeaveGuard = std::move(guard); }

    /// The bytes the open map was parsed from: the file, or the bytes of its
    /// session. The spans of the entities of mapFile() point into them.
    [[nodiscard]] const std::shared_ptr<const Bytes>& mapBytes() const { return m_mapBytes; }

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
    void modelClosed();
    void modelFailed(const QString& message);
    void modelPartVisibilityChanged(int index, bool visible);
    void modelPartSelected(int index);

    /// The inspected material changed; null material() means there is none.
    void materialChanged();
    /// Slot thumbnails arrived for the material that is already shown.
    void materialThumbnailsChanged();

    void textureOpened(const QString& name);
    void textureClosed();
    void textureFailed(const QString& message);

    void soundOpened(const QString& name);
    void soundClosed();
    void soundFailed(const QString& message);

    void actionOpened(const QString& name);
    void actionClosed();
    void actionFailed(const QString& message);

    void videoOpened(const QString& name);
    void videoClosed();
    void videoFailed(const QString& message);

    /// The string tables and the quests are read and text() holds them.
    void textOpened();
    void textClosed();
    void textFailed(const QString& message);
    /// The tables of these files were read again from their sessions after a
    /// step, an undo or a discard: textData() holds the new rows.
    void textEdited(const QStringList& files);

    void mapOpened(const QString& name);
    void mapClosed();
    void mapFailed(const QString& message);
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
    /// Result slot of the catalog job: written by the worker before it reports
    /// the job finished, read on the UI thread after that report arrives.
    struct CatalogSlot
    {
        std::shared_ptr<project::Catalog> catalog;
    };

    /// Result slot of the model job, written by the worker and read on the UI
    /// thread after the job reports itself finished, like the catalog above.
    struct ModelSlot
    {
        std::shared_ptr<render::ModelScene> scene;
        AssetRef ref;
    };

    /// Result slot of the map job, read on the UI thread the same way.
    struct MapSlot
    {
        std::shared_ptr<const map::Map> map;
        std::shared_ptr<render::MapScene> scene;
        std::shared_ptr<const map::MapScriptIndex> scripts;
        std::shared_ptr<const Bytes> bytes;
        AssetRef ref;
        /// The map parsed again after an edit, and the selection to be made
        /// again by ids.
        bool reload = false;
        EditSessions::MapSelection selection;
    };

    /// One step of the edits of a file, waiting for the one before it: one
    /// request, or the requests of a batch under its name.
    struct EditOp
    {
        EditSessions::StepKind kind = EditSessions::StepKind::Apply;
        lab::EditRequest request;
        std::string label;
        std::vector<lab::EditRequest> batch;
    };

    /// Result slot of an edit job, read on the UI thread the same way.
    struct EditSlot
    {
        std::optional<EditSessions::StepResult> result;
        EditSessions::StepKind kind = EditSessions::StepKind::Apply;
        lab::EditRequest request;
        std::vector<lab::EditRequest> batch;
        /// The open map parsed from the bytes after the step, when the step is
        /// one its scene follows in place (EditSessions::mapStepsOf).
        std::shared_ptr<const map::Map> map;
        std::shared_ptr<const map::MapScriptIndex> scripts;
        std::shared_ptr<const Bytes> bytes;
        map::MapScriptCalls calls;
    };

    /// The steps of one file: the one running, the ones waiting behind it.
    struct EditQueue
    {
        std::deque<EditOp> waiting;
        u64 job = 0;
        std::shared_ptr<EditSlot> slot;
    };

    /// Result slot of the save job: what it wrote, for which sessions.
    struct SaveSlot
    {
        std::vector<std::pair<std::string, EditSessions::Session>> sessions;
        std::vector<lab::SavedMod> saved;
        std::filesystem::path folder;
    };

    /// Result slot of the text job, read on the UI thread the same way.
    struct TextSlot
    {
        std::shared_ptr<TextData> text;
    };

    /// Result slot of a refresh of the tables of edited files: the text data
    /// the job copied, the copy with the files read again, and the files.
    struct TextRefreshSlot
    {
        std::shared_ptr<const TextData> base;
        std::shared_ptr<TextData> text;
        std::vector<std::string> files;
    };

    /// Result slot of the script job, read on the UI thread the same way.
    struct ScriptSlot
    {
        std::shared_ptr<OpenScript> script;
    };

    /// Result slot of the texture job, read on the UI thread the same way.
    struct TextureSlot
    {
        std::shared_ptr<OpenTexture> texture;
        AssetRef ref;
    };

    /// Result slot of the sound job, read on the UI thread the same way.
    struct SoundSlot
    {
        std::shared_ptr<OpenSound> sound;
        AssetRef ref;
    };

    /// Result slot of the action job, read on the UI thread the same way.
    struct ActionSlot
    {
        std::shared_ptr<OpenAction> action;
        AssetRef ref;
    };

    /// Result slot of the video job, read on the UI thread the same way.
    struct VideoSlot
    {
        std::shared_ptr<OpenVideo> video;
        AssetRef ref;
    };

    /// Result slot of the export job, read on the UI thread the same way.
    struct ExportSlot
    {
        std::shared_ptr<exporter::ExportReport> report;
    };

    /// Result slot of the XML job, read on the UI thread the same way.
    struct XmlSlot
    {
        std::shared_ptr<OpenXml> xml;
    };

    /// Result slot of the material job, and of the second job that decodes the
    /// pictures its slots name. They are two jobs because a class 36 material
    /// names five maps of up to 1024 squared: the rows are worth showing
    /// before the block decoding of the last of them is done.
    struct MaterialSlot
    {
        std::shared_ptr<OpenMaterial> material;
    };

    struct MaterialThumbnailSlot
    {
        std::shared_ptr<const OpenMaterial> material;
        std::vector<TextureFrame> frames; // aligned with material->material.textures
    };

    /// Result slot of the shared animation match job: the clips that fit the
    /// skeleton, read and sorted by match, with the model they were matched
    /// for so a result of a replaced model is dropped.
    struct MatchSlot
    {
        std::shared_ptr<render::ModelScene> scene;
        std::vector<std::shared_ptr<const geometry::Animation>> clips;
        std::vector<float> share; // aligned with clips
    };

    void onJobUpdated(quint64 id);
    void onJobFinished(quint64 id);
    void adoptCatalog(std::shared_ptr<project::Catalog> catalog);
    void adoptModel(quint64 id);
    void adoptTexture(quint64 id);
    void adoptSound(quint64 id);
    void adoptAction(quint64 id);
    void adoptVideo(quint64 id);
    void adoptMap(quint64 id);
    void adoptText(quint64 id);
    void adoptTextRefresh(quint64 id);
    void adoptScript(quint64 id);
    void adoptXml(quint64 id);
    void adoptExport(quint64 id);
    void adoptEdit(const std::string& file, quint64 id);
    void adoptSave(quint64 id);

    /// Queues one step of the edits of a file and starts it when nothing of
    /// that file runs.
    void queueEdit(const std::string& file, EditOp op);
    /// Whether a table of the text data was read from the file (its key).
    [[nodiscard]] bool holdsTables(const std::string& file) const;
    /// Asks for the tables of the file to be read again from its session;
    /// startTextRefresh() runs the job when none runs.
    void refreshText(const std::string& file);
    void startTextRefresh();
    void startNextEdit(const std::string& file);
    /// How the sessions find a template by its global id: through the index
    /// the project holds now (none before the first map is open).
    [[nodiscard]] lab::TemplateLookup templateLookup() const;
    /// An entity of the open map drawn from that template at its plain scale
    /// (no seed), whose instances a new entity of the template can copy; 0
    /// when there is none.
    [[nodiscard]] u32 unseededSourceOf(u32 templateId) const;
    /// Reads the open map again from the bytes of its session; `selection` is
    /// made once it is in, the selection of now when none is given.
    void reloadMap(std::optional<EditSessions::MapSelection> selection = std::nullopt);
    /// Brings the scene of the open map up to a step of its session in place,
    /// one change per part of a batch, and makes `selection`; false when it
    /// cannot, and the map is to be read again.
    bool patchMap(EditSlot& slot, const std::vector<EditSessions::MapStep>& steps,
                  const EditSessions::MapSelection& selection);
    /// Makes the selection by ids on the scene there is now: the ids the
    /// map draws and the filter shows, the current one by the first pick that
    /// stands for it.
    void restoreMapSelection(const EditSessions::MapSelection& selection);
    /// Whether the filter shows that entity of the open map: shownSelection()
    /// of it alone.
    [[nodiscard]] bool mapEntityShown(u32 entityId) const;
    /// Says in the status bar that a click on a hidden entity selects nothing.
    void reportHiddenEntity(u32 entityId);
    /// The request of an edit of the open map, applied to its file.
    void applyMapEdit(lab::EditRequest request);
    /// The map job over `bytes` (the file when null), shared by openMap() and reloadMap().
    void startMapJob(const project::AssetEntry& entry, std::shared_ptr<const Bytes> bytes, bool reload,
                     std::optional<EditSessions::MapSelection> selection = std::nullopt);

    /// Points the Material section at whatever the UI selected: a material
    /// asset picked in the browser wins, otherwise the material of the
    /// selected model part, otherwise nothing.
    void refreshMaterial();
    /// Reads that material record in the background. `packFile` may be empty,
    /// and the chunk index then says which pack holds the chunk.
    void openMaterial(const std::string& chunk, const std::filesystem::path& packFile);
    void closeMaterial();
    void adoptMaterial(quint64 id);
    /// Second stage: the top level of every resolved slot, scaled for a row.
    void readMaterialThumbnails();
    void adoptMaterialThumbnails(quint64 id);

    /// Starts the background job that scores the skeleton of the open model
    /// against the animation index and reads the clips that fit.
    void matchSharedAnimations();
    void adoptSharedAnimations(quint64 id);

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
                      const JobProgress& progress, const CancelToken& cancel);

    /// Template index of that catalog, built (through its disk cache) once and
    /// kept until the catalog is replaced. Its own lock, for the same reason
    /// the animation index has one: a cold build reads every pack.
    [[nodiscard]] Result<std::shared_ptr<const map::TemplateIndex>>
    templateIndexFor(const std::shared_ptr<const project::Catalog>& catalog, const std::filesystem::path& cacheFile,
                     const JobProgress& progress, const CancelToken& cancel);

    JobSystem m_jobs;
    JobRegistry m_jobRegistry;
    project::PackCache m_packs;
    AppSettings m_settings;
    // QSettings behind the interface app_settings declares; the constructor
    // reads it once and applySettings() writes it back when asked to
    std::unique_ptr<SettingsStore> m_settingsStore;
    // its worker thread reads through m_packs, so it stands after the cache
    // and the destructor lets it go before anything else
    std::unique_ptr<ThumbnailProvider> m_thumbnails;
    std::optional<project::ProjectFile> m_project;
    std::shared_ptr<project::Catalog> m_catalog;
    std::optional<th::AssetRef> m_selectedRef;
    std::shared_ptr<CatalogSlot> m_catalogSlot;
    u64 m_catalogJob = 0;
    std::shared_ptr<render::ModelScene> m_modelScene;
    std::optional<AssetRef> m_modelRef;
    std::optional<AssetRef> m_pendingAssetRef;
    std::shared_ptr<ModelSlot> m_modelSlot;
    u64 m_modelJob = 0;
    std::shared_ptr<const map::Map> m_map;
    std::shared_ptr<const Bytes> m_mapBytes;
    std::shared_ptr<render::MapScene> m_mapScene;
    std::optional<AssetRef> m_mapRef;
    std::shared_ptr<MapSlot> m_mapSlot;
    u64 m_mapJob = 0;
    /// A script ref of openAsset() whose file is the map itself, waiting for
    /// the map job it raised to land before the chunk opens over it.
    std::optional<AssetRef> m_pendingScriptRef;
    /// Pick id of the current entity of the selection of the open map, 0 for
    /// none, and the ids of every selected entity, the current one among them.
    u32 m_mapPick = 0;
    std::vector<u32> m_selection;
    /// The switches of the Map panel the selection follows (setMapFilter()).
    render::MapFilter m_mapFilter;
    /// What the Cutscenes panel has picked of the open map.
    CutsceneSelection m_cutscene;
    std::shared_ptr<const map::MapScriptIndex> m_mapScripts;
    std::shared_ptr<const OpenScript> m_script;
    std::shared_ptr<ScriptSlot> m_scriptSlot;
    u64 m_scriptJob = 0;
    std::shared_ptr<const OpenXml> m_xml;
    std::shared_ptr<XmlSlot> m_xmlSlot;
    u64 m_xmlJob = 0;
    std::shared_ptr<const TextData> m_text;
    std::shared_ptr<TextSlot> m_textSlot;
    u64 m_textJob = 0;
    /// Files whose tables are to be read again, and the one job that does it
    /// (refreshText()): the files asked while it runs go into the next one.
    std::set<std::string> m_textStale;
    std::shared_ptr<TextRefreshSlot> m_textRefreshSlot;
    u64 m_textRefreshJob = 0;
    std::shared_ptr<const OpenTexture> m_texture;
    std::optional<AssetRef> m_textureRef;
    std::shared_ptr<TextureSlot> m_textureSlot;
    u64 m_textureJob = 0;
    std::shared_ptr<const OpenSound> m_sound;
    std::optional<AssetRef> m_soundRef;
    std::shared_ptr<SoundSlot> m_soundSlot;
    u64 m_soundJob = 0;
    std::shared_ptr<const OpenAction> m_action;
    std::optional<AssetRef> m_actionRef;
    std::shared_ptr<ActionSlot> m_actionSlot;
    u64 m_actionJob = 0;
    std::shared_ptr<const OpenVideo> m_video;
    std::optional<AssetRef> m_videoRef;
    std::shared_ptr<VideoSlot> m_videoSlot;
    u64 m_videoJob = 0;
    exporter::ExporterRegistry m_exporters;
    std::shared_ptr<const exporter::ExportReport> m_exportReport;
    std::shared_ptr<ExportSlot> m_exportSlot;
    u64 m_exportJob = 0;
    /// A --export switch waiting for the catalog, like m_pendingAssetRef.
    std::optional<AssetRef> m_pendingExportRef;
    exporter::ExportOptions m_pendingExportOptions;
    exporter::ExportLayout m_pendingExportLayout = exporter::ExportLayout::Mirror;
    std::shared_ptr<MatchSlot> m_matchSlot;
    u64 m_matchJob = 0;
    std::vector<float> m_animationMatch;
    std::shared_ptr<const OpenMaterial> m_material;
    std::string m_materialChunk; // chunk of m_material, or the one being read
    std::shared_ptr<MaterialSlot> m_materialSlot;
    u64 m_materialJob = 0;
    std::vector<TextureFrame> m_materialThumbnails;
    std::shared_ptr<MaterialThumbnailSlot> m_materialThumbnailSlot;
    u64 m_materialThumbnailJob = 0;
    int m_selectedPart = -1;
    int m_pendingPart = -1;
    render::AnimationPlayer m_player;
    std::string m_pendingAnimation;
    std::mutex m_indexMutex;
    std::shared_ptr<const project::Catalog> m_indexCatalog;
    std::shared_ptr<const project::ChunkIndex> m_chunkIndex;
    std::mutex m_animationIndexMutex;
    std::shared_ptr<const project::Catalog> m_animationIndexCatalog;
    std::shared_ptr<const project::AnimationIndex> m_animationIndex;
    mutable std::mutex m_templateIndexMutex;
    std::shared_ptr<const project::Catalog> m_templateIndexCatalog;
    std::shared_ptr<const map::TemplateIndex> m_templateIndex;
    EditSessions m_edits;
    std::map<std::string, EditQueue, std::less<>> m_editQueues;
    std::unordered_map<u64, std::string> m_editJobs; // job id -> the file it edits
    std::shared_ptr<SaveSlot> m_saveSlot;
    u64 m_saveJob = 0;
    MapLeaveGuard m_mapLeaveGuard;
};

} // namespace th::app
