#pragma once

#include <QWidget>

class QComboBox;
class QLabel;
class QSlider;
class QToolButton;
class QTreeWidget;

namespace th::app {

class AppContext;

/// "Timeline": the clips of the open model and the transport that plays them.
/// The clock itself lives in the context; this panel only sends commands and
/// shows what came back, so the viewport and the panel never disagree.
class TimelinePanel : public QWidget
{
    Q_OBJECT
public:
    explicit TimelinePanel(AppContext& context, QWidget* parent = nullptr);

    /// Frames per second the viewport reports; zero shows a dash.
    void setRenderRate(double fps);

private:
    void rebuild();
    void onAnimationSelected(int index);
    void onPlaybackChanged();
    void onTimeChanged();
    void updateEnabled();

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QTreeWidget* m_clips = nullptr;
    QToolButton* m_play = nullptr;
    QToolButton* m_loop = nullptr;
    QComboBox* m_speed = nullptr;
    QSlider* m_slider = nullptr;
    QLabel* m_frame = nullptr;
    QLabel* m_tracks = nullptr;
    QLabel* m_rate = nullptr;
};

} // namespace th::app
