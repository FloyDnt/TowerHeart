#include "main_window.hpp"

#include "add_entity_dialog.hpp"
#include "app_context.hpp"
#include "catalog_status.hpp"
#include "edit_history.hpp"
#include "export_action.hpp"
#include "icons.hpp"
#include "lab_document.hpp"
#include "layout_state.hpp"
#include "localization_document.hpp"
#include "panels/asset_browser.hpp"
#include "panels/console_panel.hpp"
#include "panels/content_tree.hpp"
#include "panels/cutscene_panel.hpp"
#include "panels/dialogue_browser.hpp"
#include "panels/inspector.hpp"
#include "panels/jobs_panel.hpp"
#include "panels/map_panel.hpp"
#include "panels/outliner_panel.hpp"
#include "panels/timeline_panel.hpp"
#include "quest_document.hpp"
#include "script_document.hpp"
#include "settings_dialog.hpp"
#include "shortcut_table.hpp"
#include "shortcuts_dialog.hpp"
#include "sound_document.hpp"
#include "tables_document.hpp"
#include "template_drag.hpp"
#include "texture_document.hpp"
#include "toast_queue.hpp"
#include "toast_stack.hpp"
#include "video_document.hpp"
#include "viewport_widget.hpp"
#include "window_document.hpp"
#include "window_title.hpp"
#include "xml_document.hpp"

#include <th/audio/audio.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/core/version.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_preset.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/request.hpp>
#include <th/map/map.hpp>
#include <th/map/references.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_select.hpp>
#include <th/save/slot.hpp>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColorDialog>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <utility>

namespace th::app {
namespace {

/// The field of a folder with a button beside it that picks one.
QHBoxLayout* folderRow(QDialog& dialog, QLineEdit* field)
{
    auto* browse = new QPushButton(QStringLiteral("..."));
    browse->setToolTip(QStringLiteral("Pick a folder"));
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&dialog, field]() {
        const QString dir = QFileDialog::getExistingDirectory(&dialog, QStringLiteral("Output folder"), field->text());
        if (!dir.isEmpty()) {
            field->setText(dir);
        }
    });
    auto* row = new QHBoxLayout;
    row->addWidget(field, 1);
    row->addWidget(browse);
    return row;
}

/// OK saves what the dialog holds, Cancel closes it.
QDialogButtonBox* saveOrCancel(QDialog& dialog)
{
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Ok)->setToolTip(QStringLiteral("Save these settings"));
    box->button(QDialogButtonBox::Cancel)->setToolTip(QStringLiteral("Close without saving"));
    QObject::connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return box;
}

/// A spin box of megabytes for a setting of the project, from `minimum` to 8 GB.
QSpinBox* megabytesBox(u32 value, const QString& tip, int minimum)
{
    auto* box = new QSpinBox;
    box->setRange(minimum, 8192);
    box->setSuffix(QStringLiteral(" MB"));
    box->setValue(static_cast<int>(value));
    box->setToolTip(tip);
    return box;
}

/// The clear colour is a screen colour already (see spaceToGame/sRGB in
/// th_render), so the digits of "#rrggbb" map straight onto it.
glm::vec4 colorFromHex(const std::string& hex)
{
    const QColor color(QString::fromStdString(hex));
    return glm::vec4(static_cast<float>(color.redF()), static_cast<float>(color.greenF()),
                     static_cast<float>(color.blueF()), 1.0f);
}

/// A copy of the settings with `edit` applied, put in force and stored.
/// Everything the menus change goes through here, so a menu item and the
/// dialog write the same value to the same place.
template <typename Edit>
void editSettings(AppContext& context, Edit edit)
{
    AppSettings settings = context.settings();
    edit(settings);
    context.applySettings(settings, true);
}

/// The QKeySequence a row of shortcut_table.hpp spells, read the one place a
/// QAction actually binds it: the table itself stays free of Qt.
QKeySequence keysOf(Shortcut id)
{
    return QKeySequence::fromString(QString::fromLatin1(shortcutEntry(id).keys), QKeySequence::PortableText);
}

} // namespace

// the renderer carries the same default, and the settings put theirs on it at
// start-up, so the two spellings have to agree
static_assert(render::RenderSettings{}.msaaSamples == kMsaaSamplesDefault,
              "the default sample count of the settings is the renderer's own default");

MainWindow::MainWindow(AppContext& context, std::optional<LayoutPreset> startPreset, QWidget* parent)
    : QMainWindow(parent), m_context(context)
{
    setWindowTitle(QString::fromLatin1(kProductName));
    resize(1500, 900);
    setDockNestingEnabled(true);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);

    buildDocuments();
    setCentralWidget(buildTabStrip());
    // over whichever page m_centre shows, not one of its own - a toast has no
    // business replacing the document in the middle of the window
    m_toasts = new ToastStack(m_centre);
    m_history = new EditHistory(m_context, this);

    buildMenus();
    buildDocks();
    buildStatusBar();

    // the connections in the order they were always made: the first frame of a
    // map goes through the filter of the Map panel because connectMapDocument()
    // reads it before it hands the map to the viewport
    connectProjectStatus();
    connectViewportStatus();
    connectModelDocument();
    connectPictureFollow();
    connectMapDocument();
    connectMapEntities();
    connectPictureAndSourceDocuments();
    connectSoundDocument();
    connectVideoDocument();
    connectWindowDocument();
    connectViewportPicks();
    connectMapPanel();
    connectToasts();
    connectEditSteps();
    connectEditSaves();
    connectTabs();

    connect(&m_context, &AppContext::settingsChanged, this, &MainWindow::syncSettings);
    // the stored settings reach the viewport and the menus before the first paint
    syncSettings();

    // every dock and the tool bar exist by now: restoreState places only the
    // docks it finds by name, and the default layout kept here has to carry
    // every panel for Reset layout to put them all back
    m_defaultState = saveState();
    restoreLayout(startPreset);
}

void MainWindow::connectProjectStatus()
{
    connect(&m_context, &AppContext::projectOpened, this, [this](const QString& name) {
        m_projectName = name;
        syncTitle();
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
        m_status->setText(catalog ? QString::fromStdString(catalogStatusText(*catalog)) : QString());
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
    connect(&m_context, &AppContext::projectClosed, this, [this]() {
        // nothing of the project stays: the title is the bare name again
        m_projectName.clear();
        syncTitle();
        m_progress->setVisible(false);
        m_status->clear();
        m_stats->clear();
        m_frameTime->clear();
        statusBar()->clearMessage();
    });
}

void MainWindow::connectViewportStatus()
{
    connect(m_viewport, &ViewportWidget::rendererReady, this, [this](const QString& gpu, const QString& version) {
        log::info("viewport", "{} ({})", gpu.toStdString(), version.toStdString());
    });
    connect(m_viewport, &ViewportWidget::frameTimingChanged, this,
            [this](double averageMs, double maxMs, const QString& passes) {
                if (averageMs <= 0.0 || !m_context.project()) {
                    m_frameTime->clear();
                    return;
                }
                QString text =
                    QStringLiteral("frame %1 ms avg, %2 max").arg(averageMs, 0, 'f', 1).arg(maxMs, 0, 'f', 1);
                if (!passes.isEmpty()) {
                    text += QStringLiteral(" (%1)").arg(passes);
                }
                m_frameTime->setText(text);
            });
    connect(m_viewport, &ViewportWidget::statsChanged, this,
            [this](unsigned drawCalls, quint64 triangles, unsigned culled) {
                // the empty view of a closed project counts nothing of a project
                if (!m_context.project()) {
                    m_stats->clear();
                    return;
                }
                QString text = QStringLiteral("%1 draw calls, %2 triangles")
                                   .arg(drawCalls)
                                   .arg(QString::fromStdString(str::groupDigits(triangles)));
                if (culled > 0) {
                    text += QStringLiteral(", %1 culled").arg(culled);
                }
                m_stats->setText(text);
            });
}

void MainWindow::connectModelDocument()
{
    connect(&m_context, &AppContext::modelOpened, this, [this](const QString& name) {
        const std::shared_ptr<render::ModelScene>& model = m_context.modelScene();
        m_viewport->setModel(model);
        const auto counted = [](size_t count, const QString& noun) {
            return QStringLiteral("%1 %2%3").arg(count).arg(noun, count == 1 ? QString() : QStringLiteral("s"));
        };
        m_status->setText(QStringLiteral("%1 - %2 of %3, %4 triangles, %5")
                              .arg(name)
                              .arg(model->drawableParts())
                              .arg(counted(model->parts.size(), QStringLiteral("part")),
                                   QString::fromStdString(str::groupDigits(model->triangleCount())),
                                   counted(model->textureCount(), QStringLiteral("texture"))));
        documentArrived(Viewer::Viewport, *m_context.modelRef());
        applyPendingCameraView();
    });
    connect(&m_context, &AppContext::modelClosed, this, [this]() { m_viewport->setModel(nullptr); });
}

void MainWindow::connectPictureFollow()
{
    connect(&m_context, &AppContext::picturesChanged, this, &MainWindow::followPictures);
    connect(&m_context, &AppContext::modelReread, this, [this]() { m_viewport->replaceModel(m_context.modelScene()); });
    // a document read anew sees the pictures of now, unless they changed
    // while it was read
    const auto landed = [this](const std::optional<AssetRef>& ref) {
        if (!ref) {
            return;
        }
        m_pictureFollow.forget(ref->toString());
        for (const std::string& file : m_pictureFollow.takeChangedWhileReading()) {
            if (m_context.viewportReadsPack(file)) {
                log::info("app", "{}: read again, the pictures of {} changed while it was read", ref->name, file);
                // once the document has taken the part and the clip it opened with
                QTimer::singleShot(0, this, [this]() { m_context.readViewportAgain(); });
                return;
            }
        }
    };
    connect(&m_context, &AppContext::modelOpened, this, [this, landed]() { landed(m_context.modelRef()); });
    connect(&m_context, &AppContext::mapOpened, this, [this, landed]() { landed(m_context.mapRef()); });
}

void MainWindow::followPictures(const QString& file)
{
    if (m_context.viewportReading()) {
        m_pictureFollow.changedWhileReading(file.toStdString());
    }
    const std::optional<AssetRef> held = m_context.mapRef() ? m_context.mapRef() : m_context.modelRef();
    if (!held) {
        return;
    }
    const std::optional<std::uint64_t> front = m_tabs.front();
    const auto record = front ? m_tabRecords.find(*front) : m_tabRecords.end();
    const bool inFront =
        record != m_tabRecords.end() && record->second.viewer == Viewer::Viewport && record->second.ref == *held;
    const PictureFollow::Step step =
        m_pictureFollow.changed(held->toString(), m_context.viewportReadsPack(file.toStdString()), inFront);
    if (step == PictureFollow::Step::ReadNow) {
        log::info("app", "{}: read again, the pictures of {} changed (a pack of its record)", held->name,
                  file.toStdString());
        m_context.readViewportAgain();
    }
    // ReadWhenFront: read again when its tab comes back; a keeper compares
    // what it was built from, the pictures of that pack among them
}

void MainWindow::connectMapDocument()
{
    connect(&m_context, &AppContext::mapOpened, this, [this](const QString& name) {
        const std::shared_ptr<render::MapScene>& built = m_context.mapScene();
        const std::shared_ptr<const map::Map>& file = m_context.mapFile();
        const QString title = file && !file->displayName.empty() ? QString::fromStdString(file->displayName) : name;
        // the file either stores a water level or the basins are read out of
        // the terrain (a heuristic), and the line says which one it shows
        QString water = QStringLiteral("no water");
        if (file && file->terrain.hasWaterLevel) {
            water = QStringLiteral("water level %1").arg(built->waterLevel, 0, 'f', 2);
        } else if (!built->basins.empty()) {
            water = QStringLiteral("water: %1 %2 (inferred)")
                        .arg(built->basins.size())
                        .arg(built->basins.size() == 1 ? QStringLiteral("basin") : QStringLiteral("basins"));
        }
        // the head of the line belongs to the file; the counts after it follow
        // the filter and are written again whenever a switch moves
        m_mapStatusHead = QStringLiteral("%1 - %2 x %3 cells, height %4 to %5, %6, %7 terrain triangles")
                              .arg(title)
                              .arg(built->width)
                              .arg(built->height)
                              .arg(built->minHeight, 0, 'f', 2)
                              .arg(built->maxHeight, 0, 'f', 2)
                              .arg(water)
                              .arg(QString::fromStdString(str::groupDigits(built->triangleCount())));
        // the switches are rebuilt from the file before the viewport is told
        // about it, so the first frame already goes through the right filter
        m_map->refresh();
        m_context.setMapFilter(m_map->filter());
        m_outliner->setFilter(m_map->filter());
        m_viewport->setMap(built);
        m_viewport->setMapFilter(m_map->filter());
        documentArrived(Viewer::Viewport, *m_context.mapRef());
        // what a tab that comes back left, then what the switches ask
        applyPendingMapState();
        applyPendingCameraView();
        applyPendingMapShow();
        syncEntityActions();
    });
    connect(&m_context, &AppContext::mapClosed, this, [this]() {
        m_viewport->setMap(nullptr);
        m_mapStatusHead.clear();
    });
    connect(&m_context, &AppContext::mapPatched, m_viewport, &ViewportWidget::refreshMapScene);
    setAcceptDrops(true); // a template of the Assets panel dropped on the viewport
}

void MainWindow::connectMapEntities()
{
    connect(m_viewport, &ViewportWidget::entityMenuAsked, this, [this](const QPoint& global) {
        const map::Entity* entity = m_context.mapEntity();
        if (entity == nullptr) {
            return;
        }
        QMenu menu(this);
        QAction* copyHere = menu.addAction(QStringLiteral("Copy here"));
        copyHere->setToolTip(QStringLiteral("A copy of the entity where the pointer met the ground"));
        const std::optional<glm::vec3> place = m_viewport->menuPlace();
        copyHere->setEnabled(entity->hasTransform && place.has_value());
        connect(copyHere, &QAction::triggered, this, [this, place]() { copySelectedEntity(place); });
        QAction* remove = menu.addAction(QStringLiteral("Delete..."));
        remove->setToolTip(QStringLiteral("Take the entity out of the map"));
        connect(remove, &QAction::triggered, this, &MainWindow::deleteSelectedEntity);
        QAction* move = menu.addAction(QStringLiteral("Move to..."));
        move->setToolTip(QStringLiteral("Type the position the entity is moved to"));
        move->setEnabled(entity->hasTransform);
        connect(move, &QAction::triggered, this, &MainWindow::moveSelectedEntityTo);
        menu.exec(global);
    });
    connect(&m_context, &AppContext::mapEntitySelected, this, [this](unsigned) {
        syncEntityActions();
        const size_t count = m_context.mapSelection().size();
        if (m_selectionStatus == nullptr) {
            return;
        }
        m_selectionStatus->setText(count == 0   ? QString()
                                   : count == 1 ? QStringLiteral("1 entity selected")
                                                : QStringLiteral("%1 entities selected").arg(count));
    });
    connect(&m_context, &AppContext::mapClosed, this, &MainWindow::syncEntityActions);
    connect(&m_context, &AppContext::mapReloaded, this, [this]() {
        // the edited map read again: the camera, the switches and the
        // environment variant the window shows stay as they were
        m_viewport->replaceMap(m_context.mapScene());
        if (const int environment = m_map->environmentIndex(); environment > 0) {
            m_viewport->setMapEnvironment(static_cast<size_t>(environment));
        }
    });
    connect(&m_context, &AppContext::mapFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("map", "{}", message.toStdString());
    });
}

void MainWindow::connectPictureAndSourceDocuments()
{
    connect(&m_context, &AppContext::modelFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("model", "{}", message.toStdString());
    });
    connect(&m_context, &AppContext::textureOpened, this, [this](const QString& name) {
        documentArrived(Viewer::Texture, *m_context.textureRef());
        const std::shared_ptr<const AppContext::OpenTexture>& picture = m_context.texture();
        if (!picture) {
            return;
        }
        const image::Image& image = picture->image;
        m_status->setText(QStringLiteral("%1 - %2 x %3, %4, %5 mips, %6 face%7")
                              .arg(name)
                              .arg(image.width)
                              .arg(image.height)
                              .arg(QString::fromLatin1(image::sourceFormatName(image.source)))
                              .arg(image.mipCount())
                              .arg(image.faces())
                              .arg(image.faces() == 1 ? QString() : QStringLiteral("s")));
    });
    connect(&m_context, &AppContext::scriptOpened, this, [this](const QString& name) {
        documentArrived(Viewer::Script, m_context.script()->ref);
        m_status->setText(QStringLiteral("Script %1").arg(name));
        applyPendingScript();
    });
    connect(&m_context, &AppContext::scriptFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("script", "{}", message.toStdString());
    });
    connect(&m_context, &AppContext::xmlOpened, this, [this](const QString& name) {
        documentArrived(Viewer::Xml, m_context.xml()->ref);
        m_status->setText(QStringLiteral("XML %1").arg(name));
        applyPendingXml();
    });
    connect(&m_context, &AppContext::xmlFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("xml", "{}", message.toStdString());
    });
    connect(&m_context, &AppContext::textureFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("texture", "{}", message.toStdString());
    });
}

void MainWindow::connectWindowDocument()
{
    connect(&m_context, &AppContext::windowOpened, this, [this](const QString& name) {
        documentArrived(Viewer::Window, *m_context.windowRef());
        const std::shared_ptr<const OpenWindow>& window = m_context.window();
        if (!window) {
            return;
        }
        m_status->setText(QStringLiteral("Window %1 of %2 - %3 controls in %4 levels, %5 pictures")
                              .arg(name, QString::fromStdString(window->packName))
                              .arg(window->layout.controlCount())
                              .arg(window->layout.depth())
                              .arg(window->images.size()));
    });
    connect(&m_context, &AppContext::windowFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("window", "{}", message.toStdString());
        m_toasts->push(ToastKind::Error, QStringLiteral("Window"), message);
    });
}

void MainWindow::connectSoundDocument()
{
    connect(&m_context, &AppContext::soundOpened, this, [this](const QString& name) {
        documentArrived(Viewer::Sound, *m_context.soundRef());
        const std::shared_ptr<const AppContext::OpenSound>& open = m_context.sound();
        if (!open) {
            return;
        }
        const audio::AudioClip& clip = open->clip;
        QString line = QStringLiteral("%1 - %2, %3 Hz, %4, %5 frames, %6 s")
                           .arg(name)
                           .arg(QString::fromLatin1(audio::codecName(clip.codec)))
                           .arg(clip.sampleRate)
                           .arg(clip.channels == 1 ? QStringLiteral("mono") : QStringLiteral("stereo"))
                           .arg(QString::fromStdString(str::groupDigits(clip.frameCount())))
                           .arg(clip.durationSeconds(), 0, 'f', 2);
        if (clip.loop) {
            line += QStringLiteral(", loop %1 .. %2").arg(clip.loop->start).arg(clip.loop->end);
        }
        m_status->setText(line);
    });
    connect(&m_context, &AppContext::soundFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("sound", "{}", message.toStdString());
    });
    // a sound action is listed by the sound document, above the player
    connect(&m_context, &AppContext::actionOpened, this, [this](const QString& name) {
        documentArrived(Viewer::Sound, *m_context.actionRef());
        const std::shared_ptr<const AppContext::OpenAction>& open = m_context.action();
        m_status->setText(QStringLiteral("Sound action %1 - %2 events").arg(name).arg(open ? open->rows.size() : 0));
    });
    connect(&m_context, &AppContext::actionFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("action", "{}", message.toStdString());
    });
    connect(m_sound, &SoundDocument::message, this,
            [this](const QString& text) { statusBar()->showMessage(text, 8000); });
}

void MainWindow::connectVideoDocument()
{
    connect(&m_context, &AppContext::videoOpened, this, [this](const QString& name) {
        documentArrived(Viewer::Video, *m_context.videoRef());
        const std::shared_ptr<const AppContext::OpenVideo>& open = m_context.video();
        if (!open) {
            return;
        }
        const video::VideoInfo& info = open->info;
        QString line = QStringLiteral("%1 - %2 x %3, %4 fps, %5 frames, %6 s")
                           .arg(name)
                           .arg(info.width)
                           .arg(info.height)
                           .arg(info.fps, 0, 'f', 5)
                           .arg(QString::fromStdString(str::groupDigits(info.frameCount)))
                           .arg(info.durationSeconds, 0, 'f', 3);
        line += info.audioTracks == 0
                    ? QStringLiteral(", no sound")
                    : QStringLiteral(", %1 %2 Hz %3")
                          .arg(QString::fromStdString(info.audioCodec))
                          .arg(info.audioSampleRate)
                          .arg(info.audioChannels == 1 ? QStringLiteral("mono") : QStringLiteral("stereo"));
        m_status->setText(line);
    });
    connect(&m_context, &AppContext::videoFailed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("video", "{}", message.toStdString());
    });
    connect(m_video, &VideoDocument::message, this,
            [this](const QString& text) { statusBar()->showMessage(text, 8000); });
}

void MainWindow::connectViewportPicks()
{
    connect(&m_context, &AppContext::modelPartVisibilityChanged, this,
            [this](int, bool) { m_viewport->syncParts(m_context.selectedPart()); });
    connect(&m_context, &AppContext::modelPartSelected, this, [this](int index) { m_viewport->syncParts(index); });
    connect(m_viewport, &ViewportWidget::picked, this, [this](unsigned id, Qt::KeyboardModifiers modifiers) {
        // the ids of a map name entities, the ids of a model name its parts;
        // Ctrl adds an entity to the selection of a map or takes it out, Shift
        // adds it, a click on the ground with either leaves the selection be
        if (m_context.mapScene()) {
            if (modifiers.testFlag(Qt::ControlModifier)) {
                m_context.toggleMapSelection(id);
            } else if (modifiers.testFlag(Qt::ShiftModifier)) {
                m_context.extendMapSelection(id);
            } else {
                m_context.selectMapEntity(id);
            }
            return;
        }
        m_context.selectPart(id == 0 ? -1 : static_cast<int>(id) - 1);
    });
    connect(m_viewport, &ViewportWidget::mapCountsChanged, this, [this](const render::MapFilterCounts& counts) {
        m_map->setCounts(counts);
        showMapStatus(counts);
    });
}

void MainWindow::connectMapPanel()
{
    connect(m_map, &MapPanel::filterChanged, this, [this](const render::MapFilter& filter) {
        // the selection first: an entity the switch hides leaves it before
        // the viewport and the Outliner draw the switch
        m_context.setMapFilter(filter);
        m_viewport->setMapFilter(filter);
        m_outliner->setFilter(filter);
    });
    connect(m_map, &MapPanel::environmentSelected, this,
            [this](int index) { m_viewport->setMapEnvironment(static_cast<size_t>(index)); });
}

void MainWindow::connectToasts()
{
    // toasts: only the outcome of a long operation and the failure to open
    // something, never the running commentary statusMessage() already carries
    connect(&m_context, &AppContext::exportFinished, this, [this]() {
        const std::shared_ptr<const exporter::ExportReport>& report = m_context.exportReport();
        if (!report) {
            return;
        }
        const exporter::ExportTotals& totals = report->totals;
        const QString text = QStringLiteral("%1 of %2 assets, %3 failed, %4 skipped")
                                 .arg(static_cast<qulonglong>(totals.ok))
                                 .arg(static_cast<qulonglong>(totals.assets))
                                 .arg(static_cast<qulonglong>(totals.failed))
                                 .arg(static_cast<qulonglong>(totals.skipped));
        // the paths of this export ride along on the toast itself, so its
        // buttons still open the right folder and report once a later export
        // has replaced exportReport() with its own
        m_toasts->push(ToastKind::Info, QStringLiteral("Export finished"), text,
                       {QStringLiteral("Open folder"), QStringLiteral("Report")},
                       {QString::fromStdWString(report->outputDir.wstring()),
                        QString::fromStdWString(report->reportFile().wstring())});
    });
    connect(&m_context, &AppContext::exportFailed, this, [this](const QString& message) {
        m_toasts->push(ToastKind::Error, QStringLiteral("Export failed"), message);
    });
    connect(&m_context, &AppContext::openFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Open"), message); });
    connect(&m_context, &AppContext::catalogFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Catalog"), message); });
    connect(&m_context, &AppContext::modelFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Model"), message); });
    connect(&m_context, &AppContext::textureFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Texture"), message); });
    connect(&m_context, &AppContext::soundFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Sound"), message); });
    connect(&m_context, &AppContext::actionFailed, this, [this](const QString& message) {
        m_toasts->push(ToastKind::Error, QStringLiteral("Sound action"), message);
    });
    connect(&m_context, &AppContext::videoFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Video"), message); });
    connect(&m_context, &AppContext::mapFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Map"), message); });
    connect(&m_context, &AppContext::textFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Text"), message); });
    connect(&m_context, &AppContext::scriptFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("Script"), message); });
    connect(&m_context, &AppContext::xmlFailed, this,
            [this](const QString& message) { m_toasts->push(ToastKind::Error, QStringLiteral("XML"), message); });
    connect(m_toasts, &ToastStack::actionTriggered, this, [](quint64, const QString&, const QString& target) {
        if (!target.isEmpty()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(target));
        }
    });
}

void MainWindow::connectEditSteps()
{
    // the edits: the outcome of every step in the status bar, a refusal and
    // the derived fields an edit left as stored in a toast as well (the
    // Console has them from the log)
    connect(&m_context, &AppContext::editApplied, this, [this](const QString& file, const QString& label) {
        statusBar()->showMessage(QStringLiteral("Edited %1 in %2").arg(label, file), 8000);
        const EditSessions::Session session = m_context.edits().find(file.toStdString());
        if (session && !session->edits().empty() && !session->edits().back().result.warnings.empty()) {
            QStringList warnings;
            for (const std::string& warning : session->edits().back().result.warnings) {
                warnings << QString::fromStdString(warning);
            }
            m_toasts->push(ToastKind::Info, QStringLiteral("Edited %1").arg(label), warnings.join(QLatin1Char('\n')));
        }
        // queued: the scene of the map follows the step after this signal,
        // and a drag of the switches reads where the entity stands
        QTimer::singleShot(0, this, &MainWindow::runPendingEdits);
    });
    // a step of a file whose tab is not in front brings that tab to the front
    // once it has landed, and the status line says what moved and where
    connect(&m_context, &AppContext::editUndone, this, [this](const QString& file, const QString& label) {
        frontTabOfFile(file);
        statusBar()->showMessage(QStringLiteral("Undone: %1 in %2").arg(label, file), 8000);
        QTimer::singleShot(0, this, &MainWindow::runPendingEdits);
    });
    connect(&m_context, &AppContext::editRedone, this, [this](const QString& file, const QString& label) {
        frontTabOfFile(file);
        statusBar()->showMessage(QStringLiteral("Redone: %1 in %2").arg(label, file), 8000);
    });
    connect(&m_context, &AppContext::editFailed, this, [this](const QString& file, const QString& message) {
        m_status->setText(QStringLiteral("%1: %2").arg(file, message));
        m_toasts->push(ToastKind::Error, QStringLiteral("Edit refused"), QStringLiteral("%1: %2").arg(file, message));
        if (m_pendingEdits) {
            log::error("app", "the --edit switches stop at a refused edit");
            m_pendingEdits.reset();
        }
    });
    connect(&m_context, &AppContext::editsChanged, this, [this](const QString&) {
        syncTitle();
        syncEditActions();
    });
    connect(m_history, &EditHistory::changed, this, &MainWindow::syncEditActions);
}

void MainWindow::connectEditSaves()
{
    connect(&m_context, &AppContext::editsSaved, this, [this](const QStringList& files, const QString& folder) {
        const QString text = QStringLiteral("%1 into %2").arg(files.join(QStringLiteral(", ")), folder);
        m_status->setText(QStringLiteral("Saved as a mod folder: %1").arg(text));
        m_toasts->push(
            ToastKind::Info, QStringLiteral("Saved as a mod folder"),
            QStringLiteral("%1 with %2")
                .arg(text, files.size() == 1 ? QStringLiteral("its recipe") : QStringLiteral("their recipes")),
            {QStringLiteral("Open folder")}, {folder});
        if (std::function<void()> then = std::exchange(m_afterSave, {})) {
            then();
        }
    });
    connect(&m_context, &AppContext::editsSaveFailed, this, [this](const QString& message) {
        m_afterSave = {};
        m_status->setText(message);
        m_toasts->push(ToastKind::Error, QStringLiteral("Save as mod folder"), message);
    });
}

MainWindow::~MainWindow() = default;

void MainWindow::openProject(const project::ProjectFile& project)
{
    m_context.openProject(project);
}

void MainWindow::applyOverlays(const QString& names)
{
    for (const QString& raw : names.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString name = raw.trimmed().toLower();
        if (name == QLatin1String("skeleton")) {
            m_skeletonCurrent->setChecked(true);
        } else if (name == QLatin1String("rest")) {
            m_skeletonRest->setChecked(true);
        } else if (name == QLatin1String("no-skeleton")) {
            m_skeletonOff->setChecked(true);
        } else if (name == QLatin1String("bounds")) {
            m_bounds->setChecked(true);
        } else if (name == QLatin1String("bvh")) {
            m_bvh->setChecked(true);
        } else if (name == QLatin1String("boxes")) {
            m_boxes->setChecked(true);
        } else if (name == QLatin1String("grid") || name == QLatin1String("no-grid")) {
            // a switch of this run, not a wish to store: the menu follows it
            // through settingsChanged, the store stays as the owner left it
            AppSettings settings = m_context.settings();
            settings.gridVisible = name == QLatin1String("grid");
            m_context.applySettings(settings, false);
        } else {
            log::warning("app", "unknown overlay: {}", name.toStdString());
        }
    }
}

void MainWindow::applyTextureView(const QString& settings)
{
    m_texture->applyView(settings);
}

void MainWindow::applySound(const QString& settings)
{
    m_sound->applyPlayback(settings);
}

void MainWindow::applyVideo(const QString& settings)
{
    m_video->applyPlayback(settings);
}

void MainWindow::buildDocuments()
{
    // one document at a time in the centre, picked by the kind that was
    // opened; tabs are a shell question, not a viewer one
    m_centre = new QStackedWidget;
    m_viewport = new ViewportWidget(m_context);
    m_texture = new TextureDocument(m_context);
    m_sound = new SoundDocument(m_context);
    m_video = new VideoDocument(m_context);
    m_localization = new LocalizationDocument(m_context);
    m_quests = new QuestDocument(m_context);
    m_script = new ScriptDocument(m_context);
    connect(m_script, &ScriptDocument::editingStarted, this, &MainWindow::keepScriptTab);
    m_xml = new XmlDocument(m_context);
    m_lab = new LabDocument(m_context);
    m_tables = new TablesDocument(m_context);
    m_window = new WindowDocument(m_context);
    for (QWidget* page : std::initializer_list<QWidget*>{m_viewport, m_texture, m_sound, m_video, m_window,
                                                         m_localization, m_quests, m_script, m_xml, m_lab, m_tables}) {
        m_centre->addWidget(page);
    }
    connect(m_lab, &LabDocument::statusChanged, this, [this](const QString& text) { m_status->setText(text); });
    connect(m_lab, &LabDocument::failed, this, [this](const QString& message) {
        m_status->setText(message);
        log::error("lab", "{}", message.toStdString());
        m_toasts->push(ToastKind::Error, QStringLiteral("Format Lab"), message);
    });
    connect(m_lab, &LabDocument::tablesRequested, this, [this]() { showDocument(QStringLiteral("tables")); });
    connect(m_tables, &TablesDocument::statusChanged, this, [this](const QString& text) { m_status->setText(text); });
    connect(m_quests, &QuestDocument::scriptRequested, this, &MainWindow::openScriptAtLine);
    connect(m_quests, &QuestDocument::entityRequested, this, &MainWindow::showMapEntity);
    // the steps of --quest that are items of the menus
    m_quests->setHistoryChecks([this]() { return m_history->canUndo(); }, [this]() { return m_history->canRedo(); });
    connect(m_quests, &QuestDocument::undoRequested, this, [this]() { m_history->undo(); });
    connect(m_quests, &QuestDocument::redoRequested, this, [this]() { m_history->redo(); });
    connect(m_quests, &QuestDocument::saveRequested, this,
            [this](const QString& folder) { m_context.saveEditsAsMod(file::fromUtf8(folder.toStdString())); });
    // the steps of --window that are items of the menus
    m_window->setHistoryChecks([this]() { return m_history->canUndo(); }, [this]() { return m_history->canRedo(); });
    connect(m_window, &WindowDocument::undoRequested, this, [this]() { m_history->undo(); });
    connect(m_window, &WindowDocument::redoRequested, this, [this]() { m_history->redo(); });
    connect(m_window, &WindowDocument::saveRequested, this,
            [this](const QString& folder) { m_context.saveEditsAsMod(file::fromUtf8(folder.toStdString())); });
}

void MainWindow::connectDocumentRequests()
{
    connect(m_contentTree, &ContentTree::openInLabRequested, this, &MainWindow::openInLab);
    connect(m_contentTree, &ContentTree::tablesRequested, this, [this]() { showDocument(QStringLiteral("tables")); });
    connect(m_assetBrowser, &AssetBrowser::openInLabRequested, this, &MainWindow::openInLab);
}

void MainWindow::addTextDocuments(QMenu* view)
{
    view->addSection(QStringLiteral("Text"));
    QAction* localization = view->addAction(QStringLiteral("Locali&zation"));
    localization->setToolTip(QStringLiteral("Every string table of the installation, one column per language"));
    connect(localization, &QAction::triggered, this, [this]() { showDocument(QStringLiteral("localization")); });
    QAction* quests = view->addAction(QStringLiteral("&Quests"));
    quests->setToolTip(QStringLiteral("The quests of the campaign with the strings their keys name"));
    connect(quests, &QAction::triggered, this, [this]() { showDocument(QStringLiteral("quests")); });
    QAction* tables = view->addAction(QStringLiteral("System &Tables"));
    tables->setToolTip(QStringLiteral("The data tables of System.psp, items 60 to 91, edited cell by cell"));
    connect(tables, &QAction::triggered, this, [this]() { showDocument(QStringLiteral("tables")); });
}

void MainWindow::showDocument(const QString& name)
{
    // "localization:gold" opens the document and searches for "gold"
    const qsizetype colon = name.indexOf(QLatin1Char(':'));
    const QString wanted = (colon < 0 ? name : name.left(colon)).trimmed().toLower();
    const QString search = colon < 0 ? QString() : name.mid(colon + 1);
    if (wanted == QLatin1String("cutscene")) {
        // the map part names the file --open is opening anyway, so it is
        // checked rather than acted on; the pick waits for that map
        m_pendingCutscene = search;
        applyPendingCutscene();
    } else if (wanted == QLatin1String("localization") || wanted == QLatin1String("text")) {
        showSingleTab(TabKind::Localization, {});
        m_localization->open();
        m_localization->setSearch(search);
    } else if (wanted == QLatin1String("quests")) {
        // its edits go to the session of the quest file
        showSingleTab(TabKind::Quests, m_context.editKey(std::filesystem::path(AppContext::kQuestFile)));
        m_quests->open();
        m_quests->setSearch(search);
    } else if (wanted == QLatin1String("tables")) {
        // "tables:60" or "tables:buyables" picks a table; its edits go to the
        // session of System.psp
        showSingleTab(TabKind::Tables, m_context.editKey(std::filesystem::path("Resources/System.psp")));
        m_tables->open();
        if (!search.isEmpty()) {
            m_tables->showTable(search);
        }
    } else {
        log::warning("app", "unknown document: {}", name.toStdString());
    }
}

void MainWindow::applyCameraView(const QString& name)
{
    m_pendingCameraView = name;
}

void MainWindow::applyMapShow(const QString& names)
{
    m_pendingMapShow = names;
}

void MainWindow::applyMapSelect(const QString& name)
{
    m_pendingMapSelect = name;
}

void MainWindow::applyOutliner(const QString& settings)
{
    m_pendingOutliner = settings;
}

void MainWindow::applyScript(const QString& settings)
{
    // the selector stands first; the view is applied when the chunk arrives
    const QString selector = settings.section(QLatin1Char(','), 0, 0).trimmed();
    m_pendingScriptSelector = selector.contains(QLatin1Char('=')) ? QString() : selector;
    const ReadState<SourceState> read = readScriptSwitch(settings.toStdString());
    for (const std::string& problem : read.problems) {
        log::warning("app", "{}", problem);
    }
    m_pendingScriptState = read.state;
}

void MainWindow::applyMapEnvironment(const QString& name)
{
    m_pendingMapEnvironment = name;
}

void MainWindow::applyMapStructureState(const QString& text)
{
    bool ok = false;
    const int state = text.trimmed().toInt(&ok);
    if (!ok || state < 0 || state >= static_cast<int>(map::kTemplateStateCount)) {
        log::error("app", "--map-structure-state takes a state from 0 to 7, not \"{}\"", text.toStdString());
        return;
    }
    m_context.setMapStateWhenOpened(state);
}

void MainWindow::applyGizmoSwitch(const QString& text)
{
    const QString value = text.trimmed().toLower();
    if (value != QStringLiteral("position") && value != QStringLiteral("model")) {
        log::error("app", "--gizmo takes position or model, not \"{}\"", text.toStdString());
        return;
    }
    m_gizmoAtPosition->setChecked(value == QStringLiteral("position"));
}

void MainWindow::applyHelperBoxesSwitch(const QString& text)
{
    const QString value = text.trimmed().toLower();
    if (value != QStringLiteral("show") && value != QStringLiteral("hide")) {
        log::error("app", "--helper-boxes takes show or hide, not \"{}\"", text.toStdString());
        return;
    }
    m_helperBoxes->setChecked(value == QStringLiteral("show"));
}

void MainWindow::applyMapInts(const std::string& slot, const std::string& ints)
{
    Result<map::MetaInts> given = save::metaIntsOf(slot.empty() ? std::filesystem::path() : file::fromUtf8(slot), ints);
    if (!given) {
        log::error("app", "--map-save-slot, --map-ints: {}", given.error().message);
        return;
    }
    m_context.setMapIntsWhenOpened(std::move(*given));
}

void MainWindow::applyXml(const QString& settings)
{
    const ReadState<SourceState> read = readXmlSwitch(settings.toStdString());
    for (const std::string& problem : read.problems) {
        log::warning("app", "{}", problem);
    }
    m_pendingXmlState = read.state;
}

void MainWindow::openInLab(const AssetRef& ref)
{
    showSingleTab(TabKind::Lab, m_context.editKey(ref.file));
    m_lab->open(ref);
}

void MainWindow::applyLab(const QString& settings)
{
    const Result<lab::LabRequest> request = lab::parseLabSwitch(settings.toStdString());
    if (!request) {
        log::error("lab", "{}", request.error().message);
        return;
    }
    openInLab(AssetRef::fromString(request->key));
    m_lab->applyRequest(*request);
}

void MainWindow::applyPendingMapShow()
{
    if (!m_pendingMapShow.isEmpty()) {
        const QString names = m_pendingMapShow;
        m_pendingMapShow.clear();
        m_map->applyShow(names);
    }
    if (!m_pendingMapEnvironment.isEmpty()) {
        const QString name = m_pendingMapEnvironment;
        m_pendingMapEnvironment.clear();
        m_map->applyEnvironment(name);
    }
    if (!m_pendingMapSelect.isEmpty()) {
        const QString name = m_pendingMapSelect;
        m_pendingMapSelect.clear();
        selectMapEntityNamed(name);
    }
    if (!m_pendingOutliner.isEmpty()) {
        m_outliner->applySwitch(std::exchange(m_pendingOutliner, QString()));
    }
    if (std::exchange(m_frameSelectedPending, false)) {
        m_viewport->frameSelectedEntity();
    }
    applyPendingCutscene();
    if (!m_pendingScriptSelector.isEmpty()) {
        const QString selector = std::exchange(m_pendingScriptSelector, QString());
        if (const std::optional<AssetRef>& map = m_context.mapRef()) {
            m_context.openScript(AppContext::scriptRef(map->file, selector.toStdString()));
        }
    }
}

void MainWindow::selectMapEntityNamed(const QString& name)
{
    bool numeric = false;
    if (const uint id = name.toUInt(&numeric); numeric) {
        m_context.selectMapEntityById(id);
        return;
    }
    const std::shared_ptr<const map::MapScriptIndex>& index = m_context.mapScripts();
    const std::vector<u32>* ids = index ? index->entities(name.toStdString()) : nullptr;
    if (ids == nullptr || ids->empty()) {
        log::warning("app", "no entity named {} on the open map", name.toStdString());
        return;
    }
    m_context.selectMapEntityById(ids->front());
}

void MainWindow::applyPendingScript()
{
    if (m_pendingScriptState) {
        m_script->applyState(*std::exchange(m_pendingScriptState, std::nullopt));
    }
}

void MainWindow::showMapEntity(const QString& map, quint32 entity)
{
    // the switches --map-select and --view selected, held until the map is there
    AssetRef ref;
    ref.kind = AssetKind::Map;
    ref.file = file::fromUtf8(map.toStdString());
    ref.name = file::toUtf8(ref.file.filename());
    m_pendingMapSelect = QString::number(entity);
    m_frameSelectedPending = true;
    m_context.openAsset(ref);
    // a tab that held the map shows it without a read: the entity is selected now
    const std::optional<AssetRef>& open = m_context.mapRef();
    if (m_reading.find(Viewer::Viewport) == m_reading.end() && open && open->file == ref.file) {
        applyPendingMapShow();
    }
}

void MainWindow::openScriptAtLine(const AssetRef& ref, int line)
{
    SourceState state;
    state.line = line;
    m_pendingScriptState = state;
    m_context.openScript(ref);
    // a tab that held the chunk shows it without a read: the line is set now
    if (m_reading.find(Viewer::Script) == m_reading.end() && m_context.script() && m_context.script()->ref == ref) {
        applyPendingScript();
    }
}

void MainWindow::applyPendingCutscene()
{
    if (m_pendingCutscene.isEmpty()) {
        return;
    }
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file) {
        return; // the map is still opening; the next call picks this up
    }
    const QString settings = m_pendingCutscene;
    m_pendingCutscene.clear();
    const QString mapPart = settings.section(QLatin1Char('|'), 0, 0).trimmed();
    const std::optional<AssetRef>& ref = m_context.mapRef();
    const QString stem = ref ? QString::fromStdString(file::toUtf8(ref->file.stem())) : QString();
    if (!mapPart.isEmpty() && mapPart.compare(stem, Qt::CaseInsensitive) != 0 &&
        mapPart.compare(QString::fromStdString(file->displayName), Qt::CaseInsensitive) != 0 &&
        mapPart.compare(QString::fromStdString(file->mapId), Qt::CaseInsensitive) != 0) {
        log::warning("app", "the open map is {}, not {}", stem.toStdString(), mapPart.toStdString());
        return;
    }
    const QString rest = settings.section(QLatin1Char('|'), 1);
    if (rest.trimmed().isEmpty()) {
        log::warning("app", "no cutscene body named in: {}", settings.toStdString());
        return;
    }
    m_docks.at(static_cast<size_t>(Dock::Cutscenes))->show();
    m_docks.at(static_cast<size_t>(Dock::Cutscenes))->raise();
    m_cutscenes->applySelection(rest);
    if (!m_pendingCutscenePlay.isEmpty()) {
        const QString seconds = std::exchange(m_pendingCutscenePlay, QString());
        bool ok = false;
        const double value = seconds.trimmed().toDouble(&ok);
        if (ok && value >= 0.0) {
            m_cutscenes->seekSeconds(value);
        } else {
            log::warning("app", "--play of a cutscene takes seconds, not {}", seconds.toStdString());
        }
    }
}

void MainWindow::applyCutscenePlay(const QString& seconds)
{
    m_pendingCutscenePlay = seconds;
}

void MainWindow::showCutsceneFrame(const CutsceneFrame& frame)
{
    if (!frame.shown) {
        m_viewport->setCutsceneOverlay(0.0f, QColor(), QString());
        if (std::exchange(m_cutsceneShown, false)) {
            m_viewport->showCutsceneCameras(m_context.cutsceneBodyCameras());
        }
        return;
    }
    if (!std::exchange(m_cutsceneShown, true)) {
        // the frames around the cameras of the body are a help for picking
        // them, and in a shot that plays they stand in front of the scene
        m_viewport->showCutsceneCameras({});
    }
    if (frame.hasEye) {
        frontViewportTab();
        m_viewport->standInCamera(frame.cameraId, frame.position, frame.forward);
    }
    m_viewport->setCutsceneOverlay(frame.cover, frame.coverColor, frame.line);
}

void MainWindow::showCutsceneSelection()
{
    m_viewport->showCutsceneCameras(m_cutsceneShown ? std::vector<u32>() : m_context.cutsceneBodyCameras());
    const map::CutsceneEvent* event = m_context.cutsceneEvent();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (event == nullptr || !file) {
        return;
    }
    if (event->cameraId != 0) {
        const map::MapCamera* camera = exporter::findMapCamera(*file, event->cameraId);
        if (camera != nullptr && camera->hasTransform) {
            frontViewportTab();
            m_viewport->standInCamera(camera->id, camera->position, camera->forward);
            statusBar()->showMessage(QStringLiteral("Standing in %1").arg(QString::fromStdString(camera->name)), 5000);
        } else {
            statusBar()->showMessage(QStringLiteral("This event names a camera the map does not carry"), 5000);
        }
    }
    if (event->actor.empty()) {
        return;
    }
    // the actor is the script name of an entity; most of them stand on the
    // map, the cloned ones do not, and saying so beats a silent no-op
    const QString actor = QString::fromStdString(event->actor);
    const std::shared_ptr<const map::MapScriptIndex>& index = m_context.mapScripts();
    const std::vector<u32>* ids = index ? index->entities(event->actor) : nullptr;
    if (ids == nullptr || ids->empty()) {
        statusBar()->showMessage(QStringLiteral("%1 stands nowhere on this map").arg(actor), 5000);
        return;
    }
    m_context.selectMapEntityById(ids->front());
}

void MainWindow::applyPendingXml()
{
    if (m_pendingXmlState) {
        m_xml->applyState(*std::exchange(m_pendingXmlState, std::nullopt));
    }
}

void MainWindow::showMapStatus(const render::MapFilterCounts& counts)
{
    if (m_mapStatusHead.isEmpty()) {
        return;
    }
    const auto grouped = [](quint64 value) { return QString::fromStdString(str::groupDigits(value)); };
    const auto plural = [&grouped](quint64 value, const QString& one, const QString& many) {
        return QStringLiteral("%1 %2").arg(grouped(value), value == 1 ? one : many);
    };
    QString line =
        QStringLiteral("%1; %2 + %3 of %4 entities, %5 skipped, in %6")
            .arg(m_mapStatusHead, plural(counts.models, QStringLiteral("model"), QStringLiteral("models")),
                 plural(counts.markers, QStringLiteral("marker"), QStringLiteral("markers")), grouped(counts.entities),
                 grouped(counts.skipped), plural(counts.batches, QStringLiteral("batch"), QStringLiteral("batches")));
    // the layers stand beside the entity counts: a camera is no entity, and a
    // spawn point is one that has been counted already
    if (counts.spawnPoints != 0 || counts.cameras != 0) {
        line += QStringLiteral("; %1 spawn and %2 camera markers")
                    .arg(grouped(counts.spawnPoints), grouped(counts.cameras));
    }
    if (counts.links != 0) {
        line += QStringLiteral("; %1").arg(plural(counts.links, QStringLiteral("link"), QStringLiteral("links")));
    }
    if (counts.calls != 0) {
        line += QStringLiteral("; %1").arg(plural(counts.calls, QStringLiteral("call"), QStringLiteral("calls")));
    }
    if (counts.lights != 0) {
        line += QStringLiteral("; %1").arg(plural(counts.lights, QStringLiteral("light"), QStringLiteral("lights")));
    }
    if (counts.zones != 0) {
        line += QStringLiteral("; %1").arg(plural(counts.zones, QStringLiteral("zone"), QStringLiteral("zones")));
    }
    m_status->setText(line);
}

void MainWindow::applyPendingCameraView()
{
    if (m_pendingCamera) {
        // where a tab that comes back left its camera; the presets of --view
        // turn it from there
        m_viewport->setCamera(*std::exchange(m_pendingCamera, std::nullopt));
    }
    if (m_pendingCameraView.isEmpty()) {
        return;
    }
    const QStringList names = m_pendingCameraView.toLower().split(QLatin1Char(','), Qt::SkipEmptyParts);
    m_pendingCameraView.clear();
    for (const QString& part : names) {
        const QString name = part.trimmed();
        if (name == QLatin1String("scene")) {
            // the whole of it, as F frames it: on a map "scene,top" is the map
            // from above, where "top" alone turns about the point looked at
            m_viewport->frameScene();
        } else if (name == QLatin1String("front")) {
            m_viewport->applyCameraPreset(render::Camera::Preset::Front);
        } else if (name == QLatin1String("side")) {
            m_viewport->applyCameraPreset(render::Camera::Preset::Side);
        } else if (name == QLatin1String("top")) {
            m_viewport->applyCameraPreset(render::Camera::Preset::Top);
        } else if (name == QLatin1String("selected")) {
            // the entity --map-select names is selected after this; it is
            // framed then, from the direction the views before left
            m_frameSelectedPending = true;
        } else {
            log::warning("app", "unknown camera view: {}", name.toStdString());
        }
    }
}

void MainWindow::buildMenus()
{
    buildFileMenu();
    buildEditMenu();
    buildProjectMenu();
    QAction* frame = buildViewMenu();
    buildWindowMenu();
    buildHelpMenu();

    QToolBar* toolbar = addToolBar(QStringLiteral("Main"));
    toolbar->setObjectName(QString::fromLatin1(kMainToolBarName));
    toolbar->setMovable(false);
    toolbar->addAction(frame);
    toolbar->addAction(m_grid);
}

void MainWindow::buildFileMenu()
{
    QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
    addExportActions(file);
    file->addSeparator();
    // the edited files in the layout of the game, outside it, each with the
    // recipe of its edits; the game itself is never written to
    m_saveMod = file->addAction(QStringLiteral("Save as &mod folder..."));
    m_saveMod->setEnabled(false);
    m_saveMod->setToolTip(QStringLiteral("Write every edited file into a folder outside the game, in the layout of "
                                         "the game, with a recipe of its edits beside it"));
    connect(m_saveMod, &QAction::triggered, this, [this]() { saveEditsAsModFolder(); });
    file->addSeparator();
    QAction* closeFront = file->addAction(QStringLiteral("Close &tab"));
    closeFront->setShortcut(keysOf(Shortcut::CloseTab));
    closeFront->setToolTip(QStringLiteral("Close the tab in front; the edits of its file stay in their session"));
    connect(closeFront, &QAction::triggered, this, [this]() {
        if (const std::optional<std::uint64_t> front = m_tabs.front()) {
            closeTab(*front);
        }
    });
    QAction* closeProject = file->addAction(QStringLiteral("&Close project"));
    closeProject->setToolTip(QStringLiteral("Close the open project and its catalog"));
    connect(closeProject, &QAction::triggered, this, &MainWindow::closeProjectAsked);
    file->addSeparator();
    QAction* appSettings = file->addAction(QStringLiteral("&Settings..."));
    appSettings->setShortcut(keysOf(Shortcut::Settings));
    appSettings->setToolTip(QStringLiteral("Viewport, sound, export and log settings of the application"));
    connect(appSettings, &QAction::triggered, this, &MainWindow::openSettings);
    file->addSeparator();
    QAction* quit = file->addAction(QStringLiteral("E&xit"));
    quit->setShortcut(keysOf(Shortcut::Quit));
    quit->setToolTip(QStringLiteral("Quit the application"));
    connect(quit, &QAction::triggered, this, &QWidget::close);
}

void MainWindow::addExportActions(QMenu* file)
{
    QAction* exportSelected = file->addAction(actionIcon("export"), QStringLiteral("&Export..."));
    exportSelected->setEnabled(false);
    exportSelected->setToolTip(QStringLiteral("Export the selected asset"));
    connect(exportSelected, &QAction::triggered, this, [this]() {
        const project::Catalog* catalog = m_context.catalog();
        const project::AssetEntry* entry = m_context.selected();
        if (catalog == nullptr || entry == nullptr) {
            return;
        }
        exportAssetsWithDialog(this, m_context, {catalog->refOf(*entry)});
    });
    // the menu exports what is selected, so it stays out of reach until
    // something is; the browser exports its own rows through its context menu
    connect(&m_context, &AppContext::selectionChanged, this,
            [exportSelected](const project::AssetEntry* asset) { exportSelected->setEnabled(asset != nullptr); });
    connect(&m_context, &AppContext::projectClosed, this, [exportSelected]() { exportSelected->setEnabled(false); });

    // the text of the installation is no asset of the catalog and nothing in
    // the browser selects it, so it has an entry of its own; it asks for the
    // folder and nothing else - there is one way to write a table
    QAction* exportText = file->addAction(actionIcon("export_text"), QStringLiteral("Export &text..."));
    exportText->setEnabled(false);
    exportText->setToolTip(QStringLiteral("Export every string table, quest and XML block of the installation"));
    connect(exportText, &QAction::triggered, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Export the text to folder"));
        if (dir.isEmpty()) {
            return;
        }
        exporter::ExportOptions options;
        options.outputDir = file::fromUtf8(dir.toStdString());
        m_context.exportAssets({}, std::move(options), exporter::ExportLayout::Mirror, true);
    });
    connect(&m_context, &AppContext::projectOpened, this, [exportText]() { exportText->setEnabled(true); });
    connect(&m_context, &AppContext::projectClosed, this, [exportText]() { exportText->setEnabled(false); });
}

void MainWindow::buildEditMenu()
{
    // the menu mirrors the edit sessions through the undo stack of EditHistory;
    // the items name the edit they take back or apply again
    QMenu* edit = menuBar()->addMenu(QStringLiteral("&Edit"));
    m_undo = edit->addAction(QStringLiteral("&Undo"));
    m_undo->setShortcut(keysOf(Shortcut::Undo));
    m_undo->setToolTip(QStringLiteral("Take the last edit back"));
    connect(m_undo, &QAction::triggered, this, [this]() { m_history->undo(); });
    m_redo = edit->addAction(QStringLiteral("&Redo"));
    m_redo->setShortcut(keysOf(Shortcut::Redo));
    m_redo->setToolTip(QStringLiteral("Apply the edit undone last again"));
    connect(m_redo, &QAction::triggered, this, [this]() { m_history->redo(); });
    syncEditActions();
    // the selected entity of the open map: each item is one request of the
    // session of the map, so one step of Undo
    edit->addSeparator();
    m_copyEntity = edit->addAction(QStringLiteral("&Copy entity"));
    m_copyEntity->setShortcut(keysOf(Shortcut::CopyEntity));
    m_copyEntity->setToolTip(QStringLiteral("Copy the selected entities of the map one unit along x; the copies are "
                                            "selected"));
    connect(m_copyEntity, &QAction::triggered, this, [this]() { copySelectedEntity(std::nullopt); });
    m_deleteEntity = edit->addAction(QStringLiteral("&Delete entity..."));
    m_deleteEntity->setShortcut(keysOf(Shortcut::DeleteEntity));
    m_deleteEntity->setToolTip(QStringLiteral("Take the selected entities out of the map"));
    connect(m_deleteEntity, &QAction::triggered, this, &MainWindow::deleteSelectedEntity);
    m_moveEntity = edit->addAction(QStringLiteral("&Move entity to..."));
    m_moveEntity->setToolTip(QStringLiteral("Type the position the current entity is moved to; the other selected "
                                            "entities move by the same delta"));
    connect(m_moveEntity, &QAction::triggered, this, &MainWindow::moveSelectedEntityTo);
    m_addEntity = edit->addAction(QStringLiteral("&Add entity..."));
    m_addEntity->setShortcut(keysOf(Shortcut::AddEntity));
    m_addEntity->setToolTip(QStringLiteral("A new entity from a template, at the centre of the view"));
    connect(m_addEntity, &QAction::triggered, this, &MainWindow::addEntityFromTemplate);
    syncEntityActions();
}

void MainWindow::buildProjectMenu()
{
    QMenu* project = menuBar()->addMenu(QStringLiteral("&Project"));
    QAction* settings = project->addAction(QStringLiteral("Project &Settings..."));
    settings->setToolTip(QStringLiteral("Output folder and pack cache of this project"));
    connect(settings, &QAction::triggered, this, &MainWindow::openProjectSettings);
}

QAction* MainWindow::buildViewMenu()
{
    QMenu* view = menuBar()->addMenu(QStringLiteral("&View"));
    QAction* frame = addFrameActions(view);
    addCameraMenu(view);
    addOverlayActions(view);
    addRenderSwitches(view);
    addShadingModes(view);
    addMsaaAndBackground(view);
    addResearchActions(view);
    return frame;
}

QAction* MainWindow::addFrameActions(QMenu* view)
{
    QAction* frame = view->addAction(actionIcon("frame_scene"), QStringLiteral("&Frame scene"));
    frame->setShortcut(keysOf(Shortcut::FrameScene));
    frame->setToolTip(QStringLiteral("Fit the camera to whatever is open"));
    // scoped to the viewport (and not the window at large), like the preset
    // shortcuts below: a digit or an F typed into a search box or a timeline
    // field must not be read as a camera command
    frame->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_viewport->addAction(frame);
    connect(frame, &QAction::triggered, this, [this]() { m_viewport->frameScene(); });
    QAction* frameSelected = view->addAction(QStringLiteral("Frame &selected entity"));
    frameSelected->setShortcut(keysOf(Shortcut::FrameSelected));
    frameSelected->setToolTip(QStringLiteral("Fit the camera to the selected entity of the map"));
    frameSelected->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_viewport->addAction(frameSelected);
    connect(frameSelected, &QAction::triggered, this, [this]() { m_viewport->frameSelectedEntity(); });
    QAction* gizmo = view->addAction(QStringLiteral("&Gizmo"));
    gizmo->setCheckable(true);
    gizmo->setChecked(m_viewport->gizmoVisible());
    gizmo->setToolTip(QStringLiteral("Handles on the selected entity of a map: the arrows move it along one world axis "
                                     "(Ctrl: whole units), the rings turn it about one (Ctrl: 15 degrees, Shift: 90; a "
                                     "structure piece turns by 90), the centre square drags it over the ground"));
    connect(gizmo, &QAction::toggled, this, [this](bool on) { m_viewport->setGizmoVisible(on); });
    m_gizmoAtPosition = view->addAction(QStringLiteral("Gizmo at the &Position"));
    m_gizmoAtPosition->setCheckable(true);
    m_gizmoAtPosition->setChecked(m_viewport->gizmoAtPosition());
    m_gizmoAtPosition->setToolTip(
        QStringLiteral("Keep the gizmo at the position of every entity. Off, the gizmo of an entity whose position "
                       "lies more than ten units outside the box of its model (the pieces of the Tower, which keep one "
                       "origin for the building) stands at the middle of that box, and a ring turns it about there"));
    connect(m_gizmoAtPosition, &QAction::toggled, this, [this](bool on) { m_viewport->setGizmoAtPosition(on); });
    m_helperBoxes = view->addAction(QStringLiteral("Helper &Boxes"));
    m_helperBoxes->setCheckable(true);
    m_helperBoxes->setChecked(false);
    m_helperBoxes->setToolTip(
        QStringLiteral("Draw the helper boxes of the models: the unit cube about the origin of a model or a bone that "
                       "names collision, a pivot or a dummy, the stand-in of the Tower and the models of helper boxes "
                       "alone a map places. Off, they are left out of a model that draws anything else, in the map "
                       "and in the model viewer, neither drawn nor picked, and out of an export from the window"));
    connect(m_helperBoxes, &QAction::toggled, this, [this](bool on) { m_context.setHelperBoxes(on); });
    connect(m_viewport, &ViewportWidget::gizmoDragged, this,
            [this](const QString& text) { statusBar()->showMessage(text, 2000); });
    return frame;
}

void MainWindow::addCameraMenu(QMenu* view)
{
    QMenu* cameraMenu = view->addMenu(QStringLiteral("&Camera"));
    const auto addCameraPreset = [this, cameraMenu](const QString& label, Shortcut shortcut,
                                                    render::Camera::Preset preset) {
        QAction* action = cameraMenu->addAction(label);
        action->setShortcut(keysOf(shortcut));
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        action->setToolTip(QStringLiteral("Camera preset: %1").arg(QString(label).remove(QLatin1Char('&'))));
        m_viewport->addAction(action);
        connect(action, &QAction::triggered, this, [this, preset]() { m_viewport->applyCameraPreset(preset); });
    };
    // the numpad convention DCC tools use: 1 front, 3 side, 7 top
    addCameraPreset(QStringLiteral("&Front"), Shortcut::CameraFront, render::Camera::Preset::Front);
    addCameraPreset(QStringLiteral("&Side"), Shortcut::CameraSide, render::Camera::Preset::Side);
    addCameraPreset(QStringLiteral("&Top"), Shortcut::CameraTop, render::Camera::Preset::Top);

    cameraMenu->addSeparator();
    QAction* flyMode = cameraMenu->addAction(QStringLiteral("F&ly"));
    flyMode->setCheckable(true);
    flyMode->setToolTip(QStringLiteral("WASD moves, Q/E up and down, right button looks, wheel sets speed"));
    flyMode->setShortcut(keysOf(Shortcut::FlyMode));
    flyMode->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_viewport->addAction(flyMode);
    connect(flyMode, &QAction::toggled, this, [this](bool on) {
        m_viewport->setCameraMode(on ? render::Camera::Mode::Fly : render::Camera::Mode::Orbit);
    });
    connect(m_viewport, &ViewportWidget::cameraModeChanged, this, [flyMode](render::Camera::Mode mode) {
        const QSignalBlocker blocker(flyMode); // opening a document flips this without the user clicking it
        flyMode->setChecked(mode == render::Camera::Mode::Fly);
    });
    connect(m_viewport, &ViewportWidget::flySpeedChanged, this, [this](double unitsPerSecond) {
        statusBar()->showMessage(QStringLiteral("Fly speed: %1 units/s").arg(unitsPerSecond, 0, 'f', 1), 1000);
    });
}

void MainWindow::addOverlayActions(QMenu* view)
{
    view->addSection(QStringLiteral("Overlays"));
    QMenu* skeletonMenu = view->addMenu(QStringLiteral("S&keleton"));
    auto* skeletonGroup = new QActionGroup(this);
    const auto addSkeletonMode = [this, skeletonMenu, skeletonGroup](const QString& label, const QString& tip,
                                                                     ViewportWidget::SkeletonOverlay mode) {
        QAction* action = skeletonMenu->addAction(label);
        action->setCheckable(true);
        action->setChecked(mode == m_viewport->skeletonOverlay());
        action->setToolTip(tip);
        skeletonGroup->addAction(action);
        connect(action, &QAction::toggled, this, [this, mode](bool on) {
            if (on) {
                m_viewport->setSkeletonOverlay(mode);
            }
        });
        return action;
    };
    m_skeletonOff = addSkeletonMode(QStringLiteral("&Off"), QStringLiteral("No skeleton overlay"),
                                    ViewportWidget::SkeletonOverlay::Off);
    m_skeletonRest = addSkeletonMode(QStringLiteral("&Rest pose"), QStringLiteral("Bones as the record stores them"),
                                     ViewportWidget::SkeletonOverlay::Rest);
    m_skeletonCurrent =
        addSkeletonMode(QStringLiteral("&Current pose"), QStringLiteral("Bones as the playing clip poses them"),
                        ViewportWidget::SkeletonOverlay::Current);

    m_bounds = view->addAction(QStringLiteral("&Bounds"));
    m_bounds->setCheckable(true);
    m_bounds->setToolTip(QStringLiteral("The oriented box the model record carries"));
    connect(m_bounds, &QAction::toggled, this, [this](bool on) { m_viewport->setBoundsOverlay(on); });

    m_bvh = view->addAction(QStringLiteral("Triangle &hierarchy"));
    m_bvh->setCheckable(true);
    m_bvh->setToolTip(QStringLiteral("The leaf boxes of the triangle hierarchy every mesh record carries"));
    connect(m_bvh, &QAction::toggled, this, [this](bool on) { m_viewport->setBvhOverlay(on); });

    m_boxes = view->addAction(QStringLiteral("Mesh &volumes"));
    m_boxes->setCheckable(true);
    m_boxes->setToolTip(QStringLiteral("The oriented boxes of field 50 of the mesh records, as stored"));
    connect(m_boxes, &QAction::toggled, this, [this](bool on) { m_viewport->setBoxesOverlay(on); });

    QAction* grid = view->addAction(actionIcon("show_grid"), QStringLiteral("Show &grid"));
    grid->setCheckable(true);
    grid->setChecked(true);
    grid->setToolTip(QStringLiteral("Reference grid; its step follows the size of the open model"));
    connect(grid, &QAction::toggled, this,
            [this](bool on) { editSettings(m_context, [on](AppSettings& s) { s.gridVisible = on; }); });
    m_grid = grid;
}

void MainWindow::addRenderSwitches(QMenu* view)
{
    view->addSeparator();
    QAction* wireframe = view->addAction(QStringLiteral("&Wireframe"));
    wireframe->setCheckable(true);
    wireframe->setToolTip(QStringLiteral("Draw triangle edges instead of shaded faces"));
    connect(wireframe, &QAction::toggled, this, [this](bool on) {
        m_viewport->renderer().settings().wireframe = on;
        m_viewport->update();
    });

    QAction* fog = view->addAction(QStringLiteral("Environment fo&g"));
    fog->setCheckable(true);
    fog->setChecked(true);
    fog->setToolTip(QStringLiteral("Distance fog of the map's environment preset; an overview camera"
                                   " stands past the fog end and sees nothing but fog with it on"));
    connect(fog, &QAction::toggled, this, [this](bool on) {
        m_viewport->renderer().settings().fog = on;
        m_viewport->update();
    });

    QAction* sky = view->addAction(QStringLiteral("Environment s&ky"));
    sky->setCheckable(true);
    sky->setChecked(true);
    sky->setToolTip(QStringLiteral("The sky grid of the map's environment preset drawn behind the map: five "
                                   "bands from the horizon to the zenith by eight sectors of azimuth"));
    connect(sky, &QAction::toggled, this, [this](bool on) {
        m_viewport->renderer().settings().sky = on;
        m_viewport->update();
    });

    QAction* vertexColors = view->addAction(QStringLiteral("Vertex colo&urs"));
    vertexColors->setCheckable(true);
    vertexColors->setChecked(true);
    vertexColors->setToolTip(QStringLiteral("The colour element of the vertices multiplied into the lit colour, the "
                                            "baked shading of the artists; off, every vertex reads white"));
    connect(vertexColors, &QAction::toggled, this, [this](bool on) {
        m_viewport->renderer().settings().vertexColors = on;
        m_viewport->update();
    });
}

void MainWindow::addShadingModes(QMenu* view)
{
    // exclusive: Unlit stays a global override even though DrawMaterial also
    // carries its own per-item switch (used by thumbnails, not this menu)
    auto* shadingGroup = new QActionGroup(this);
    const auto addShadingMode = [this, view, shadingGroup](const QString& label, const QString& tip,
                                                           render::ViewMode mode, bool checked) {
        QAction* action = view->addAction(label);
        action->setCheckable(true);
        action->setChecked(checked);
        action->setToolTip(tip);
        shadingGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, mode]() {
            m_viewport->renderer().settings().viewMode = mode;
            m_viewport->update();
        });
    };
    addShadingMode(QStringLiteral("&Lit"), QStringLiteral("Shade with the model's materials"), render::ViewMode::Lit,
                   true);
    addShadingMode(QStringLiteral("&Unlit"), QStringLiteral("Flat colour, no lighting"), render::ViewMode::Unlit,
                   false);
    addShadingMode(QStringLiteral("&Normals"), QStringLiteral("Colour by surface normal"), render::ViewMode::Normals,
                   false);
}

void MainWindow::addMsaaAndBackground(QMenu* view)
{
    // the menu and the settings dialog show one value: both write through the
    // settings, and syncSettings() moves the checkmarks back
    QMenu* msaaMenu = view->addMenu(QStringLiteral("&MSAA"));
    m_msaaGroup = new QActionGroup(this);
    for (const int samples : msaaSampleCounts()) {
        QAction* action =
            msaaMenu->addAction(samples == 0 ? QStringLiteral("&Off") : QStringLiteral("&%1x").arg(samples));
        action->setCheckable(true);
        action->setData(samples);
        action->setToolTip(QStringLiteral("Multisample anti-aliasing"));
        m_msaaGroup->addAction(action);
        connect(action, &QAction::triggered, this,
                [this, samples]() { editSettings(m_context, [samples](AppSettings& s) { s.msaaSamples = samples; }); });
    }

    QMenu* backgroundMenu = view->addMenu(QStringLiteral("&Background"));
    const auto setBackground = [this](const QString& hex) {
        editSettings(m_context, [&hex](AppSettings& s) { s.background = hex.toStdString(); });
    };
    QAction* darkBackground = backgroundMenu->addAction(QStringLiteral("&Dark (default)"));
    darkBackground->setToolTip(QStringLiteral("Clear colour of the viewport"));
    connect(darkBackground, &QAction::triggered, this,
            [setBackground]() { setBackground(QString::fromStdString(settingsDefaults().background)); });
    // a neutral mid grey to judge the diffuse colour of a model against
    QAction* greyBackground = backgroundMenu->addAction(QStringLiteral("&Grey"));
    greyBackground->setToolTip(QStringLiteral("Clear colour of the viewport"));
    connect(greyBackground, &QAction::triggered, this, [setBackground]() { setBackground(QStringLiteral("#808080")); });
    backgroundMenu->addSeparator();
    QAction* customBackground = backgroundMenu->addAction(QStringLiteral("&Custom..."));
    customBackground->setToolTip(QStringLiteral("Pick a clear colour"));
    connect(customBackground, &QAction::triggered, this, [this, setBackground]() {
        const QColor initial(QString::fromStdString(m_context.settings().background));
        const QColor chosen = QColorDialog::getColor(initial, this, QStringLiteral("Background Color"));
        if (chosen.isValid()) {
            setBackground(chosen.name(QColor::HexRgb));
        }
    });
}

void MainWindow::addResearchActions(QMenu* view)
{
    view->addSection(QStringLiteral("Research"));
    QAction* formatLab = view->addAction(QStringLiteral("Format &Lab"));
    formatLab->setEnabled(false);
    formatLab->setToolTip(QStringLiteral("Bytes, structure and field names of the selected asset"));
    connect(formatLab, &QAction::triggered, this, [this]() {
        const project::Catalog* catalog = m_context.catalog();
        const project::AssetEntry* entry = m_context.selected();
        if (catalog != nullptr && entry != nullptr) {
            openInLab(catalog->refOf(*entry));
        }
    });
    // the same rule File > Export... follows: nothing selected, nothing to open
    connect(&m_context, &AppContext::selectionChanged, this,
            [formatLab](const project::AssetEntry* asset) { formatLab->setEnabled(asset != nullptr); });
    connect(&m_context, &AppContext::projectClosed, this, [formatLab]() { formatLab->setEnabled(false); });

    addTextDocuments(view);
}

void MainWindow::buildWindowMenu()
{
    QMenu* window = menuBar()->addMenu(QStringLiteral("&Window"));
    QMenu* layoutMenu = window->addMenu(QStringLiteral("&Layout"));
    // no checkmarks: one would go stale the moment a panel is dragged out of
    // place, and a checkmark that lies is worse than none
    for (const LayoutPreset preset : layoutPresets()) {
        QAction* action = layoutMenu->addAction(QString::fromLatin1(presetName(preset)));
        action->setToolTip(QStringLiteral("Show and raise the panels this occasion needs"));
        connect(action, &QAction::triggered, this, [this, preset]() { applyLayoutPreset(preset); });
    }
    window->addSeparator();
    QAction* next = window->addAction(QStringLiteral("&Next tab"));
    next->setShortcut(keysOf(Shortcut::NextTab));
    next->setToolTip(QStringLiteral("Bring the next tab of the strip to the front"));
    connect(next, &QAction::triggered, this, [this]() { stepTab(1); });
    QAction* previous = window->addAction(QStringLiteral("&Previous tab"));
    // Shift+Tab arrives as Backtab
    previous->setShortcuts({keysOf(Shortcut::PreviousTab), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Backtab)});
    previous->setToolTip(QStringLiteral("Bring the tab before it in the strip to the front"));
    connect(previous, &QAction::triggered, this, [this]() { stepTab(-1); });
    window->addSeparator();
    QAction* reset = window->addAction(actionIcon("reset_layout"), QStringLiteral("&Reset layout"));
    reset->setToolTip(QStringLiteral("Put every panel back where the default layout starts it"));
    connect(reset, &QAction::triggered, this, &MainWindow::resetLayout);
    window->addSeparator();
    // dock toggles are appended in buildDocks()
    window->setObjectName(QStringLiteral("menuWindow"));
}

void MainWindow::buildHelpMenu()
{
    QMenu* help = menuBar()->addMenu(QStringLiteral("&Help"));
    QAction* shortcuts = help->addAction(QStringLiteral("&Keyboard shortcuts..."));
    shortcuts->setShortcut(keysOf(Shortcut::KeyboardShortcuts));
    shortcuts->setToolTip(QStringLiteral("Every shortcut of the window, the viewport and the browser"));
    connect(shortcuts, &QAction::triggered, this, [this]() {
        auto* dialog = new ShortcutsDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    });
    QAction* about = help->addAction(QStringLiteral("&About"));
    about->setToolTip(QStringLiteral("Version of %1").arg(QString::fromLatin1(kProductName)));
    connect(about, &QAction::triggered, this, [this]() {
        QMessageBox::about(this, QStringLiteral("About %1").arg(QString::fromLatin1(kProductName)),
                           QStringLiteral("<b>%1 %2</b><br>Asset studio for Overlord (2007).")
                               .arg(QString::fromLatin1(kProductName), QString::fromLatin1(kVersionString)));
    });
}

void MainWindow::buildDocks()
{
    createDocks();
    arrangeDocks();

    connect(m_contentTree, &ContentTree::fileFilterChanged, m_assetBrowser, &AssetBrowser::setFilter);
    connectDocumentRequests();
    connect(m_viewport, &ViewportWidget::frameRateChanged, m_timeline, &TimelinePanel::setRenderRate);
    connect(&m_context, &AppContext::cutsceneSelected, this, &MainWindow::showCutsceneSelection);
    connect(m_cutscenes, &CutscenePanel::frameChanged, this, &MainWindow::showCutsceneFrame);

    connectOutliner();
}

void MainWindow::createDocks()
{
    const auto areaOf = [](DockSide side) {
        switch (side) {
        case DockSide::Right: return Qt::RightDockWidgetArea;
        case DockSide::Bottom: return Qt::BottomDockWidgetArea;
        case DockSide::Left: break;
        }
        return Qt::LeftDockWidgetArea;
    };
    // titles, objectNames and starting sides come from the one table the
    // fingerprint of the saved layout is taken from, so a panel added or
    // dropped here cannot leave that fingerprint behind
    auto makeDock = [this, areaOf](Dock which, QWidget* widget) {
        const DockPanel& panel = dockPanel(which);
        auto* dock = new QDockWidget(QString::fromLatin1(panel.title), this);
        dock->setObjectName(QString::fromLatin1(panel.objectName));
        dock->setWidget(widget);
        addDockWidget(areaOf(panel.side), dock);
        if (auto* menu = menuBar()->findChild<QMenu*>(QStringLiteral("menuWindow"))) {
            QAction* toggle = dock->toggleViewAction();
            toggle->setToolTip(QStringLiteral("Show or hide the %1 panel").arg(QString::fromLatin1(panel.title)));
            menu->addAction(toggle);
        }
        return dock;
    };

    m_contentTree = new ContentTree(m_context);
    m_assetBrowser = new AssetBrowser(m_context);
    m_inspector = new Inspector(m_context);
    m_console = new ConsolePanel;
    m_jobs = new JobsPanel(m_context);
    m_map = new MapPanel(m_context);
    m_timeline = new TimelinePanel(m_context);
    m_dialogue = new DialogueBrowser(m_context);
    m_cutscenes = new CutscenePanel(m_context);
    m_outliner = new OutlinerPanel(m_context);

    QDockWidget* content = makeDock(Dock::Content, m_contentTree);
    QDockWidget* assets = makeDock(Dock::Assets, m_assetBrowser);
    QDockWidget* dialogue = makeDock(Dock::Dialogue, m_dialogue);
    QDockWidget* console = makeDock(Dock::Console, m_console);
    QDockWidget* inspector = makeDock(Dock::Inspector, m_inspector);
    QDockWidget* jobs = makeDock(Dock::Jobs, m_jobs);
    QDockWidget* timeline = makeDock(Dock::Timeline, m_timeline);
    QDockWidget* mapDock = makeDock(Dock::Map, m_map);
    QDockWidget* cutscenes = makeDock(Dock::Cutscenes, m_cutscenes);
    QDockWidget* outliner = makeDock(Dock::Outliner, m_outliner);
    m_docks = {content, assets, dialogue, console, inspector, jobs, timeline, mapDock, cutscenes, outliner};
}

void MainWindow::arrangeDocks()
{
    const auto docked = [this](Dock which) { return m_docks.at(static_cast<size_t>(which)); };
    QDockWidget* content = docked(Dock::Content);
    QDockWidget* assets = docked(Dock::Assets);
    QDockWidget* inspector = docked(Dock::Inspector);
    QDockWidget* jobs = docked(Dock::Jobs);
    QDockWidget* timeline = docked(Dock::Timeline);
    QDockWidget* outliner = docked(Dock::Outliner);

    // splits before tabify: QMainWindow::splitDockWidget moves its second dock
    // to the new area through addChildWidget, which pulls that dock out of
    // whatever tab group it already sits in. Tabifying first (as a past
    // revision did) let this split pull Timeline back out of the Timeline/Map
    // group it had just joined, leaving Map alone as a third dock
    splitDockWidget(content, jobs, Qt::Vertical);
    // the outliner of the open map under Content, beside the filters of the
    // Map panel across the window
    splitDockWidget(content, outliner, Qt::Vertical);
    // under the Inspector: both belong to the open model and stay side by side
    splitDockWidget(inspector, timeline, Qt::Vertical);

    // tabify from the same table the presets and the test read, so the two
    // groups are named once
    for (const TabGroup& group : tabGroups()) {
        QDockWidget* base = m_docks.at(static_cast<size_t>(group.docks.front()));
        for (const Dock which : group.docks.subspan(1)) {
            tabifyDockWidget(base, m_docks.at(static_cast<size_t>(which)));
        }
        base->raise();
    }
    // a safety net for the next time this function changes: verify the tabify
    // above actually landed, instead of trusting the call order to stay right
    for (const TabGroup& group : tabGroups()) {
        QDockWidget* base = m_docks.at(static_cast<size_t>(group.docks.front()));
        const QList<QDockWidget*> tabified = tabifiedDockWidgets(base);
        for (const Dock which : group.docks.subspan(1)) {
            QDockWidget* dock = m_docks.at(static_cast<size_t>(which));
            if (!tabified.contains(dock)) {
                log::warning("app", "{} did not land in the tab group of {}", dockPanel(which).objectName,
                             dockPanel(group.docks.front()).objectName);
            }
        }
    }
    // every height in one call, and never one dock on its own: a debug build of
    // Qt checks the area number of each dock in resizeDocks against the length
    // of the list it was handed, so a bottom dock (area 3) sized alone walks
    // that check off the end and stops the application before it opens
    resizeDocks({content, inspector}, {340, 340}, Qt::Horizontal);
    resizeDocks({content, outliner, jobs, inspector, timeline, assets}, {300, 300, 160, 480, 280, 260}, Qt::Vertical);
}

void MainWindow::connectOutliner()
{
    // the switches the Outliner shows belong to the Map panel: a check box of
    // either one moves the same setting, and the filter comes back to both
    connect(m_outliner, &OutlinerPanel::groupShownChanged, m_map, &MapPanel::setGroupShown);
    connect(m_outliner, &OutlinerPanel::familyShownChanged, m_map, &MapPanel::setFamilyShown);
    connect(m_outliner, &OutlinerPanel::hiddenEntitiesChanged, this,
            [this](const std::vector<u32>& ids) { m_map->setHiddenEntities(ids); });
    connect(m_outliner, &OutlinerPanel::frameRequested, this, [this]() { m_viewport->frameSelectedEntity(); });
    connect(m_outliner, &OutlinerPanel::copyBesideRequested, this, [this]() { copySelectedEntity(std::nullopt); });
    connect(m_outliner, &OutlinerPanel::moveRequested, this, &MainWindow::moveSelectedEntityTo);
    connect(m_outliner, &OutlinerPanel::deleteRequested, this, &MainWindow::deleteSelectedEntity);
    connect(m_outliner, &OutlinerPanel::camerasPicked, this,
            [this](const std::vector<u32>& cameras) { m_viewport->showCutsceneCameras(cameras); });
    connect(m_outliner, &OutlinerPanel::cameraEntered, this, [this](u32 cameraId) {
        const std::shared_ptr<const map::Map>& file = m_context.mapFile();
        const map::MapCamera* camera = file ? exporter::findMapCamera(*file, cameraId) : nullptr;
        if (camera == nullptr || !camera->hasTransform) {
            statusBar()->showMessage(QStringLiteral("This camera carries no position"), 5000);
            return;
        }
        frontViewportTab();
        m_viewport->standInCamera(camera->id, camera->position, camera->forward);
        statusBar()->showMessage(QStringLiteral("Standing in %1").arg(QString::fromStdString(camera->name)), 5000);
    });
}

void MainWindow::buildStatusBar()
{
    m_status = new QLabel(QStringLiteral("Ready"));
    m_stats = new QLabel;
    m_frameTime = new QLabel;
    m_selectionStatus = new QLabel;
    m_selectionStatus->setToolTip(QStringLiteral("The entities selected on the map: Ctrl+click adds or takes one out, "
                                                 "Shift+click adds, a box over empty ground selects, Esc clears"));
    m_progress = new QProgressBar;
    m_progress->setRange(0, 100);
    m_progress->setMaximumWidth(220);
    m_progress->setVisible(false);
    statusBar()->addWidget(m_status, 1);
    statusBar()->addPermanentWidget(m_selectionStatus);
    statusBar()->addPermanentWidget(m_progress);
    statusBar()->addPermanentWidget(m_frameTime);
    statusBar()->addPermanentWidget(m_stats);
}

void MainWindow::restoreLayout(std::optional<LayoutPreset> startPreset)
{
    QSettings settings;
    restoreGeometry(settings.value(QStringLiteral("mainWindow/geometry")).toByteArray());
    // one restoreState per start-up: Qt keeps a state restored into a hidden
    // window that opens maximized as a copy, to lay it out again on a later
    // resize, and the preset's restoreState right after show() frees the
    // layout items that copy still points at, so the next layout of the window
    // ends in a pure virtual call. The preset replaces every panel of the
    // saved state anyway, so the saved state is not read.
    if (startPreset) {
        log::info("app", "layout preset {} in place of the saved panel layout", presetName(*startPreset));
        return;
    }
    const QByteArray state = settings.value(QStringLiteral("mainWindow/state")).toByteArray();
    const QString fingerprint = settings.value(QStringLiteral("mainWindow/layout")).toString();
    // a blob of another set of panels restores as a window nobody laid out, so
    // it is dropped rather than applied; the default layout above stands
    if (!layoutStateUsable(fingerprint.toStdString(), static_cast<size_t>(state.size()))) {
        if (!state.isEmpty()) {
            log::info("app", "the saved window layout is of another set of panels: taking the default one");
        }
        return;
    }
    if (!restoreState(state)) {
        log::warning("app", "the saved window layout could not be read: taking the default one");
        restoreState(m_defaultState);
    }
}

void MainWindow::saveLayout()
{
    QSettings settings;
    settings.setValue(QStringLiteral("mainWindow/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("mainWindow/state"), saveState());
    settings.setValue(QStringLiteral("mainWindow/layout"), QString::fromStdString(layoutFingerprint()));
}

void MainWindow::applyLayoutPreset(LayoutPreset preset)
{
    // the geometry always comes from the default layout - a preset only
    // decides which panels show and which tab of a group is raised
    restoreState(m_defaultState);
    const std::span<const DockVisibility> decisions = presetDocks(preset);
    for (size_t i = 0; i < m_docks.size(); ++i) {
        QDockWidget* dock = m_docks.at(i);
        const DockVisibility decision = decisions[i];
        dock->setVisible(decision != DockVisibility::Hidden);
        if (decision == DockVisibility::Raised) {
            dock->raise();
        }
    }
    m_status->setText(QStringLiteral("Layout: %1").arg(QString::fromLatin1(presetName(preset))));
}

void MainWindow::resetLayout()
{
    applyLayoutPreset(LayoutPreset::Default);
}

void MainWindow::applyConsole(const QString& settings)
{
    for (const QString& raw : settings.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        if (raw.trimmed().compare(QLatin1String("show"), Qt::CaseInsensitive) == 0) {
            QDockWidget* dock = m_docks.at(static_cast<size_t>(Dock::Console));
            dock->setVisible(true);
            dock->raise();
            break;
        }
    }
    const Result<ConsoleFilter> filter = parseConsoleFilter(settings.toStdString());
    if (!filter) {
        log::error("app", "{}", filter.error().message);
        return;
    }
    m_console->setFilter(*filter);
}

void MainWindow::applySettingsSwitch(const QString& settings)
{
    bool show = false;
    for (const QString& raw : settings.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        if (raw.trimmed().compare(QLatin1String("show"), Qt::CaseInsensitive) == 0) {
            show = true;
            break;
        }
    }
    const Result<SettingsUpdate> update = parseSettingsSwitch(settings.toStdString());
    if (!update) {
        log::error("app", "{}", update.error().message);
        return;
    }
    if (!update->empty()) {
        AppSettings edited = m_context.settings();
        update->applyTo(edited);
        // for this session alone: an automation run must leave the store the
        // way the owner set it
        m_context.applySettings(edited, false);
    }
    if (show) {
        openSettings();
    }
}

void MainWindow::openSettings()
{
    auto* dialog = new SettingsDialog(m_context, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void MainWindow::syncSettings()
{
    const AppSettings& settings = m_context.settings();
    {
        const QSignalBlocker blocker(m_grid); // the menu shows the value, it does not set it again
        m_grid->setChecked(settings.gridVisible);
    }
    m_viewport->setGridVisible(settings.gridVisible);
    for (QAction* action : m_msaaGroup->actions()) {
        action->setChecked(action->data().toInt() == settings.msaaSamples);
    }
    m_viewport->renderer().settings().msaaSamples = settings.msaaSamples;
    m_viewport->setBackground(colorFromHex(settings.background));
    m_viewport->setFlySpeed(settings.flySpeed);
    m_viewport->setFlyLookInvert(render::FlyLookInvert{settings.flyInvertHorizontal, settings.flyInvertVertical});
    m_viewport->update();
}

void MainWindow::openProjectSettings()
{
    if (!m_context.project()) {
        return;
    }
    project::ProjectFile edited = *m_context.project();

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Project Settings"));

    auto* outputDir = new QLineEdit(QString::fromStdWString(edited.outputDir.wstring()));
    outputDir->setToolTip(QStringLiteral("Folder an export writes into by default"));
    QHBoxLayout* outputRow = folderRow(dialog, outputDir);

    QSpinBox* cacheLimit =
        megabytesBox(edited.settings.packCacheLimitMb,
                     QStringLiteral("Resource packs kept decoded in memory before the oldest is evicted"), 64);

    auto* useCache = new QCheckBox(QStringLiteral("Cache the catalog on disk"));
    useCache->setChecked(edited.settings.useCatalogCache);
    useCache->setToolTip(QStringLiteral("Skip re-scanning every pack the next time this project opens"));

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Output folder"), outputRow);
    form->addRow(QStringLiteral("Pack cache limit"), cacheLimit);
    QSpinBox* keptVideo = megabytesBox(edited.settings.keptScenesVideoMb,
                                       QStringLiteral("Video memory the maps and models of tabs out of sight may "
                                                      "keep, so that they come back without a read; 0 keeps none"),
                                       0);
    QSpinBox* keptPrivate =
        megabytesBox(edited.settings.keptScenesPrivateMb,
                     QStringLiteral("Memory of the process the same scenes may keep, with the copy the driver "
                                    "keeps of what they hold on the card; 0 keeps none"),
                     0);
    form->addRow(QStringLiteral("Kept scenes, video card"), keptVideo);
    form->addRow(QStringLiteral("Kept scenes, memory"), keptPrivate);
    form->addRow(QString(), useCache);

    auto* layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(saveOrCancel(dialog));

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    edited.outputDir = std::filesystem::path(outputDir->text().toStdWString());
    edited.settings.packCacheLimitMb = static_cast<u32>(cacheLimit->value());
    edited.settings.useCatalogCache = useCache->isChecked();
    edited.settings.keptScenesVideoMb = static_cast<u32>(keptVideo->value());
    edited.settings.keptScenesPrivateMb = static_cast<u32>(keptPrivate->value());

    if (Status s = edited.save(); !s) {
        QMessageBox::warning(this, QStringLiteral("Project Settings"), QString::fromStdString(s.error().message));
        return;
    }
    m_context.applyProjectSettings(edited);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (!draftsMayGo(tabIds(), QStringLiteral("the application closes"))) {
        event->ignore();
        return;
    }
    if (m_context.edits().dirty()) {
        switch (askAboutUnsavedEdits(m_context.edits().dirtyFiles(), QStringLiteral("the application closes"))) {
        case UnsavedChoice::Save:
            // the window closes once the save has written the files
            event->ignore();
            saveEditsAsModFolder([this]() { close(); });
            return;
        case UnsavedChoice::Discard: m_context.discardAllEdits(); break;
        case UnsavedChoice::Cancel: event->ignore(); return;
        }
    }
    saveLayout();
    m_context.closeProject();
    QMainWindow::closeEvent(event);
}

MainWindow::UnsavedChoice MainWindow::askAboutUnsavedEdits(const std::vector<std::string>& files, const QString& what)
{
    QStringList names;
    for (const std::string& file : files) {
        names << QString::fromStdString(file);
    }
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("Unsaved edits"));
    box.setText(QStringLiteral("%1 %2 edits no mod folder holds, and %3.")
                    .arg(names.join(QStringLiteral(", ")),
                         files.size() == 1 ? QStringLiteral("holds") : QStringLiteral("hold"), what));
    box.setInformativeText(QStringLiteral("Save them as a mod folder first, discard them, or cancel?"));
    QPushButton* save = box.addButton(QStringLiteral("Save as mod folder..."), QMessageBox::AcceptRole);
    save->setToolTip(QStringLiteral("Write the edited files into a folder outside the game, then go on"));
    QPushButton* discard = box.addButton(QStringLiteral("Discard"), QMessageBox::DestructiveRole);
    discard->setToolTip(QStringLiteral("Drop the edits; the files read as installed again"));
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    cancel->setToolTip(QStringLiteral("Keep the edits and stay where you are"));
    box.setDefaultButton(save);
    box.exec();
    if (box.clickedButton() == save) {
        return UnsavedChoice::Save;
    }
    if (box.clickedButton() == discard) {
        return UnsavedChoice::Discard;
    }
    return UnsavedChoice::Cancel;
}

bool MainWindow::saveEditsAsModFolder(std::function<void()> then)
{
    if (!m_context.project() || !m_context.edits().dirty()) {
        return false;
    }
    const QString dir =
        QFileDialog::getExistingDirectory(this, QStringLiteral("Save the edited files as a mod folder"));
    if (dir.isEmpty()) {
        return false;
    }
    const std::filesystem::path folder = file::fromUtf8(dir.toStdString());
    const std::filesystem::path& game = m_context.project()->gameRoot;
    if (file::liesUnder(folder, game)) {
        const QString message =
            QStringLiteral("%1 lies inside the game folder %2; the tool never writes into the game, "
                           "so the mod goes elsewhere and is carried in by hand")
                .arg(dir, QString::fromStdString(file::toUtf8(game)));
        m_status->setText(message);
        m_toasts->push(ToastKind::Error, QStringLiteral("Save as mod folder"), message);
        return false;
    }
    m_afterSave = std::move(then);
    m_context.saveEditsAsMod(folder);
    return true;
}

void MainWindow::closeProjectAsked()
{
    if (!draftsMayGo(tabIds(), QStringLiteral("the project closes"))) {
        return;
    }
    if (m_context.edits().dirty()) {
        switch (askAboutUnsavedEdits(m_context.edits().dirtyFiles(), QStringLiteral("the project closes"))) {
        case UnsavedChoice::Save: saveEditsAsModFolder([this]() { m_context.closeProject(); }); return;
        case UnsavedChoice::Discard: break;
        case UnsavedChoice::Cancel: return;
        }
    }
    m_context.closeProject();
}

void MainWindow::syncEditActions()
{
    if (m_undo == nullptr || m_redo == nullptr) {
        return;
    }
    const QString undo = m_history->undoText();
    const QString redo = m_history->redoText();
    m_undo->setText(undo.isEmpty() ? QStringLiteral("&Undo") : QStringLiteral("&Undo %1").arg(undo));
    m_redo->setText(redo.isEmpty() ? QStringLiteral("&Redo") : QStringLiteral("&Redo %1").arg(redo));
    m_undo->setEnabled(m_history->canUndo());
    m_redo->setEnabled(m_history->canRedo());
    if (m_saveMod != nullptr) {
        m_saveMod->setEnabled(m_context.edits().dirty());
    }
}

void MainWindow::syncEntityActions()
{
    if (m_copyEntity == nullptr) {
        return;
    }
    // nothing edits a document under the line of a tab being read
    const bool reading = m_viewport->readingShown();
    const map::Entity* entity = m_context.mapEntity();
    const bool placed = entity != nullptr && entity->hasTransform && !reading;
    m_copyEntity->setEnabled(placed);
    m_deleteEntity->setEnabled(!m_context.mapSelection().empty() && !reading);
    m_moveEntity->setEnabled(placed);
    if (m_addEntity != nullptr) {
        m_addEntity->setEnabled(m_context.mapFile() != nullptr);
    }
}

namespace {

/// What an entity is called in the dialogs: its script name, its display
/// name, or its id.
QString entityTitle(const map::Entity& entity)
{
    if (!entity.scriptName.empty()) {
        return QString::fromStdString(entity.scriptName);
    }
    if (!entity.displayName.empty()) {
        return QString::fromStdString(entity.displayName);
    }
    return QStringLiteral("entity %1").arg(entity.id);
}

/// "11 scripts, 1 map chunk": the references by kind, in the order of the kinds.
QString referenceCounts(const std::vector<map::EntityReference>& references)
{
    struct Kind
    {
        map::ReferenceKind kind;
        const char* one;
        const char* many;
    };
    static constexpr Kind kKinds[] = {
        {map::ReferenceKind::Script, "script", "scripts"},
        {map::ReferenceKind::MapChunk, "map chunk", "map chunks"},
        {map::ReferenceKind::Target, "spawner that targets it", "spawners that target it"},
        {map::ReferenceKind::Link, "link", "links"},
        {map::ReferenceKind::Member, "member list", "member lists"},
        {map::ReferenceKind::EventScript, "event script", "event scripts"},
        {map::ReferenceKind::Event, "cutscene event", "cutscene events"},
        {map::ReferenceKind::Body, "cutscene body", "cutscene bodies"},
    };
    QStringList parts;
    for (const Kind& kind : kKinds) {
        const auto count = std::count_if(references.begin(), references.end(),
                                         [&kind](const map::EntityReference& r) { return r.kind == kind.kind; });
        if (count > 0) {
            parts << QStringLiteral("%1 %2").arg(count).arg(QLatin1String(count == 1 ? kind.one : kind.many));
        }
    }
    return parts.join(QStringLiteral(", "));
}

/// References listed in the dialog itself; the rest are in its details.
constexpr size_t kListedReferences = 14;

} // namespace

void MainWindow::copySelectedEntity(const std::optional<glm::vec3>& place)
{
    const map::Entity* current = m_context.mapEntity();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const std::optional<glm::vec3> shown = m_viewport->shownEntityPosition();
    if (current == nullptr || !file || !shown) {
        return;
    }
    // each beside itself, one unit along x, on the ground when it stands on
    // it; at a place of the menu the current one there and the others by the
    // same offset over their own ground
    std::vector<std::pair<u32, Vec3>> copies;
    for (const map::Entity* entity : m_context.mapSelectionEntities()) {
        if (!entity->hasTransform) {
            continue;
        }
        const glm::vec3 from = m_viewport->shownPositionOf(*entity);
        const glm::vec3 position =
            place ? (entity->id == current->id ? *place
                                               : render::groupMovedPosition(file->terrain, from, *place - *shown, true))
                  : render::nudgedPosition(file->terrain, from, glm::vec3(1, 0, 0));
        copies.emplace_back(entity->id, Vec3{position.x, position.y, position.z});
    }
    m_context.copyMapEntities(copies);
}

void MainWindow::deleteSelectedEntity()
{
    const std::vector<const map::Entity*> entities = m_context.mapSelectionEntities();
    if (entities.empty()) {
        return;
    }
    std::vector<u32> ids;
    // the references of every entity, under its name when there are several
    std::vector<std::pair<const map::Entity*, std::vector<map::EntityReference>>> named;
    std::vector<map::EntityReference> references;
    // the game walks on the meshes of the pieces present, so a piece taken
    // out leaves no floor; worth a word even when nothing names the piece
    bool structure = false;
    for (const map::Entity* entity : entities) {
        ids.push_back(entity->id);
        std::vector<map::EntityReference> own = m_context.mapReferencesTo(entity->id);
        references.insert(references.end(), own.begin(), own.end());
        if (!own.empty()) {
            named.emplace_back(entity, std::move(own));
        }
        structure = structure || entity->family() == map::EntityFamily::Structure;
    }
    if (references.empty() && !structure) {
        m_context.removeMapEntities(ids);
        return;
    }
    const map::Entity& first = *entities.front();
    QMessageBox box(QMessageBox::Warning, QStringLiteral("Delete entity"),
                    entities.size() == 1
                        ? QStringLiteral("Remove %1 (entity %2) from the map?").arg(entityTitle(first)).arg(first.id)
                        : QStringLiteral("Remove the %1 selected entities from the map?").arg(entities.size()),
                    QMessageBox::NoButton, this);
    QStringList lines;
    if (!references.empty()) {
        lines << QStringLiteral("Referred to by %1. The removal leaves these references as they are:")
                     .arg(referenceCounts(references));
        QStringList all;
        size_t listed = 0;
        for (const auto& [entity, own] : named) {
            if (entities.size() > 1) {
                const QString head = QStringLiteral("%1 (entity %2):").arg(entityTitle(*entity)).arg(entity->id);
                all << head;
                if (listed < kListedReferences) {
                    lines << head;
                }
            }
            for (const map::EntityReference& reference : own) {
                const QString line = QStringLiteral("- %1").arg(QString::fromStdString(reference.what));
                all << line;
                if (listed < kListedReferences) {
                    lines << line;
                }
                ++listed;
            }
        }
        if (references.size() > kListedReferences) {
            lines << QStringLiteral("... and %1 more (Show Details)").arg(references.size() - kListedReferences);
        }
        box.setDetailedText(all.join(QLatin1Char('\n')));
    } else {
        lines << (entities.size() == 1 ? QStringLiteral("Nothing in the map refers to it.")
                                       : QStringLiteral("Nothing in the map refers to them."));
    }
    if (structure) {
        lines << QString()
              << QStringLiteral("A structure piece: the game walks on the meshes of the pieces present, so a removed "
                                "piece leaves no floor where it stood, and the spot may read as a wall in the game.");
    }
    box.setInformativeText(lines.join(QLatin1Char('\n')));
    QPushButton* remove = box.addButton(QStringLiteral("Remove"), QMessageBox::DestructiveRole);
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() == remove) {
        m_context.removeMapEntities(ids);
    }
}

void MainWindow::moveSelectedEntityTo()
{
    const map::Entity* entity = m_context.mapEntity();
    const std::optional<glm::vec3> shown = m_viewport->shownEntityPosition();
    if (entity == nullptr || !shown) {
        return;
    }
    const u32 id = entity->id;
    bool ok = false;
    const QString text = QInputDialog::getText(
        this, QStringLiteral("Move entity to"), QStringLiteral("Position of %1 (x, y, z):").arg(entityTitle(*entity)),
        QLineEdit::Normal,
        QStringLiteral("%1, %2, %3").arg(shown->x, 0, 'g', 9).arg(shown->y, 0, 'g', 9).arg(shown->z, 0, 'g', 9), &ok);
    if (!ok) {
        return;
    }
    const QStringList parts = text.split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts);
    std::array<float, 3> values{};
    bool valid = parts.size() == 3;
    for (int i = 0; valid && i < 3; ++i) {
        values[static_cast<size_t>(i)] = parts[i].toFloat(&valid);
    }
    if (!valid) {
        m_toasts->push(ToastKind::Error, QStringLiteral("Move entity to"),
                       QStringLiteral("\"%1\" is not three numbers x, y, z").arg(text));
        return;
    }
    // the other selected entities by the same delta
    const glm::vec3 target(values[0], values[1], values[2]);
    const glm::vec3 delta = target - *shown;
    std::vector<render::EntityMove> moves{{id, *shown, target}};
    for (const map::Entity* other : m_context.mapSelectionEntities()) {
        if (other->id != id && other->hasTransform) {
            const glm::vec3 from = m_viewport->shownPositionOf(*other);
            moves.push_back({other->id, from, from + delta});
        }
    }
    // the shown place again is no move and no step of the Edit menu
    const std::vector<render::EntityMove> changing = render::changingMoves(moves);
    if (!changing.empty()) {
        m_context.moveMapEntities(changing);
    }
}

DropScene MainWindow::templateDropScene(const QMimeData* mime) const
{
    DropScene scene;
    scene.templateId = templateIdOf(mime);
    scene.mapOpen = m_context.mapFile() != nullptr;
    scene.viewportShown = m_viewport != nullptr && m_viewport->isVisible();
    if (m_viewport != nullptr) {
        const QPoint corner = m_viewport->mapTo(this, QPoint(0, 0));
        scene.viewportCorner = glm::vec2(static_cast<float>(corner.x()), static_cast<float>(corner.y()));
        scene.viewportSize =
            glm::vec2(static_cast<float>(m_viewport->width()), static_cast<float>(m_viewport->height()));
    }
    return scene;
}

void MainWindow::logTemplateDrag(const char* step, const QDropEvent& event, DropRefusal answer)
{
    const bool move = event.type() == QEvent::DragMove;
    if (move && m_lastDragAnswer == answer) {
        return;
    }
    m_lastDragAnswer = move ? std::optional<DropRefusal>(answer) : std::nullopt;
    const std::optional<u32> templateId = templateIdOf(event.mimeData());
    log::debug("app", "template drag {} at {}, {} of the window, template {}, actions {}: {}", step,
               event.position().x(), event.position().y(), templateId ? std::to_string(*templateId) : "none",
               static_cast<int>(event.possibleActions()), dropRefusalText(answer));
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    // taken wherever it enters, over the Assets panel as a rule: the moves and
    // the drop of a drag reach the widget that took its enter and no other
    const DropRefusal answer = enterRefusal(templateDropScene(event->mimeData()));
    logTemplateDrag("enter", *event, answer);
    if (answer == DropRefusal::None) {
        event->acceptProposedAction();
    }
}

void MainWindow::dragMoveEvent(QDragMoveEvent* event)
{
    const glm::vec2 at(static_cast<float>(event->position().x()), static_cast<float>(event->position().y()));
    const DropRefusal answer = dragRefusal(templateDropScene(event->mimeData()), at);
    logTemplateDrag("move", *event, answer);
    if (answer == DropRefusal::None) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void MainWindow::dropEvent(QDropEvent* event)
{
    const DropScene scene = templateDropScene(event->mimeData());
    const glm::vec2 at(static_cast<float>(event->position().x()), static_cast<float>(event->position().y()));
    const std::optional<glm::vec2> local = viewportPointOf(scene, at);
    const std::optional<glm::vec3> ground =
        local && scene.mapOpen ? m_viewport->groundPointAt(QPointF(local->x, local->y)) : std::nullopt;
    // into the group of the selected entity, or BASE
    const DropDecision decision = dropDecision(scene, at, ground, m_context.selectedEntityGroup());
    logTemplateDrag("drop", *event, decision.refusal);
    if (decision.refusal == DropRefusal::NoGround) {
        m_toasts->push(ToastKind::Error, QStringLiteral("Add entity"),
                       QStringLiteral("The template was dropped where the pointer meets no ground"));
    }
    if (decision.refusal != DropRefusal::None) {
        return;
    }
    event->acceptProposedAction();
    const glm::vec3& place = decision.add.position;
    m_context.addMapEntity(decision.add.templateId, Vec3{place.x, place.y, place.z}, decision.add.group);
}

void MainWindow::addEntityFromTemplate()
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file) {
        return;
    }
    const std::shared_ptr<const map::TemplateIndex> templates = m_context.templateIndex();
    if (!templates) {
        m_toasts->push(ToastKind::Error, QStringLiteral("Add entity"),
                       QStringLiteral("The template index of the installation is not built yet"));
        return;
    }
    std::vector<std::string> groups;
    for (const map::EntityGroup& group : file->groups) {
        groups.push_back(group.name);
    }
    const glm::vec3 at = m_viewport->viewCentreOnGround();
    AddEntityDialog dialog(*templates, groups, m_context.selectedEntityGroup(), Vec3{at.x, at.y, at.z}, this);
    if (dialog.exec() != QDialog::Accepted || !dialog.choice()) {
        return;
    }
    const AddEntityDialog::Choice& choice = *dialog.choice();
    m_context.addMapEntity(choice.templateId, choice.position, choice.group);
}

void MainWindow::syncTitle()
{
    setWindowTitle(QString::fromStdString(windowTitleText(m_projectName.toStdString())));
    setWindowModified(m_context.edits().dirty());
}

namespace {

QString textOf(const std::string& text)
{
    return QString::fromStdString(text);
}

QStringList textsOf(const std::vector<std::string>& texts)
{
    QStringList out;
    for (const std::string& text : texts) {
        out << textOf(text);
    }
    return out;
}

QList<EntitySwitch> entitySwitchesOf(const std::vector<std::pair<std::string, std::string>>& moves)
{
    QList<EntitySwitch> out;
    for (const auto& [name, value] : moves) {
        out.append(EntitySwitch{textOf(name), textOf(value)});
    }
    return out;
}

} // namespace

void MainWindow::applySwitches(Switches switches, std::optional<LayoutPreset> preset)
{
    // the switches about the window before the ones about the documents in
    // it, and those before the asset of --open and its edits
    applyWindowSwitches(switches, preset);
    applyDocumentSwitches(switches);
    applyOpenSwitches(switches);
    applyStringSwitches(switches);
}

void MainWindow::applyWindowSwitches(const Switches& switches, std::optional<LayoutPreset> preset)
{
    if (!switches.settings.empty()) {
        applySettingsSwitch(textOf(switches.settings));
    }
    if (preset) {
        applyLayoutPreset(*preset);
    }
    if (!switches.console.empty()) {
        applyConsole(textOf(switches.console));
    }
    if (!switches.overlays.empty()) {
        applyOverlays(textOf(switches.overlays));
    }
    if (!switches.texture.empty()) {
        applyTextureView(textOf(switches.texture));
    }
    if (!switches.material.empty()) {
        m_inspector->applyMaterialSwitch(textOf(switches.material));
    }
    if (!switches.window.empty()) {
        m_window->applySwitch(textOf(switches.window));
    }
    if (!switches.view.empty()) {
        applyCameraView(textOf(switches.view));
    }
    applyMapViewSwitches(switches);
    if (!switches.outliner.empty()) {
        applyOutliner(textOf(switches.outliner));
    }
    if (!switches.script.empty()) {
        applyScript(textOf(switches.script));
    }
    if (!switches.xml.empty()) {
        applyXml(textOf(switches.xml));
    }
}

void MainWindow::applyMapViewSwitches(const Switches& switches)
{
    if (!switches.mapShow.empty()) {
        applyMapShow(textOf(switches.mapShow));
    }
    if (!switches.mapEnvironment.empty()) {
        applyMapEnvironment(textOf(switches.mapEnvironment));
    }
    if (!switches.mapStructureState.empty()) {
        applyMapStructureState(textOf(switches.mapStructureState));
    }
    if (!switches.mapStage.empty()) {
        m_context.setMapStageWhenOpened(map::splitStageNames(switches.mapStage));
    }
    if (!switches.gizmo.empty()) {
        applyGizmoSwitch(textOf(switches.gizmo));
    }
    if (!switches.helperBoxes.empty()) {
        applyHelperBoxesSwitch(textOf(switches.helperBoxes));
    }
    if (!switches.mapInts.empty() || !switches.mapSaveSlot.empty()) {
        applyMapInts(switches.mapSaveSlot, switches.mapInts);
    }
    if (!switches.mapSelect.empty()) {
        applyMapSelect(textOf(switches.mapSelect));
    }
}

void MainWindow::applyDocumentSwitches(Switches& switches)
{
    if (!switches.document.empty()) {
        const QString document = textOf(std::exchange(switches.document, {}));
        // a cutscene takes --play as the seconds to set its clock to, so
        // the switch is not left for an animation of --open
        if (!switches.play.empty() && document.trimmed().startsWith(QStringLiteral("cutscene"), Qt::CaseInsensitive)) {
            applyCutscenePlay(textOf(std::exchange(switches.play, {})));
        }
        showDocument(document);
    }
    if (!switches.quest.empty()) {
        // the Quests document on one quest, the steps run once its links are read
        showDocument(QStringLiteral("quests"));
        m_quests->applySwitch(textOf(switches.quest));
    }
    if (!switches.sound.empty()) {
        applySound(textOf(switches.sound));
    }
    if (!switches.video.empty()) {
        applyVideo(textOf(switches.video));
    }
    if (!switches.lab.empty()) {
        applyLab(textOf(switches.lab));
    }
}

void MainWindow::applyOpenSwitches(Switches& switches)
{
    if (!switches.tab.empty()) {
        // after the document of the last --open, when there is one
        m_tabAfterOpens = !switches.opens.empty();
        applyTabSwitch(textOf(std::exchange(switches.tab, {})));
    }
    if (switches.opens.empty()) {
        if (!switches.exportTo.empty()) {
            log::error("app", "--export needs --open to name what it exports");
        }
        return;
    }
    if (!switches.play.empty()) {
        m_context.playAnimationWhenOpened(textOf(std::exchange(switches.play, {})));
    }
    if (const int part = switches.part ? textOf(*switches.part).toInt() : -1; part >= 0) {
        m_context.selectPartWhenOpened(part);
    }
    // a tab each, the last one in front; the switches act on the last
    std::vector<AssetRef> refs;
    for (const std::string& open : std::exchange(switches.opens, {})) {
        refs.push_back(AssetRef::fromString(open));
    }
    const AssetRef ref = refs.back();
    // before the asset opens, so the switches see it arrive
    applyEditSwitches(ref, textsOf(std::exchange(switches.edits, {})), std::exchange(switches.undo, 0),
                      textOf(std::exchange(switches.saveMod, {})), entitySwitchesOf(std::exchange(switches.moves, {})),
                      textOf(std::exchange(switches.hover, {})));
    if (!switches.exportTo.empty()) {
        applyExportSwitch(ref, std::exchange(switches.exportTo, {}));
    }
    m_context.openAssetsWhenReady(std::move(refs));
}

void MainWindow::applyExportSwitch(const AssetRef& ref, const std::string& value)
{
    const Result<ExportSwitch> parsed = parseExportSwitch(value);
    if (!parsed) {
        log::error("app", "{}", parsed.error().message);
        return;
    }
    // the same overlay order the export dialog follows: the settings' own
    // preset/layout/overwrite, then the fields the switch actually named on
    // top of them
    const AppSettings& settings = m_context.settings();
    exporter::ExportOptions options;
    options.outputDir = file::fromUtf8(parsed->folder);
    options.overwrite = settings.exportOverwrite;
    const std::string presetName = parsed->preset.value_or(settings.exportPreset);
    const exporter::ExportLayout layout = parsed->layout.value_or(settings.exportLayout);
    if (presetName != "Custom") {
        if (const Result<exporter::ExportOptions> withPreset = exporter::applyPreset(presetName, options)) {
            options = *withPreset;
        }
    }
    m_context.exportAssetWhenReady(ref, std::move(options), layout);
}

void MainWindow::applyStringSwitches(Switches& switches)
{
    // strings name their table by the key, so they need no --open
    const bool strings = std::all_of(switches.edits.begin(), switches.edits.end(), [](const std::string& edit) {
        return textOf(edit).trimmed().startsWith(QStringLiteral("text="));
    });
    if (!switches.edits.empty() && switches.moves.empty() && switches.hover.empty() && strings) {
        applyTextEditSwitches(textsOf(std::exchange(switches.edits, {})), std::exchange(switches.undo, 0),
                              textOf(std::exchange(switches.saveMod, {})));
    }
    if (!switches.edits.empty() || switches.undo > 0 || !switches.saveMod.empty() || !switches.moves.empty() ||
        !switches.hover.empty()) {
        log::error("app", "--edit, --add, --select, --box, --drag, --nudge, --rotate, --move-axis, --undo, "
                          "--hover and --save-mod need --open to name the file they edit");
    }
}

void MainWindow::applyEditSwitches(const AssetRef& target, const QStringList& edits, int undo,
                                   const QString& saveFolder, const QList<EntitySwitch>& moves, const QString& hover)
{
    if (edits.isEmpty() && undo <= 0 && saveFolder.isEmpty() && moves.isEmpty() && hover.isEmpty()) {
        return;
    }
    PendingEdits pending;
    pending.target = target;
    pending.edits = edits;
    pending.moves = moves;
    pending.hover = hover;
    pending.undo = undo;
    pending.saveFolder = saveFolder;
    m_pendingEdits = std::move(pending);
    // a map is ready once it is open, a record of a pack once the catalog
    // that names it is
    const auto start = [this]() {
        if (m_pendingEdits && !m_pendingEdits->started) {
            m_pendingEdits->started = true;
            runPendingEdits();
        }
    };
    if (file::extension(target.file) == "omp") {
        connect(
            &m_context, &AppContext::mapOpened, this, [start](const QString&) { start(); }, Qt::SingleShotConnection);
    } else {
        connect(&m_context, &AppContext::catalogReady, this, start, Qt::SingleShotConnection);
    }
}

void MainWindow::applyTextEditSwitches(const QStringList& edits, int undo, const QString& saveFolder)
{
    if (edits.isEmpty() && undo <= 0 && saveFolder.isEmpty()) {
        return;
    }
    PendingEdits pending;
    pending.edits = edits;
    pending.undo = undo;
    pending.saveFolder = saveFolder;
    m_pendingEdits = std::move(pending);
    // a string is found by its key in the tables, so they are read first
    const auto start = [this]() {
        if (m_pendingEdits && !m_pendingEdits->started) {
            m_pendingEdits->started = true;
            runPendingEdits();
        }
    };
    if (m_context.textData()) {
        start();
        return;
    }
    connect(&m_context, &AppContext::textOpened, this, start, Qt::SingleShotConnection);
    m_context.openText();
}

namespace {

/// A move of --drag, --nudge, --rotate or --move-axis as read: the entity, the
/// numbers and, for a turn or a move along an arrow, the axis.
struct EntityMove
{
    uint id = 0;
    std::array<float, 3> values{};
    int axis = -1;
};

/// "<id> dx,dz", "<id> dx,dy,dz", or "<id> x|y|z <degrees or units>"; none when
/// the value does not read.
std::optional<EntityMove> readEntityMove(const EntitySwitch& move)
{
    const bool drag = move.name == QStringLiteral("--drag");
    const bool nudge = move.name == QStringLiteral("--nudge");
    const QStringList words = move.value.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    bool valid = !words.isEmpty();
    EntityMove read;
    read.id = valid ? words[0].toUInt(&valid) : 0;
    if (drag || nudge) {
        const QStringList numbers =
            words.size() == 2 ? words[1].split(QLatin1Char(','), Qt::SkipEmptyParts) : QStringList();
        valid = valid && words.size() == 2 && numbers.size() == (drag ? 2 : 3);
        for (int i = 0; valid && i < numbers.size(); ++i) {
            read.values[static_cast<size_t>(i)] = numbers[i].toFloat(&valid);
        }
    } else {
        valid = valid && words.size() == 3 && words[1].size() == 1;
        read.axis = valid ? static_cast<int>(QStringLiteral("xyz").indexOf(words[1].toLower())) : -1;
        valid = valid && read.axis >= 0;
        read.values[0] = valid ? words[2].toFloat(&valid) : 0.0f;
    }
    if (!valid) {
        return std::nullopt;
    }
    return read;
}

/// What a move switch takes, for the line that refuses one.
const char* expectedMove(const EntitySwitch& move)
{
    return move.name == QStringLiteral("--drag")     ? "\"<id> dx,dz\""
           : move.name == QStringLiteral("--nudge")  ? "\"<id> dx,dy,dz\""
           : move.name == QStringLiteral("--rotate") ? "\"<id> x|y|z degrees\""
                                                     : "\"<id> x|y|z units\"";
}

/// Why a move switch sent nothing.
void logUnsentMove(const EntitySwitch& move, uint id)
{
    const std::string name = move.name.toStdString();
    const std::string text = move.value.toStdString();
    if (move.name == QStringLiteral("--drag") || move.name == QStringLiteral("--nudge")) {
        log::error("app", "{} \"{}\": no placed entity {} to move, or no ground under the pointer", name, text, id);
    } else if (move.name == QStringLiteral("--rotate")) {
        log::error("app",
                   "{} \"{}\": no entity {} with a rotation to turn, its ring edge on from this view, or a "
                   "snap that leaves the turn at nothing",
                   name, text, id);
    } else {
        log::error("app", "{} \"{}\": no placed entity {} to move, or its arrow along the line of sight", name, text,
                   id);
    }
}

} // namespace

void MainWindow::runPendingEdits()
{
    if (!m_pendingEdits || !m_pendingEdits->started) {
        return;
    }
    PendingEdits& pending = *m_pendingEdits;
    if (pending.waiting > 0) {
        --pending.waiting; // the step this call follows has landed
    }
    if (pending.waiting > 0) {
        return;
    }
    if (!pending.edits.isEmpty()) {
        runPendingEdit(pending);
        return;
    }
    if (!pending.moves.isEmpty() && (pending.moves.front().name == QStringLiteral("--select") ||
                                     pending.moves.front().name == QStringLiteral("--box"))) {
        runPendingSelection(pending);
        return;
    }
    if (!pending.moves.isEmpty()) {
        runPendingMove(pending);
        return;
    }
    if (pending.undo > 0) {
        runPendingUndo(pending);
        return;
    }
    if (!pending.hover.isEmpty()) {
        hoverGizmoSwitch(std::exchange(pending.hover, QString()));
    }
    const QString folder = pending.saveFolder;
    m_pendingEdits.reset();
    if (!folder.isEmpty()) {
        m_context.saveEditsAsMod(file::fromUtf8(folder.toStdString()));
    }
    applyPendingTab();
}

void MainWindow::runPendingEdit(PendingEdits& pending)
{
    const QString text = pending.edits.takeFirst();
    Result<lab::EditRequest> request = lab::parseEditRequest(text.toStdString());
    if (!request) {
        log::error("app", "--edit \"{}\": {}", text.toStdString(), request.error().message);
        m_pendingEdits.reset();
        return;
    }
    if (request->kind == lab::EditRequest::Kind::Text) {
        // the file of the table that answers the key, a pack or a .8ld
        const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
        const text::StringTable* table = loaded ? loaded->strings.tableOf(request->key) : nullptr;
        if (table == nullptr) {
            log::error("app", "--edit \"{}\": no table carries the key {}", text.toStdString(), request->key);
            m_pendingEdits.reset();
            return;
        }
        showSingleTab(TabKind::Localization, {});
        m_localization->revealKey(QString::fromStdString(request->key),
                                  text::languageFromName(request->language).value_or(text::Language::English));
        pending.waiting = 1;
        m_context.applyEdit(table->path, std::move(*request));
        return;
    }
    // a texture of the game as a picture is read from the installation
    if (request->picture && !request->picture->loaded() && m_context.project()) {
        lab::TexturePicture picture = *request->picture;
        if (Status read = lab::loadGameTexture(picture, m_context.project()->gameRoot); !read) {
            log::error("app", "--edit \"{}\": {}", text.toStdString(), read.error().message);
            m_pendingEdits.reset();
            return;
        }
        request->picture = std::make_shared<const lab::TexturePicture>(std::move(picture));
    }
    // a slot names a texture of a system pack by its chunk; its name is read there
    if (m_context.project()) {
        if (Status read = lab::loadSlotTexture(*request, m_context.project()->gameRoot); !read) {
            log::error("app", "--edit \"{}\": {}", text.toStdString(), read.error().message);
            m_pendingEdits.reset();
            return;
        }
    }
    // the file of the asset --open names: the map, or the pack of the record
    pending.waiting = 1;
    m_context.applyEdit(pending.target.file, std::move(*request));
}

void MainWindow::runPendingSelection(PendingEdits& pending)
{
    // a selection: no step of the sessions, so the next switch follows at once
    const EntitySwitch select = pending.moves.takeFirst();
    const QStringList parts = select.value.split(QLatin1Char(','), Qt::SkipEmptyParts);
    bool valid = !parts.isEmpty();
    if (select.name == QStringLiteral("--select")) {
        std::vector<u32> ids;
        for (int i = 0; valid && i < parts.size(); ++i) {
            ids.push_back(parts[i].trimmed().toUInt(&valid));
        }
        if (valid) {
            m_context.selectMapEntities(ids, false, ids.front());
            log::info("app", "--select: {} of {} entities selected", m_context.mapSelection().size(), ids.size());
        }
    } else {
        std::array<qreal, 4> corners{};
        valid = parts.size() == 4;
        for (int i = 0; valid && i < 4; ++i) {
            corners[static_cast<size_t>(i)] = parts[i].trimmed().toDouble(&valid);
        }
        if (valid) {
            m_viewport->selectByBox(QPointF(corners[0], corners[1]), QPointF(corners[2], corners[3]), false);
            log::info("app", "--box: {} entities selected", m_context.mapSelection().size());
        }
    }
    if (!valid) {
        log::error("app", "{} \"{}\": expected {}", select.name.toStdString(), select.value.toStdString(),
                   select.name == QStringLiteral("--select") ? "\"<id>,<id>,...\"" : "\"x0,y0,x1,y1\"");
        m_pendingEdits.reset();
        return;
    }
    runPendingEdits();
}

void MainWindow::runPendingMove(PendingEdits& pending)
{
    const EntitySwitch move = pending.moves.takeFirst();
    const std::optional<EntityMove> read = readEntityMove(move);
    if (!read) {
        log::error("app", "{} \"{}\": expected {}", move.name.toStdString(), move.value.toStdString(),
                   expectedMove(move));
        m_pendingEdits.reset();
        return;
    }
    // an entity of the selection becomes its current one and the move
    // takes the whole selection; any other is selected alone
    const std::vector<u32> selection = m_context.mapSelection();
    if (std::find(selection.begin(), selection.end(), read->id) != selection.end()) {
        m_context.selectMapEntities(selection, false, read->id);
    } else {
        m_context.selectMapEntityById(read->id);
    }
    // the pointer has to see the entity: the camera frames it first
    m_viewport->frameSelectedEntity();
    bool sent = false;
    if (move.name == QStringLiteral("--drag")) {
        sent = m_viewport->dragSelectedEntityBy(read->values[0], read->values[1]);
    } else if (move.name == QStringLiteral("--nudge")) {
        sent = m_viewport->nudgeSelectedEntity(glm::vec3(read->values[0], read->values[1], read->values[2]));
    } else if (move.name == QStringLiteral("--rotate")) {
        sent = m_viewport->turnSelectedEntityBy(read->axis, read->values[0]);
    } else {
        sent = m_viewport->moveSelectedEntityAlong(read->axis, read->values[0]);
    }
    if (!sent) {
        logUnsentMove(move, read->id);
        m_pendingEdits.reset();
        return;
    }
    pending.waiting = 1;
}

void MainWindow::runPendingUndo(PendingEdits& pending)
{
    if (!m_history->canUndo()) {
        log::error("app", "--undo: the Edit menu has nothing to take back");
        m_pendingEdits.reset();
        return;
    }
    --pending.undo;
    pending.waiting = 1;
    m_undo->trigger();
}

void MainWindow::hoverGizmoSwitch(const QString& value)
{
    // "<id> <handle>"
    const QStringList words = value.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    bool valid = words.size() == 2;
    const uint id = valid ? words[0].toUInt(&valid) : 0;
    const std::optional<render::GizmoHandle> handle =
        valid ? render::gizmoHandleOf(words[1].toStdString()) : std::nullopt;
    if (!valid || !handle || *handle == render::GizmoHandle::None) {
        log::error("app", "--hover \"{}\": expected \"<id> move-x|move-y|move-z|rotate-x|rotate-y|rotate-z|centre\"",
                   value.toStdString());
        return;
    }
    m_context.selectMapEntityById(id);
    m_viewport->frameSelectedEntity();
    // where the pointer takes each handle, in the logical pixels of the
    // viewport and of the client area of the window, for a click from outside
    for (const render::GizmoHandle each :
         {render::GizmoHandle::MoveX, render::GizmoHandle::MoveY, render::GizmoHandle::MoveZ,
          render::GizmoHandle::RotateX, render::GizmoHandle::RotateY, render::GizmoHandle::RotateZ,
          render::GizmoHandle::Centre}) {
        const std::string label(render::gizmoHandleName(each));
        if (const std::optional<QPointF> point = m_viewport->gizmoHandlePoint(each)) {
            const QPoint client = m_viewport->mapTo(this, point->toPoint());
            log::info("app", "gizmo of entity {}: {} at {}, {} of the viewport, {}, {} of the window (scale {})", id,
                      label, qRound(point->x()), qRound(point->y()), client.x(), client.y(), devicePixelRatioF());
        } else {
            log::info("app", "gizmo of entity {}: {} cannot be taken from this view", id, label);
        }
    }
    const std::optional<QPointF> point = m_viewport->gizmoHandlePoint(*handle);
    if (!point) {
        log::error("app",
                   "--hover \"{}\": the handle cannot be taken from this view, or no placed entity {} is selected",
                   value.toStdString(), id);
        return;
    }
    m_viewport->hoverGizmo(*point);
}

} // namespace th::app
