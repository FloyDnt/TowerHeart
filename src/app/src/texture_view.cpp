#include "texture_view.hpp"

#include "texture_frame.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QWheelEvent>

#include <algorithm>

namespace th::app {
namespace {

/// Ground the frame sits on; darker than the board so the edges of a picture
/// with transparent corners stay visible.
const QColor kCanvasColor(0x21, 0x24, 0x28);

/// At and above this zoom the texels are drawn as squares: a texture viewer is
/// read for the single pixel, not for a smooth picture of it.
constexpr float kSharpFrom = 1.0f;

/// How much of the frame has to stay inside the window when it is dragged.
constexpr int kKeepVisible = 24;

} // namespace

TextureView::TextureView(QWidget* parent) : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(160, 120);
    setCursor(Qt::OpenHandCursor);
}

void TextureView::setFrame(const QImage& frame, bool keepView)
{
    const bool sameSize = frame.size() == m_frame.size();
    m_frame = frame;
    if (!keepView || !sameSize) {
        fit();
        return;
    }
    clampOrigin();
    update();
}

void TextureView::clear()
{
    m_frame = QImage();
    update();
}

void TextureView::fit()
{
    if (m_frame.isNull()) {
        m_zoom = 1.0f;
        emit zoomChanged(m_zoom);
        update();
        return;
    }
    m_zoom = fitZoom(static_cast<u32>(m_frame.width()), static_cast<u32>(m_frame.height()), width(), height());
    m_fitted = true;
    centre();
    emit zoomChanged(m_zoom);
    update();
}

void TextureView::setZoom(float zoom)
{
    setZoomAt(zoom, QPointF(width() / 2.0, height() / 2.0));
}

void TextureView::setZoomAt(float zoom, const QPointF& anchor)
{
    const float wanted = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (wanted == m_zoom) {
        return;
    }
    // the texel under the anchor keeps its place: the offset from the origin
    // to the anchor scales with the zoom
    const double factor = static_cast<double>(wanted) / static_cast<double>(m_zoom);
    m_origin = anchor - (anchor - m_origin) * factor;
    m_zoom = wanted;
    m_fitted = false;
    clampOrigin();
    emit zoomChanged(m_zoom);
    update();
}

void TextureView::setView(float zoom, const QPointF& origin)
{
    m_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    m_origin = origin;
    m_fitted = false;
    clampOrigin();
    emit zoomChanged(m_zoom);
    update();
}

void TextureView::centre()
{
    if (m_frame.isNull()) {
        m_origin = QPointF();
        return;
    }
    const double w = m_frame.width() * static_cast<double>(m_zoom);
    const double h = m_frame.height() * static_cast<double>(m_zoom);
    m_origin = QPointF((width() - w) / 2.0, (height() - h) / 2.0);
}

void TextureView::clampOrigin()
{
    if (m_frame.isNull()) {
        return;
    }
    const double w = m_frame.width() * static_cast<double>(m_zoom);
    const double h = m_frame.height() * static_cast<double>(m_zoom);
    m_origin.setX(std::clamp(m_origin.x(), kKeepVisible - w, width() - static_cast<double>(kKeepVisible)));
    m_origin.setY(std::clamp(m_origin.y(), kKeepVisible - h, height() - static_cast<double>(kKeepVisible)));
}

void TextureView::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), kCanvasColor);
    if (m_frame.isNull()) {
        return;
    }
    const QRectF target(m_origin, QSizeF(m_frame.width() * static_cast<double>(m_zoom),
                                         m_frame.height() * static_cast<double>(m_zoom)));
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < kSharpFrom);
    painter.drawImage(target, m_frame, QRectF(m_frame.rect()));
}

void TextureView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_fitted) {
        fit();
        return;
    }
    clampOrigin();
}

void TextureView::mousePressEvent(QMouseEvent* event)
{
    if (event->buttons() & (Qt::LeftButton | Qt::MiddleButton | Qt::RightButton)) {
        m_panning = true;
        m_lastMouse = event->pos();
        setCursor(Qt::ClosedHandCursor);
    }
}

void TextureView::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_panning) {
        return;
    }
    m_origin += event->pos() - m_lastMouse;
    m_lastMouse = event->pos();
    m_fitted = false;
    clampOrigin();
    update();
}

void TextureView::mouseReleaseEvent(QMouseEvent*)
{
    m_panning = false;
    setCursor(Qt::OpenHandCursor);
}

void TextureView::wheelEvent(QWheelEvent* event)
{
    const int direction = event->angleDelta().y() > 0 ? 1 : -1;
    setZoomAt(zoomStep(m_zoom, direction), event->position());
    event->accept();
}

} // namespace th::app
