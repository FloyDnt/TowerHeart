#include "waveform_view.hpp"

#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>

#include <algorithm>
#include <utility>

namespace th::app {
namespace {

const QColor kBackground(0x1f, 0x21, 0x24);
const QColor kMidLine(0x45, 0x48, 0x4e);
const QColor kPeaks(0x4f, 0x8c, 0xff);
const QColor kLoopFill(0x4f, 0xff, 0xa0, 0x28);
const QColor kLoopEdge(0x4f, 0xff, 0xa0, 0xb0);
const QColor kCursor(0xff, 0xd0, 0x5a);
const QColor kRowLabel(0x9a, 0x9e, 0xa5);

/// Gap above and below a channel row, so two rows do not touch.
constexpr int kRowGap = 3;

} // namespace

WaveformView::WaveformView(QWidget* parent) : QWidget(parent)
{
    setMinimumHeight(120);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setCursor(Qt::PointingHandCursor);
    setAutoFillBackground(false);
}

void WaveformView::setClip(std::shared_ptr<const audio::AudioClip> clip)
{
    m_clip = std::move(clip);
    m_position = 0;
    m_range = FrameRange{};
    reduce();
    update();
}

void WaveformView::setRange(const FrameRange& range)
{
    if (m_range.begin == range.begin && m_range.end == range.end) {
        return;
    }
    m_range = range;
    update();
}

void WaveformView::setPosition(u64 frame)
{
    if (m_position == frame) {
        return;
    }
    const int before = xOfFrame(m_position);
    m_position = frame;
    const int now = xOfFrame(frame);
    // only the two cursor columns are repainted; a 189 second clip would
    // otherwise redraw thousands of peak columns thirty times a second
    if (std::abs(now - before) > 2) {
        update(QRect(std::min(before, now) - 1, 0, 3, height()));
        update(QRect(std::max(before, now) - 1, 0, 3, height()));
    } else {
        update(QRect(std::min(before, now) - 1, 0, std::abs(now - before) + 3, height()));
    }
}

void WaveformView::reduce()
{
    if (!m_clip || width() <= 0) {
        m_peaks = Waveform{};
        return;
    }
    m_peaks = reduceWaveform(*m_clip, static_cast<u32>(width()));
}

void WaveformView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (event->size().width() != event->oldSize().width()) {
        reduce();
    }
}

u64 WaveformView::frameAt(int x) const
{
    if (!m_clip || width() <= 0) {
        return 0;
    }
    const int column = std::clamp(x, 0, width() - 1);
    return frameOfColumn(static_cast<u32>(column), static_cast<u32>(width()), m_clip->frameCount());
}

int WaveformView::xOfFrame(u64 frame) const
{
    if (!m_clip || width() <= 0) {
        return 0;
    }
    return static_cast<int>(columnOfFrame(frame, static_cast<u32>(width()), m_clip->frameCount()));
}

void WaveformView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !m_clip) {
        QWidget::mousePressEvent(event);
        return;
    }
    emit seekRequested(frameAt(event->position().toPoint().x()));
}

void WaveformView::mouseMoveEvent(QMouseEvent* event)
{
    if ((event->buttons() & Qt::LeftButton) == 0 || !m_clip) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    emit seekRequested(frameAt(event->position().toPoint().x()));
}

void WaveformView::paintEvent(QPaintEvent* event)
{
    QPainter painter(this);
    painter.fillRect(event->rect(), kBackground);
    if (m_peaks.empty() || !m_clip) {
        painter.setPen(kRowLabel);
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("No sound open"));
        return;
    }

    const int rows = static_cast<int>(m_peaks.channels);
    const int rowHeight = height() / rows;
    const int firstColumn = std::max(event->rect().left(), 0);
    const int lastColumn = std::min(event->rect().right() + 1, static_cast<int>(m_peaks.columns));

    // the loop region under the peaks, so the waveform stays readable on it
    if (m_range.length() > 0 && m_range.length() < m_clip->frameCount()) {
        const int from = xOfFrame(m_range.begin);
        const int to = xOfFrame(m_range.end > 0 ? m_range.end - 1 : 0);
        painter.fillRect(QRect(from, 0, std::max(to - from, 1), height()), kLoopFill);
        painter.setPen(kLoopEdge);
        painter.drawLine(from, 0, from, height());
        painter.drawLine(to, 0, to, height());
    }

    for (int row = 0; row < rows; ++row) {
        const int rowTop = row * rowHeight + kRowGap;
        const int rowBottom = (row + 1) * rowHeight - kRowGap;
        const int middle = (rowTop + rowBottom) / 2;
        const int half = std::max((rowBottom - rowTop) / 2, 1);
        painter.setPen(kMidLine);
        painter.drawLine(event->rect().left(), middle, event->rect().right(), middle);

        painter.setPen(kPeaks);
        const WaveformColumn* peaks = m_peaks.row(static_cast<u16>(row));
        for (int x = firstColumn; x < lastColumn; ++x) {
            const WaveformColumn& column = peaks[x];
            // 32768 rather than 32767: the low end of the sample range is one
            // step further out, and a full scale sample has to stay inside
            const int top = middle - column.high * half / 32768;
            const int bottom = middle - column.low * half / 32768;
            painter.drawLine(x, top, x, bottom);
        }
        if (rows > 1) {
            painter.setPen(kRowLabel);
            painter.drawText(QRect(4, rowTop, 60, 14), Qt::AlignLeft | Qt::AlignTop,
                             row == 0 ? QStringLiteral("L") : QStringLiteral("R"));
        }
    }

    const int cursor = xOfFrame(m_position);
    painter.setPen(kCursor);
    painter.drawLine(cursor, 0, cursor, height());
}

} // namespace th::app
