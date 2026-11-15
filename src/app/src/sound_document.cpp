#include "sound_document.hpp"

#include "app_context.hpp"
#include "icons.hpp"
#include "sound_player.hpp"
#include "waveform_view.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QRandomGenerator>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace th::app {
namespace {

/// Width of the fact column; the waveform takes the rest, as in the texture
/// document.
constexpr int kSideWidth = 260;

/// Steps of the position slider. The clip is mapped onto them rather than
/// onto its frames: a 189 second clip has nine million of those and a slider
/// works in int.
constexpr int kPositionSteps = 2000;

QString timeText(double seconds)
{
    const int whole = static_cast<int>(seconds);
    return QStringLiteral("%1:%2.%3")
        .arg(whole / 60)
        .arg(whole % 60, 2, 10, QLatin1Char('0'))
        .arg(static_cast<int>((seconds - whole) * 10.0));
}

QString numberText(f32 value)
{
    return QString::number(static_cast<double>(value), 'g', 4);
}

/// A value with its spread, "0.85 +- 0.05", or a dash for none.
QString spreadText(const std::optional<f32>& value, const std::optional<f32>& spread)
{
    if (!value) {
        return spread ? QStringLiteral("+- %1").arg(numberText(*spread)) : QStringLiteral("-");
    }
    return spread ? QStringLiteral("%1 +- %2").arg(numberText(*value), numberText(*spread)) : numberText(*value);
}

/// The draws of the two play buttons.
f64 systemDraw()
{
    return QRandomGenerator::global()->generateDouble();
}

/// Columns of the event table of a sound action.
enum EventColumn
{
    kEventId,
    kEventName,
    kEventSound,
    kEventPack,
    kEventVolume,
    kEventPitch,
    kEventDistance
};

} // namespace

SoundDocument::SoundDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_player = new SoundPlayer(this);
    m_waveform = new WaveformView;

    m_title = new QLabel;
    m_title->setWordWrap(true);
    m_title->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));

    m_placeholder = new QLabel(QStringLiteral("No sound open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setWordWrap(true);

    m_info = new QTreeWidget;
    m_info->setHeaderLabels({QStringLiteral("Property"), QStringLiteral("Value")});
    m_info->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_info->header()->setStretchLastSection(true);
    m_info->setRootIsDecorated(false);
    m_info->setAlternatingRowColors(true);

    m_play = new QToolButton;
    m_play->setText(QStringLiteral("Play"));
    m_play->setIcon(actionIcon("play"));
    m_play->setIconSize(smallIconSize(*this));
    m_play->setToolTip(QStringLiteral("Play, or hold the position"));
    m_stop = new QToolButton;
    m_stop->setText(QStringLiteral("Stop"));
    m_stop->setIcon(actionIcon("stop"));
    m_stop->setIconSize(smallIconSize(*this));
    m_stop->setToolTip(QStringLiteral("Stop and rewind"));

    m_position = new QSlider(Qt::Horizontal);
    m_position->setRange(0, kPositionSteps);
    m_position->setToolTip(QStringLiteral("Position in the clip"));

    m_time = new QLabel;
    m_time->setObjectName(QStringLiteral("hint"));
    m_time->setMinimumWidth(120);

    m_loop = new QCheckBox(QStringLiteral("Loop"));
    m_loop->setChecked(false); // as the player starts: a clip plays once
    m_loop->setToolTip(QStringLiteral("Repeat; a clip with sampler loop points repeats those alone"));

    m_volume = new QSlider(Qt::Horizontal);
    m_volume->setRange(0, 100);
    m_volume->setFixedWidth(90);
    m_volume->setToolTip(QStringLiteral("Volume"));
    m_volumeValue = new QLabel;
    m_volumeValue->setObjectName(QStringLiteral("hint"));
    m_volumeValue->setMinimumWidth(36);

    showVolumePercent(m_context.settings().soundVolume);

    // the position slider gets a row of its own under the waveform: side by
    // side with the buttons it would be left with a few dozen pixels
    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(6, 0, 6, 4);
    buttons->addWidget(m_play);
    buttons->addWidget(m_stop);
    buttons->addWidget(m_time);
    buttons->addStretch(1);
    buttons->addWidget(m_loop);
    buttons->addSpacing(12);
    buttons->addWidget(new QLabel(QStringLiteral("Volume")));
    buttons->addWidget(m_volume);
    buttons->addWidget(m_volumeValue);

    auto* centre = new QVBoxLayout;
    centre->setContentsMargins(0, 0, 0, 0);
    centre->setSpacing(2);
    centre->addWidget(m_waveform, 1);
    centre->addWidget(m_position);
    centre->addLayout(buttons);
    auto* centreWidget = new QWidget;
    centreWidget->setLayout(centre);

    // the events of a sound action, above the waveform while one is listed
    m_actionTitle = new QLabel;
    m_actionTitle->setWordWrap(true);
    m_actionTitle->setStyleSheet(QStringLiteral("font-weight: bold;"));
    m_actionValues = new QLabel;
    m_actionValues->setObjectName(QStringLiteral("hint"));
    m_actionValues->setWordWrap(true);
    m_actionValues->setToolTip(QStringLiteral("Fields 40/20, 40/21 and 40/22 of the record; the names come from the "
                                              "property table of the editor, what they do in the game is a guess"));
    m_playVariant = new QToolButton;
    m_playVariant->setText(QStringLiteral("Play variant"));
    m_playVariant->setIcon(actionIcon("play"));
    m_playVariant->setIconSize(smallIconSize(*this));
    m_playVariant->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_playVariant->setToolTip(QStringLiteral("Play one event drawn at random; how the game picks one is unknown"));
    m_playAll = new QToolButton;
    m_playAll->setText(QStringLiteral("Play all"));
    m_playAll->setIcon(actionIcon("play"));
    m_playAll->setIconSize(smallIconSize(*this));
    m_playAll->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_playAll->setToolTip(QStringLiteral("Play every event in order with a pause of NextDelay +- its spread after "
                                         "each sound"));
    m_planState = new QLabel;
    m_planState->setObjectName(QStringLiteral("hint"));
    auto* rules = new QLabel(
        QStringLiteral("Play variant draws an event at random: the game's rule of choice is unknown. Play all waits "
                       "NextDelay +- its spread after each sound, a guess at what the two numbers mean. Volume and "
                       "pitch of an event are shown, not applied."));
    rules->setObjectName(QStringLiteral("hint"));
    rules->setWordWrap(true);

    m_events = new QTreeWidget;
    m_events->setHeaderLabels({QStringLiteral("#"), QStringLiteral("Event"), QStringLiteral("Sound"),
                               QStringLiteral("Pack"), QStringLiteral("Volume"), QStringLiteral("Pitch spread"),
                               QStringLiteral("Distance")});
    m_events->headerItem()->setToolTip(kEventId, QStringLiteral("Id of the event inside the action (field 1)"));
    m_events->headerItem()->setToolTip(kEventSound, QStringLiteral("The sound record the event names (field 70)"));
    m_events->headerItem()->setToolTip(kEventPack, QStringLiteral("The file that holds the sound record"));
    m_events->headerItem()->setToolTip(kEventVolume, QStringLiteral("SFX Volume and its spread (fields 63, 64)"));
    m_events->headerItem()->setToolTip(kEventPitch,
                                       QStringLiteral("SFX Frequency spread (field 62); the frequency itself is "
                                                      "field 61"));
    m_events->headerItem()->setToolTip(kEventDistance, QStringLiteral("SFX Min / Max Distance (fields 65, 66)"));
    m_events->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_events->header()->setStretchLastSection(true);
    m_events->setRootIsDecorated(false);
    m_events->setAlternatingRowColors(true);
    m_events->setUniformRowHeights(true);
    m_events->setToolTip(QStringLiteral("Select a row to open its sound in the player"));

    auto* actionButtons = new QHBoxLayout;
    actionButtons->setContentsMargins(0, 0, 0, 0);
    actionButtons->addWidget(m_playVariant);
    actionButtons->addWidget(m_playAll);
    actionButtons->addSpacing(8);
    actionButtons->addWidget(m_planState, 1);
    auto* actionLayout = new QVBoxLayout;
    actionLayout->setContentsMargins(6, 4, 6, 4);
    actionLayout->setSpacing(4);
    actionLayout->addWidget(m_actionTitle);
    actionLayout->addWidget(m_actionValues);
    actionLayout->addLayout(actionButtons);
    actionLayout->addWidget(rules);
    actionLayout->addWidget(m_events, 1);
    m_actionPanel = new QWidget;
    m_actionPanel->setLayout(actionLayout);
    m_actionPanel->setVisible(false);

    m_split = new QSplitter(Qt::Vertical);
    m_split->setChildrenCollapsible(false);
    m_split->addWidget(m_actionPanel);
    m_split->addWidget(centreWidget);
    m_split->setStretchFactor(0, 1);
    m_split->setStretchFactor(1, 1);

    m_pause = new QTimer(this);
    m_pause->setSingleShot(true);
    m_pause->setTimerType(Qt::PreciseTimer);

    auto* side = new QVBoxLayout;
    side->setContentsMargins(4, 4, 4, 4);
    side->setSpacing(6);
    side->addWidget(m_title);
    side->addWidget(m_placeholder);
    side->addWidget(m_info, 1);
    auto* sideWidget = new QWidget;
    sideWidget->setLayout(side);
    sideWidget->setFixedWidth(kSideWidth);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_split, 1);
    layout->addWidget(sideWidget);

    connectContext();
    connect(m_playVariant, &QToolButton::clicked, this, &SoundDocument::playVariant);
    connect(m_playAll, &QToolButton::clicked, this, &SoundDocument::playAll);
    connect(m_events, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
        if (current == nullptr) {
            return;
        }
        stopPlan(); // a row picked by hand ends a play of the action
        openRow(m_events->indexOfTopLevelItem(current), false);
    });
    connect(m_pause, &QTimer::timeout, this, [this]() {
        if (m_plan != Plan::Pausing || m_step >= m_steps.size()) {
            return;
        }
        m_plan = Plan::Starting;
        const int row = static_cast<int>(m_steps[m_step].event);
        markRow(row);
        showPlanState();
        openRow(row, true);
    });

    connect(m_play, &QToolButton::clicked, this, [this]() {
        stopPlan();
        if (m_player->playing()) {
            m_player->pause();
        } else {
            m_player->play();
        }
    });
    connect(m_stop, &QToolButton::clicked, this, [this]() {
        stopPlan(); // first, so the stop is not taken for the end of a step
        m_player->stop();
    });
    connect(m_loop, &QCheckBox::toggled, this, [this](bool on) {
        m_player->setLooping(on);
        refreshRange();
    });
    connect(m_volume, &QSlider::valueChanged, this, [this](int value) { storeVolumePercent(value); });
    connect(&m_context, &AppContext::settingsChanged, this,
            [this]() { showVolumePercent(m_context.settings().soundVolume); });
    connect(m_position, &QSlider::valueChanged, this, [this](int value) {
        if (m_syncing) {
            return;
        }
        const std::shared_ptr<const AppContext::OpenSound>& open = m_context.sound();
        if (!open) {
            return;
        }
        const u64 frames = open->clip.frameCount();
        m_player->seekFrame(frames ? static_cast<u64>(value) * (frames - 1) / kPositionSteps : 0);
    });
    connect(m_waveform, &WaveformView::seekRequested, this,
            [this](quint64 frame) { m_player->seekFrame(static_cast<u64>(frame)); });
    connect(m_player, &SoundPlayer::positionChanged, this, &SoundDocument::refreshPosition);
    connect(m_player, &SoundPlayer::playingChanged, this, [this](bool playing) {
        m_play->setText(playing ? QStringLiteral("Pause") : QStringLiteral("Play"));
        m_play->setIcon(playing ? actionIcon("pause") : actionIcon("play"));
        if (playing && m_plan == Plan::Starting) {
            m_plan = Plan::Playing;
            showPlanState();
        } else if (!playing && m_plan == Plan::Playing) {
            ++m_step; // the sound of the step ran out
            nextStep();
        }
    });
    connect(m_player, &SoundPlayer::failed, this, [this](const QString& text) {
        stopPlan();
        emit message(text);
    });

    clear();
}

SoundDocument::~SoundDocument() = default;

void SoundDocument::clear()
{
    m_player->setClip(nullptr);
    m_waveform->setClip(nullptr);
    m_title->setText(QStringLiteral("No sound open"));
    m_placeholder->setVisible(true);
    m_info->clear();
    m_info->setVisible(false);
    m_play->setEnabled(false);
    m_stop->setEnabled(false);
    m_position->setEnabled(false);
    m_loop->setText(QStringLiteral("Loop"));
    const QSignalBlocker positionBlocker(m_position);
    m_position->setValue(0);
    m_time->clear();
}

void SoundDocument::connectContext()
{
    connect(&m_context, &AppContext::soundOpened, this, [this](const QString&) { showSound(); });
    connect(&m_context, &AppContext::soundClosed, this, &SoundDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &SoundDocument::clear);

    connect(&m_context, &AppContext::actionOpened, this, [this](const QString&) { showAction(); });
    connect(&m_context, &AppContext::actionClosed, this, &SoundDocument::hideAction);
    connect(&m_context, &AppContext::projectClosed, this, &SoundDocument::hideAction);
    // a double click asks for the clip it opens to play; a clip that does not
    // decode leaves no wish behind for the next one
    connect(&m_context, &AppContext::playWanted, this, [this]() { m_wantedPlay = true; });
    connect(&m_context, &AppContext::soundFailed, this, [this](const QString&) {
        m_wantedPlay.reset();
        if (m_plan == Plan::Starting) {
            ++m_step; // a sound that does not decode is passed over
            nextStep();
        }
    });
}

void SoundDocument::showSound()
{
    const std::shared_ptr<const AppContext::OpenSound>& open = m_context.sound();
    if (!open) {
        clear();
        return;
    }
    describe();
    // the clip is shared with the player, which reads it on the audio thread
    auto clip = std::shared_ptr<const audio::AudioClip>(open, &open->clip);
    m_player->setClip(clip);
    m_waveform->setClip(clip);
    m_play->setEnabled(true);
    m_stop->setEnabled(true);
    m_position->setEnabled(true);
    takeWantedPlayback();
    refreshRange();
    refreshPosition();
    if (m_actionShown) {
        // a sound opened from elsewhere puts the listed action away
        const int row = rowOfOpenSound();
        if (row < 0) {
            hideAction();
        } else {
            markRow(row);
        }
    }
}

void SoundDocument::applyPlayback(const QString& settings)
{
    for (const QString& raw : settings.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString entry = raw.trimmed().toLower();
        const qsizetype equals = entry.indexOf(QLatin1Char('='));
        const QString key = equals < 0 ? entry : entry.left(equals).trimmed();
        const QString value = equals < 0 ? QString() : entry.mid(equals + 1).trimmed();
        if (key == QLatin1String("play")) {
            m_wantedPlay = true;
        } else if (key == QLatin1String("pause") || key == QLatin1String("stop")) {
            m_wantedPlay = false;
        } else if (key == QLatin1String("loop") && (value == QLatin1String("on") || value == QLatin1String("off"))) {
            m_wantedLoop = value == QLatin1String("on");
        } else if (key == QLatin1String("volume")) {
            bool number = false;
            const int percent = value.toInt(&number);
            if (!number) {
                log::warning("app", "volume is not a number: {}", value.toStdString());
                continue;
            }
            storeVolumePercent(percent); // clamped and stored the way the slider stores it
        } else if (key == QLatin1String("variant") || key == QLatin1String("all")) {
            m_wantedPlan = key;
        } else if (key == QLatin1String("seek")) {
            bool number = false;
            const double seconds = value.toDouble(&number);
            if (!number) {
                log::warning("app", "seek is not a number of seconds: {}", value.toStdString());
                continue;
            }
            m_wantedSeek = seconds;
        } else {
            log::warning("app", "unknown sound setting: {}", entry.toStdString());
        }
    }
}

void SoundDocument::takeWantedPlayback()
{
    if (m_wantedLoop) {
        m_loop->setChecked(*m_wantedLoop); // the box carries it to the player
    }
    if (m_wantedSeek) {
        m_player->seekSeconds(*m_wantedSeek);
    }
    if (m_wantedPlay) {
        if (*m_wantedPlay) {
            m_player->play();
        } else {
            m_player->pause();
        }
    }
    // asked for once, for the sound the switch was given with
    m_wantedLoop.reset();
    m_wantedSeek.reset();
    m_wantedPlay.reset();
}

void SoundDocument::showVolumePercent(int percent)
{
    m_player->setVolume(percent);
    const int applied = m_player->volume(); // clamped into 0..100 by the player
    const QSignalBlocker blocker(m_volume);
    m_volume->setValue(applied);
    m_volumeValue->setText(QStringLiteral("%1%").arg(applied));
}

void SoundDocument::storeVolumePercent(int percent)
{
    AppSettings settings = m_context.settings();
    settings.soundVolume = percent;
    // one volume for both documents, and it is remembered between runs
    m_context.applySettings(settings, true);
}

void SoundDocument::refreshRange()
{
    m_waveform->setRange(m_player->range());
}

void SoundDocument::refreshPosition()
{
    const std::shared_ptr<const AppContext::OpenSound>& open = m_context.sound();
    if (!open) {
        return;
    }
    const u64 frame = m_player->positionFrame();
    m_waveform->setPosition(frame);
    const u64 frames = open->clip.frameCount();
    m_syncing = true;
    m_position->setValue(frames > 1 ? static_cast<int>(frame * kPositionSteps / (frames - 1)) : 0);
    m_syncing = false;
    showTime(frame);
}

void SoundDocument::showTime(u64 frame)
{
    const std::shared_ptr<const AppContext::OpenSound>& open = m_context.sound();
    if (!open) {
        m_time->clear();
        return;
    }
    m_time->setText(QStringLiteral("%1 / %2").arg(timeText(secondsOfFrame(frame, open->clip.sampleRate)),
                                                  timeText(open->clip.durationSeconds())));
}

void SoundDocument::addRow(const QString& key, const QString& value)
{
    auto* item = new QTreeWidgetItem(m_info, {key, value});
    item->setToolTip(1, value);
}

void SoundDocument::describe()
{
    const std::shared_ptr<const AppContext::OpenSound>& open = m_context.sound();
    if (!open) {
        return;
    }
    const audio::AudioClip& clip = open->clip;
    const std::optional<AssetRef>& ref = m_context.soundRef();

    m_title->setText(QString::fromStdString(ref && !ref->name.empty() ? ref->name : clip.name));
    m_placeholder->setVisible(false);
    m_info->setVisible(true);
    m_info->clear();
    if (ref) {
        addRow(QStringLiteral("File"), QString::fromStdWString(ref->file.filename().wstring()));
        if (!ref->chunk.empty()) {
            addRow(QStringLiteral("Chunk"), QString::fromStdString(ref->chunk));
        }
    }
    if (!open->recordClass.empty()) {
        addRow(QStringLiteral("Class"), QString::fromStdString(open->recordClass));
    }
    if (!open->sourceName.empty()) {
        addRow(QStringLiteral("Source"), QString::fromStdString(open->sourceName));
    }
    if (open->format) {
        addRow(QStringLiteral("Field 101"), QString::number(*open->format));
    }
    if (open->extra) {
        addRow(QStringLiteral("Field 104"), QString::number(*open->extra));
    }
    addRow(QStringLiteral("Container"), QString::fromLatin1(audio::containerName(open->container)));
    addRow(QStringLiteral("Codec"), QString::fromLatin1(audio::codecName(clip.codec)));
    addRow(QStringLiteral("Rate"), QStringLiteral("%1 Hz").arg(clip.sampleRate));
    addRow(QStringLiteral("Channels"),
           QStringLiteral("%1 (%2)")
               .arg(clip.channels)
               .arg(clip.channels == 1 ? QStringLiteral("mono") : QStringLiteral("stereo")));
    addRow(QStringLiteral("Frames"), QString::fromStdString(str::groupDigits(clip.frameCount())));
    addRow(QStringLiteral("Duration"), QStringLiteral("%1 s").arg(clip.durationSeconds(), 0, 'f', 3));
    // the switch says which of the two the loop button does: repeat the marked
    // region, or repeat the clip
    m_loop->setText(clip.loop ? QStringLiteral("Loop region") : QStringLiteral("Loop"));
    m_loop->setToolTip(clip.loop ? QStringLiteral("Repeat the region the sampler chunk marks")
                                 : QStringLiteral("Repeat the whole clip; it marks no loop region"));
    if (clip.loop) {
        // the sampler chunk names the last frame that is played
        addRow(QStringLiteral("Loop"),
               QStringLiteral("%1 .. %2 (%3 s)")
                   .arg(QString::fromStdString(str::groupDigits(clip.loop->start)),
                        QString::fromStdString(str::groupDigits(clip.loop->end)))
                   .arg(secondsOfFrame(clip.loop->end + 1 - clip.loop->start, clip.sampleRate), 0, 'f', 3));
    } else {
        addRow(QStringLiteral("Loop"), QStringLiteral("none"));
    }
    addRow(QStringLiteral("Stored"),
           QStringLiteral("%1 bytes").arg(QString::fromStdString(str::groupDigits(open->byteSize))));
}

void SoundDocument::showAction()
{
    const std::shared_ptr<const AppContext::OpenAction>& open = m_context.action();
    if (!open) {
        hideAction();
        return;
    }
    stopPlan();
    m_planState->clear();
    const effect::Action& action = open->action;
    m_actionShown = true;
    const std::optional<AssetRef>& ref = m_context.actionRef();
    m_actionTitle->setText(
        QStringLiteral("%1  %2  (%3)")
            .arg(QString::fromStdString(action.name), QString::fromStdString(action.chunk),
                 ref ? QString::fromStdWString(ref->file.filename().wstring()) : QStringLiteral("?")));
    size_t playable = 0;
    for (const exporter::ActionEventRow& row : open->rows) {
        playable += row.sound.resolved ? 1 : 0;
    }
    const QString limit = action.maxSimultaneous ? QString::number(*action.maxSimultaneous) : QStringLiteral("not set");
    const QString delay = action.nextDelay ? spreadText(action.nextDelay, action.nextDelaySpread) + QStringLiteral(" s")
                                           : QStringLiteral("not set");
    m_actionValues->setText(QStringLiteral("%1 events, %2 with the sound in the installation; MaxSimultaneous %3, "
                                           "NextDelay %4")
                                .arg(open->rows.size())
                                .arg(playable)
                                .arg(limit, delay));
    fillEvents();
    m_actionPanel->setVisible(true);
    m_playVariant->setEnabled(playable > 0);
    m_playAll->setEnabled(playable > 0);

    const QString wanted = std::exchange(m_wantedPlan, QString());
    if (wanted == QLatin1String("variant")) {
        playVariant();
        return;
    }
    if (wanted == QLatin1String("all")) {
        playAll();
        return;
    }
    // the first sound at hand goes into the player, waiting for a button
    for (const exporter::ActionEventRow& row : open->rows) {
        if (row.sound.resolved) {
            markRow(static_cast<int>(row.index));
            openRow(static_cast<int>(row.index), false);
            return;
        }
    }
}

void SoundDocument::hideAction()
{
    stopPlan();
    m_actionShown = false;
    m_actionPanel->setVisible(false);
    const QSignalBlocker blocker(m_events);
    m_events->clear();
}

void SoundDocument::fillEvents()
{
    const QSignalBlocker blocker(m_events);
    m_events->clear();
    const std::shared_ptr<const AppContext::OpenAction>& open = m_context.action();
    if (!open) {
        return;
    }
    const QColor missing = palette().color(QPalette::Disabled, QPalette::Text);
    for (const exporter::ActionEventRow& row : open->rows) {
        auto* item = new QTreeWidgetItem(m_events);
        item->setText(kEventId, QString::number(row.id));
        item->setText(kEventName, QString::fromStdString(row.name));
        item->setText(kEventSound, QString::fromStdString(row.soundName));
        QString soundTip = QString::fromStdString(row.soundChunk);
        if (!row.sound.name.empty() && row.sound.name != row.soundName) {
            soundTip += QStringLiteral("\nthe record itself is named %1").arg(QString::fromStdString(row.sound.name));
        }
        item->setToolTip(kEventSound, soundTip);
        if (row.sound.resolved) {
            item->setText(kEventPack, QString::fromStdWString(row.sound.path.filename().wstring()));
            item->setToolTip(kEventPack, QString::fromStdString(row.sound.file));
        } else {
            item->setText(kEventPack, QStringLiteral("not in the installation"));
            item->setToolTip(
                kEventPack,
                QStringLiteral("No pack of the installation holds %1").arg(QString::fromStdString(row.soundChunk)));
            for (int column = 0; column < m_events->columnCount(); ++column) {
                item->setForeground(column, missing);
            }
        }
        item->setText(kEventVolume, spreadText(row.volume, row.volumeSpread));
        item->setText(kEventPitch,
                      row.frequencySpread ? QStringLiteral("+- %1 Hz").arg(*row.frequencySpread) : QStringLiteral("-"));
        if (row.frequency) {
            item->setToolTip(kEventPitch, QStringLiteral("SFX Frequency %1 Hz").arg(*row.frequency));
        }
        item->setText(kEventDistance,
                      row.minDistance && row.maxDistance
                          ? QStringLiteral("%1 .. %2").arg(numberText(*row.minDistance), numberText(*row.maxDistance))
                          : QStringLiteral("-"));
    }
}

int SoundDocument::rowOfOpenSound() const
{
    const std::shared_ptr<const AppContext::OpenAction>& open = m_context.action();
    const std::optional<AssetRef>& sound = m_context.soundRef();
    if (!open || !sound) {
        return -1;
    }
    for (size_t i = 0; i < open->sounds.size(); ++i) {
        if (open->sounds[i] && *open->sounds[i] == *sound) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void SoundDocument::markRow(int row)
{
    const QSignalBlocker blocker(m_events);
    if (QTreeWidgetItem* item = m_events->topLevelItem(row)) {
        m_events->setCurrentItem(item);
        m_events->scrollToItem(item);
    }
}

void SoundDocument::openRow(int row, bool play)
{
    const std::shared_ptr<const AppContext::OpenAction>& open = m_context.action();
    if (!open || row < 0 || static_cast<size_t>(row) >= open->sounds.size()) {
        return;
    }
    const std::optional<AssetRef>& sound = open->sounds[static_cast<size_t>(row)];
    if (!sound) {
        emit message(QStringLiteral("%1 is not in the installation")
                         .arg(QString::fromStdString(open->rows[static_cast<size_t>(row)].soundChunk)));
        if (m_plan == Plan::Starting) {
            ++m_step;
            nextStep();
        }
        return;
    }
    const std::optional<AssetRef>& current = m_context.soundRef();
    if (m_context.sound() && current && *current == *sound) {
        // the clip is decoded already: rewind it rather than read it again
        if (play) {
            m_player->stop();
            m_player->play();
        }
        return;
    }
    if (play) {
        m_wantedPlay = true;
    }
    m_context.openSound(*sound);
}

void SoundDocument::playVariant()
{
    const std::shared_ptr<const AppContext::OpenAction>& open = m_context.action();
    if (!open || !m_actionShown) {
        return;
    }
    const std::optional<exporter::ActionStep> step =
        exporter::pickVariant(exporter::playableRows(open->rows), &systemDraw);
    if (!step) {
        emit message(
            QStringLiteral("no sound of %1 is in the installation").arg(QString::fromStdString(open->action.name)));
        return;
    }
    startPlan({*step}, QStringLiteral("Variant"));
}

void SoundDocument::playAll()
{
    const std::shared_ptr<const AppContext::OpenAction>& open = m_context.action();
    if (!open || !m_actionShown) {
        return;
    }
    std::vector<exporter::ActionStep> steps =
        exporter::playAllSteps(open->action, exporter::playableRows(open->rows), &systemDraw);
    if (steps.empty()) {
        emit message(
            QStringLiteral("no sound of %1 is in the installation").arg(QString::fromStdString(open->action.name)));
        return;
    }
    startPlan(std::move(steps), QStringLiteral("All"));
}

void SoundDocument::startPlan(std::vector<exporter::ActionStep> steps, const QString& what)
{
    stopPlan();
    // one pass of each sound: a looping clip would never hand the turn on
    m_loop->setChecked(false);
    m_player->stop();
    m_steps = std::move(steps);
    m_step = 0;
    m_planName = what;
    nextStep();
}

void SoundDocument::stopPlan()
{
    m_pause->stop();
    if (m_plan == Plan::Idle) {
        return;
    }
    m_plan = Plan::Idle;
    m_planState->setText(QStringLiteral("%1: stopped at sound %2 of %3")
                             .arg(m_planName)
                             .arg(std::min(m_step + 1, m_steps.size()))
                             .arg(m_steps.size()));
    m_steps.clear();
    m_step = 0;
}

void SoundDocument::nextStep()
{
    if (m_step >= m_steps.size()) {
        m_plan = Plan::Idle;
        m_planState->setText(QStringLiteral("%1: %2 sound%3 played")
                                 .arg(m_planName)
                                 .arg(m_steps.size())
                                 .arg(m_steps.size() == 1 ? QString() : QStringLiteral("s")));
        m_steps.clear();
        m_step = 0;
        return;
    }
    m_plan = Plan::Pausing;
    m_pause->start(static_cast<int>(std::lround(m_steps[m_step].pause * 1000.0f)));
    showPlanState();
}

void SoundDocument::showPlanState()
{
    if (m_plan == Plan::Idle || m_step >= m_steps.size()) {
        return;
    }
    const exporter::ActionStep& step = m_steps[m_step];
    QString event;
    if (const std::shared_ptr<const AppContext::OpenAction>& open = m_context.action();
        open && step.event < open->rows.size()) {
        const exporter::ActionEventRow& row = open->rows[step.event];
        event = QStringLiteral("event %1 %2").arg(row.id).arg(QString::fromStdString(row.soundName));
    }
    const QString where = QStringLiteral("%1: sound %2 of %3").arg(m_planName).arg(m_step + 1).arg(m_steps.size());
    switch (m_plan) {
    case Plan::Pausing:
        m_planState->setText(QStringLiteral("%1, %2 after a pause of %3 s")
                                 .arg(where, event, QString::number(static_cast<double>(step.pause), 'f', 2)));
        break;
    case Plan::Starting: m_planState->setText(QStringLiteral("%1, opening %2").arg(where, event)); break;
    case Plan::Playing: m_planState->setText(QStringLiteral("%1, %2 playing").arg(where, event)); break;
    case Plan::Idle: break;
    }
}

} // namespace th::app
