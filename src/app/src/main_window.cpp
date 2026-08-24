#include "main_window.hpp"

#include "app_context.hpp"
#include "panels/asset_browser.hpp"
#include "panels/console_panel.hpp"
#include "panels/content_tree.hpp"
#include "panels/inspector.hpp"
#include "panels/jobs_panel.hpp"
#include "viewport_widget.hpp"

#include <th/core/log.hpp>
#include <th/core/version.hpp>

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDockWidget>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressBar>
#include <QSettings>
#include <QStatusBar>
#include <QToolBar>

namespace th::app {

MainWindow::MainWindow(AppContext& context, QWidget* parent) : QMainWindow(parent), m_context(context)
{
    setWindowTitle(QString::fromLatin1(kProductName));
    resize(1500, 900);
    setDockNestingEnabled(true);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);

    m_viewport = new ViewportWidget;
    setCentralWidget(m_viewport);

    buildMenus();
    buildDocks();
    buildStatusBar();

    connect(&m_context, &AppContext::projectOpened, this, [this](const QString& name) {
        setWindowTitle(QStringLiteral("%1 - %2").arg(name, QString::fromLatin1(kProductName)));
        m_progress->setVisible(true);
        m_progress->setValue(0);
        m_status->setText(QStringLiteral("Indexing the installation..."));
    });
    connect(&m_context, &AppContext::catalogProgress, this, [this](int percent, const QString& current) {
        m_progress->setValue(percent);
        m_status->setText(QStringLiteral("Indexing %1").arg(current));
    });
    connect(&m_context, &AppContext::catalogReady, this, [this]() {
        m_progress->setVisible(false);
        const auto* catalog = m_context.catalog();
        m_status->setText(QStringLiteral("%1 packs, %2 assets")
                              .arg(catalog ? catalog->packs().size() : 0)
                              .arg(catalog ? catalog->assets().size() : 0));
    });
    connect(&m_context, &AppContext::catalogCancelled, this, [this]() {
        // the user stopped the indexing: no dialog, and the next open restarts it
        m_progress->setVisible(false);
        m_status->setText(QStringLiteral("Indexing cancelled"));
    });
    connect(&m_context, &AppContext::catalogFailed, this, [this](const QString& message) {
        m_progress->setVisible(false);
        m_status->setText(message);
        QMessageBox::warning(this, QString::fromLatin1(kProductName), message);
    });
    connect(&m_context, &AppContext::statusMessage, this,
            [this](const QString& message, int timeout) { statusBar()->showMessage(message, timeout); });
    connect(m_viewport, &ViewportWidget::rendererReady, this, [this](const QString& gpu, const QString& version) {
        log::info("viewport", "{} ({})", gpu.toStdString(), version.toStdString());
    });
    connect(m_viewport, &ViewportWidget::statsChanged, this, [this](unsigned drawCalls, unsigned triangles) {
        m_stats->setText(QStringLiteral("%1 draw calls, %2 triangles").arg(drawCalls).arg(triangles));
    });

    m_defaultState = saveState();
    restoreLayout();
}

MainWindow::~MainWindow() = default;

void MainWindow::openProject(const project::ProjectFile& project)
{
    m_context.openProject(project);
}

void MainWindow::buildMenus()
{
    QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
    QAction* closeProject = file->addAction(QStringLiteral("&Close project"));
    connect(closeProject, &QAction::triggered, this, [this]() { m_context.closeProject(); });
    file->addSeparator();
    QAction* quit = file->addAction(QStringLiteral("E&xit"));
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &QWidget::close);

    QMenu* view = menuBar()->addMenu(QStringLiteral("&View"));
    QAction* frame = view->addAction(QStringLiteral("&Frame scene"));
    frame->setShortcut(QKeySequence(Qt::Key_F));
    connect(frame, &QAction::triggered, this, [this]() { m_viewport->frameScene(); });
    QAction* grid = view->addAction(QStringLiteral("Show &grid"));
    grid->setCheckable(true);
    grid->setChecked(true);
    connect(grid, &QAction::toggled, this, [this](bool on) {
        m_viewport->scene().showGrid = on;
        m_viewport->update();
    });

    QMenu* window = menuBar()->addMenu(QStringLiteral("&Window"));
    QAction* reset = window->addAction(QStringLiteral("&Reset layout"));
    connect(reset, &QAction::triggered, this, &MainWindow::resetLayout);
    window->addSeparator();
    // dock toggles are appended in buildDocks()
    window->setObjectName(QStringLiteral("menuWindow"));

    QMenu* help = menuBar()->addMenu(QStringLiteral("&Help"));
    QAction* about = help->addAction(QStringLiteral("&About"));
    connect(about, &QAction::triggered, this, [this]() {
        QMessageBox::about(this, QStringLiteral("About %1").arg(QString::fromLatin1(kProductName)),
                           QStringLiteral("<b>%1 %2</b><br>Asset studio for Overlord (2007).")
                               .arg(QString::fromLatin1(kProductName), QString::fromLatin1(kVersionString)));
    });

    QToolBar* toolbar = addToolBar(QStringLiteral("Main"));
    toolbar->setObjectName(QStringLiteral("mainToolBar"));
    toolbar->setMovable(false);
    toolbar->addAction(frame);
    toolbar->addAction(grid);
}

void MainWindow::buildDocks()
{
    auto makeDock = [this](const QString& title, const QString& name, QWidget* widget, Qt::DockWidgetArea area) {
        auto* dock = new QDockWidget(title, this);
        dock->setObjectName(name);
        dock->setWidget(widget);
        addDockWidget(area, dock);
        if (auto* menu = menuBar()->findChild<QMenu*>(QStringLiteral("menuWindow"))) {
            menu->addAction(dock->toggleViewAction());
        }
        return dock;
    };

    m_contentTree = new ContentTree(m_context);
    m_assetBrowser = new AssetBrowser(m_context);
    m_inspector = new Inspector(m_context);
    m_console = new ConsolePanel;
    m_jobs = new JobsPanel(m_context);

    QDockWidget* content =
        makeDock(QStringLiteral("Content"), QStringLiteral("dockContent"), m_contentTree, Qt::LeftDockWidgetArea);
    QDockWidget* assets =
        makeDock(QStringLiteral("Assets"), QStringLiteral("dockAssets"), m_assetBrowser, Qt::BottomDockWidgetArea);
    QDockWidget* console =
        makeDock(QStringLiteral("Console"), QStringLiteral("dockConsole"), m_console, Qt::BottomDockWidgetArea);
    QDockWidget* inspector =
        makeDock(QStringLiteral("Inspector"), QStringLiteral("dockInspector"), m_inspector, Qt::RightDockWidgetArea);
    QDockWidget* jobs = makeDock(QStringLiteral("Jobs"), QStringLiteral("dockJobs"), m_jobs, Qt::LeftDockWidgetArea);
    tabifyDockWidget(assets, console);
    assets->raise();
    splitDockWidget(content, jobs, Qt::Vertical);
    resizeDocks({content, inspector}, {280, 340}, Qt::Horizontal);
    resizeDocks({content, jobs}, {560, 200}, Qt::Vertical);
    resizeDocks({assets}, {260}, Qt::Vertical);

    connect(m_contentTree, &ContentTree::fileFilterChanged, m_assetBrowser, &AssetBrowser::setFilter);
}

void MainWindow::buildStatusBar()
{
    m_status = new QLabel(QStringLiteral("Ready"));
    m_stats = new QLabel;
    m_progress = new QProgressBar;
    m_progress->setRange(0, 100);
    m_progress->setMaximumWidth(220);
    m_progress->setVisible(false);
    statusBar()->addWidget(m_status, 1);
    statusBar()->addPermanentWidget(m_progress);
    statusBar()->addPermanentWidget(m_stats);
}

void MainWindow::restoreLayout()
{
    QSettings settings;
    restoreGeometry(settings.value(QStringLiteral("mainWindow/geometry")).toByteArray());
    restoreState(settings.value(QStringLiteral("mainWindow/state")).toByteArray());
}

void MainWindow::saveLayout()
{
    QSettings settings;
    settings.setValue(QStringLiteral("mainWindow/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("mainWindow/state"), saveState());
}

void MainWindow::resetLayout()
{
    restoreState(m_defaultState);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    saveLayout();
    m_context.closeProject();
    QMainWindow::closeEvent(event);
}

} // namespace th::app
