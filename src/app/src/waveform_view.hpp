#pragma once

#include "waveform.hpp"

#include <th/audio/audio.hpp>

#include <QWidget>

#include <memory>
#include <optional>

namespace th::app {

/// Waveform of the open clip across the whole width: one row per channel, a
/// column of peaks per pixel, the loop region marked when the clip carries one
/// and a cursor at the position of the player. Clicking or dragging over it
/// asks for a seek.
class WaveformView : public QWidget
{
    Q_OBJECT
public:
    explicit WaveformView(QWidget* parent = nullptr);

    /// Takes the clip to draw; null clears the view. The peaks are reduced to
    /// the current width and again whenever the widget is resized.
    void setClip(std::shared_ptr<const audio::AudioClip> clip);

    /// Frames the loop switch lets the player walk, drawn as the region; an
    /// empty range draws none.
    void setRange(const FrameRange& range);

    /// Position of the cursor, in frames of the clip.
    void setPosition(u64 frame);

signals:
    /// A click or a drag over the waveform asks for that frame.
    void seekRequested(quint64 frame);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    void reduce();
    /// Frame the x of a mouse event points at.
    [[nodiscard]] u64 frameAt(int x) const;
    /// x of a frame, in widget coordinates.
    [[nodiscard]] int xOfFrame(u64 frame) const;

    std::shared_ptr<const audio::AudioClip> m_clip;
    Waveform m_peaks;
    FrameRange m_range;
    u64 m_position = 0;
};

} // namespace th::app
