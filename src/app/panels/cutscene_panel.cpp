#include "cutscene_panel.hpp"

#include "src/app_context.hpp"
#include "src/icons.hpp"
#include "src/sound_player.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/map/map.hpp>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace th::app {
namespace {

/// Roles the place of a row rides in: which body of the map, which of its
/// tracks, which event on it. -1 stands for "this row is not one".
constexpr int kBodyRole = Qt::UserRole;
constexpr int kTrackRole = Qt::UserRole + 1;
constexpr int kEventRole = Qt::UserRole + 2;

int roleOf(const QTreeWidgetItem& item, int role)
{
    const QVariant value = item.data(0, role);
    return value.isValid() ? value.toInt() : -1;
}

QString counted(size_t count)
{
    return QString::fromStdString(str::groupDigits(count));
}

/// "1 track", "13 tracks".
QString plural(size_t count, const QString& one, const QString& many)
{
    return QStringLiteral("%1 %2").arg(counted(count), count == 1 ? one : many);
}

/// What a body row says about itself beside its name.
QString bodySummary(const exporter::CutsceneBodyView& view)
{
    QString text = QStringLiteral("%1, %2").arg(plural(view.tracks, QStringLiteral("track"), QStringLiteral("tracks")),
                                                plural(view.events, QStringLiteral("event"), QStringLiteral("events")));
    if (view.hooks != 0) {
        text += QStringLiteral(", %1").arg(plural(view.hooks, QStringLiteral("hook"), QStringLiteral("hooks")));
    }
    if (view.camera != nullptr) {
        text += QStringLiteral(", camera %1").arg(QString::fromStdString(view.camera->name));
    } else if (!view.unresolved.empty()) {
        text += QStringLiteral(", %1").arg(QString::fromStdString(view.unresolved));
    }
    if (!view.centre.empty()) {
        text += QStringLiteral(", centre %1").arg(QString::fromStdString(view.centre));
    }
    return text;
}

/// The tooltip of an event row: the key of a line and the file that speaks
/// it, which are too long for the column.
QString eventTooltip(const exporter::CutsceneEventView& view)
{
    QString text = QString::fromStdString(view.kind + ": " + view.detail);
    if (!view.textKey.empty()) {
        text += QStringLiteral("\nkey %1").arg(QString::fromStdString(view.textKey));
        text += view.voice.empty() ? QStringLiteral("\nno voice file")
                                   : QStringLiteral("\nvoice %1").arg(QString::fromStdString(view.voice));
    }
    if (view.camera != nullptr) {
        text += QStringLiteral("\nclick to stand the viewport in this camera");
    }
    if (!view.actor.empty()) {
        text += QStringLiteral("\nactor %1").arg(QString::fromStdString(view.actor));
    }
    return text;
}

/// Seconds per step of the time slider.
constexpr float kSliderStep = 0.001f;

/// The tick of the transport: thirty frames a second.
constexpr int kTickMs = 33;

/// Wall time one tick may advance the clock by, so a window that was dragged
/// or hidden resumes where it was instead of jumping ahead.
constexpr qint64 kMaxTickMs = 100;

/// Seconds back from the clock the "fired" line looks for marks.
constexpr float kMarkWindow = 1.0f;

/// Events the transport only marks: what they do happens in the scripts and
/// the animation of the game, which the viewer does not run.
bool marksOnly(u8 recordClass)
{
    switch (recordClass) {
    case map::cutsceneEvent::kScript:
    case map::cutsceneEvent::kSound:
    case map::cutsceneEvent::kAnimation:
    case map::cutsceneEvent::kFace:
    case map::cutsceneEvent::kSpawnMinion:
    case map::cutsceneEvent::kCenter:
    case map::cutsceneEvent::kVideo: return true;
    default: return false;
    }
}

QString shortened(const std::string& text, int limit)
{
    QString out = QString::fromStdString(text);
    if (out.size() > limit) {
        out = out.left(limit) + QStringLiteral("...");
    }
    return out;
}

/// Whether a row or any of its children carries `needle`.
bool matches(QTreeWidgetItem& item, const QString& needle)
{
    if (needle.isEmpty()) {
        return true;
    }
    bool found = false;
    for (int column = 0; column < item.columnCount(); ++column) {
        found = found || item.text(column).contains(needle, Qt::CaseInsensitive);
    }
    for (int i = 0; i < item.childCount(); ++i) {
        // every child is asked, so a hidden one is hidden even when its
        // parent is shown for another child's sake
        found = matches(*item.child(i), needle) || found;
    }
    item.setHidden(!found);
    return found;
}

} // namespace

CutscenePanel::CutscenePanel(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No map open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setWordWrap(true);
    m_placeholder->setAlignment(Qt::AlignHCenter | Qt::AlignTop);

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Find a scene, an event or a line"));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Show only the rows carrying this text: the name of a scene, the label of an "
                                        "event, or what it points at"));

    m_tree = new QTreeWidget;
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({QStringLiteral("Scene"), QStringLiteral("Time"), QStringLiteral("What")});
    m_tree->setAlternatingRowColors(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setStretchLastSection(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->setToolTip(QStringLiteral("Cutscene bodies of the map file: every scene, its tracks and the events on "
                                      "them in the order the editor listed them. Picking a camera event stands the "
                                      "viewport in that camera; picking an event with an actor selects the entity of "
                                      "that script name; a double click on a script event opens its script."));

    m_counts = new QLabel;
    m_counts->setObjectName(QStringLiteral("hint"));
    m_counts->setWordWrap(true);

    m_play = new QToolButton;
    m_play->setText(QStringLiteral("Play"));
    m_play->setIcon(actionIcon("play"));
    m_play->setIconSize(smallIconSize(*this));
    m_play->setToolTip(QStringLiteral("Play or pause the picked scene from the time the slider shows"));
    m_stop = new QToolButton;
    m_stop->setText(QStringLiteral("Stop"));
    m_stop->setIcon(actionIcon("stop"));
    m_stop->setIconSize(smallIconSize(*this));
    m_stop->setToolTip(QStringLiteral("Stop the scene, rewind it and take the subtitle and the fade off the viewport"));
    m_slider = new QSlider(Qt::Horizontal);
    m_slider->setRange(0, 0);
    m_slider->setToolTip(QStringLiteral("Time on the track, from zero to its end point"));
    m_clockText = new QLabel;
    m_clockText->setToolTip(QStringLiteral("Seconds from the start of the track, and its length"));
    m_glide = new QCheckBox(QStringLiteral("Glide"));
    m_glide->setChecked(true);
    m_glide->setToolTip(QStringLiteral(
        "Move the eye from one camera event to the next over the time between them instead of cutting at each. "
        "The files do not say which the game does; most camera events at different times name the camera before "
        "them again, which reads as a hold between keyframes"));

    m_track = new QLabel;
    m_track->setObjectName(QStringLiteral("hint"));
    m_track->setWordWrap(true);
    m_marks = new QLabel;
    m_marks->setObjectName(QStringLiteral("hint"));
    m_marks->setWordWrap(true);
    m_marks->setToolTip(QStringLiteral("Events of the last second that the viewer only marks: scripts, sounds, "
                                       "animations, faces, spawns and videos run in the game, not here"));
    auto* still = new QLabel(QStringLiteral("Actors stand still: their positions over time are not in the files"));
    still->setObjectName(QStringLiteral("hint"));
    still->setWordWrap(true);

    auto* transport = new QHBoxLayout;
    transport->setContentsMargins(0, 0, 0, 0);
    transport->addWidget(m_play);
    transport->addWidget(m_stop);
    transport->addWidget(m_slider, 1);
    transport->addWidget(m_clockText);
    transport->addWidget(m_glide);

    auto* bodyLayout = new QVBoxLayout;
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(4);
    bodyLayout->addWidget(m_search);
    bodyLayout->addWidget(m_tree, 1);
    bodyLayout->addLayout(transport);
    bodyLayout->addWidget(m_track);
    bodyLayout->addWidget(m_marks);
    bodyLayout->addWidget(still);
    bodyLayout->addWidget(m_counts);
    m_body = new QWidget;
    m_body->setLayout(bodyLayout);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);

    connectTree();
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& needle) {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            matches(*m_tree->topLevelItem(i), needle.trimmed());
        }
    });
    connect(&m_context, &AppContext::mapOpened, this, [this](const QString&) { refresh(); });
    connect(&m_context, &AppContext::mapClosed, this, &CutscenePanel::refresh);
    connect(&m_context, &AppContext::projectClosed, this, &CutscenePanel::refresh);
    connect(&m_context, &AppContext::textOpened, this, &CutscenePanel::onTextOpened);
    connect(&m_context, &AppContext::cutsceneSelected, this, &CutscenePanel::onCutsceneSelected);

    m_tick = new QTimer(this);
    m_tick->setTimerType(Qt::PreciseTimer);
    m_tick->setInterval(kTickMs);
    connect(m_tick, &QTimer::timeout, this, &CutscenePanel::onTick);
    m_sound = new SoundPlayer(this);
    m_sound->setLooping(false);
    m_sound->setVolume(m_context.settings().soundVolume);
    connect(&m_context, &AppContext::settingsChanged, this,
            [this]() { m_sound->setVolume(m_context.settings().soundVolume); });
    connect(m_sound, &SoundPlayer::failed, this,
            [](const QString& message) { log::warning("app", "cutscene voice: {}", message.toStdString()); });

    connect(m_play, &QToolButton::clicked, this, [this]() { m_playing ? pause() : play(); });
    connect(m_stop, &QToolButton::clicked, this, &CutscenePanel::stop);
    connect(m_slider, &QSlider::valueChanged, this,
            [this](int value) { setTime(static_cast<float>(value) * kSliderStep, false); });
    connect(m_glide, &QCheckBox::toggled, this, [this]() {
        if (m_shown) {
            showMoment(m_clock.at(m_seconds));
        }
    });

    refresh();
}

void CutscenePanel::connectTree()
{
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &CutscenePanel::onRowSelected);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* row, int) { openEventScript(row); });
}

CutscenePanel::~CutscenePanel()
{
    m_tick->stop();
    m_sound->stop();
}

void CutscenePanel::refresh()
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (m_clockMap && m_clockMap != file) {
        dropClock();
    }
    const bool open = file != nullptr && !file->cutsceneBodies.empty();
    m_placeholder->setText(file ? QStringLiteral("This map carries no cutscene body") : QStringLiteral("No map open"));
    m_placeholder->setVisible(!open);
    m_body->setVisible(open);
    rebuild();
}

void CutscenePanel::rebuild()
{
    m_loading = true;
    m_marked = nullptr;
    m_markedCue = nullptr;
    m_tree->clear();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file) {
        m_counts->clear();
        m_loading = false;
        return;
    }
    const exporter::CutsceneContext context = m_context.cutsceneContext();
    size_t tracks = 0;
    size_t events = 0;
    bool wantsText = false;

    for (size_t b = 0; b < file->cutsceneBodies.size(); ++b) {
        const map::CutsceneBody& body = file->cutsceneBodies[b];
        const exporter::CutsceneBodyView view = exporter::viewCutsceneBody(context, body);
        tracks += view.tracks;
        events += view.events;
        auto* bodyRow = new QTreeWidgetItem(m_tree);
        bodyRow->setText(0, QString::fromStdString(body.name));
        bodyRow->setText(1, QString::fromStdString(exporter::cutsceneSeconds(view.length)));
        bodyRow->setText(2, bodySummary(view));
        bodyRow->setData(0, kBodyRole, static_cast<int>(b));
        bodyRow->setData(0, kTrackRole, -1);
        bodyRow->setData(0, kEventRole, -1);

        for (size_t t = 0; t < body.tracks.size(); ++t) {
            const map::CutsceneTrack& track = body.tracks[t];
            // a body of one track is the usual case; hanging its events
            // straight off the body saves a level that says nothing
            QTreeWidgetItem* parent = bodyRow;
            if (body.tracks.size() > 1) {
                parent = new QTreeWidgetItem(bodyRow);
                QString title =
                    track.title.empty() ? QStringLiteral("track %1").arg(t + 1) : QString::fromStdString(track.title);
                parent->setText(0, title);
                parent->setText(
                    1, QString::fromStdString(exporter::cutsceneSeconds(exporter::cutsceneTrackLength(track))));
                parent->setText(2, track.description.empty()
                                       ? plural(track.events.size(), QStringLiteral("event"), QStringLiteral("events"))
                                       : QString::fromStdString(track.description));
                parent->setData(0, kBodyRole, static_cast<int>(b));
                parent->setData(0, kTrackRole, static_cast<int>(t));
                parent->setData(0, kEventRole, -1);
            } else if (!track.title.empty()) {
                bodyRow->setText(0, QStringLiteral("%1 - %2").arg(QString::fromStdString(body.name),
                                                                  QString::fromStdString(track.title)));
            }

            for (size_t e = 0; e < track.events.size(); ++e) {
                const map::CutsceneEvent& event = track.events[e];
                wantsText = wantsText || event.recordClass == map::cutsceneEvent::kDialogue ||
                            event.recordClass == map::cutsceneEvent::kFace;
                const exporter::CutsceneEventView eventView = exporter::viewCutsceneEvent(context, event);
                auto* row = new QTreeWidgetItem(parent);
                row->setText(0, event.name.empty() ? QString::fromStdString(eventView.kind)
                                                   : QString::fromStdString(event.name));
                row->setText(1, QString::fromStdString(exporter::cutsceneEventTime(event)));
                row->setText(2, QString::fromStdString(eventView.detail));
                row->setToolTip(0, eventTooltip(eventView));
                row->setToolTip(2, eventTooltip(eventView));
                row->setData(0, kBodyRole, static_cast<int>(b));
                row->setData(0, kTrackRole, static_cast<int>(t));
                row->setData(0, kEventRole, static_cast<int>(e));
            }
        }
    }

    QString text = QStringLiteral("%1, %2, %3")
                       .arg(plural(file->cutsceneBodies.size(), QStringLiteral("body"), QStringLiteral("bodies")),
                            plural(tracks, QStringLiteral("track"), QStringLiteral("tracks")),
                            plural(events, QStringLiteral("event"), QStringLiteral("events")));
    if (wantsText && !m_context.textData()) {
        // the lines are keys until the tables are read; reading them opens
        // every pack of the installation, so it is a job of its own
        text += m_context.textLoading() ? QStringLiteral(", reading the string tables...")
                                        : QStringLiteral(", the lines are keys until the string tables are read");
        m_context.openText();
    }
    m_counts->setText(text);

    const AppContext::CutsceneSelection& selection = m_context.cutsceneSelection();
    if (QTreeWidgetItem* row = rowOf(selection.body, selection.track, selection.event); row != nullptr) {
        m_tree->setCurrentItem(row);
    }
    const QString needle = m_search->text().trimmed();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        matches(*m_tree->topLevelItem(i), needle);
    }
    m_loading = false;
    if (m_shown) {
        markRow(m_clock.at(m_seconds).current);
    }
    updateTransport();
}

void CutscenePanel::onTextOpened()
{
    // the keys of the lines become the lines themselves; the pick stays where
    // it is, because rebuild() puts the current row back
    if (m_context.mapFile()) {
        rebuild();
    }
    if (m_shown) {
        showMoment(m_clock.at(m_seconds));
    }
}

void CutscenePanel::onRowSelected()
{
    if (m_loading) {
        return;
    }
    const QTreeWidgetItem* row = m_tree->currentItem();
    if (row == nullptr) {
        m_context.selectCutscene({});
        return;
    }
    AppContext::CutsceneSelection selection;
    selection.body = roleOf(*row, kBodyRole);
    selection.track = roleOf(*row, kTrackRole);
    selection.event = roleOf(*row, kEventRole);
    m_context.selectCutscene(selection);
}

void CutscenePanel::openEventScript(const QTreeWidgetItem* row)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const std::optional<AssetRef>& map = m_context.mapRef();
    const int body = row != nullptr ? roleOf(*row, kBodyRole) : -1;
    const int track = row != nullptr ? roleOf(*row, kTrackRole) : -1;
    const int event = row != nullptr ? roleOf(*row, kEventRole) : -1;
    if (!file || !map || body < 0 || track < 0 || event < 0) {
        return;
    }
    const map::CutsceneEvent& picked = file->cutsceneBodies[static_cast<size_t>(body)]
                                           .tracks[static_cast<size_t>(track)]
                                           .events[static_cast<size_t>(event)];
    if (picked.recordClass != map::cutsceneEvent::kScript || picked.script.bytecode.empty()) {
        return;
    }
    // the walk to the block of the event by the places of the body, the track
    // and the event, which are their places in the file, opened by the
    // selector the listing gives it, so it is the tab the Quests list opens
    const std::string walk = "120/#@" + std::to_string(body) + "/20/#@" + std::to_string(track) + "/34/30/#@" +
                             std::to_string(event) + "/30";
    m_context.openScript(AppContext::scriptRef(map->file, m_context.mapScriptSelector(walk)), TabUse::Step);
}

QTreeWidgetItem* CutscenePanel::rowOf(int body, int track, int event) const
{
    if (body < 0) {
        return nullptr;
    }
    for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it) {
        QTreeWidgetItem* row = *it;
        if (roleOf(*row, kBodyRole) == body && roleOf(*row, kTrackRole) == track && roleOf(*row, kEventRole) == event) {
            return row;
        }
    }
    return nullptr;
}

void CutscenePanel::applySelection(const QString& bodyAndEvent)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file) {
        log::warning("app", "no map open, nothing to pick a cutscene body of");
        return;
    }
    const QString wantedBody = bodyAndEvent.section(QLatin1Char('|'), 0, 0).trimmed();
    const QString wantedEvent = bodyAndEvent.section(QLatin1Char('|'), 1).trimmed();
    const map::CutsceneBody* body = exporter::findCutsceneBody(*file, wantedBody.toStdString());
    if (body == nullptr) {
        log::warning("app", "no cutscene body of the open map is named {}", wantedBody.toStdString());
        return;
    }
    AppContext::CutsceneSelection selection;
    selection.body = static_cast<int>(body - file->cutsceneBodies.data());
    if (!wantedEvent.isEmpty()) {
        bool found = false;
        for (size_t t = 0; t < body->tracks.size() && !found; ++t) {
            const map::CutsceneTrack& track = body->tracks[t];
            for (size_t e = 0; e < track.events.size() && !found; ++e) {
                const bool byIndex =
                    wantedEvent.startsWith(QLatin1Char('#')) && wantedEvent.mid(1).toInt() == static_cast<int>(e) + 1;
                if (byIndex ||
                    QString::fromStdString(track.events[e].name).compare(wantedEvent, Qt::CaseInsensitive) == 0) {
                    selection.track = static_cast<int>(t);
                    selection.event = static_cast<int>(e);
                    found = true;
                }
            }
        }
        if (!found) {
            log::warning("app", "no event of {} is named {}", body->name, wantedEvent.toStdString());
        }
    }
    pick(CutscenePick{selection.body, selection.track, selection.event});
}

void CutscenePanel::pick(const CutscenePick& selection)
{
    m_context.selectCutscene(AppContext::CutsceneSelection{selection.body, selection.track, selection.event});
    if (QTreeWidgetItem* row = rowOf(selection.body, selection.track, selection.event); row != nullptr) {
        for (QTreeWidgetItem* parent = row->parent(); parent != nullptr; parent = parent->parent()) {
            parent->setExpanded(true);
        }
        row->setExpanded(true);
        m_tree->setCurrentItem(row);
        m_tree->scrollToItem(row);
    }
}

void CutscenePanel::onCutsceneSelected()
{
    // another row of the same track leaves the clock where it is; another
    // track or another body is another timeline
    const AppContext::CutsceneSelection& selection = m_context.cutsceneSelection();
    const int track = selection.body < 0 ? -1 : std::max(selection.track, 0);
    if (selection.body != m_clockBody || track != m_clockTrack || m_context.mapFile() != m_clockMap) {
        loadClock();
    }
}

void CutscenePanel::dropClock()
{
    stop();
    m_clock = exporter::CutsceneClock();
    m_voices.clear();
    m_clockMap.reset();
    m_clockBody = -1;
    m_clockTrack = -1;
    updateTransport();
}

void CutscenePanel::loadClock()
{
    dropClock();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const AppContext::CutsceneSelection& selection = m_context.cutsceneSelection();
    if (!file || selection.body < 0 || selection.body >= static_cast<int>(file->cutsceneBodies.size())) {
        return;
    }
    const map::CutsceneBody& body = file->cutsceneBodies[static_cast<size_t>(selection.body)];
    const int track = std::max(selection.track, 0);
    if (track >= static_cast<int>(body.tracks.size())) {
        return; // two bodies of the game wrap no track at all
    }
    m_clockMap = file;
    m_clockBody = selection.body;
    m_clockTrack = track;
    const map::CutsceneTrack& events = body.tracks[static_cast<size_t>(track)];
    const std::filesystem::path root = m_context.cutsceneContext().gameRoot;
    m_voices.assign(events.events.size(), nullptr);
    m_clock = exporter::CutsceneClock(events, file.get(), [&](const map::CutsceneEvent& event) {
        Result<audio::AudioClip> voice = exporter::cutsceneVoice(root, event.subject);
        if (!voice) {
            log::debug("app", "{}", voice.error().message);
            return 0.0f;
        }
        const f32 seconds = static_cast<f32>(voice->durationSeconds());
        m_voices[static_cast<size_t>(&event - events.events.data())] =
            std::make_shared<const audio::AudioClip>(std::move(*voice));
        return seconds;
    });
    updateTransport();
}

void CutscenePanel::play()
{
    if (m_clock.length() <= 0.0f) {
        return;
    }
    if (m_seconds >= m_clock.length()) {
        m_seconds = 0.0f;
    }
    m_playing = true;
    m_speaking = nullptr;
    m_wall.restart();
    m_tick->start();
    setTime(m_seconds, true);
}

void CutscenePanel::pause()
{
    m_playing = false;
    m_tick->stop();
    m_sound->pause();
    // a line picked up again resumes at the clock, not where the sound was
    m_speaking = nullptr;
    updateTransport();
}

void CutscenePanel::stop()
{
    m_playing = false;
    m_tick->stop();
    m_sound->stop();
    m_speaking = nullptr;
    m_seconds = 0.0f;
    if (m_shown) {
        m_shown = false;
        emit frameChanged(CutsceneFrame{});
    }
    markRow(nullptr);
    m_marks->clear();
    updateTransport();
}

void CutscenePanel::seekSeconds(double seconds)
{
    if (m_clockBody < 0) {
        log::warning("app", "no cutscene track is picked, nothing to set the clock of");
        return;
    }
    if (m_playing) {
        pause();
    }
    setTime(static_cast<float>(seconds), false);
}

void CutscenePanel::onTick()
{
    const qint64 elapsed = std::min(m_wall.restart(), kMaxTickMs);
    const float next = m_seconds + static_cast<float>(elapsed) / 1000.0f;
    if (next >= m_clock.length()) {
        setTime(m_clock.length(), true);
        pause();
        return;
    }
    setTime(next, true);
}

void CutscenePanel::setTime(float seconds, bool fire)
{
    if (m_clockBody < 0) {
        return;
    }
    m_seconds = std::clamp(seconds, 0.0f, m_clock.length());
    m_shown = true;
    const exporter::CutsceneMoment moment = m_clock.at(m_seconds);
    if (fire && m_playing && moment.line != m_speaking) {
        // each line speaks once, from where the clock stands in it
        m_speaking = moment.line;
        const std::shared_ptr<const audio::AudioClip> voice =
            moment.line != nullptr ? m_voices[moment.line->index] : nullptr;
        if (voice) {
            m_sound->setClip(voice);
            m_sound->seekSeconds(static_cast<double>(m_seconds - moment.line->start));
            m_sound->play();
        }
    }
    showMoment(moment);
}

void CutscenePanel::showMoment(const exporter::CutsceneMoment& moment)
{
    if (!m_clockMap) {
        return;
    }
    CutsceneFrame frame;
    frame.shown = true;
    const exporter::CutsceneEye eye = exporter::cutsceneEye(*m_clockMap, moment, m_glide->isChecked());
    if (eye.camera != nullptr) {
        frame.hasEye = true;
        frame.cameraId = eye.camera->id;
        frame.position = eye.position;
        frame.forward = eye.forward;
    } else {
        // before the first cut of a track the scene stands in the camera of
        // its body, when it names one
        const map::CutsceneBody& body = m_clockMap->cutsceneBodies[static_cast<size_t>(m_clockBody)];
        const map::MapCamera* camera = exporter::findMapCamera(*m_clockMap, body.cameraId);
        if (camera != nullptr && camera->hasTransform) {
            const Vec3 shake = exporter::cutsceneShakeOffset(moment);
            frame.hasEye = true;
            frame.cameraId = camera->id;
            frame.position = {camera->position.x + shake.x, camera->position.y + shake.y, camera->position.z + shake.z};
            frame.forward = camera->forward;
        }
    }
    frame.cover = moment.cover;
    frame.coverColor =
        QColor(static_cast<int>((moment.coverColor >> 16) & 0xFF), static_cast<int>((moment.coverColor >> 8) & 0xFF),
               static_cast<int>(moment.coverColor & 0xFF));
    const exporter::CutsceneContext context = m_context.cutsceneContext();
    if (moment.line != nullptr) {
        const exporter::CutsceneEventView view = exporter::viewCutsceneEvent(context, *moment.line->event);
        const QString said = QString::fromStdString(view.text.empty() ? view.textKey : view.text);
        frame.line = view.actor.empty() ? said : QStringLiteral("%1: %2").arg(QString::fromStdString(view.actor), said);
    }
    emit frameChanged(frame);

    QStringList marks;
    const float from = std::max(0.0f, moment.time - kMarkWindow);
    for (const exporter::CutsceneCue* cue : m_clock.firedBetween(from, std::nextafter(moment.time, 1e9f))) {
        if (!marksOnly(cue->event->recordClass)) {
            continue;
        }
        const exporter::CutsceneEventView view = exporter::viewCutsceneEvent(context, *cue->event);
        marks << QStringLiteral("%1 %2 %3")
                     .arg(QString::fromStdString(exporter::cutsceneSeconds(cue->start)),
                          QString::fromStdString(view.kind), shortened(view.detail, 48));
    }
    m_marks->setText(marks.isEmpty() ? QString() : QStringLiteral("Fired: %1").arg(marks.join(QStringLiteral("; "))));
    markRow(moment.current);
    updateTransport();
}

void CutscenePanel::markRow(const exporter::CutsceneCue* cue)
{
    if (cue == m_markedCue && (cue == nullptr || m_marked != nullptr)) {
        return;
    }
    if (m_marked != nullptr) {
        for (int column = 0; column < m_tree->columnCount(); ++column) {
            m_marked->setBackground(column, QBrush());
        }
        QFont font = m_marked->font(0);
        font.setBold(false);
        m_marked->setFont(0, font);
    }
    m_markedCue = cue;
    m_marked = cue != nullptr ? rowOf(m_clockBody, m_clockTrack, static_cast<int>(cue->index)) : nullptr;
    if (m_marked == nullptr) {
        return;
    }
    QColor tint = palette().color(QPalette::Highlight);
    tint.setAlpha(90);
    for (int column = 0; column < m_tree->columnCount(); ++column) {
        m_marked->setBackground(column, tint);
    }
    QFont font = m_marked->font(0);
    font.setBold(true);
    m_marked->setFont(0, font);
    m_tree->scrollToItem(m_marked);
}

void CutscenePanel::updateTransport()
{
    const bool loaded = m_clockBody >= 0;
    const float length = m_clock.length();
    m_play->setEnabled(loaded && length > 0.0f);
    m_stop->setEnabled(loaded);
    m_slider->setEnabled(loaded && length > 0.0f);
    m_play->setText(m_playing ? QStringLiteral("Pause") : QStringLiteral("Play"));
    m_play->setIcon(m_playing ? actionIcon("pause") : actionIcon("play"));
    {
        const QSignalBlocker blocker(m_slider);
        m_slider->setRange(0, static_cast<int>(std::lround(length / kSliderStep)));
        m_slider->setValue(static_cast<int>(std::lround(m_seconds / kSliderStep)));
    }
    m_clockText->setText(loaded ? QStringLiteral("%1 / %2 s")
                                      .arg(QString::fromStdString(exporter::cutsceneSeconds(m_seconds)),
                                           QString::fromStdString(exporter::cutsceneSeconds(length)))
                                : QStringLiteral("- s"));
    if (!loaded || !m_clockMap) {
        m_track->setText(QStringLiteral("Pick a scene to play it"));
        return;
    }
    const map::CutsceneBody& body = m_clockMap->cutsceneBodies[static_cast<size_t>(m_clockBody)];
    QString text = QString::fromStdString(body.name);
    if (body.tracks.size() > 1) {
        // what starts a track is not in the files, so one plays at a time
        const map::CutsceneTrack& track = body.tracks[static_cast<size_t>(m_clockTrack)];
        text += QStringLiteral(", track %1 of %2").arg(m_clockTrack + 1).arg(body.tracks.size());
        if (!track.title.empty()) {
            text += QStringLiteral(" %1").arg(QString::fromStdString(track.title));
        }
        text += QStringLiteral("; pick a row of another track to play that one");
    }
    m_track->setText(text);
}

} // namespace th::app
