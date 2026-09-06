#pragma once

#include <th/project/project.hpp>
#include <th/render/map_filter.hpp>

#include <QMainWindow>

class QAction;
class QProgressBar;
class QLabel;
class QStackedWidget;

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
class TimelinePanel;
class TextureDocument;
class SoundDocument;
class VideoDocument;

/// Editor style main window: the open document in the centre, dockable panels
/// around it (Content, Jobs, Assets, Inspector, Timeline, Console), menus, tool
/// bar and status bar. The centre holds the viewport, the texture document and
/// the sound document and the video document, and shows whichever kind was
/// opened last; a model and a
/// map are both documents of the viewport, which keeps the application on one
/// OpenGL context (see ViewportWidget).
class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(AppContext& context, QWidget* parent = nullptr);
    ~MainWindow() override;

    void openProject(const project::ProjectFile& project);

    /// Switches viewer overlays on from a comma separated list, the way the
    /// --overlays switch spells them: "skeleton" (the pose that is playing),
    /// "rest" (the rest pose), "bounds", "grid", and "no-skeleton" / "no-grid"
    /// for the other way. An unknown name is reported and left out; the menu
    /// follows the list either way.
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

    /// Hands the Map panel the switches of the --map-show list; see
    /// MapPanel::applyShow(). Held back until a map is open, because the group
    /// list and the counters are built from the file.
    void applyMapShow(const QString& names);

    /// Picks the environment variant of the --map-env switch by name; see
    /// MapPanel::applyEnvironment(). Held back the same way.
    void applyMapEnvironment(const QString& name);

    /// Points the camera at a preset ("front"/"side"/"top", as the --view
    /// switch spells them) once the model this session is opening publishes
    /// modelOpened() — the presets need its box, which is not there yet when
    /// main() parses the arguments.
    void applyCameraView(const QString& name);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void buildMenus();
    void buildDocks();
    void buildStatusBar();
    void restoreLayout();
    void saveLayout();
    void resetLayout();
    void openProjectSettings();
    /// Applies and clears m_pendingCameraView, once there is a box to frame.
    void applyPendingCameraView();
    /// The same for m_pendingMapShow, once a map is open.
    void applyPendingMapShow();
    /// Writes the status line of the open map with the counts the filter left.
    void showMapStatus(const render::MapFilterCounts& counts);

    AppContext& m_context;
    QStackedWidget* m_centre = nullptr;
    ViewportWidget* m_viewport = nullptr;
    TextureDocument* m_texture = nullptr;
    SoundDocument* m_sound = nullptr;
    VideoDocument* m_video = nullptr;
    ContentTree* m_contentTree = nullptr;
    AssetBrowser* m_assetBrowser = nullptr;
    DialogueBrowser* m_dialogue = nullptr;
    Inspector* m_inspector = nullptr;
    ConsolePanel* m_console = nullptr;
    JobsPanel* m_jobs = nullptr;
    MapPanel* m_map = nullptr;
    TimelinePanel* m_timeline = nullptr;
    QProgressBar* m_progress = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_stats = nullptr;
    QLabel* m_frameTime = nullptr;
    // overlay switches of the View menu, kept so --overlays moves the same
    // checkmarks the user would
    QAction* m_skeletonOff = nullptr;
    QAction* m_skeletonRest = nullptr;
    QAction* m_skeletonCurrent = nullptr;
    QAction* m_bounds = nullptr;
    QAction* m_grid = nullptr;
    /// Camera view named by --view, waiting for the document it frames to open.
    QString m_pendingCameraView;
    /// Switches named by --map-show, waiting for a map to open.
    QString m_pendingMapShow;
    /// Environment variant named by --map-env, waiting the same way.
    QString m_pendingMapEnvironment;
    /// Head of the status line of the open map, up to the entity counts.
    QString m_mapStatusHead;
    QByteArray m_defaultState;
};

} // namespace th::app
