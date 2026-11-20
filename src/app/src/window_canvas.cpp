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

Qt::Alignment alignmentOf(TextAlign align)
{
    switch (align) {
    case TextAlign::Left: return Qt::AlignLeft | Qt::AlignVCenter;
    case TextAlign::Right: return Qt::AlignRight | Qt::AlignVCenter;
    case TextAlign::Centre: break;
    }
    return Qt::AlignCenter;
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

void WindowCanvas::replaceWindow(std::shared_ptr<const OpenWindow> window, std::vector<QString> texts)
{
    m_window = std::move(window);
    m_texts = std::move(texts);
    m_images.clear();
    if (m_window) {
        for (const auto& [key, picture] : m_window->images) {
            const QImage wrapped(picture.rgba.data(), picture.width, picture.height, picture.width * 4,
                                 QImage::Format_RGBA8888);
            m_images.emplace(key, wrapped.copy());
        }
    }
    if (m_selected && (!m_window || *m_selected >= m_window->controls.size())) {
        m_selected.reset();
    }
    m_drag = Drag::None;
    update();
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

void WindowCanvas::setBackdrop(QImage backdrop)
{
    m_backdrop = std::move(backdrop);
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
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    // a neutral ground: the grounds of the menus are black at half or less
    painter.fillRect(design, QColor(128, 128, 128));
    if (!m_backdrop.isNull()) {
        painter.drawImage(design, m_backdrop);
    }
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    if (m_window) {
        for (size_t i = 0; i < m_window->controls.size(); ++i) {
            drawControl(painter, i);
        }
    }
    painter.setPen(QPen(QColor(110, 110, 120), 0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(design);
    drawSelection(painter);
}

void WindowCanvas::drawSelection(QPainter& painter) const
{
    if (!m_window || !m_selected || *m_selected >= m_window->controls.size()) {
        return;
    }
    const ViewControl& view = m_window->controls[*m_selected];
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(255, 210, 0), 2.0 / m_zoom));
    painter.drawRect(rectOf(view.rect));
    if ((m_drag == Drag::Move || m_drag == Drag::Size) && m_moved) {
        // where the release puts it
        painter.setPen(QPen(QColor(120, 230, 255), 2.0 / m_zoom, Qt::DashLine));
        painter.drawRect(rectOf(draggedRect()));
    }
    if (!m_editable || !view.sized) {
        return;
    }
    const double half = 4.0 / m_zoom;
    painter.setPen(QPen(QColor(40, 40, 40), 1.0 / m_zoom));
    painter.setBrush(QColor(255, 210, 0));
    const QRectF r = rectOf(view.rect);
    const std::array<QPointF, 8> points{
        r.topLeft(),     QPointF(r.center().x(), r.top()),    r.topRight(),   QPointF(r.right(), r.center().y()),
        r.bottomRight(), QPointF(r.center().x(), r.bottom()), r.bottomLeft(), QPointF(r.left(), r.center().y())};
    for (const QPointF& point : points) {
        painter.drawRect(QRectF(point.x() - half, point.y() - half, 2 * half, 2 * half));
    }
}

int WindowCanvas::handleAt(QPointF point) const
{
    if (!m_editable || !m_window || !m_selected || !m_window->controls[*m_selected].sized) {
        return -1;
    }
    const DesignRect& d = m_window->controls[*m_selected].rect;
    const QRectF r =
        QRectF(m_origin.x() + d.left * m_zoom, m_origin.y() + d.top * m_zoom, d.width * m_zoom, d.height * m_zoom);
    const std::array<QPointF, 8> points{
        r.topLeft(),     QPointF(r.center().x(), r.top()),    r.topRight(),   QPointF(r.right(), r.center().y()),
        r.bottomRight(), QPointF(r.center().x(), r.bottom()), r.bottomLeft(), QPointF(r.left(), r.center().y())};
    for (size_t i = 0; i < points.size(); ++i) {
        if (std::abs(points[i].x() - point.x()) <= 6.0 && std::abs(points[i].y() - point.y()) <= 6.0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

DesignRect WindowCanvas::draggedRect() const
{
    DesignRect r = m_window->controls[*m_selected].rect;
    const QPointF delta = (m_lastMouse - m_pressAt) / static_cast<double>(m_zoom);
    const i32 dx = static_cast<i32>(std::lround(delta.x()));
    const i32 dy = static_cast<i32>(std::lround(delta.y()));
    if (m_drag == Drag::Move) {
        return DesignRect{r.left + dx, r.top + dy, r.width, r.height};
    }
    // the corners and edges a handle carries: 0 top left, clockwise to 7 the left edge
    const bool left = m_handle == 0 || m_handle == 6 || m_handle == 7;
    const bool right = m_handle == 2 || m_handle == 3 || m_handle == 4;
    const bool top = m_handle == 0 || m_handle == 1 || m_handle == 2;
    const bool bottom = m_handle == 4 || m_handle == 5 || m_handle == 6;
    if (left) {
        r.left += dx;
        r.width -= dx;
    }
    r.width += right ? dx : 0;
    if (top) {
        r.top += dy;
        r.height -= dy;
    }
    r.height += bottom ? dy : 0;
    return r;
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
                         static_cast<int>(alignmentOf(look.align)) | (multiline ? Qt::TextWordWrap : 0),
                         m_texts[index]);
        return;
    }
    drawRuns(painter, view, runs, look.align);
}

void WindowCanvas::drawRuns(QPainter& painter, const ViewControl& view, const std::vector<TextRun>& runs,
                            TextAlign align) const
{
    // one line: the words in the font set, each mark <I=n> a small square with its number
    const QFontMetricsF metrics(painter.font());
    const double mark = metrics.height() * 0.8;
    double width = 0.0;
    for (const TextRun& run : runs) {
        width += run.icon >= 0 ? mark + 4.0 : metrics.horizontalAdvance(QString::fromStdString(run.text));
    }
    const QRectF area = rectOf(view.rect);
    double x = align == TextAlign::Left    ? area.left()
               : align == TextAlign::Right ? area.right() - width
                                           : area.center().x() - width / 2;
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
    m_moved = false;
    m_pressAt = event->position();
    m_lastMouse = event->position();
    m_drag = Drag::Pan;
    if (event->button() != Qt::LeftButton || !m_editable || !m_window || !m_selected) {
        return;
    }
    m_handle = handleAt(event->position());
    if (m_handle >= 0) {
        m_drag = Drag::Size;
        return;
    }
    const QPointF at = toDesign(event->position());
    if (m_window->controls[*m_selected].rect.contains(static_cast<i32>(std::floor(at.x())),
                                                      static_cast<i32>(std::floor(at.y())))) {
        m_drag = Drag::Move;
    }
}

void WindowCanvas::mouseMoveEvent(QMouseEvent* event)
{
    if (m_drag == Drag::None) {
        return;
    }
    if ((event->position() - m_pressAt).manhattanLength() > 4.0) {
        m_moved = true;
    }
    if (m_moved && m_drag == Drag::Pan) {
        m_origin += event->position() - m_lastMouse;
        m_fitted = false;
    }
    m_lastMouse = event->position();
    if (m_moved) {
        update();
    }
}

void WindowCanvas::mouseReleaseEvent(QMouseEvent* event)
{
    m_lastMouse = event->position();
    endDrag(event);
    m_drag = Drag::None;
    m_handle = -1;
    update();
}

void WindowCanvas::endDrag(QMouseEvent* event)
{
    if (!m_window) {
        return;
    }
    if (m_moved && (m_drag == Drag::Move || m_drag == Drag::Size)) {
        const DesignRect from = m_window->controls[*m_selected].rect;
        const DesignRect to = draggedRect();
        const int index = static_cast<int>(*m_selected);
        if (m_drag == Drag::Move) {
            emit controlMoved(index, to.left - from.left, to.top - from.top);
        } else {
            emit controlSized(index, to.left, to.top, to.width, to.height);
        }
        return;
    }
    if (m_moved || event->button() != Qt::LeftButton) {
        return;
    }
    const QPointF at = toDesign(event->position());
    const std::optional<size_t> hit = controlAt(m_window->controls, static_cast<i32>(std::floor(at.x())),
                                                static_cast<i32>(std::floor(at.y())), m_hiddenShown);
    emit controlClicked(hit ? static_cast<int>(*hit) : -1);
}

} // namespace th::app
