#include "cutscene_overlay.hpp"

#include <QFont>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>

namespace th::app {

CutsceneOverlay::CutsceneOverlay(QWidget* parent) : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::NoFocus);
    hide();
}

void CutsceneOverlay::present(float cover, const QColor& color, const QString& line)
{
    const float clamped = std::clamp(cover, 0.0f, 1.0f);
    if (clamped == m_cover && color == m_color && line == m_line) {
        return;
    }
    m_cover = clamped;
    m_color = color;
    m_line = line;
    setVisible(m_cover > 0.0f || !m_line.isEmpty());
    raise();
    update();
}

void CutsceneOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (m_cover > 0.0f) {
        QColor fill = m_color;
        fill.setAlphaF(m_cover);
        painter.fillRect(rect(), fill);
    }
    if (m_line.isEmpty()) {
        return;
    }
    // a subtitle the size the game sets its own: about a twenty-fifth of the
    // height, never smaller than a readable minimum
    QFont font = painter.font();
    font.setPixelSize(std::max(14, height() / 25));
    font.setBold(true);
    painter.setFont(font);
    const int margin = std::max(8, height() / 30);
    const QRect area(width() / 10, 0, width() * 8 / 10, height() - margin);
    const int flags = Qt::AlignHCenter | Qt::AlignBottom | Qt::TextWordWrap;
    const QRect text = painter.boundingRect(area, flags, m_line);
    const int pad = font.pixelSize() / 3;
    QPainterPath box;
    box.addRoundedRect(text.adjusted(-2 * pad, -pad, 2 * pad, pad), pad, pad);
    painter.fillPath(box, QColor(0, 0, 0, 150));
    painter.setPen(QColor(250, 245, 225));
    painter.drawText(area, flags, m_line);
}

} // namespace th::app
