#pragma once

#include <th/project/project.hpp>

#include <QMainWindow>

class QAction;
class QProgressBar;
class QLabel;

namespace th::app {

class AppContext;
class ViewportWidget;
class ContentTree;
class AssetBrowser;
class Inspector;
class ConsolePanel;
class JobsPanel;
class TimelinePanel;

/// Editor style main window: viewport in the centre, dockable panels around
/// it (Content, Jobs, Assets, Inspector, Timeline, Console), menus, tool bar and
/// status bar.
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

    AppContext& m_context;
    ViewportWidget* m_viewport = nullptr;
    ContentTree* m_contentTree = nullptr;
    AssetBrowser* m_assetBrowser = nullptr;
    Inspector* m_inspector = nullptr;
    ConsolePanel* m_console = nullptr;
    JobsPanel* m_jobs = nullptr;
    TimelinePanel* m_timeline = nullptr;
    QProgressBar* m_progress = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_stats = nullptr;
    // overlay switches of the View menu, kept so --overlays moves the same
    // checkmarks the user would
    QAction* m_skeletonOff = nullptr;
    QAction* m_skeletonRest = nullptr;
    QAction* m_skeletonCurrent = nullptr;
    QAction* m_bounds = nullptr;
    QAction* m_grid = nullptr;
    QByteArray m_defaultState;
};

} // namespace th::app
