#include "video_document.hpp"

#include "app_context.hpp"
#include "icons.hpp"
#include "video_player.hpp"
#include "video_view.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace th::app {
namespace {

/// Width of the fact column; the picture takes the rest, as in the texture
/// and sound documents.
constexpr int kSideWidth = 260;

/// Steps of the position slider. A slider works in int and the longest video
/// of the game is 1 178 pictures long, so the file is mapped onto these.
constexpr int kPositionSteps = 2000;

/// Volume the document starts with when the settings hold none; the same key
/// as the sound document, so the two move together.
constexpr int kDefaultVolume = 70;

QString timeText(double seconds)
{
    const int whole = static_cast<int>(seconds);
    return QStringLiteral("%1:%2.%3")
        .arg(whole / 60)
        .arg(whole % 60, 2, 10, QLatin1Char('0'))
        .arg(static_cast<int>((seconds - whole) * 10.0));
}

} // namespace

VideoDocument::VideoDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_player = new VideoPlayer(this);
    m_view = new VideoView;
    m_player->setSink(
        [this](Bytes&& rgba, int width, int height) { return m_view->setFrame(std::move(rgba), width, height); });

    m_title = new QLabel;
    m_title->setWordWrap(true);
    m_title->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));

    m_placeholder = new QLabel(QStringLiteral("No video open"));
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
    m_play->setToolTip(QStringLiteral("Play, or hold the picture"));
    m_stop = new QToolButton;
    m_stop->setText(QStringLiteral("Stop"));
    m_stop->setIcon(actionIcon("stop"));
    m_stop->setIconSize(smallIconSize(*this));
    m_stop->setToolTip(QStringLiteral("Stop and rewind"));
    m_step = new QToolButton;
    m_step->setText(QStringLiteral("Step"));
    m_step->setIcon(actionIcon("step"));
    m_step->setIconSize(smallIconSize(*this));
    m_step->setToolTip(QStringLiteral("One picture forward, the sound with it"));

    m_position = new QSlider(Qt::Horizontal);
    m_position->setRange(0, kPositionSteps);
    m_position->setToolTip(QStringLiteral("Position in the file; Bink is walked to it, which takes a moment"));

    m_time = new QLabel;
    m_time->setObjectName(QStringLiteral("hint"));
    m_time->setMinimumWidth(150);

    m_volume = new QSlider(Qt::Horizontal);
    m_volume->setRange(0, 100);
    m_volume->setFixedWidth(90);
    m_volume->setToolTip(QStringLiteral("Volume"));
    m_volumeValue = new QLabel;
    m_volumeValue->setObjectName(QStringLiteral("hint"));
    m_volumeValue->setMinimumWidth(36);

    showVolumePercent(m_context.settings().soundVolume);

    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(6, 0, 6, 4);
    buttons->addWidget(m_play);
    buttons->addWidget(m_stop);
    buttons->addWidget(m_step);
    buttons->addWidget(m_time);
    buttons->addStretch(1);
    buttons->addWidget(new QLabel(QStringLiteral("Volume")));
    buttons->addWidget(m_volume);
    buttons->addWidget(m_volumeValue);

    auto* centre = new QVBoxLayout;
    centre->setContentsMargins(0, 0, 0, 0);
    centre->setSpacing(2);
    centre->addWidget(m_view, 1);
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

    connect(&m_context, &AppContext::videoOpened, this, [this](const QString&) { showVideo(); });
    connect(&m_context, &AppContext::videoClosed, this, &VideoDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &VideoDocument::clear);

    connect(m_play, &QToolButton::clicked, this, [this]() {
        if (m_player->playing()) {
            m_player->pause();
        } else {
            m_player->play();
        }
    });
    connect(m_stop, &QToolButton::clicked, m_player, &VideoPlayer::stop);
    connect(m_step, &QToolButton::clicked, m_player, &VideoPlayer::stepFrame);
    connect(m_volume, &QSlider::valueChanged, this, [this](int value) { storeVolumePercent(value); });
    connect(&m_context, &AppContext::settingsChanged, this,
            [this]() { showVolumePercent(m_context.settings().soundVolume); });
    connect(m_position, &QSlider::valueChanged, this, [this](int value) {
        if (m_syncing) {
            return;
        }
        const double seconds = static_cast<double>(value) * m_player->durationSeconds() / kPositionSteps;
        if (m_position->isSliderDown()) {
            // dragging only moves the label: every seek walks the file, so one
            // is done when the handle is let go
            m_time->setText(QStringLiteral("%1 / %2").arg(timeText(seconds), timeText(m_player->durationSeconds())));
            return;
        }
        m_player->seekSeconds(seconds);
    });
    connect(m_position, &QSlider::sliderReleased, this, [this]() {
        if (m_syncing) {
            return;
        }
        m_player->seekSeconds(static_cast<double>(m_position->value()) * m_player->durationSeconds() / kPositionSteps);
    });
    connect(m_player, &VideoPlayer::positionChanged, this, &VideoDocument::refreshPosition);
    connect(m_player, &VideoPlayer::playingChanged, this, [this](bool playing) {
        m_play->setText(playing ? QStringLiteral("Pause") : QStringLiteral("Play"));
        m_play->setIcon(playing ? actionIcon("pause") : actionIcon("play"));
        refreshEnabled();
    });
    connect(m_player, &VideoPlayer::busyChanged, this, [this](bool busy) {
        refreshEnabled();
        refreshPosition();
        if (!busy) {
            takeWantedPlayback();
        }
    });
    connect(m_player, &VideoPlayer::failed, this, &VideoDocument::message);

    clear();
}

VideoDocument::~VideoDocument() = default;

void VideoDocument::clear()
{
    m_player->setDecoder(nullptr);
    m_view->clear();
    m_title->setText(QStringLiteral("No video open"));
    m_placeholder->setVisible(true);
    m_info->clear();
    m_info->setVisible(false);
    refreshEnabled();
    const QSignalBlocker positionBlocker(m_position);
    m_position->setValue(0);
    m_time->clear();
}

void VideoDocument::showVideo()
{
    const std::shared_ptr<const AppContext::OpenVideo>& open = m_context.video();
    if (!open || !open->decoder) {
        clear();
        return;
    }
    describe();
    m_player->setDecoder(open->decoder);
    refreshEnabled();
    refreshPosition();
}

void VideoDocument::refreshEnabled()
{
    const bool open = m_context.video() != nullptr;
    const bool ready = open && !m_player->busy();
    m_play->setEnabled(ready);
    m_stop->setEnabled(ready);
    m_step->setEnabled(ready);
    m_position->setEnabled(ready);
}

void VideoDocument::applyPlayback(const QString& settings)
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
        } else if (key == QLatin1String("step")) {
            bool number = false;
            const int steps = value.toInt(&number);
            if (!number) {
                log::warning("app", "step is not a number of pictures: {}", value.toStdString());
                continue;
            }
            m_wantedSteps = std::max(0, steps);
        } else {
            log::warning("app", "unknown video setting: {}", entry.toStdString());
        }
    }
}

void VideoDocument::takeWantedPlayback()
{
    // one ask at a time: the seek walks the file, and the rest is done once
    // the transport is back
    if (m_wantedSeek) {
        const double seconds = *m_wantedSeek;
        m_wantedSeek.reset();
        m_player->seekSeconds(seconds);
        return;
    }
    if (m_wantedPlay) {
        if (*m_wantedPlay) {
            m_player->play();
        } else {
            m_player->pause();
        }
        m_wantedPlay.reset();
    }
    for (; m_wantedSteps > 0; --m_wantedSteps) {
        m_player->stepFrame();
    }
}

void VideoDocument::showVolumePercent(int percent)
{
    m_player->setVolume(percent);
    const int applied = m_player->volume(); // clamped into 0..100 by the player
    const QSignalBlocker blocker(m_volume);
    m_volume->setValue(applied);
    m_volumeValue->setText(QStringLiteral("%1%").arg(applied));
}

void VideoDocument::storeVolumePercent(int percent)
{
    AppSettings settings = m_context.settings();
    settings.soundVolume = percent;
    // one volume for both documents, and it is remembered between runs
    m_context.applySettings(settings, true);
}

void VideoDocument::refreshPosition()
{
    const std::shared_ptr<const AppContext::OpenVideo>& open = m_context.video();
    if (!open) {
        return;
    }
    const double duration = m_player->durationSeconds();
    const double seconds = m_player->positionSeconds();
    if (!m_position->isSliderDown()) {
        m_syncing = true;
        m_position->setValue(duration > 0 ? static_cast<int>(seconds * kPositionSteps / duration) : 0);
        m_syncing = false;
    }
    QString line = QStringLiteral("%1 / %2").arg(timeText(seconds), timeText(duration));
    if (m_player->busy()) {
        line += QStringLiteral("  seeking...");
    }
    m_time->setText(line);
}

void VideoDocument::addRow(const QString& key, const QString& value)
{
    auto* item = new QTreeWidgetItem(m_info, {key, value});
    item->setToolTip(1, value);
}

void VideoDocument::describe()
{
    const std::shared_ptr<const AppContext::OpenVideo>& open = m_context.video();
    if (!open) {
        return;
    }
    const video::VideoInfo& info = open->info;
    const std::optional<AssetRef>& ref = m_context.videoRef();

    m_title->setText(ref ? QString::fromStdWString(ref->file.filename().wstring()) : QString());
    m_placeholder->setVisible(false);
    m_info->setVisible(true);
    m_info->clear();
    if (ref) {
        addRow(QStringLiteral("File"), QString::fromStdWString(ref->file.filename().wstring()));
    }
    addRow(QStringLiteral("Container"), QString::fromStdString(info.codec));
    addRow(QStringLiteral("Size"), QStringLiteral("%1 x %2").arg(info.width).arg(info.height));
    // the rate is a fraction in the header and none of the files is at exactly
    // thirty, so it is written out rather than rounded
    addRow(QStringLiteral("Frame rate"), QStringLiteral("%1 fps").arg(info.fps, 0, 'f', 5));
    addRow(QStringLiteral("Frames"), QString::fromStdString(str::groupDigits(info.frameCount)));
    addRow(QStringLiteral("Duration"), QStringLiteral("%1 s").arg(info.durationSeconds, 0, 'f', 3));
    if (info.audioTracks == 0) {
        addRow(QStringLiteral("Audio"), QStringLiteral("none"));
    } else {
        addRow(QStringLiteral("Audio"), QString::fromStdString(info.audioCodec));
        addRow(QStringLiteral("Rate"), QStringLiteral("%1 Hz").arg(info.audioSampleRate));
        addRow(QStringLiteral("Channels"),
               QStringLiteral("%1 (%2)")
                   .arg(info.audioChannels)
                   .arg(info.audioChannels == 1 ? QStringLiteral("mono") : QStringLiteral("stereo")));
        if (info.audioTracks > 1) {
            addRow(QStringLiteral("Tracks"), QString::number(info.audioTracks));
        }
    }
    addRow(QStringLiteral("Stored"),
           QStringLiteral("%1 bytes").arg(QString::fromStdString(str::groupDigits(open->byteSize))));
}

} // namespace th::app
