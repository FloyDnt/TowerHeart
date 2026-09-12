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
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>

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
    m_loop->setChecked(true);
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
    layout->addWidget(centreWidget, 1);
    layout->addWidget(sideWidget);

    connect(&m_context, &AppContext::soundOpened, this, [this](const QString&) { showSound(); });
    connect(&m_context, &AppContext::soundClosed, this, &SoundDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &SoundDocument::clear);

    connect(m_play, &QToolButton::clicked, this, [this]() {
        if (m_player->playing()) {
            m_player->pause();
        } else {
            m_player->play();
        }
    });
    connect(m_stop, &QToolButton::clicked, m_player, &SoundPlayer::stop);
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
    });
    connect(m_player, &SoundPlayer::failed, this, &SoundDocument::message);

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

} // namespace th::app
