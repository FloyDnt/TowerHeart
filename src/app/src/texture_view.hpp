#pragma once

#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QWidget>

namespace th::app {

/// Canvas of the texture document: one composed frame, zoomed and panned.
/// No OpenGL - the picture arrives as RGBA8 already, so QPainter draws it and
/// the viewport keeps the only context of the application.
class TextureView : public QWidget
{
    Q_OBJECT
public:
    explicit TextureView(QWidget* parent = nullptr);

    /// Shows that frame. `keepView` holds the current zoom and pan, which is
    /// what switching a channel wants; a frame of another size is fitted
    /// either way, because a view of the level before means nothing on it.
    void setFrame(const QImage& frame, bool keepView);
    void clear();

    [[nodiscard]] float zoom() const { return m_zoom; }
    /// Largest zoom step that shows the whole frame.
    void fit();
    void setZoom(float zoom);
    /// Zoom around a point of the widget, so the texel under it stays put.
    void setZoomAt(float zoom, const QPointF& anchor);
    /// The zoom came from fit() and nothing moved the frame since.
    [[nodiscard]] bool fitted() const { return m_fitted; }
    /// The top left of the frame in widget coordinates.
    [[nodiscard]] const QPointF& origin() const { return m_origin; }
    /// Puts the frame at that zoom with its top left there, as a view left
    /// earlier had it; kept inside the window as a drag would be.
    void setView(float zoom, const QPointF& origin);

signals:
    void zoomChanged(float zoom);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    /// Keeps the frame from being dragged out of the window entirely.
    void clampOrigin();
    void centre();

    QImage m_frame;
    float m_zoom = 1.0f;
    QPointF m_origin; // top left of the frame in widget coordinates
    QPoint m_lastMouse;
    bool m_panning = false;
    /// The zoom came from fit() and nobody has touched it since, so a resized
    /// window fits the frame again instead of leaving it in a corner.
    bool m_fitted = true;
};

} // namespace th::app
