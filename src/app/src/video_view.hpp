#pragma once

#include <th/core/types.hpp>

#include <QImage>
#include <QWidget>

namespace th::app {

/// Canvas of the video document: one picture, fitted into the widget with its
/// proportions kept and black bands where the shape of the window and the
/// shape of the picture disagree. No OpenGL - the frames arrive as RGBA8 and
/// the viewport keeps the only context of the application.
class VideoView : public QWidget
{
    Q_OBJECT
public:
    explicit VideoView(QWidget* parent = nullptr);

    /// Shows that picture and hands back the buffer of the one it replaces,
    /// so the player can decode into it again instead of allocating 3.5 MB
    /// thirty times a second. The image is drawn straight out of the buffer
    /// this keeps, without a copy.
    Bytes setFrame(Bytes&& rgba, int width, int height);
    Bytes clear();

    /// Where the picture is drawn inside the widget, black bands excluded.
    [[nodiscard]] QRect pictureRect() const;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    Bytes m_rgba;
    QImage m_frame; // a view of m_rgba, rebuilt whenever that moves
};

} // namespace th::app
