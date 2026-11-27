// The tabs over the centre of the main window: the strip, the documents its
// tabs hold in the viewers, the state a tab keeps while another document has
// its viewer, and what an open asked for anywhere makes of the tabs.

#include "app_context.hpp"
#include "lab_document.hpp"
#include "localization_document.hpp"
#include "main_window.hpp"
#include "media_part.hpp"
#include "panels/cutscene_panel.hpp"
#include "panels/map_panel.hpp"
#include "quest_document.hpp"
#include "script_document.hpp"
#include "sound_document.hpp"
#include "tables_document.hpp"
#include "texture_document.hpp"
#include "video_document.hpp"
#include "viewport_widget.hpp"
#include "window_document.hpp"
#include "xml_document.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/lab/script_edit.hpp>

#include <QAction>
#include <QEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>
#include <functional>
#include <utility>

namespace th::app {
namespace {

/// Closes the tab under the pointer when the middle button is let go over it.
class MiddleClose : public QObject
{
public:
    MiddleClose(QTabBar* bar, std::function<void(int)> close) : QObject(bar), m_bar(bar), m_close(std::move(close))
    {
        bar->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == m_bar && event->type() == QEvent::MouseButtonRelease) {
            const auto* mouse = static_cast<const QMouseEvent*>(event);
            const int index = m_bar->tabAt(mouse->position().toPoint());
            if (mouse->button() == Qt::MiddleButton && index >= 0) {
                m_close(index);
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QTabBar* m_bar;
    std::function<void(int)> m_close;
};

/// The title of a tab as its label draws it: the preview in italics, a tab
/// whose file holds unsaved edits marked. A label rather than the text of the
/// tab, because a tab bar sets one font for every tab.
QLabel* tabLabel(const DocumentTab& tab, const std::string& title)
{
    QString text = QString::fromStdString(title).toHtmlEscaped();
    if (tab.dirty) {
        text += QStringLiteral(" *");
    }
    if (!tab.kept) {
        text = QStringLiteral("<i>%1</i>").arg(text);
    }
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::RichText);
    // the press, the drag and the double click belong to the tab under it
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    return label;
}

QString tabTip(const DocumentTab& tab)
{
    QString tip;
    switch (tab.kind) {
    case TabKind::Asset: {
        const size_t bar = tab.key.find('|');
        tip = QStringLiteral("File: %1").arg(QString::fromStdString(tab.key.substr(0, bar)));
        if (bar != std::string::npos && bar + 1 < tab.key.size()) {
            tip += QStringLiteral("\nChunk: %1").arg(QString::fromStdString(tab.key.substr(bar + 1)));
        }
        break;
    }
    case TabKind::Localization: tip = QStringLiteral("Every string table of the installation"); break;
    case TabKind::Quests: tip = QStringLiteral("The quests of the campaign"); break;
    case TabKind::Tables: tip = QStringLiteral("The data tables of System.psp, items 60 to 91"); break;
    case TabKind::Lab: tip = QStringLiteral("Bytes and structure of %1").arg(QString::fromStdString(tab.file)); break;
    }
    if (tab.dirty) {
        tip += QStringLiteral("\nIts file holds unsaved edits, kept in its session");
    }
    if (!tab.kept) {
        tip += QStringLiteral("\nPreview: the next asset opened by browsing takes its place; a double click keeps it");
    }
    return tip;
}

const char* singleName(TabKind kind)
{
    switch (kind) {
    case TabKind::Localization: return "Localization";
    case TabKind::Quests: return "Quests";
    case TabKind::Tables: return "System Tables";
    case TabKind::Lab: return "Format Lab";
    case TabKind::Asset: break;
    }
    return "";
}

} // namespace

QWidget* MainWindow::buildTabStrip()
{
    m_tabBar = new QTabBar;
    m_tabBar->setObjectName(QStringLiteral("documentTabs"));
    m_tabBar->setDocumentMode(true);
    m_tabBar->setTabsClosable(true);
    m_tabBar->setMovable(true);
    m_tabBar->setUsesScrollButtons(true);
    m_tabBar->setExpanding(false);
    m_tabBar->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tabBar->setVisible(false);
    const auto idAt = [this](int index) { return static_cast<std::uint64_t>(m_tabBar->tabData(index).toULongLong()); };
    connect(m_tabBar, &QTabBar::currentChanged, this, [this, idAt](int index) {
        if (index >= 0) {
            activateTab(idAt(index));
        }
    });
    connect(m_tabBar, &QTabBar::tabCloseRequested, this, [this, idAt](int index) { closeTab(idAt(index)); });
    connect(m_tabBar, &QTabBar::tabMoved, this,
            [this](int from, int to) { m_tabs.move(static_cast<size_t>(from), static_cast<size_t>(to)); });
    connect(m_tabBar, &QTabBar::tabBarDoubleClicked, this, [this, idAt](int index) {
        if (index >= 0 && m_tabs.keep(idAt(index))) {
            syncTabStrip();
        }
    });
    connect(m_tabBar, &QWidget::customContextMenuRequested, this, &MainWindow::showTabMenu);
    new MiddleClose(m_tabBar, [this, idAt](int index) { closeTab(idAt(index)); });

    auto* centre = new QWidget;
    auto* layout = new QVBoxLayout(centre);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_tabBar);
    layout->addWidget(m_centre, 1);
    return centre;
}

void MainWindow::connectTabs()
{
    m_context.setOpenRouter([this](const AssetRef& ref, TabUse use) { return routeOpen(ref, use); });
    connect(&m_context, &AppContext::documentLeaving, this, &MainWindow::documentLeaving);
    connect(m_viewport, &ViewportWidget::wholeFrameDrawn, this, &MainWindow::viewportFramed);
    // a scene is kept for a tab of the strip alone
    m_context.keptScenes().setWanted(
        [this](const std::string& key) { return m_tabs.find(TabKind::Asset, key) != nullptr; });
    // a document that fails to open again closes its tab; the failure itself
    // was said by the handlers connected before these
    connect(&m_context, &AppContext::modelFailed, this, [this]() { documentFailed(Viewer::Viewport); });
    connect(&m_context, &AppContext::mapFailed, this, [this]() { documentFailed(Viewer::Viewport); });
    // a read cancelled closes its tab as one that failed: no reading line stays
    // over the viewport, and the tab beside it, or the empty centre, comes up
    connect(&m_context, &AppContext::viewportReadCancelled, this, [this](const QString& name) {
        documentFailed(Viewer::Viewport);
        statusBar()->showMessage(QStringLiteral("The read of %1 was cancelled; its tab closed").arg(name), 8000);
    });
    connect(&m_context, &AppContext::textureFailed, this, [this]() { documentFailed(Viewer::Texture); });
    connect(&m_context, &AppContext::soundFailed, this, [this]() { documentFailed(Viewer::Sound); });
    connect(&m_context, &AppContext::actionFailed, this, [this]() { documentFailed(Viewer::Sound); });
    connect(&m_context, &AppContext::videoFailed, this, [this]() { documentFailed(Viewer::Video); });
    connect(&m_context, &AppContext::windowFailed, this, [this]() { documentFailed(Viewer::Window); });
    connect(&m_context, &AppContext::scriptFailed, this, [this]() { documentFailed(Viewer::Script); });
    connect(&m_context, &AppContext::xmlFailed, this, [this]() { documentFailed(Viewer::Xml); });
    connect(&m_context, &AppContext::editsChanged, this, [this]() {
        m_tabs.setDirtyFiles(m_context.edits().dirtyFiles());
        syncTabStrip();
    });
    connect(&m_context, &AppContext::projectClosed, this, [this]() {
        // the context has closed every document by now
        m_tabs.closeAll();
        m_tabRecords.clear();
        m_reading.clear();
        m_restoring.clear();
        syncReadingView();
        syncTabStrip();
        m_centre->setCurrentWidget(m_viewport);
    });
}

std::optional<MainWindow::TabTarget> MainWindow::tabTarget(const AssetRef& asked) const
{
    TabTarget target;
    target.ref = asked;
    if (AppContext::isScriptRef(asked)) {
        // a chunk named by a walk goes by what the listing calls it; the walk
        // stands in the tooltip, which names the key
        target.viewer = Viewer::Script;
        const std::string selector = asked.chunk.substr(AppContext::kScriptChunkPrefix.size());
        const std::string named = lab::walkName(selector);
        target.document.name = shortTabName(named.empty() ? selector : named);
    } else if (AppContext::isXmlRef(asked)) {
        target.viewer = Viewer::Xml;
        const size_t colon = asked.chunk.find(':');
        target.document.name = "XML of " + file::toUtf8(asked.file.filename()) +
                               (colon == std::string::npos ? std::string() : " " + asked.chunk.substr(colon + 1));
    } else if (!assetTarget(asked, target)) {
        return std::nullopt;
    }
    target.document.kind = TabKind::Asset;
    target.document.key = target.ref.toString();
    target.document.file = m_context.editKey(target.ref.file);
    return target;
}

bool MainWindow::assetTarget(const AssetRef& asked, TabTarget& target) const
{
    const project::Catalog* catalog = m_context.catalog();
    if (catalog == nullptr) {
        return false; // the part holds it until the catalog comes, and a tab with it
    }
    if (const project::AssetEntry* entry = catalog->find(asked)) {
        const std::optional<Viewer> viewer = viewerOf(entry->kind);
        if (!viewer) {
            return false; // a kind no document reads: the inspector describes it
        }
        target.viewer = *viewer;
        target.ref = catalog->refOf(*entry);
        target.document.name = entry->name;
        return true;
    }
    // a texture added by an edit session, which the catalog does not list
    if (!asked.chunk.empty() && asked.kind == AssetKind::Texture) {
        target.viewer = Viewer::Texture;
        target.document.name = asked.name;
        return true;
    }
    // a loose audio or video file, catalogued or not
    if (!asked.chunk.empty()) {
        return false;
    }
    if (MediaPart::namesSoundFile(asked.file)) {
        target.viewer = Viewer::Sound;
    } else if (MediaPart::namesVideoFile(asked.file)) {
        target.viewer = Viewer::Video;
    } else {
        return false;
    }
    target.document.name = file::toUtf8(asked.file.filename());
    return true;
}

bool MainWindow::routeOpen(const AssetRef& ref, TabUse use)
{
    const std::optional<TabTarget> target = tabTarget(ref);
    if (!target) {
        return true; // no tab shows it: the context reads it, or says why it does not
    }
    noteFrontStatus();
    const TabOpening opening = m_tabs.open(target->document, use);
    if (opening.dropped) {
        // the preview taken over lets its document go, unless the new one
        // replaces it in the same viewer anyway
        const auto dropped = m_tabRecords.find(*opening.dropped);
        if (dropped != m_tabRecords.end() && dropped->second.viewer != target->viewer) {
            closeTabDocument(*opening.dropped);
        }
        m_tabRecords.erase(*opening.dropped);
    }
    TabRecord& record = m_tabRecords[opening.id];
    record.viewer = target->viewer;
    record.ref = target->ref;
    syncTabStrip();
    if (use == TabUse::Parked || showHeldTab(opening.id)) {
        return false;
    }
    return beginRead(opening.id);
}

void MainWindow::showSingleTab(TabKind kind, std::string file)
{
    noteFrontStatus();
    const TabOpening opening = m_tabs.open(TabDocument{kind, {}, singleName(kind), std::move(file)}, TabUse::Kept);
    syncTabStrip();
    m_centre->setCurrentWidget(singlePage(kind));
    showTabStatus(*m_tabs.find(opening.id));
}

QWidget* MainWindow::singlePage(TabKind kind) const
{
    switch (kind) {
    case TabKind::Localization: return m_localization;
    case TabKind::Quests: return m_quests;
    case TabKind::Tables: return m_tables;
    case TabKind::Lab: return m_lab;
    case TabKind::Asset: break;
    }
    return m_viewport;
}

QWidget* MainWindow::pageOf(Viewer viewer) const
{
    switch (viewer) {
    case Viewer::Viewport: return m_viewport;
    case Viewer::Texture: return m_texture;
    case Viewer::Sound: return m_sound;
    case Viewer::Video: return m_video;
    case Viewer::Window: return m_window;
    case Viewer::Script: return m_script;
    case Viewer::Xml: return m_xml;
    }
    return m_viewport;
}

void MainWindow::activateTab(std::uint64_t id)
{
    const std::optional<std::uint64_t> front = m_tabs.front();
    if (front == id || m_tabs.find(id) == nullptr) {
        return;
    }
    noteFrontStatus();
    const auto record = m_tabRecords.find(id);
    m_switch.tab.reset();
    if (record != m_tabRecords.end() && record->second.viewer == Viewer::Viewport) {
        m_switch.clock.start();
        m_switch.tab = id;
        m_switch.read = false;
    }
    if (m_tabs.bringToFront(id)) {
        syncTabStrip();
        showFrontTab();
    }
    syncReadingView();
}

void MainWindow::syncReadingView()
{
    const auto reading = m_reading.find(Viewer::Viewport);
    const bool waits = reading != m_reading.end() && m_tabs.front() == reading->second;
    m_viewport->showReading(waits ? QString::fromStdString(m_tabs.title(reading->second)) : QString());
    if (waits) {
        m_centre->setCurrentWidget(m_viewport); // not the page of the tab before under this title
        m_status->clear();                      // nor the line of the document before
    }
    syncEntityActions();
}

void MainWindow::clickTab(size_t place)
{
    if (place < m_tabs.tabs().size()) {
        activateTab(m_tabs.tabs()[place].id);
    }
}

void MainWindow::viewportFramed(double uploadMs, unsigned slices)
{
    const std::optional<std::uint64_t> tab = m_switch.tab;
    const auto record = tab ? m_tabRecords.find(*tab) : m_tabRecords.end();
    if (record == m_tabRecords.end() || m_tabs.front() != tab) {
        m_switch.tab.reset();
        return;
    }
    if (!holdsDocument(record->second)) {
        return; // the frame of the viewport emptied for the document on its way
    }
    m_switch.tab.reset();
    const double totalMs = static_cast<double>(m_switch.clock.nsecsElapsed()) / 1.0e6;
    const ReadTimes read = m_switch.read ? m_context.viewportReadTimes() : ReadTimes{};
    const auto ms = [](double value) { return std::llround(value); };
    log::info("tabs",
              "{} in front in {} ms to the whole frame: read {}, build {}, upload {} in {} slices, the rest {}; {}",
              record->second.ref.name, ms(totalMs), ms(read.readMs), ms(read.buildMs), ms(uploadMs), slices,
              ms(totalMs - read.readMs - read.buildMs - uploadMs),
              !m_switch.read ? "held by the viewport"
              : read.kept    ? "kept"
                             : "read again");
    emit tabBackDrawn();
}

void MainWindow::stepTab(int step)
{
    const std::optional<std::uint64_t> front = m_tabs.front();
    if (const std::optional<std::uint64_t> next = front ? m_tabs.neighbour(*front, step) : std::nullopt) {
        activateTab(*next);
    }
}

void MainWindow::showFrontTab()
{
    const std::optional<std::uint64_t> front = m_tabs.front();
    const DocumentTab* tab = front ? m_tabs.find(*front) : nullptr;
    if (tab == nullptr) {
        // no tab left: the centre is the empty viewport, the line and the
        // Inspector name nothing, as after the project closes; a message over
        // it (the edits that stay) runs out on its own
        closeUntabbedDocuments();
        m_centre->setCurrentWidget(m_viewport);
        m_status->clear();
        m_context.select(nullptr);
        m_heldEntry.reset();
        return;
    }
    if (tab->kind != TabKind::Asset) {
        // the documents with one tab keep their state in their widget
        m_centre->setCurrentWidget(singlePage(tab->kind));
        showTabStatus(*tab);
        return;
    }
    if (!showHeldTab(tab->id) && beginRead(tab->id)) {
        m_context.readAsset(m_tabRecords.at(tab->id).ref);
    }
}

bool MainWindow::holdsDocument(const TabRecord& record) const
{
    const AssetRef& ref = record.ref;
    switch (record.viewer) {
    case Viewer::Viewport: return m_context.mapRef() == ref || m_context.modelRef() == ref;
    case Viewer::Texture: return m_context.textureRef() == ref;
    case Viewer::Sound:
        // a listed action holds the document; a sound alone holds it when no
        // action is listed above it
        return m_sound->showsAction() ? m_context.actionRef() == ref : m_context.soundRef() == ref;
    case Viewer::Video: return m_context.videoRef() == ref;
    case Viewer::Window: return m_context.windowRef() == ref;
    case Viewer::Script: return m_context.script() && m_context.script()->ref == ref;
    case Viewer::Xml: return m_context.xml() && m_context.xml()->ref == ref;
    }
    return false;
}

bool MainWindow::showHeldTab(std::uint64_t id)
{
    const TabRecord& record = m_tabRecords.at(id);
    // a sound a listed action plays is shown alone, without the action
    if (record.viewer == Viewer::Sound && m_sound->showsAction() && m_context.soundRef() == record.ref &&
        m_context.actionRef() != record.ref) {
        m_context.closeAction();
    }
    if (!holdsDocument(record)) {
        return false;
    }
    if (const auto reading = m_reading.find(record.viewer); reading != m_reading.end() && reading->second != id) {
        // another document was on its way to this viewer: the one it holds stays
        m_context.cancelOpen(record.viewer);
        m_reading.erase(reading);
        if (m_restoring.erase(record.viewer) > 0) {
            dropWishes(record.viewer);
        }
    }
    syncReadingView();
    m_centre->setCurrentWidget(pageOf(record.viewer));
    selectTabAsset(record.ref);
    showTabStatus(*m_tabs.find(id));
    if (record.viewer == Viewer::Viewport && m_switch.tab == id) {
        m_viewport->reportWholeFrame();
    }
    // the pictures of a pack it drew changed while its tab stood behind
    if (record.viewer == Viewer::Viewport && m_pictureFollow.fronted(record.ref.toString())) {
        log::info("app", "{}: read again, the pictures of a pack it drew changed behind its tab", record.ref.name);
        m_context.readViewportAgain();
    }
    return true;
}

void MainWindow::noteFrontStatus()
{
    // the line goes back up when the tab comes back without a read
    if (const std::optional<std::uint64_t> front = m_tabs.front()) {
        m_tabs.setStatus(*front, m_status->text().toStdString());
    }
}

void MainWindow::showTabStatus(const DocumentTab& tab)
{
    // a document shown again sends no signal that writes the line of its own
    if (!tab.status.empty()) {
        m_status->setText(QString::fromStdString(tab.status));
    }
}

bool MainWindow::beginRead(std::uint64_t id)
{
    TabRecord& record = m_tabRecords.at(id);
    if (const auto reading = m_reading.find(record.viewer); reading != m_reading.end() && reading->second == id) {
        return false; // on its way already
    }
    if (record.parked) {
        wishState(record.viewer, *record.parked);
        m_restoring[record.viewer] = id;
    } else if (m_restoring.erase(record.viewer) > 0) {
        dropWishes(record.viewer); // the state of the tab read before is not this one's
    }
    m_reading[record.viewer] = id;
    m_switch.read = m_switch.read || m_switch.tab == id;
    syncReadingView();
    return true;
}

void MainWindow::documentArrived(Viewer viewer, const AssetRef& ref)
{
    std::optional<std::uint64_t> id;
    if (const auto reading = m_reading.find(viewer); reading != m_reading.end()) {
        const auto record = m_tabRecords.find(reading->second);
        if (record != m_tabRecords.end() && record->second.ref == ref) {
            id = reading->second;
        }
        m_reading.erase(reading);
    }
    if (const auto restoring = m_restoring.find(viewer); restoring != m_restoring.end()) {
        if (restoring->second != id) {
            dropWishes(viewer); // another document went first: the state was not its
        }
        m_restoring.erase(restoring);
    }
    if (!id) {
        const DocumentTab* tab = m_tabs.find(TabKind::Asset, ref.toString());
        // the sound of a row of a listed action belongs to the tab of the action
        const bool row = viewer == Viewer::Sound && m_sound->showsAction() && m_context.actionRef() != ref;
        if (tab == nullptr || row) {
            return; // a document of no tab: the map a script opened with
        }
        id = tab->id;
    }
    m_tabRecords[*id].parked.reset();
    syncReadingView();
    if (m_tabs.front() == id) {
        m_centre->setCurrentWidget(pageOf(viewer));
        selectTabAsset(ref);
        // after the switches the opened handler applies next
        m_tabAfterOpens = false;
        QTimer::singleShot(0, this, &MainWindow::applyPendingTab);
    }
}

void MainWindow::documentFailed(Viewer viewer)
{
    const auto reading = m_reading.find(viewer);
    if (reading == m_reading.end()) {
        return;
    }
    const std::uint64_t id = reading->second;
    m_reading.erase(reading);
    if (m_restoring.erase(viewer) > 0) {
        dropWishes(viewer);
    }
    syncReadingView();
    closeTab(id);
}

void MainWindow::documentLeaving(Viewer viewer, const AssetRef& ref)
{
    const DocumentTab* tab = m_tabs.find(TabKind::Asset, ref.toString());
    if (tab == nullptr) {
        return;
    }
    if (const auto record = m_tabRecords.find(tab->id); record != m_tabRecords.end()) {
        record->second.parked = captureState(viewer, ref);
    }
}

MainWindow::ParkedState MainWindow::captureState(Viewer viewer, const AssetRef& ref) const
{
    ParkedState parked;
    switch (viewer) {
    case Viewer::Viewport:
        parked.camera = m_viewport->camera();
        if (m_context.mapRef() == ref) {
            parked.state = captureMapState();
        } else {
            parked.state = m_context.modelView();
        }
        break;
    case Viewer::Texture: parked.state = m_texture->viewState(); break;
    case Viewer::Sound: {
        PlaybackState playback = m_sound->playbackState();
        if (m_context.actionRef() == ref) {
            playback.seekSeconds.reset(); // the place of a row's sound is no place of the action
        }
        parked.state = playback;
        break;
    }
    case Viewer::Video: parked.state = m_video->playbackState(); break;
    case Viewer::Window: parked.state = m_window->viewState(); break;
    case Viewer::Script: parked.state = m_script->state(); break;
    case Viewer::Xml: parked.state = m_xml->state(); break;
    }
    return parked;
}

MapState MainWindow::captureMapState() const
{
    MapState state;
    state.selection = m_context.mapSelection();
    const map::Entity* current = m_context.mapEntity();
    state.current = current != nullptr ? current->id : 0;
    state.groups = m_map->filter().groups;
    state.environment = std::max(0, m_map->environmentIndex());
    state.structureState = m_context.mapScene() ? m_context.mapScene()->objects.state : 0;
    if (m_context.mapScene()) {
        state.stage = m_context.mapScene()->objects.stage.scripts;
        state.ints = m_context.mapScene()->objects.stage.ints;
    }
    const AppContext::CutsceneSelection& pick = m_context.cutsceneSelection();
    state.cutscene = CutscenePick{pick.body, pick.track, pick.event};
    return state;
}

void MainWindow::wishState(Viewer viewer, const ParkedState& parked)
{
    switch (viewer) {
    case Viewer::Viewport:
        m_pendingCamera = parked.camera;
        if (const auto* map = std::get_if<MapState>(&parked.state)) {
            m_pendingMapState = *map;
            m_context.setMapStateWhenOpened(map->structureState);
            m_context.setMapStageWhenOpened(map->stage);
            m_context.setMapIntsWhenOpened(map->ints);
        } else if (const auto* model = std::get_if<ModelState>(&parked.state)) {
            m_context.viewModelWhenOpened(*model);
        }
        break;
    case Viewer::Texture:
        if (const auto* texture = std::get_if<TextureState>(&parked.state)) {
            m_texture->wantView(*texture);
        }
        break;
    case Viewer::Sound:
    case Viewer::Video:
        if (const auto* playback = std::get_if<PlaybackState>(&parked.state)) {
            viewer == Viewer::Sound ? m_sound->wantPlayback(*playback) : m_video->wantPlayback(*playback);
        }
        break;
    case Viewer::Window:
        if (const auto* window = std::get_if<WindowState>(&parked.state)) {
            m_window->wantView(*window);
        }
        break;
    case Viewer::Script:
    case Viewer::Xml:
        if (const auto* source = std::get_if<SourceState>(&parked.state)) {
            (viewer == Viewer::Script ? m_pendingScriptState : m_pendingXmlState) = *source;
        }
        break;
    }
}

void MainWindow::dropWishes(Viewer viewer)
{
    switch (viewer) {
    case Viewer::Viewport:
        m_pendingCamera.reset();
        m_pendingMapState.reset();
        m_context.setMapStateWhenOpened(0);
        m_context.setMapStageWhenOpened({});
        m_context.viewModelWhenOpened({});
        break;
    case Viewer::Texture: m_texture->wantView({}); break;
    case Viewer::Sound: m_sound->wantPlayback({}); break;
    case Viewer::Video: m_video->wantPlayback({}); break;
    case Viewer::Window: m_window->wantView({}); break;
    case Viewer::Script: m_pendingScriptState.reset(); break;
    case Viewer::Xml: m_pendingXmlState.reset(); break;
    }
}

void MainWindow::applyPendingMapState()
{
    if (!m_pendingMapState) {
        return;
    }
    const MapState state = *std::exchange(m_pendingMapState, std::nullopt);
    // the switches before the selection: a selection holds shown entities only
    m_map->setGroupsShown(state.groups);
    m_map->setEnvironmentIndex(state.environment);
    if (!state.selection.empty()) {
        m_context.selectMapEntities(state.selection, false, state.current);
    }
    if (state.cutscene.body >= 0) {
        m_cutscenes->pick(state.cutscene);
    }
}

void MainWindow::selectTabAsset(const AssetRef& ref)
{
    const project::Catalog* catalog = m_context.catalog();
    if (const project::AssetEntry* entry = catalog != nullptr ? catalog->find(ref) : nullptr) {
        m_context.select(entry);
        return;
    }
    // a record an edit added is no entry of the catalog: the inspector reads
    // the one the session of its pack holds
    const EditSessions::Session session = catalog != nullptr ? m_context.editSession(ref.file) : nullptr;
    const Result<container::AssetRecord> record =
        session ? session->record(ref.chunk) : Result<container::AssetRecord>(Error("no session"));
    if (!record) {
        return;
    }
    project::AssetEntry held;
    held.kind = ref.kind;
    held.name = record->name;
    held.chunk = record->chunk;
    held.file = ref.file.is_absolute() || !m_context.project() ? ref.file : m_context.project()->gameRoot / ref.file;
    held.flag = record->record.flag;
    held.offset = record->span.offset;
    held.size = record->span.size();
    for (const project::PackSummary& pack : catalog->packs()) {
        held.packId = pack.file == held.file ? pack.packId : held.packId;
    }
    m_heldEntry = std::move(held);
    m_context.select(&*m_heldEntry);
}

QStringList MainWindow::draftTitles(const std::vector<std::uint64_t>& ids) const
{
    QStringList titles;
    for (const std::uint64_t id : ids) {
        const auto record = m_tabRecords.find(id);
        if (record == m_tabRecords.end() || record->second.viewer != Viewer::Script) {
            continue;
        }
        bool typed = false;
        if (holdsDocument(record->second)) {
            typed = m_script->draft().has_value();
        } else if (record->second.parked) {
            const auto* source = std::get_if<SourceState>(&record->second.parked->state);
            typed = source != nullptr && source->draft.has_value();
        }
        if (typed) {
            titles << QString::fromStdString(m_tabs.title(id));
        }
    }
    return titles;
}

bool MainWindow::draftsMayGo(const std::vector<std::uint64_t>& ids, const QString& what)
{
    const QStringList titles = draftTitles(ids);
    if (titles.isEmpty()) {
        return true;
    }
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("Script not applied"));
    box.setText(
        QStringLiteral("The text typed into %1 is not applied, and %2.").arg(titles.join(QStringLiteral(", ")), what));
    box.setInformativeText(QStringLiteral("No session holds it: Apply writes it into the session of its file. Let "
                                          "the text go?"));
    QPushButton* discard = box.addButton(QStringLiteral("Discard"), QMessageBox::DestructiveRole);
    discard->setToolTip(QStringLiteral("Drop the text typed"));
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    cancel->setToolTip(QStringLiteral("Keep the text and stay where you are"));
    box.setDefaultButton(cancel);
    box.exec();
    return box.clickedButton() == discard;
}

std::vector<std::uint64_t> MainWindow::tabIds() const
{
    std::vector<std::uint64_t> ids;
    for (const DocumentTab& tab : m_tabs.tabs()) {
        ids.push_back(tab.id);
    }
    return ids;
}

void MainWindow::keepScriptTab()
{
    const std::shared_ptr<const AppContext::OpenScript>& open = m_context.script();
    const DocumentTab* tab = open ? m_tabs.find(TabKind::Asset, open->ref.toString()) : nullptr;
    if (tab != nullptr && !tab->kept && m_tabs.keep(tab->id)) {
        syncTabStrip();
    }
}

void MainWindow::closeTab(std::uint64_t id)
{
    const DocumentTab* tab = m_tabs.find(id);
    if (tab == nullptr || !draftsMayGo({id}, QStringLiteral("the tab closes"))) {
        return;
    }
    tab = m_tabs.find(id);
    const bool front = m_tabs.front() == id;
    if (tab->dirty) {
        sayEditsStay({tab->file});
    }
    closeTabDocument(id);
    m_tabRecords.erase(id);
    m_tabs.close(id);
    syncTabStrip();
    if (front) {
        showFrontTab();
    }
}

void MainWindow::closeTabsBut(std::optional<std::uint64_t> kept)
{
    std::vector<std::uint64_t> closing = tabIds();
    std::erase(closing, kept.value_or(0));
    if (!draftsMayGo(closing, QStringLiteral("the tabs close"))) {
        return;
    }
    std::vector<std::uint64_t> ids;
    std::vector<std::string> dirty;
    for (const DocumentTab& tab : m_tabs.tabs()) {
        if (tab.id == kept) {
            continue;
        }
        ids.push_back(tab.id);
        if (tab.dirty) {
            dirty.push_back(tab.file);
        }
    }
    for (const std::uint64_t id : ids) {
        closeTabDocument(id);
        m_tabRecords.erase(id);
    }
    if (kept) {
        m_tabs.closeOthers(*kept);
    } else {
        m_tabs.closeAll();
    }
    syncTabStrip();
    if (!dirty.empty()) {
        sayEditsStay(dirty);
    }
    showFrontTab();
}

void MainWindow::closeTabDocument(std::uint64_t id)
{
    const auto found = m_tabRecords.find(id);
    if (found == m_tabRecords.end()) {
        return; // a document with one tab keeps its state in its widget
    }
    const TabRecord& record = found->second;
    if (const auto reading = m_reading.find(record.viewer); reading != m_reading.end() && reading->second == id) {
        m_context.cancelOpen(record.viewer);
        m_reading.erase(reading);
        if (m_restoring.erase(record.viewer) > 0) {
            dropWishes(record.viewer);
        }
        syncReadingView();
    }
    if (record.viewer == Viewer::Viewport) {
        m_context.keptScenes().drop(record.ref.toString());
    }
    if (!holdsDocument(record)) {
        return;
    }
    switch (record.viewer) {
    case Viewer::Viewport: m_context.mapRef() == record.ref ? m_context.closeMap() : m_context.closeModel(); break;
    case Viewer::Texture: m_context.closeTexture(); break;
    case Viewer::Sound:
        // one sound at a time: the one its tab plays goes with it
        if (m_context.actionRef() == record.ref) {
            m_context.closeAction();
        }
        m_context.closeSound();
        break;
    case Viewer::Video: m_context.closeVideo(); break;
    case Viewer::Window: m_context.closeWindow(); break;
    case Viewer::Script: m_context.closeScript(); break;
    case Viewer::Xml: m_context.closeXml(); break;
    }
}

void MainWindow::closeUntabbedDocuments()
{
    m_context.closeMap();
    m_context.closeModel();
    m_context.closeTexture();
    m_context.closeAction();
    m_context.closeSound();
    m_context.closeVideo();
    m_context.closeWindow();
    m_context.closeScript();
    m_context.closeXml();
}

void MainWindow::sayEditsStay(const std::vector<std::string>& files)
{
    QStringList names;
    for (const std::string& file : files) {
        names << QString::fromStdString(file);
    }
    statusBar()->showMessage(QStringLiteral("%1 %2 unsaved edits; they stay in the session until Save as mod folder "
                                            "writes them or the project closes")
                                 .arg(names.join(QStringLiteral(", ")),
                                      files.size() == 1 ? QStringLiteral("holds") : QStringLiteral("hold")),
                             10000);
}

void MainWindow::discardEditsAsked(const std::string& file)
{
    const QString name = QString::fromStdString(file);
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("Discard edits"));
    box.setText(QStringLiteral("Discard the unsaved edits of %1?").arg(name));
    box.setInformativeText(QStringLiteral("The file reads as installed again, and its steps leave the Edit menu; the "
                                          "edits of other files stay."));
    QPushButton* discard = box.addButton(QStringLiteral("Discard"), QMessageBox::DestructiveRole);
    discard->setToolTip(QStringLiteral("Drop the edits of %1").arg(name));
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    cancel->setToolTip(QStringLiteral("Keep the edits"));
    box.setDefaultButton(cancel);
    box.exec();
    if (box.clickedButton() == discard) {
        m_context.discardEdits(file);
        statusBar()->showMessage(QStringLiteral("Discarded the edits of %1; it reads as installed").arg(name), 8000);
    }
}

void MainWindow::syncTabStrip()
{
    // a tab that went without its document closing (a preview taken over)
    // leaves no scene kept behind it
    m_context.keptScenes().dropUnwanted();
    const QSignalBlocker blocker(m_tabBar);
    while (m_tabBar->count() > 0) {
        m_tabBar->removeTab(m_tabBar->count() - 1);
    }
    for (const DocumentTab& tab : m_tabs.tabs()) {
        const int index = m_tabBar->addTab(QString());
        m_tabBar->setTabData(index, QVariant::fromValue(static_cast<qulonglong>(tab.id)));
        m_tabBar->setTabButton(index, QTabBar::LeftSide, tabLabel(tab, m_tabs.title(tab.id)));
        m_tabBar->setTabToolTip(index, tabTip(tab));
        // the tab itself has no text, its label draws the title: the name a
        // screen reader gives the tab is set apart (the buttons of a tab are
        // no children of its item, so the close cross has no name to take)
        m_tabBar->setAccessibleTabName(index, QString::fromStdString(m_tabs.spokenTitle(tab.id)));
    }
    if (const std::optional<std::uint64_t> front = m_tabs.front()) {
        m_tabBar->setCurrentIndex(static_cast<int>(m_tabs.indexOf(*front).value_or(0)));
    }
    m_tabBar->setVisible(!m_tabs.empty());
}

void MainWindow::showTabMenu(const QPoint& at)
{
    const int index = m_tabBar->tabAt(at);
    const std::uint64_t id = index >= 0 ? static_cast<std::uint64_t>(m_tabBar->tabData(index).toULongLong()) : 0;
    const DocumentTab* tab = m_tabs.find(id);
    if (tab == nullptr) {
        return;
    }
    QMenu menu(this);
    QAction* keep = menu.addAction(QStringLiteral("&Keep open"));
    keep->setToolTip(QStringLiteral("The tab stays when another asset is opened by browsing"));
    keep->setEnabled(!tab->kept);
    connect(keep, &QAction::triggered, this, [this, id]() {
        if (m_tabs.keep(id)) {
            syncTabStrip();
        }
    });
    QAction* discard = menu.addAction(QStringLiteral("&Discard edits..."));
    discard->setToolTip(QStringLiteral("Drop the unsaved edits of the file of this tab; it reads as installed again"));
    discard->setEnabled(tab->dirty);
    connect(discard, &QAction::triggered, this, [this, file = tab->file]() { discardEditsAsked(file); });
    menu.addSeparator();
    QAction* close = menu.addAction(QStringLiteral("&Close"));
    close->setToolTip(QStringLiteral("Close this tab; the edits of its file stay in their session"));
    connect(close, &QAction::triggered, this, [this, id]() { closeTab(id); });
    QAction* others = menu.addAction(QStringLiteral("Close &others"));
    others->setToolTip(QStringLiteral("Close every tab but this one"));
    others->setEnabled(m_tabs.tabs().size() > 1);
    connect(others, &QAction::triggered, this, [this, id]() { closeTabsBut(id); });
    QAction* all = menu.addAction(QStringLiteral("Close &all"));
    all->setToolTip(QStringLiteral("Close every tab; the centre shows the empty viewport"));
    connect(all, &QAction::triggered, this, [this]() { closeTabsBut(std::nullopt); });
    menu.exec(m_tabBar->mapToGlobal(at));
}

void MainWindow::frontViewportTab()
{
    const std::optional<AssetRef> held = m_context.mapRef() ? m_context.mapRef() : m_context.modelRef();
    const DocumentTab* tab = held ? m_tabs.find(TabKind::Asset, held->toString()) : nullptr;
    if (tab != nullptr) {
        activateTab(tab->id);
    } else if (held) {
        routeOpen(*held, TabUse::Kept); // a map read with a script gets a tab of its own
    } else {
        m_centre->setCurrentWidget(m_viewport);
    }
}

void MainWindow::applyTabSwitch(const QString& value)
{
    bool number = false;
    const int tab = value.trimmed().toInt(&number);
    if (!number || tab < 1) {
        log::warning("app", "--tab takes the place of a tab in the strip, from 1, not {}", value.toStdString());
        return;
    }
    m_pendingTab = tab;
    QTimer::singleShot(0, this, &MainWindow::applyPendingTab);
}

void MainWindow::applyPendingTab()
{
    if (m_pendingTab == 0 || m_tabAfterOpens || !m_reading.empty() || m_pendingEdits) {
        return; // a document or an edit of the switches is still on its way
    }
    const auto place = static_cast<size_t>(std::exchange(m_pendingTab, 0) - 1);
    if (place >= m_tabs.tabs().size()) {
        log::warning("app", "--tab {}: the strip holds {} tabs", place + 1, m_tabs.tabs().size());
        return;
    }
    activateTab(m_tabs.tabs()[place].id);
}

void MainWindow::frontTabOfFile(const QString& file)
{
    const std::string key = file.toStdString();
    const std::optional<std::uint64_t> front = m_tabs.front();
    const DocumentTab* inFront = front ? m_tabs.find(*front) : nullptr;
    if (inFront != nullptr && inFront->file == key) {
        return;
    }
    if (const DocumentTab* tab = m_tabs.lastUsedOf(key)) {
        activateTab(tab->id);
    }
}

} // namespace th::app
