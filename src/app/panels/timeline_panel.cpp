#include "timeline_panel.hpp"

#include "src/app_context.hpp"
#include "src/icons.hpp"

#include <th/render/playback.hpp>

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>
#include <vector>

namespace th::app {
namespace {

/// The rates the combo offers, in the order it lists them.
constexpr float kSpeeds[] = {0.25f, 0.5f, 1.0f, 2.0f};
constexpr int kDefaultSpeed = 2; // 1x

QString speedLabel(float speed)
{
    return QStringLiteral("%1x").arg(static_cast<double>(speed), 0, 'g', 3);
}

} // namespace

TimelinePanel::TimelinePanel(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No model open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setWordWrap(true);
    m_placeholder->setAlignment(Qt::AlignHCenter | Qt::AlignTop);

    m_clips = new QTreeWidget;
    m_clips->setHeaderLabels(
        {QStringLiteral("Animation"), QStringLiteral("Match"), QStringLiteral("Frames"), QStringLiteral("FPS")});
    m_clips->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_clips->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_clips->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_clips->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_clips->header()->setStretchLastSection(false);
    m_clips->setRootIsDecorated(false);
    m_clips->setAlternatingRowColors(true);
    m_clips->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_clips->setSelectionMode(QAbstractItemView::SingleSelection);

    m_play = new QToolButton;
    m_play->setCheckable(true);
    m_play->setText(QStringLiteral("Play"));
    m_play->setIcon(actionIcon("play"));
    m_play->setIconSize(smallIconSize(*this));
    m_play->setToolTip(QStringLiteral("Play or pause the selected animation"));
    m_loop = new QToolButton;
    m_loop->setCheckable(true);
    m_loop->setText(QStringLiteral("Loop"));
    m_loop->setIcon(actionIcon("loop"));
    m_loop->setIconSize(smallIconSize(*this));
    m_loop->setToolTip(QStringLiteral("Start the clip over at its end"));

    m_speed = new QComboBox;
    for (float speed : kSpeeds) {
        m_speed->addItem(speedLabel(speed), static_cast<double>(speed));
    }
    m_speed->setCurrentIndex(kDefaultSpeed);
    m_speed->setToolTip(QStringLiteral("Playback speed"));

    m_frame = new QLabel;
    m_tracks = new QLabel;
    m_tracks->setObjectName(QStringLiteral("hint"));
    m_rate = new QLabel;
    m_rate->setObjectName(QStringLiteral("hint"));
    m_rate->setToolTip(QStringLiteral("Frames per second the viewport paints"));
    setRenderRate(0);

    m_slider = new QSlider(Qt::Horizontal);
    m_slider->setRange(0, 0);
    m_slider->setToolTip(QStringLiteral("Rotation frame of the clip"));

    auto* transport = new QHBoxLayout;
    transport->setContentsMargins(0, 0, 0, 0);
    transport->addWidget(m_play);
    transport->addWidget(m_loop);
    transport->addWidget(m_speed);
    transport->addSpacing(8);
    transport->addWidget(m_frame);
    transport->addStretch(1);
    transport->addWidget(m_tracks);
    transport->addSpacing(8);
    transport->addWidget(m_rate);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_clips, 1);
    layout->addLayout(transport);
    layout->addWidget(m_slider);

    connect(&m_context, &AppContext::modelOpened, this, [this](const QString&) { rebuild(); });
    connect(&m_context, &AppContext::sharedAnimationsAdded, this, &TimelinePanel::rebuild);
    connect(&m_context, &AppContext::modelClosed, this, &TimelinePanel::rebuild);
    connect(&m_context, &AppContext::projectClosed, this, &TimelinePanel::rebuild);
    connect(&m_context, &AppContext::animationSelected, this, &TimelinePanel::onAnimationSelected);
    connect(&m_context, &AppContext::playbackChanged, this, &TimelinePanel::onPlaybackChanged);
    connect(&m_context, &AppContext::playbackTimeChanged, this, &TimelinePanel::onTimeChanged);

    connect(m_clips, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
        m_context.selectAnimation(current ? m_clips->indexOfTopLevelItem(current) : -1);
    });
    connect(m_play, &QToolButton::toggled, this, [this](bool on) { m_context.setPlaying(on); });
    connect(m_loop, &QToolButton::toggled, this, [this](bool on) { m_context.setLooping(on); });
    connect(m_speed, &QComboBox::currentIndexChanged, this,
            [this](int index) { m_context.setPlaybackSpeed(static_cast<float>(m_speed->itemData(index).toDouble())); });
    connect(m_slider, &QSlider::valueChanged, this, [this](int value) { m_context.seekFrame(value); });

    rebuild();
}

void TimelinePanel::rebuild()
{
    const QSignalBlocker blocker(m_clips);
    m_clips->clear();

    const std::shared_ptr<render::ModelScene>& model = m_context.modelScene();
    QString empty;
    if (!model) {
        empty = QStringLiteral("No model open");
    } else if (model->skeleton() == nullptr) {
        empty = QStringLiteral("%1 has no skeleton to pose")
                    .arg(QString::fromStdString(model->model.name.empty() ? model->model.chunk : model->model.name));
    } else if (model->animations.empty()) {
        const QString name = QString::fromStdString(model->model.name.empty() ? model->model.chunk : model->model.name);
        empty = m_context.matchingAnimations()
                    ? QStringLiteral("Matching shared animations for %1").arg(name)
                    : QStringLiteral("%1 names no animations and no shared clip fits").arg(name);
    }
    m_placeholder->setText(empty);
    m_placeholder->setVisible(!empty.isEmpty());
    m_clips->setVisible(empty.isEmpty());

    if (empty.isEmpty()) {
        const std::vector<float>& matches = m_context.animationMatches();
        for (size_t i = 0; i < model->animations.size(); ++i) {
            const std::shared_ptr<const geometry::Animation>& clip = model->animations[i];
            // a clip the record names itself carries no share: the model binds
            // it by right, not by how many track names fit
            const float match = i < matches.size() ? matches[i] : -1.0f;
            const QString matchText =
                match < 0.0f ? QStringLiteral("own") : QStringLiteral("%1%").arg(qRound(match * 100.0f));
            auto* item = new QTreeWidgetItem(
                m_clips, {QString::fromStdString(clip->name), matchText, QString::number(render::clipFrameCount(*clip)),
                          QString::number(static_cast<double>(render::clipFps(*clip)), 'g', 4)});
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
            item->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
            item->setToolTip(0, QStringLiteral("%1, %2 tracks, %3 ms")
                                    .arg(QString::fromStdString(clip->chunk))
                                    .arg(clip->tracks.size())
                                    .arg(clip->durationUs / 1000));
        }
    }

    onAnimationSelected(m_context.player().selectedClip());
    onPlaybackChanged();
}

void TimelinePanel::onAnimationSelected(int index)
{
    {
        const QSignalBlocker blocker(m_clips);
        m_clips->setCurrentItem(index >= 0 && index < m_clips->topLevelItemCount() ? m_clips->topLevelItem(index)
                                                                                   : nullptr);
    }
    const render::AnimationPlayer& player = m_context.player();
    {
        const QSignalBlocker blocker(m_slider);
        m_slider->setRange(0, static_cast<int>(player.frameCount()) - 1);
    }
    m_tracks->setText(
        player.current() == nullptr
            ? QString()
            // a clip shared between characters drives bones this
            // skeleton does not own; those tracks are ignored
            : QStringLiteral("%1 of %2 tracks on bones").arg(player.boundTracks()).arg(player.trackCount()));
    updateEnabled();
    onTimeChanged();
}

void TimelinePanel::onPlaybackChanged()
{
    const render::AnimationPlayer& player = m_context.player();
    {
        const QSignalBlocker blocker(m_play);
        m_play->setChecked(player.playing());
        m_play->setText(player.playing() ? QStringLiteral("Pause") : QStringLiteral("Play"));
        m_play->setIcon(player.playing() ? actionIcon("pause") : actionIcon("play"));
    }
    {
        const QSignalBlocker blocker(m_loop);
        m_loop->setChecked(player.looping());
    }
    const QSignalBlocker blocker(m_speed);
    for (int i = 0; i < m_speed->count(); ++i) {
        if (static_cast<float>(m_speed->itemData(i).toDouble()) == player.speed()) {
            m_speed->setCurrentIndex(i);
            break;
        }
    }
    updateEnabled();
}

void TimelinePanel::onTimeChanged()
{
    const render::AnimationPlayer& player = m_context.player();
    const QSignalBlocker blocker(m_slider);
    m_slider->setValue(static_cast<int>(player.frame()));
    m_frame->setText(player.current() == nullptr
                         ? QString()
                         : QStringLiteral("frame %1 / %2").arg(player.frame()).arg(player.frameCount() - 1));
}

void TimelinePanel::setRenderRate(double fps)
{
    m_rate->setText(fps > 0 ? QStringLiteral("%1 fps").arg(fps, 0, 'f', 0) : QStringLiteral("- fps"));
}

void TimelinePanel::updateEnabled()
{
    const bool hasClip = m_context.player().current() != nullptr;
    m_play->setEnabled(hasClip);
    m_loop->setEnabled(hasClip);
    m_speed->setEnabled(hasClip);
    m_slider->setEnabled(hasClip && m_context.player().frameCount() > 1);
}

} // namespace th::app
