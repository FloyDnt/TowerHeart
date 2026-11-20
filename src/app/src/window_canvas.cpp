#include "texture_frame.hpp"
#include "window_document.hpp"

#include <th/core/strings.hpp>

#include <QFont>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace th::app {

namespace {

/// The scale at which the design space fills the canvas, a margin around it.
float fittedZoom(int width, int height)
{
    constexpr int kMargin = 16;
    const float across = static_cast<float>(std::max(1, width - 2 * kMargin)) / static_cast<float>(ui::kDesignWidth);
    const float down = static_cast<float>(std::max(1, height - 2 * kMargin)) / static_cast<float>(ui::kDesignHeight);
    return std::clamp(std::min(across, down), kMinZoom, kMaxZoom);
}

QRectF rectOf(const DesignRect& rect)
{
    return QRectF(rect.left, rect.top, rect.width, rect.height);
}

/// The stored colour 0x00BBGGRR of a style.
QColor colourOf(u32 stored)
{
    return QColor(static_cast<int>(stored & 0xFFu), static_cast<int>((stored >> 8) & 0xFFu),
                  static_cast<int>((stored >> 16) & 0xFFu));
}

Qt::Alignment alignmentOf(i32 alignment)
{
    switch (alignment) {
    case 2: return Qt::AlignLeft | Qt::AlignVCenter;
    case 3: return Qt::AlignRight | Qt::AlignVCenter;
    default: return Qt::AlignCenter;
    }
}

bool drawsText(ui::ControlKind kind)
{
    return kind == ui::ControlKind::Label || kind == ui::ControlKind::Button || kind == ui::ControlKind::ListBox ||
           kind == ui::ControlKind::Edit || kind == ui::ControlKind::Memo;
}

} // namespace

WindowCanvas::WindowCanvas(QWidget* parent) : QWidget(parent)
{
    setMouseTracking(false);
    setMinimumSize(320, 200);
    setFocusPolicy(Qt::ClickFocus);
}

void WindowCanvas::setWindow(std::shared_ptr<const OpenWindow> window, std::vector<QString> texts,
                             std::map<std::string, QString> families)
{
    m_window = std::move(window);
    m_texts = std::move(texts);
    m_families = std::move(families);
    m_images.clear();
    m_selected.reset();
    if (m_window) {
        for (const auto& [key, picture] : m_window->images) {
            const QImage wrapped(picture.rgba.data(), picture.width, picture.height, picture.width * 4,
                                 QImage::Format_RGBA8888);
            m_images.emplace(key, wrapped.copy());
        }
    }
    fit();
}

void WindowCanvas::setTexts(std::vector<QString> texts)
{
    m_texts = std::move(texts);
    update();
}

void WindowCanvas::setHiddenShown(bool shown)
{
    m_hiddenShown = shown;
    update();
}

void WindowCanvas::setSelected(std::optional<size_t> index)
{
    m_selected = index;
    update();
}

void WindowCanvas::fit()
{
    m_zoom = fittedZoom(width(), height());
    m_origin = QPointF((width() - ui::kDesignWidth * m_zoom) / 2.0, (height() - ui::kDesignHeight * m_zoom) / 2.0);
    m_fitted = true;
    update();
}

void WindowCanvas::setView(float zoom, QPointF origin)
{
    m_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    m_origin = origin;
    m_fitted = false;
    update();
}

QPointF WindowCanvas::toDesign(QPointF point) const
{
    return (point - m_origin) / static_cast<double>(m_zoom);
}

void WindowCanvas::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(48, 48, 52));
    painter.translate(m_origin);
    painter.scale(m_zoom, m_zoom);
    const QRectF design(0, 0, ui::kDesignWidth, ui::kDesignHeight);
    painter.fillRect(design, Qt::black);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    if (m_window) {
        for (size_t i = 0; i < m_window->controls.size(); ++i) {
            drawControl(painter, i);
        }
    }
    painter.setPen(QPen(QColor(110, 110, 120), 0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(design);
    if (m_window && m_selected && *m_selected < m_window->controls.size()) {
        painter.setPen(QPen(QColor(255, 210, 0), 2.0 / m_zoom));
        painter.drawRect(rectOf(m_window->controls[*m_selected].rect));
    }
}

void WindowCanvas::drawControl(QPainter& painter, size_t index) const
{
    const ViewControl& view = m_window->controls[index];
    if (!view.shown && !m_hiddenShown) {
        return;
    }
    painter.save();
    painter.setOpacity(view.shown ? 1.0 : 0.45);
    const ui::ControlKind kind = view.control->kind;
    if (kind == ui::ControlKind::Model || kind == ui::ControlKind::Effect || !view.sized) {
        drawBox(painter, view);
    } else {
        drawPictures(painter, index);
        if (drawsText(kind)) {
            drawText(painter, index);
        }
        if (kind == ui::ControlKind::TabControl || kind == ui::ControlKind::Gauge ||
            kind == ui::ControlKind::HScrollBar || kind == ui::ControlKind::VScrollBar) {
            // pictures of several pieces the view does not lay out: the outline and the type
            painter.setPen(QPen(QColor(140, 140, 150), 0, Qt::DotLine));
            painter.drawRect(rectOf(view.rect));
        }
    }
    painter.restore();
}

void WindowCanvas::drawPictures(QPainter& painter, size_t index) const
{
    const ViewControl& view = m_window->controls[index];
    const std::vector<DrawnPicture>& pictures = m_window->pictures[index];
    // a background lies between the pieces of the frame the control is drawn with
    DesignRect inside = view.rect;
    for (const DrawnPicture& drawn : pictures) {
        if (drawn.resolved && drawn.frame) {
            inside = insideFrame(view.rect, drawn.sizes);
        }
    }
    for (const DrawnPicture& drawn : pictures) {
        if (!drawn.resolved) {
            continue;
        }
        if (!drawn.frame) {
            const DesignRect& area = drawn.use.fill == PictureFill::Inside ? inside : view.rect;
            if (const auto image = m_images.find(drawn.keys[0]); image != m_images.end() && !area.empty()) {
                painter.drawImage(rectOf(area), image->second);
            }
            continue;
        }
        const std::array<DesignRect, 8> pieces = frameRects(view.rect, drawn.sizes);
        for (size_t i = 0; i < 8; ++i) {
            if (const auto image = m_images.find(drawn.keys[i]); image != m_images.end() && !pieces[i].empty()) {
                painter.drawImage(rectOf(pieces[i]), image->second);
            }
        }
    }
}

void WindowCanvas::drawText(QPainter& painter, size_t index) const
{
    const ViewControl& view = m_window->controls[index];
    if (index >= m_texts.size() || m_texts[index].isEmpty()) {
        return;
    }
    const TextLook look = textLook(*view.control);
    QFont font;
    if (const auto family = m_families.find(str::toLower(look.font)); family != m_families.end()) {
        font.setFamily(family->second);
    }
    const int height = look.height > 0 ? look.height : std::max(8, view.rect.height * 6 / 10);
    font.setPixelSize(std::max(1, height));
    painter.setFont(font);
    painter.setPen(colourOf(look.colour));
    const std::vector<TextRun> runs = textRuns(m_texts[index].toStdString());
    const bool marks = std::any_of(runs.begin(), runs.end(), [](const TextRun& run) { return run.icon >= 0; });
    if (view.control->kind == ui::ControlKind::Memo || !marks) {
        const bool multiline = view.control->kind == ui::ControlKind::Memo;
        painter.drawText(rectOf(view.rect),
                         static_cast<int>(alignmentOf(look.alignment)) | (multiline ? Qt::TextWordWrap : 0),
                         m_texts[index]);
        return;
    }
    drawRuns(painter, view, runs, look.alignment);
}

void WindowCanvas::drawRuns(QPainter& painter, const ViewControl& view, const std::vector<TextRun>& runs,
                            i32 alignment) const
{
    // one line: the words in the font set, each mark <I=n> a small square with its number
    const QFontMetricsF metrics(painter.font());
    const double mark = metrics.height() * 0.8;
    double width = 0.0;
    for (const TextRun& run : runs) {
        width += run.icon >= 0 ? mark + 4.0 : metrics.horizontalAdvance(QString::fromStdString(run.text));
    }
    const QRectF area = rectOf(view.rect);
    double x = alignment == 2 ? area.left() : (alignment == 3 ? area.right() - width : area.center().x() - width / 2);
    const double baseline = area.center().y() + (metrics.ascent() - metrics.descent()) / 2.0;
    const QPen textPen = painter.pen();
    for (const TextRun& run : runs) {
        if (run.icon < 0) {
            const QString words = QString::fromStdString(run.text);
            painter.drawText(QPointF(x, baseline), words);
            x += metrics.horizontalAdvance(words);
            continue;
        }
        const QRectF box(x + 2.0, area.center().y() - mark / 2.0, mark, mark);
        painter.setPen(QPen(QColor(220, 60, 50), 0));
        painter.setBrush(QColor(220, 60, 50, 60));
        painter.drawRoundedRect(box, mark / 6.0, mark / 6.0);
        QFont small = painter.font();
        small.setPixelSize(std::max(1, static_cast<int>(mark * 0.6)));
        painter.save();
        painter.setFont(small);
        painter.drawText(box, Qt::AlignCenter, QString::number(run.icon));
        painter.restore();
        painter.setPen(textPen);
        painter.setBrush(Qt::NoBrush);
        x += mark + 4.0;
    }
}

void WindowCanvas::drawBox(QPainter& painter, const ViewControl& view) const
{
    painter.setPen(QPen(QColor(90, 170, 230), 0, Qt::DashLine));
    painter.setBrush(QColor(90, 170, 230, 40));
    painter.drawRect(rectOf(view.rect));
    QFont font;
    font.setPixelSize(18);
    painter.setFont(font);
    painter.setPen(QColor(150, 200, 240));
    QString label = QString::fromLatin1(ui::controlKindName(view.control->kind)) + QStringLiteral("\n") +
                    QString::fromStdString(view.control->name);
    if (!view.sized) {
        label += QStringLiteral("\n(no size in the record)");
    }
    painter.drawText(rectOf(view.rect).adjusted(4, 4, -4, -4), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, label);
}

void WindowCanvas::resizeEvent(QResizeEvent*)
{
    if (m_fitted) {
        fit();
    }
}

void WindowCanvas::wheelEvent(QWheelEvent* event)
{
    const int direction = event->angleDelta().y() > 0 ? 1 : (event->angleDelta().y() < 0 ? -1 : 0);
    if (direction == 0) {
        return;
    }
    const float next = zoomStep(m_zoom, direction);
    const QPointF anchor = event->position();
    m_origin = anchor - (anchor - m_origin) * static_cast<double>(next / m_zoom);
    m_zoom = next;
    m_fitted = false;
    update();
    event->accept();
}

void WindowCanvas::mousePressEvent(QMouseEvent* event)
{
    m_panning = true;
    m_moved = false;
    m_pressAt = event->position();
    m_lastMouse = event->position();
}

void WindowCanvas::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_panning) {
        return;
    }
    if ((event->position() - m_pressAt).manhattanLength() > 4.0) {
        m_moved = true;
    }
    if (m_moved) {
        m_origin += event->position() - m_lastMouse;
        m_fitted = false;
        update();
    }
    m_lastMouse = event->position();
}

void WindowCanvas::mouseReleaseEvent(QMouseEvent* event)
{
    const bool click = m_panning && !m_moved && event->button() == Qt::LeftButton;
    m_panning = false;
    if (!click || !m_window) {
        return;
    }
    const QPointF at = toDesign(event->position());
    const std::optional<size_t> hit = controlAt(m_window->controls, static_cast<i32>(std::floor(at.x())),
                                                static_cast<i32>(std::floor(at.y())), m_hiddenShown);
    emit controlClicked(hit ? static_cast<int>(*hit) : -1);
}

} // namespace th::app
