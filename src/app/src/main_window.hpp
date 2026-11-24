#pragma once

#include "document_state.hpp"
#include "document_tabs.hpp"
#include "layout_state.hpp"
#include "picture_follow.hpp"
#include "switches.hpp"
#include "template_drop.hpp"

#include <th/core/asset.hpp>
#include <th/project/catalog.hpp>
#include <th/project/project.hpp>
#include <th/render/camera.hpp>
#include <th/render/map_filter.hpp>

#include <QElapsedTimer>
#include <QMainWindow>
#include <QStringList>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

class QAction;
class QActionGroup;
class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QMimeData;
class QDockWidget;
class QProgressBar;
class QLabel;
class QMenu;
class QStackedWidget;
class QTabBar;

namespace th::app {

class AppContext;
class ViewportWidget;
class ContentTree;
class AssetBrowser;
class DialogueBrowser;
class Inspector;
class ConsolePanel;
class JobsPanel;
class MapPanel;
class OutlinerPanel;
class TimelinePanel;
class CutscenePanel;
struct CutsceneFrame;
class TextureDocument;
class WindowDocument;
class SoundDocument;
class VideoDocument;
class LocalizationDocument;
class TablesDocument;
class QuestDocument;
class ScriptDocument;
class XmlDocument;
class LabDocument;
class ToastStack;
class EditHistory;

/// One switch that selects entities of the open map or moves or turns them
/// through the code of the mouse or the keys: its name ("--select", "--box",
/// "--drag", "--nudge", "--rotate", "--move-axis") and its value, kept in the
/// order of the command line.
struct EntitySwitch
{
    QString name;
    QString value;
};

/// Editor style main window: the open document in the centre, dockable panels
/// around it (Content, Jobs, Assets, Inspector, Timeline, Console), menus, tool
/// bar and status bar. The centre holds the viewport, the texture document and
/// the documents of sound, video, text and scripts under a strip of tabs, one
/// per document opened, and shows the viewer of the tab in front; a model and
/// a map are both documents of the viewport, which keeps the application on
/// one OpenGL context (see ViewportWidget). The
/// text of the game has two documents of its own, opened from the View menu
/// rather than by picking an asset: the string tables and the quests are of
/// the installation, not of one record. The script document is of one Lua
/// chunk and opens from a key: the inspector of a map entity, or the --open
/// switch. The Format Lab document stands beside them all and reads the bytes
/// of any of it: a record, a whole pack or a map.
class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    /// `startPreset` is the layout preset the run applies once the window is
    /// shown (the --layout-preset switch): the window then restores the saved
    /// geometry alone and leaves the saved panel layout unread, see
    /// restoreLayout().
    explicit MainWindow(AppContext& context, std::optional<LayoutPreset> startPreset = std::nullopt,
                        QWidget* parent = nullptr);
    ~MainWindow() override;

    void openProject(const project::ProjectFile& project);

    /// The one viewport of the window; --audit perf reads its frames.
    [[nodiscard]] ViewportWidget* viewport() const { return m_viewport; }
    /// The tabs of the strip, and the one at a place of it brought to the front
    /// as a click on it brings it: --audit tabs walks them.
    [[nodiscard]] size_t tabCount() const { return m_tabs.tabs().size(); }
    void clickTab(size_t place);

    /// Switches viewer overlays on from a comma separated list, the way the
    /// --overlays switch spells them: "skeleton" (the pose that is playing),
    /// "rest" (the rest pose), "bounds", "bvh" (the leaves of the triangle
    /// hierarchy), "boxes" (the volumes of field 50), "grid", and
    /// "no-skeleton" / "no-grid" for the other way. An unknown name is
    /// reported and left out; the menu follows the list either way.
    void applyOverlays(const QString& names);

    /// Hands the texture document the view settings of the --texture switch;
    /// see TextureDocument::applyView().
    void applyTextureView(const QString& settings);

    /// Hands the sound document the transport settings of the --sound switch;
    /// see SoundDocument::applyPlayback().
    void applySound(const QString& settings);

    /// The same for the video document and the --video switch; see
    /// VideoDocument::applyPlayback().
    void applyVideo(const QString& settings);

    /// Brings one of the documents of the text of the game to the centre and
    /// starts its read: "localization" or "quests", as the --document switch
    /// spells them and as the View menu opens them. Text behind a colon
    /// ("quests:tower") goes into the search box of that document.
    /// "cutscene:<map>|<body>|<event>" picks a scene of the open map in the
    /// Cutscenes panel instead, the map part standing for the file --open
    /// named (empty, or its name, or the stem of its file) and the event part
    /// being optional; it is held back until that map is open. An unknown
    /// name is reported and nothing changes.
    void showDocument(const QString& name);

    /// Hands the Map panel the switches of the --map-show list; see
    /// MapPanel::applyShow(). Held back until a map is open, because the group
    /// list and the counters are built from the file.
    void applyMapShow(const QString& names);

    /// Picks the environment variant of the --map-env switch by name; see
    /// MapPanel::applyEnvironment(). Held back the same way.
    void applyMapEnvironment(const QString& name);
    /// --map-structure-state: the state the map of --open draws its pieces in.
    void applyMapStructureState(const QString& text);
    /// --map-save-slot and --map-ints: the meta ints the stage of the map of
    /// --open is laid with; a slot or a pair that does not read is logged.
    void applyMapInts(const std::string& slot, const std::string& ints);
    /// --gizmo position|model: View > Gizmo at the position on or off.
    void applyGizmoSwitch(const QString& text);
    /// The switches of the map view: what it shows, its lighting, state, stage
    /// and ints, the gizmo, the helper boxes and the entity selected.
    void applyMapViewSwitches(const Switches& switches);
    /// --helper-boxes show|hide: View > Helper Boxes on or off.
    void applyHelperBoxesSwitch(const QString& text);

    /// Selects one entity of the open map by the name scripts address it with,
    /// by the label the editor shows, or by its record id, the way the --map-
    /// select switch spells it. Held back until a map is open, and it stands
    /// in for the click in the viewport the GUI automation rules keep off the
    /// owner's desktop.
    void applyMapSelect(const QString& name);
    /// Hands the Outliner the steps of the --outliner switch once a map is
    /// open; see OutlinerPanel::applySwitch.
    void applyOutliner(const QString& settings);

    /// Sets the clock of the cutscene --document picks to the seconds of the
    /// --play switch and shows that frame, paused. Held back until the scene
    /// is picked.
    void applyCutscenePlay(const QString& seconds);

    /// Opens one script of the open map and says how to show it, as the
    /// --script switch spells it: the selector first (a record name of the map
    /// or its number), then "view=source|listing|stored", "find=<text>" for
    /// the search box, and "mention=<name>" to click that row of the Mentions
    /// list. Held back until a map is open, because the selector names a
    /// record of it.
    void applyScript(const QString& settings);

    /// Hands the XML document the view settings of the --xml switch, once the
    /// block that --open named finishes reading: "view=formatted|stored",
    /// "find=<text>" for the search box.
    void applyXml(const QString& settings);

    /// Brings the Format Lab to the centre on the bytes `ref` names: the
    /// record of a pack, or the whole file when the key carries no chunk.
    void openInLab(const AssetRef& ref);

    /// Applies the --lab switch: the key of the asset first, then the page,
    /// the node, the search and the cursor (see lab::parseLabSwitch). The key
    /// is read through the pack itself, so this needs no catalog and is
    /// applied as soon as the window is up. A run naming --lab and --open both
    /// ends on the document of --open, which arrives with the catalog.
    void applyLab(const QString& settings);

    /// Points the camera at a preset ("front"/"side"/"top", as the --view
    /// switch spells them) once the model this session is opening publishes
    /// modelOpened() — the presets need its box, which is not there yet when
    /// main() parses the arguments.
    void applyCameraView(const QString& name);

    /// Applies a window layout preset: restores the geometry of the default
    /// layout, then sets each panel's visibility and raised tab from
    /// presetDocks(). Reset layout is this same call with LayoutPreset::Default.
    void applyLayoutPreset(LayoutPreset preset);

    /// Applies the --console switch: a "show" field (mixed in with the rest,
    /// comma separated) raises the Console dock; everything else is parsed by
    /// parseConsoleFilter() and becomes the panel's filter. A parse error is
    /// logged and the filter is left as it was.
    void applyConsole(const QString& settings);

    /// Applies the --settings switch: a "show" field (mixed in with the rest,
    /// comma separated) opens the Settings dialog; everything else is parsed
    /// by parseSettingsSwitch() and applied for this session alone, without
    /// reaching the store - an automation run must not overwrite what the
    /// owner set. A parse error is logged and nothing changes.
    void applySettingsSwitch(const QString& settings);

    /// The --edit, --select, --box, --drag, --nudge, --rotate, --move-axis,
    /// --undo, --hover and --save-mod switches: once the asset `target` names
    /// is open (the map, or the record of a pack), each edit is applied to its
    /// file in turn ("<locator> <field> <value>", as thcli mod recipe takes
    /// them), then each switch of `moves` in its order: a selection of several
    /// entities ("<id>,<id>,...", AppContext::selectMapEntities) or of the ones
    /// a box takes ("x0,y0,x1,y1" in logical pixels of the viewport,
    /// ViewportWidget::selectByBox), or a move that makes its entity the
    /// current one (of the selection when it is in it, else alone) and goes
    /// through the code of the mouse or the keys for the whole selection: a
    /// drag ("<id> dx,dz",
    /// ViewportWidget::dragSelectedEntityBy), a nudge ("<id> dx,dy,dz",
    /// nudgeSelectedEntity), a turn by a ring of the gizmo ("<id> x|y|z
    /// degrees", turnSelectedEntityBy) or a move along an arrow ("<id> x|y|z
    /// units", moveSelectedEntityAlong); then Edit > Undo is pressed `undo`
    /// times, then `hover` ("<id> <handle>", the names of gizmoHandleName())
    /// puts the pointer over a handle of the gizmo of that entity and logs
    /// where every handle can be taken, then the dirty sessions are written
    /// into `saveFolder`; every step waits for the one before it to land. They
    /// stand in for the mouse, the inspector and the Save as dialog, which the
    /// GUI automation rules keep off the owner's desktop.
    void applyEditSwitches(const AssetRef& target, const QStringList& edits, int undo, const QString& saveFolder,
                           const QList<EntitySwitch>& moves, const QString& hover);
    /// The --edit switches without --open, each a string of a table
    /// ("text=<key> <language> <text>"): once the string tables are read,
    /// each goes to the session of the file of the table that answers its
    /// key, shown in the Localization document first; then Edit > Undo is
    /// pressed `undo` times and the dirty sessions are written into
    /// `saveFolder`, as above.
    void applyTextEditSwitches(const QStringList& edits, int undo, const QString& saveFolder);

    /// The switches of the run (see Switches), applied in their order once the
    /// window is shown and its project opened: the settings, `preset` (the
    /// layout preset the window was built with) and the rest of what is about
    /// the window, then the documents, then the asset of --open with its play,
    /// part, edits and export, then the strings an --edit sets without --open.
    void applySwitches(Switches switches, std::optional<LayoutPreset> preset);

signals:
    /// A tab of the viewport brought to the front drew the whole frame of its
    /// document; the time it took is in the log.
    void tabBackDrawn();

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    /// --audit kept plays its cases through the handlers of the window.
    friend class KeptAudit;

    /// The groups of applySwitches(), in its order; each takes the switches it
    /// spends out of `switches`.
    void applyWindowSwitches(const Switches& switches, std::optional<LayoutPreset> preset);
    void applyDocumentSwitches(Switches& switches);
    void applyOpenSwitches(Switches& switches);
    /// --export of the asset `ref` names.
    void applyExportSwitch(const AssetRef& ref, const std::string& value);
    /// --tab N: the Nth tab of the strip (from 1) comes to the front once the
    /// documents of the switches have opened and their edits have landed.
    void applyTabSwitch(const QString& value);
    /// The same, once nothing is on its way any more.
    void applyPendingTab();
    /// The --edit lines that set strings, and the report of the edit switches
    /// left without --open.
    void applyStringSwitches(Switches& switches);

    /// The connections the constructor makes, in the order it makes them
    /// (the order is kept: the slots of a signal run in the order connected).
    /// The status bar follows the project and the catalog.
    void connectProjectStatus();
    /// The line of the GPU in the log, the frame time and the draw counts.
    void connectViewportStatus();
    /// The model to the viewport and its line in the status bar.
    void connectModelDocument();
    /// The model or the map of the viewport follows the pictures the window
    /// shows for a pack it drew (PictureFollow).
    void connectPictureFollow();
    void followPictures(const QString& file);
    /// The map to the viewport: the switches of the Map panel are read from
    /// the file before the viewport has the map, so its first frame goes
    /// through the right filter; and the window takes the drops of templates.
    void connectMapDocument();
    /// The menu of an entity, the count of the selection, the map read again
    /// and the failure of a map.
    void connectMapEntities();
    /// The failure of a model, the texture document, the script and the XML
    /// document.
    void connectPictureAndSourceDocuments();
    /// The sound document, which lists a sound action as well.
    void connectSoundDocument();
    void connectVideoDocument();
    /// The status line and the failure of the window document.
    void connectWindowDocument();
    /// The parts of a model, a click in the viewport, the counts of a map.
    void connectViewportPicks();
    /// The switches and the environment of the Map panel.
    void connectMapPanel();
    /// Toasts: the outcome of a long operation and the failure to open
    /// something.
    void connectToasts();
    /// The steps of the edit sessions in the status bar, the toasts, the
    /// title and the Edit menu.
    void connectEditSteps();
    /// A save as a mod folder.
    void connectEditSaves();

    void buildDocuments();

    /// The tabs over the centre (main_window_tabs.cpp). A tab is an asset, the
    /// key of a document of one viewer, or one of the documents with one tab;
    /// what a tab keeps while another document has its viewer, its key and
    /// viewer, and what a viewer is reading are kept here, the list itself in
    /// m_tabs.
    struct TabTarget
    {
        TabDocument document;
        Viewer viewer = Viewer::Viewport;
        AssetRef ref;
    };
    /// The state of a document put aside: the state of its viewer, and the
    /// camera when the viewer is the viewport.
    struct ParkedState
    {
        DocumentState state;
        std::optional<render::Camera> camera;
    };
    struct TabRecord
    {
        Viewer viewer = Viewer::Viewport;
        AssetRef ref;
        std::optional<ParkedState> parked;
    };
    /// The strip and the widget the strip and the centre share.
    QWidget* buildTabStrip();
    /// The router of the opens of the context, the documents that leave their
    /// viewers, the failures that close a tab, the edits that mark one.
    void connectTabs();
    /// What an open asked for anywhere makes of the tabs (AppContext::OpenRouter):
    /// a tab for the asset, its viewer shown when it holds the document; true
    /// when the document is to be read.
    bool routeOpen(const AssetRef& ref, TabUse use);
    /// The tab an asset is shown in, the key and viewer of its document; none
    /// for an asset no viewer reads, or one the catalog cannot place yet.
    [[nodiscard]] std::optional<TabTarget> tabTarget(const AssetRef& asked) const;
    /// The part of tabTarget() an asset of the catalog or a loose media file
    /// answers; false for any other.
    bool assetTarget(const AssetRef& asked, TabTarget& target) const;
    /// The tab of Localization, Quests, System Tables or the Format Lab to the
    /// front, kept, and its page; `file` the file its edits go to.
    void showSingleTab(TabKind kind, std::string file);
    [[nodiscard]] QWidget* singlePage(TabKind kind) const;
    [[nodiscard]] QWidget* pageOf(Viewer viewer) const;
    void activateTab(std::uint64_t id);
    /// Ctrl+Tab (1) and Ctrl+Shift+Tab (-1).
    void stepTab(int step);
    /// The page of the tab in front: its viewer when it holds the document,
    /// else the document read again; the empty viewport with no tab left.
    void showFrontTab();
    [[nodiscard]] bool holdsDocument(const TabRecord& record) const;
    /// The titles of the tabs among `ids` whose script holds text typed and not
    /// applied: in the script document, or in the state a tab put aside.
    [[nodiscard]] QStringList draftTitles(const std::vector<std::uint64_t>& ids) const;
    /// Asks once before text typed into the scripts of `ids` is lost, since no
    /// session holds it (`what`: "the tab closes"); true when nothing is typed
    /// or the user lets it go.
    [[nodiscard]] bool draftsMayGo(const std::vector<std::uint64_t>& ids, const QString& what);
    /// Every tab of the strip.
    [[nodiscard]] std::vector<std::uint64_t> tabIds() const;
    /// The editor of the script opened: its tab is kept.
    void keepScriptTab();
    /// Shows the viewer of a tab whose document it still holds; false when it
    /// does not hold it.
    bool showHeldTab(std::uint64_t id);
    /// Hands the viewer the state the tab kept and notes that its document is
    /// on its way; false when it is already.
    bool beginRead(std::uint64_t id);
    /// A document landed in its viewer: the tab that was reading it, or the
    /// tab of that key, holds it now; its page shows when the tab is in front.
    void documentArrived(Viewer viewer, const AssetRef& ref);
    /// The document a viewer was reading failed: its tab closes.
    void documentFailed(Viewer viewer);
    /// The state of a document about to leave its viewer goes to its tab.
    void documentLeaving(Viewer viewer, const AssetRef& ref);
    /// The viewport says which document it reads while the tab in front waits
    /// for it, and its page is in front then; it draws the document it holds
    /// again otherwise.
    void syncReadingView();
    /// The whole frame of the document of the viewport: the tab brought to
    /// the front (switchClock) is logged with the time it took, split.
    void viewportFramed(double uploadMs, unsigned slices);
    [[nodiscard]] ParkedState captureState(Viewer viewer, const AssetRef& ref) const;
    [[nodiscard]] MapState captureMapState() const;
    /// The state goes to the wishes the viewer takes once the document has
    /// opened, the same ones the switches fill; dropWishes() empties them.
    void wishState(Viewer viewer, const ParkedState& parked);
    void dropWishes(Viewer viewer);
    /// The group switches, the lighting, the selection and the cutscene of a
    /// map tab, once its map is open again.
    void applyPendingMapState();
    /// Makes the asset of a tab in front the selected one, for the inspector;
    /// a record an edit added, which the catalog does not list, as the session
    /// of its pack holds it (m_heldEntry).
    void selectTabAsset(const AssetRef& ref);
    /// Notes the status line on the tab in front before another one takes its
    /// place, and puts it back when that tab comes back.
    void noteFrontStatus();
    void showTabStatus(const DocumentTab& tab);
    void closeTab(std::uint64_t id);
    /// Closes every tab but `kept`, or all of them.
    void closeTabsBut(std::optional<std::uint64_t> kept);
    /// The document of a tab leaves its viewer, or stops on its way there.
    void closeTabDocument(std::uint64_t id);
    /// Every viewer emptied, for a centre with no tab.
    void closeUntabbedDocuments();
    /// The status line names the files whose tabs closed with unsaved edits.
    void sayEditsStay(const std::vector<std::string>& files);
    /// Asks once, naming the file, then drops the session of that one file:
    /// the mark of its tabs goes and an open map of it is read as installed.
    void discardEditsAsked(const std::string& file);
    void syncTabStrip();
    void showTabMenu(const QPoint& at);
    /// The tab of the document of the viewport to the front: what a cutscene
    /// camera or the Outliner does when it stands the view somewhere.
    void frontViewportTab();
    /// The tab of that file (the key of its session) that was in front last,
    /// to the front, unless the tab in front is of that file already: what
    /// Undo and Redo of an edit of a file not in front do.
    void frontTabOfFile(const QString& file);
    /// The menus in the order of the menu bar, then the tool bar.
    void buildMenus();
    void buildFileMenu();
    /// File > Export... and File > Export text...
    void addExportActions(QMenu* file);
    void buildEditMenu();
    void buildProjectMenu();
    /// The View menu; returns its Frame scene action, which the tool bar
    /// carries too.
    QAction* buildViewMenu();
    /// Frame scene, Frame selected entity, Gizmo.
    QAction* addFrameActions(QMenu* view);
    /// The camera presets and the fly mode.
    void addCameraMenu(QMenu* view);
    /// Skeleton, bounds, hierarchy, mesh volumes, grid.
    void addOverlayActions(QMenu* view);
    /// Wireframe, fog, sky, vertex colours.
    void addRenderSwitches(QMenu* view);
    /// Lit, Unlit, Normals.
    void addShadingModes(QMenu* view);
    /// The MSAA and Background menus, written through the settings.
    void addMsaaAndBackground(QMenu* view);
    /// Format Lab and the text documents.
    void addResearchActions(QMenu* view);
    /// The text documents of the View menu: Localization, Quests, System Tables.
    void addTextDocuments(QMenu* view);
    void buildWindowMenu();
    void buildHelpMenu();
    void buildDocks();
    /// The panels and their docks, each dock toggle in the Window menu.
    void createDocks();
    /// The splits, the tab groups and the sizes of the docks.
    void arrangeDocks();
    /// The Outliner: its switches are the Map panel's, its menu the
    /// viewport's.
    void connectOutliner();
    /// The panels that ask for a document of the centre: the Format Lab, the
    /// System tables.
    void connectDocumentRequests();
    void buildStatusBar();
    void restoreLayout(std::optional<LayoutPreset> startPreset);
    void saveLayout();
    void resetLayout();
    void openProjectSettings();
    /// File > Settings...: opened with QDialog::open(), so the rest of the
    /// start-up switches and the automation's screenshots keep running.
    void openSettings();
    /// Puts AppContext::settings() on the viewport, the log and the menu items
    /// that show the same values; connected to AppContext::settingsChanged().
    void syncSettings();
    /// Applies and clears m_pendingCameraView, once there is a box to frame.
    void applyPendingCameraView();
    /// The same for m_pendingMapShow, once a map is open.
    void applyPendingMapShow();
    /// The same for m_pendingScriptState, once the script it names is open.
    void applyPendingScript();
    /// Opens the chunk in the script document with the cursor on that line
    /// of its text: a call site of the Quests document.
    void openScriptAtLine(const AssetRef& ref, int line);
    /// Opens the map (its file below the game root), selects that entity of
    /// it and frames it: the spawner of a condition the Quests document names.
    void showMapEntity(const QString& map, quint32 entity);
    /// The same for m_pendingXmlState, once the block it names is open.
    void applyPendingXml();
    /// The same for m_pendingCutscene, once a map is open.
    void applyPendingCutscene();
    /// Follows a pick of the Cutscenes panel: frames the cameras of the body,
    /// stands the viewport in the camera of a camera event and selects the
    /// entity an event names as its actor.
    void showCutsceneSelection();
    /// Stands the viewport where a frame of a playing cutscene says and lays
    /// its fade and subtitle; a stopped clock takes the overlay down.
    void showCutsceneFrame(const CutsceneFrame& frame);
    /// Selects the entity of the open map that name stands for.
    void selectMapEntityNamed(const QString& name);
    /// Writes the status line of the open map with the counts the filter left.
    void showMapStatus(const render::MapFilterCounts& counts);

    /// What to do with edits no mod folder holds before they are lost.
    enum class UnsavedChoice
    {
        Save,
        Discard,
        Cancel
    };
    /// Asks it, naming the files and what is about to happen (`what`, "the map
    /// closes").
    UnsavedChoice askAboutUnsavedEdits(const std::vector<std::string>& files, const QString& what);
    /// File > Save as mod folder...: a folder dialog, then the save on a
    /// worker; `then` runs once the save has written every file. False when
    /// the dialog was cancelled or the folder refused.
    bool saveEditsAsModFolder(std::function<void()> then = {});
    /// File > Close project, asking first while edits are unsaved.
    void closeProjectAsked();
    /// The Undo and Redo items follow the stack and the sessions.
    void syncEditActions();
    /// The title carries "*" while a session holds unsaved edits.
    void syncTitle();
    /// The next step of the --edit / --undo / --save-mod switches, once the
    /// edit before it has landed.
    void runPendingEdits();
    struct PendingEdits;
    /// The kinds of step runPendingEdits() takes: an --edit line, a --select
    /// or a --box, a move through the code of the mouse or the keys, an
    /// --undo.
    void runPendingEdit(PendingEdits& pending);
    void runPendingSelection(PendingEdits& pending);
    void runPendingMove(PendingEdits& pending);
    void runPendingUndo(PendingEdits& pending);
    /// --hover "<id> <handle>": selects and frames the entity, logs where the
    /// pointer takes each handle of its gizmo, and puts it over the one named.
    void hoverGizmoSwitch(const QString& value);
    /// Edit > Copy entity (Ctrl+D) and Copy here of the context menu: a copy
    /// of the selected entity at `place`, one unit along x from where it is
    /// shown when none is given.
    void copySelectedEntity(const std::optional<glm::vec3>& place);
    /// Edit > Delete entity (Del): asks first, naming what refers to the
    /// entity, when anything does or when it is a structure piece.
    void deleteSelectedEntity();
    /// Edit > Move entity to...: a position typed as x, y, z.
    void moveSelectedEntityTo();
    /// Edit > Add entity...: a template by name, a group and a position, then
    /// one add request of the session of the map.
    void addEntityFromTemplate();
    /// A template of the Assets panel dragged over the viewport of the open
    /// map: the window takes the drop, since the viewport (an OpenGL widget)
    /// cannot without turning into a native window, and puts the entity where
    /// the pointer meets the ground (dropDecision()). What a drag over the
    /// window finds: the template its data names, the map and the viewport.
    [[nodiscard]] DropScene templateDropScene(const QMimeData* mime) const;
    /// Logs at the debug level what a handler of a template drag got and what
    /// it made of it; a move only when its answer differs from the last one.
    void logTemplateDrag(const char* step, const QDropEvent& event, DropRefusal answer);
    /// The entity items follow the selection of the open map.
    void syncEntityActions();

    AppContext& m_context;
    QStackedWidget* m_centre = nullptr;
    QTabBar* m_tabBar = nullptr;
    DocumentTabs m_tabs;
    PictureFollow m_pictureFollow;
    std::map<std::uint64_t, TabRecord> m_tabRecords;
    /// The tab whose document each viewer is reading, until it lands or fails.
    std::map<Viewer, std::uint64_t> m_reading;
    /// The viewers whose wishes hold the state of that tab, until it lands.
    std::map<Viewer, std::uint64_t> m_restoring;
    /// The camera of a tab that comes back, for the document the viewport
    /// opens next.
    std::optional<render::Camera> m_pendingCamera;
    /// The rest of the state of a map tab that comes back.
    std::optional<MapState> m_pendingMapState;
    /// The record of the tab in front that the catalog does not list (a texture
    /// added by an edit), as the session holds it: the inspector shows it.
    std::optional<project::AssetEntry> m_heldEntry;
    /// The tab --tab names, from 1, waiting for the documents of the switches.
    int m_pendingTab = 0;
    /// --tab waits for the document of the last --open.
    bool m_tabAfterOpens = false;
    /// A tab of the viewport brought to the front, timed from the click to the
    /// whole frame of its document: the clock, the tab, and whether the
    /// document was read.
    struct SwitchClock
    {
        QElapsedTimer clock;
        std::optional<std::uint64_t> tab;
        bool read = false;
    };
    SwitchClock m_switch;
    ToastStack* m_toasts = nullptr;
    ViewportWidget* m_viewport = nullptr;
    TextureDocument* m_texture = nullptr;
    WindowDocument* m_window = nullptr;
    SoundDocument* m_sound = nullptr;
    VideoDocument* m_video = nullptr;
    LocalizationDocument* m_localization = nullptr;
    QuestDocument* m_quests = nullptr;
    ScriptDocument* m_script = nullptr;
    XmlDocument* m_xml = nullptr;
    LabDocument* m_lab = nullptr;
    TablesDocument* m_tables = nullptr;
    ContentTree* m_contentTree = nullptr;
    AssetBrowser* m_assetBrowser = nullptr;
    DialogueBrowser* m_dialogue = nullptr;
    Inspector* m_inspector = nullptr;
    ConsolePanel* m_console = nullptr;
    JobsPanel* m_jobs = nullptr;
    MapPanel* m_map = nullptr;
    TimelinePanel* m_timeline = nullptr;
    CutscenePanel* m_cutscenes = nullptr;
    OutlinerPanel* m_outliner = nullptr;
    QProgressBar* m_progress = nullptr;
    QLabel* m_status = nullptr;
    /// "3 entities selected" while a map has a selection.
    QLabel* m_selectionStatus = nullptr;
    QLabel* m_stats = nullptr;
    QLabel* m_frameTime = nullptr;
    // overlay switches of the View menu, kept so --overlays moves the same
    // checkmarks the user would
    QAction* m_skeletonOff = nullptr;
    QAction* m_skeletonRest = nullptr;
    QAction* m_skeletonCurrent = nullptr;
    QAction* m_bounds = nullptr;
    QAction* m_bvh = nullptr;
    /// View > Gizmo at the position (MapInteraction::setGizmoAtPosition).
    QAction* m_gizmoAtPosition = nullptr;
    /// View > Helper Boxes (AppContext::setHelperBoxes).
    QAction* m_helperBoxes = nullptr;
    QAction* m_boxes = nullptr;
    QAction* m_grid = nullptr;
    // the MSAA options of the View menu; the sample count rides along as the
    // action's data, so the settings pick the right checkmark by value
    QActionGroup* m_msaaGroup = nullptr;
    /// Camera view named by --view, waiting for the document it frames to open.
    QString m_pendingCameraView;
    /// --view named "selected": the entity --map-select names is framed once selected.
    bool m_frameSelectedPending = false;
    /// The answer to the last move of a template drag, for its log line.
    std::optional<DropRefusal> m_lastDragAnswer;
    /// Switches named by --map-show, waiting for a map to open.
    QString m_pendingMapShow;
    /// Environment variant named by --map-env, waiting the same way.
    QString m_pendingMapEnvironment;
    /// Entity named by --map-select, waiting the same way.
    QString m_pendingMapSelect;
    /// Steps of --outliner, waiting the same way.
    QString m_pendingOutliner;
    /// The record --script names, waiting for a map to open it on.
    QString m_pendingScriptSelector;
    /// How --script shows the script once it is open.
    std::optional<SourceState> m_pendingScriptState;
    /// How --xml shows the block --open names once it is open.
    std::optional<SourceState> m_pendingXmlState;
    /// Body and event of --document "cutscene:...", waiting for a map to open.
    QString m_pendingCutscene;
    /// Seconds of --play for that cutscene, waiting for it to be picked.
    QString m_pendingCutscenePlay;
    /// A cutscene frame is on the viewport: the frames of its cameras are down.
    bool m_cutsceneShown = false;
    /// Head of the status line of the open map, up to the entity counts.
    QString m_mapStatusHead;
    /// The project name of the title, without the mark of unsaved edits.
    QString m_projectName;
    EditHistory* m_history = nullptr;
    QAction* m_undo = nullptr;
    QAction* m_redo = nullptr;
    QAction* m_saveMod = nullptr;
    QAction* m_copyEntity = nullptr;
    QAction* m_deleteEntity = nullptr;
    QAction* m_moveEntity = nullptr;
    QAction* m_addEntity = nullptr;
    /// What runs once a save started by a dialog has written its files: the
    /// close or the quit that was waiting for it.
    std::function<void()> m_afterSave;
    /// The --edit / --undo / --save-mod switches, waiting for their asset.
    struct PendingEdits
    {
        AssetRef target;
        QStringList edits;
        int undo = 0;
        QString saveFolder;
        QList<EntitySwitch> moves;
        QString hover;
        bool started = false;
        int waiting = 0; // steps handed to the sessions and not landed yet
    };
    std::optional<PendingEdits> m_pendingEdits;
    QByteArray m_defaultState;
    // one dock widget per Dock, filled by buildDocks() in that enum's order;
    // applyLayoutPreset() reads presetDocks() against this array
    std::array<QDockWidget*, kDockCount> m_docks{};
};

} // namespace th::app
