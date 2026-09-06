#include "video_view.hpp"

#include <QPainter>

#include <algorithm>
#include <utility>

namespace th::app {
namespace {

/// The bands beside the picture. Black rather than the board colour: a video
/// is watched, and a grey frame around it pulls the eye off the picture.
const QColor kBandColour(0, 0, 0);

} // namespace

VideoView::VideoView(QWidget* parent) : QWidget(parent)
{
    setMinimumSize(160, 90);
    setAutoFillBackground(false);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

Bytes VideoView::setFrame(Bytes&& rgba, int width, int height)
{
    const size_t needed = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    if (width <= 0 || height <= 0 || rgba.size() < needed) {
        return std::move(rgba);
    }
    // the image views the buffer, so it is dropped before the buffer moves
    m_frame = QImage();
    Bytes previous = std::exchange(m_rgba, std::move(rgba));
    m_frame = QImage(m_rgba.data(), width, height, width * 4, QImage::Format_RGBA8888);
    update();
    return previous;
}

Bytes VideoView::clear()
{
    m_frame = QImage();
    Bytes previous = std::exchange(m_rgba, Bytes());
    update();
    return previous;
}

QRect VideoView::pictureRect() const
{
    if (m_frame.isNull()) {
        return {};
    }
    const double scale =
        std::min(static_cast<double>(width()) / m_frame.width(), static_cast<double>(height()) / m_frame.height());
    const int drawn = std::max(1, static_cast<int>(m_frame.width() * scale));
    const int tall = std::max(1, static_cast<int>(m_frame.height() * scale));
    return {(width() - drawn) / 2, (height() - tall) / 2, drawn, tall};
}

void VideoView::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), kBandColour);
    if (m_frame.isNull()) {
        return;
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(pictureRect(), m_frame, m_frame.rect());
}

} // namespace th::app
