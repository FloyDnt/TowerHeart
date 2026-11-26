#pragma once

#include "document_state.hpp"
#include "edits_part.hpp"
#include "map_view_ask.hpp"
#include "project_part.hpp"

#include <th/core/asset.hpp>
#include <th/map/references.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/map_select.hpp>

#include <QObject>
#include <QString>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace th::app {

/// The map document: the open map, its scene and its scripts, the selection
/// of its entities under the switches of the Map panel, the edits of the map
/// as requests of its session, and the scene following every step of that
/// session, in place where it can and read again where it cannot. A part of
/// AppContext.
class MapPart : public QObject
{
    Q_OBJECT
public:
    /// One entity of a turn: its new rotation, and its new position when the
    /// turn carried it round a pivot.
    struct EntityTurn
    {
        u32 entity = 0;
        std::optional<Vec3> position;
        Quat rotation;
    };

    MapPart(JobsPart& jobs, ProjectPart& project, EditsPart& edits, QObject* parent = nullptr);

    /// Reads the map file into a landscape on the worker pool (a row in Jobs)
    /// and publishes it with mapOpened(); the viewport uploads it from there.
    /// A map is a loose file, so the key of the asset carries no chunk.
    void open(const AssetRef& ref);
    /// The same, with the script that key names opened once the map job has
    /// landed (scriptDue()), whether the map came up or not.
    void openForScript(const AssetRef& ref, const AssetRef& script);
    void close();
    /// The same, the open map kept with its scene while its tab is out of
    /// sight (SceneKeeper): another document takes the viewport.
    void park();
    /// What the open map was built from stands now: what a read would be
    /// built from is the same.
    [[nodiscard]] bool sourcesStandNow() const;
    /// The record of the open map: what it was built from.
    [[nodiscard]] const KeptSources& sources() const { return m_sources; }
    /// Whether `record` stands against what a read of the open map would be
    /// built from now, drawn as it is.
    [[nodiscard]] bool standsNow(const KeptSources& record) const;
    /// Drops the map on its way, if one is: the open map stays.
    void cancelOpen();

    /// The open map and its landscape, or null. The parsed file rides along:
    /// the entities of it belong to the tasks that place objects.
    [[nodiscard]] const std::shared_ptr<const map::Map>& file() const { return m_map; }
    [[nodiscard]] const std::shared_ptr<render::MapScene>& scene() const { return m_mapScene; }
    /// Reads the open map again from its session or its file, as after a step
    /// of its own: the camera, the switches and the selection stay
    /// (mapReloaded()). The pictures of a pack it drew may have changed.
    void readAgain() { reloadMap(); }
    /// The open map drew a picture of `file` (a path below the game root): a
    /// model it places or its terrain.
    [[nodiscard]] bool drewPicturesOf(const std::string& file) const;
    /// The open map was built from `file` (an edit key): a picture it drew,
    /// or any pack of its record (the packs of its models and their meshes,
    /// of its terrain and its lighting).
    [[nodiscard]] bool readsPack(const std::string& file) const;
    /// A map is being read.
    [[nodiscard]] bool reading() const { return m_mapJob != 0; }
    [[nodiscard]] const std::optional<AssetRef>& ref() const { return m_mapRef; }
    /// The bytes the open map was parsed from: the file, or the bytes of its
    /// session. The spans of the entities of file() point into them.
    [[nodiscard]] const std::shared_ptr<const Bytes>& bytes() const { return m_mapBytes; }
    /// Which entities of the open map its own scripts name, both ways. Null
    /// until a map is open; rebuilt with every map.
    [[nodiscard]] const std::shared_ptr<const map::MapScriptIndex>& scripts() const { return m_mapScripts; }
    /// How long the open map took to read and to build.
    [[nodiscard]] const ReadTimes& readTimes() const { return m_readTimes; }

    /// Selects the entity a pick id of the open map names, and it alone; zero
    /// or an id the map does not carry selects nothing: clicking the ground of
    /// a map ends up here with zero and takes the selection down. An entity
    /// the filter hides is said in the status bar and leaves the selection as
    /// it was (render::selectionClick()).
    void selectEntity(u32 pickId);
    /// The selection of the open map: the ids of the entities selected, in the
    /// order they were added, and among them the current one, the one a pick
    /// id names (what the inspector shows and the gizmo stands on). Empty when
    /// nothing is selected. Every change of it is reported by
    /// mapEntitySelected() with the pick id of the current one.
    [[nodiscard]] const std::vector<u32>& selection() const { return m_selection; }
    /// The records of the selection in the open map, in its order.
    [[nodiscard]] std::vector<const map::Entity*> selectionEntities() const;
    /// Ctrl+click: the entity a pick id names joins the selection as the
    /// current one, or leaves it when it was in it (the current one then
    /// passes to the one added last). Zero or a hidden entity changes nothing.
    void toggleSelection(u32 pickId);
    /// Shift+click: the entity joins the selection, or stays in it, as the
    /// current one. Zero or a hidden entity changes nothing.
    void extendSelection(u32 pickId);
    /// The selection set to the entities with these ids that stand on the map
    /// and that the filter shows (`add` keeps the ones selected before),
    /// `current` the current one when it is among them, else the current one
    /// before, else the first. A box on the viewport, a group row of the
    /// Outliner and --select end up here.
    void selectEntities(const std::vector<u32>& ids, bool add, u32 current = 0);
    /// The switches of the Map panel, which the selection follows: an entity
    /// they leave out of the viewport (its family or group switched off, or
    /// hidden one by one) is never selected (render::shownSelection()). A
    /// switch that hides selected entities takes them out of the selection,
    /// the current one passing to the first shown one that stays.
    void setFilter(const render::MapFilter& filter);
    /// Draws the structure pieces of the open map in `state`, a view of the
    /// tool (0 when a map opens, kept while it is read again; the scene says
    /// which in MapObjects::state): the objects of the map built again as a
    /// reload does, the selection and the camera kept. An ask while a reading
    /// runs replaces what that reading was asked (MapViewAsks).
    void setViewState(int state);
    /// The next map opened draws its structure pieces in `state` from its
    /// first reading, as it was left; a map opens in 0 otherwise.
    void setStateWhenOpened(int state) { m_openState = state; }
    /// Draws the open map at a stage of the story: the scripts named, in
    /// order, give single pieces their states over the one number of
    /// setViewState (map::stageStates; the scene says which in
    /// MapObjects::stage), read again as setViewState does. Empty: none.
    void setViewStage(const std::vector<std::string>& scripts);
    /// The next map opened draws that stage from its first reading.
    void setStageWhenOpened(std::vector<std::string> scripts) { m_openStage = std::move(scripts); }
    /// Lays the stage of the open map with these meta ints (map::stageStates):
    /// what GetMetaInt reads, given by hand or read from a save slot; read
    /// again as setViewStage does. Empty: none.
    void setViewInts(const map::MetaInts& ints);
    /// Draws the helper boxes of the models of the map, or leaves them out of
    /// a model that draws anything else (the default); read again.
    void setHelperBoxes(bool shown);
    /// What the tab of `ref` shows when it is the open map: its structure
    /// state, its stage and the ints of it; none for another asset.
    [[nodiscard]] std::optional<MapView> viewOf(const AssetRef& ref) const;
    /// What the next map opened is asked to show (the switches of the window).
    [[nodiscard]] MapView viewWhenOpened() const { return MapView{m_openState, m_openStage, m_openInts}; }
    /// The next map opened lays its stage with these ints from its first reading.
    void setIntsWhenOpened(map::MetaInts ints) { m_openInts = std::move(ints); }
    /// Where the selected entity stands among the batches, or null when
    /// nothing is selected.
    [[nodiscard]] const render::MapPick* pick() const;
    /// The record of the selected entity in the open map file, or null.
    [[nodiscard]] const map::Entity* entity() const;
    /// The template that entity names, or null when no pack of the
    /// installation carries that global id.
    [[nodiscard]] const map::ObjectTemplate* entityTemplate() const;
    /// Key of the model record the selected entity draws, for opening it in
    /// the model viewer. The file is empty when the entity draws a marker or
    /// the catalog does not hold the record.
    [[nodiscard]] AssetRef modelRef() const;

    /// Selects the entity of the open map carrying that record id, the way a
    /// click in the viewport selects the one it hit. An id the map does not
    /// carry, or one no copy on screen stands for, selects nothing.
    void selectEntityById(u32 entityId);
    /// The pick id of the first copy on screen of that entity, 0 for none.
    [[nodiscard]] u32 pickOfEntity(u32 entityId) const;
    /// The record of the open map with that entity id, or null.
    [[nodiscard]] const map::Entity* entityById(u32 entityId) const;

    /// Edits of the open map by entity, each one request of its session and
    /// one step of the Edit menu: field 20 set to `position` ("position of
    /// <name>"), a copy standing at `position` (the copy is selected once it
    /// is in), the entity taken out. The scene follows in place
    /// (updateMapScene) where it can.
    void moveEntity(u32 entityId, const Vec3& position);
    void copyEntity(u32 entityId, const Vec3& position);
    void removeEntity(u32 entityId);
    /// The same for several entities at once, each one batch of the session of
    /// the map (lab::EditSession::applyBatch()) and one step of the Edit menu:
    /// "move of 3 entities", "copy of 3 entities", "removal of 3 entities". One
    /// entity alone is the single request above. The copies are selected once
    /// they are in. A move sends only the entities whose target differs from
    /// where they are shown (render::changingMoves()); when none does it sends
    /// nothing and makes no step.
    void moveEntities(std::span<const render::EntityMove> moves);
    void copyEntities(const std::vector<std::pair<u32, Vec3>>& copies);
    void removeEntities(const std::vector<u32>& entityIds);
    /// A turn of several entities, or of one about a pivot of its own: the
    /// positions on field 20 and the rotations on field 21, entity by entity,
    /// as one batch named `label` ("turn of 3 entities"); a single request
    /// when only one rotation changes.
    void turnEntities(const std::vector<EntityTurn>& turns, const std::string& label);
    /// Requests of the session of the open map as one batch named `label`.
    void applyBatch(std::string label, std::vector<lab::EditRequest> requests);
    /// A new entity from the template with that global id standing at
    /// `position` in the group named (BASE when empty): one add request of the
    /// session of the map; the new entity is selected once it is in. The scene
    /// copies the instances of an entity of the same template that stands at
    /// its plain scale, else the map is read again with the model.
    void addEntity(u32 templateId, const Vec3& position, const std::string& group);
    /// The name of the group of the selected entity of the open map; BASE
    /// when nothing is selected.
    [[nodiscard]] std::string selectedEntityGroup() const;
    /// What in the open map refers to that entity, by id or by name: what a
    /// removal leaves dangling (map::referencesTo).
    [[nodiscard]] std::vector<map::EntityReference> referencesTo(u32 entityId) const;

    /// The steps of the session of the open map (EditsPart): a step refused
    /// puts back what the viewport showed ahead of it, a step taken brings the
    /// scene up to the file, the session gone reads the map from the file.
    void followRefusal(const std::string& file, const std::vector<lab::EditRequest>& requests);
    void followStep(const std::string& file, const lab::SessionEdit& edit, EditSessions::StepKind kind,
                    const std::shared_ptr<EditsPart::StepMap>& parsed);
    void followDiscard(const std::string& file);

signals:
    void mapOpened(const QString& name);
    /// The open map is about to be closed or replaced by another one: the
    /// selection, the state and the scene are still the ones it had.
    void mapLeaving();
    void mapClosed();
    void mapFailed(const QString& message);
    /// The read of a map that was to be opened was cancelled (the Jobs panel):
    /// no document comes for its tab.
    void mapCancelled(const QString& name);
    void mapEntitySelected(unsigned pickId);
    void mapReloaded();
    void mapPatched();
    void statusMessage(const QString& message, int timeoutMs);
    /// A map is about to take the viewport, which shows one document: the
    /// model that is open lets go.
    void viewportWanted();
    /// The script openForScript() named, now that the map job has landed.
    void scriptDue(const th::AssetRef& ref);

private:
    /// Result slot of the map job, read on the UI thread after the job
    /// reports itself finished.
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
        /// The state the structure pieces are drawn in, and the scripts of
        /// the stage drawn over it.
        int state = 0;
        std::vector<std::string> stage;
        map::MetaInts ints;
        bool helperBoxes = false;
        /// The reading this is (MapViewAsks::reading).
        u64 ticket = 0;
        ReadTimes times;
        /// What the scene was built from, stamped by the job as it read.
        KeptSources sources;
        /// How many reads in a row this one follows that landed past what
        /// they were built from (readAgainIfPast).
        int rereads = 0;
    };

    /// The work of one map job, stage by stage (map_part.cpp).
    class SceneBuild;

    /// What the open map is: the parsed file, the bytes it was parsed from,
    /// its scene and scripts, its key and how long it took to read.
    struct MapDocument
    {
        std::shared_ptr<const map::Map> map;
        std::shared_ptr<const Bytes> bytes;
        std::shared_ptr<render::MapScene> scene;
        std::shared_ptr<const map::MapScriptIndex> scripts;
        AssetRef ref;
        ReadTimes times;
        KeptSources sources;
    };
    /// The same while its tab is out of sight.
    struct KeptMap final : KeptDocument
    {
        explicit KeptMap(MapDocument kept) : document(std::move(kept)) {}
        MapDocument document;
    };

    /// The map of `entry` as it was left, when the keeper holds it and what it
    /// was built from stands; false when it is to be read.
    bool openKept(const project::AssetEntry& entry);
    /// Offers the open map to the keeper as it leaves.
    void keepOpenMap();
    /// What a read of the files the record `kept` names would be built from
    /// now, drawn with `shape`.
    [[nodiscard]] KeptSources sourcesNow(const KeptSources& kept, std::string shape) const;
    /// The shape of the open map under the switches of now.
    [[nodiscard]] std::string shownShape() const;
    /// The document becomes the open map.
    void takeMap(MapDocument document);
    /// The open map a new one, not one read again: nothing selected, the
    /// group switches of the map before gone, mapOpened().
    void showOpened();
    /// The open map goes, offered to the keeper, as another one is read.
    void leaveForRead();
    /// The record of the scene of `slot`, its stamps moved out of it.
    [[nodiscard]] KeptSources recordOf(MapSlot& slot) const;
    /// A map that lands already past what it was built from (the helper boxes
    /// switched, a step of its file while it was read) is read again in place
    /// of being shown, as it was asked; true when it is.
    bool readAgainIfPast(const std::shared_ptr<MapSlot>& slot, const KeptSources& record,
                         const std::optional<AssetRef>& pendingScript);
    /// The open map goes; mapClosed().
    void letGo();

    void onJobFinished(quint64 id);
    void adoptMap(quint64 id);
    /// Reads the open map again from the bytes of its session; `selection` is
    /// made once it is in, the selection of now when none is given.
    void reloadMap(std::optional<EditSessions::MapSelection> selection = std::nullopt);
    /// The asks of the view go back to what the scene shows: a reading
    /// cancelled or failed brought nothing of what it was asked.
    void resetAsks();
    /// The map job over `bytes` (the file when null), shared by open() and reloadMap().
    void startMapJob(const project::AssetEntry& entry, std::shared_ptr<const Bytes> bytes, bool reload,
                     std::optional<EditSessions::MapSelection> selection = std::nullopt);
    /// Brings the scene of the open map up to a step of its session in place,
    /// one change per part of a batch, and makes `selection`; false when it
    /// cannot, and the map is to be read again.
    bool patchMap(EditsPart::StepMap& parsed, const std::vector<EditSessions::MapStep>& steps,
                  const EditSessions::MapSelection& selection);
    /// Makes the selection by ids on the scene there is now: the ids the
    /// map draws and the filter shows, the current one by the first pick that
    /// stands for it.
    void restoreSelection(const EditSessions::MapSelection& selection);
    /// What a click that picked that entity of the open map (zero: nothing)
    /// makes of the selection: render::selectionClick() under the filter.
    [[nodiscard]] render::SelectionClick clickOn(u32 entityId) const;
    /// Says in the status bar that a click on a hidden entity selects nothing;
    /// the selection stays as it was.
    void reportHiddenEntity(u32 entityId);
    /// The request of an edit of the open map, applied to its file.
    void applyEdit(lab::EditRequest request);
    /// An entity of the open map drawn from that template at its plain scale
    /// (no seed), whose instances a new entity of the template can copy; 0
    /// when there is none.
    [[nodiscard]] u32 unseededSourceOf(u32 templateId) const;
    /// Whether `file` (its key) is the file of the open map.
    [[nodiscard]] bool holdsFile(const std::string& file) const;

    JobsPart& m_jobs;
    ProjectPart& m_project;
    EditsPart& m_edits;
    std::shared_ptr<const map::Map> m_map;
    std::shared_ptr<const Bytes> m_mapBytes;
    std::shared_ptr<render::MapScene> m_mapScene;
    std::optional<AssetRef> m_mapRef;
    std::shared_ptr<MapSlot> m_mapSlot;
    u64 m_mapJob = 0;
    /// A script ref whose file is the map itself, waiting for the map job it
    /// raised to land before the chunk opens over it.
    std::optional<AssetRef> m_pendingScriptRef;
    /// Pick id of the current entity of the selection of the open map, 0 for
    /// none, and the ids of every selected entity, the current one among them.
    u32 m_mapPick = 0;
    std::vector<u32> m_selection;
    /// The switches of the Map panel the selection follows (setFilter()).
    render::MapFilter m_mapFilter;
    /// The state and the stage the next reading of the open map draws, the
    /// last asked, and which reading is the one to show.
    MapViewAsks m_view;
    /// The state the next map opened draws its pieces in, asked for once,
    /// and the scripts of its stage.
    int m_openState = 0;
    std::vector<std::string> m_openStage;
    map::MetaInts m_openInts;
    bool m_helperBoxes = false;
    std::shared_ptr<const map::MapScriptIndex> m_mapScripts;
    ReadTimes m_readTimes;
    /// What the open map was built from.
    KeptSources m_sources;
};

} // namespace th::app
