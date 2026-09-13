#include "hex_view.hpp"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QResizeEvent>
#include <QScrollBar>

#include <algorithm>

namespace th::app {
namespace {

constexpr int kMargin = 6;
constexpr int kGroupGap = 2; // characters between the offset, the hex and the ASCII columns

char printable(u8 byte)
{
    return (byte >= 0x20 && byte < 0x7f) ? static_cast<char>(byte) : '.';
}

QString hexByte(u8 byte)
{
    static const char* digits = "0123456789abcdef";
    QString out;
    out += QLatin1Char(digits[byte >> 4]);
    out += QLatin1Char(digits[byte & 0x0f]);
    return out;
}

} // namespace

HexView::HexView(QWidget* parent) : QAbstractScrollArea(parent)
{
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setCursor(Qt::IBeamCursor);
    viewport()->setBackgroundRole(QPalette::Base);
    viewport()->setAutoFillBackground(true);
    setToolTip(QStringLiteral("Bytes of the record: arrows and Page Up/Down move the cursor,"
                              " dragging marks a run, Ctrl+C copies it as hex"));
    updateMetrics();
}

void HexView::updateMetrics()
{
    const QFontMetrics metrics(font());
    m_metrics.cell = std::max(1, metrics.horizontalAdvance(QLatin1Char('0')));
    m_metrics.line = metrics.height();
    m_metrics.ascent = metrics.ascent();
    // the offset column is as wide as the largest offset of the range needs
    const u64 last = m_layout.span.end;
    int digits = 8;
    for (u64 bound = 1ull << 32; bound != 0 && last >= bound; bound <<= 4) {
        ++digits;
    }
    m_metrics.offsetChars = digits;
}

void HexView::setData(ByteSpan bytes, Span span)
{
    m_data = bytes.data();
    m_size = bytes.size();
    m_layout.span = Span{std::min<u64>(span.offset, m_size), std::min<u64>(span.end, m_size)};
    m_highlight = Span{};
    m_cursor = m_layout.span.offset;
    m_anchor = m_cursor;
    m_selection = m_layout.span.empty() ? Span{} : Span{m_cursor, m_cursor + 1};
    updateMetrics();
    updateScrollBars();
    verticalScrollBar()->setValue(0);
    horizontalScrollBar()->setValue(0);
    viewport()->update();
    emit cursorMoved(m_cursor);
}

void HexView::clear()
{
    m_data = nullptr;
    m_size = 0;
    m_layout.span = Span{};
    m_highlight = Span{};
    m_selection = Span{};
    m_cursor = 0;
    m_anchor = 0;
    updateScrollBars();
    viewport()->update();
}

int HexView::contentWidth() const
{
    const int chars = m_metrics.offsetChars + kGroupGap + static_cast<int>(kBytesPerLine) * 3 - 1 + kGroupGap +
                      static_cast<int>(kBytesPerLine);
    return kMargin * 2 + chars * m_metrics.cell;
}

QSize HexView::sizeHint() const
{
    const int bars = verticalScrollBar()->sizeHint().width() + frameWidth() * 2;
    return {contentWidth() + bars, m_metrics.line * 24};
}

int HexView::hexColumnX(size_t column) const
{
    const int start = kMargin + (m_metrics.offsetChars + kGroupGap) * m_metrics.cell;
    return start + static_cast<int>(column) * 3 * m_metrics.cell;
}

int HexView::asciiColumnX(size_t column) const
{
    const int start = hexColumnX(kBytesPerLine) + (kGroupGap - 1) * m_metrics.cell;
    return start + static_cast<int>(column) * m_metrics.cell;
}

u64 HexView::visibleRows() const
{
    return static_cast<u64>(std::max(1, viewport()->height() / std::max(1, m_metrics.line)));
}

u64 HexView::firstVisibleRow() const
{
    return static_cast<u64>(std::max(0, verticalScrollBar()->value()));
}

void HexView::updateScrollBars()
{
    const u64 rows = m_layout.rows();
    const u64 page = visibleRows();
    const auto maximum = static_cast<int>(rows > page ? rows - page : 0);
    verticalScrollBar()->setRange(0, maximum);
    verticalScrollBar()->setPageStep(static_cast<int>(page));
    verticalScrollBar()->setSingleStep(1);

    const int extra = std::max(0, contentWidth() - viewport()->width());
    horizontalScrollBar()->setRange(0, extra);
    horizontalScrollBar()->setPageStep(viewport()->width());
    horizontalScrollBar()->setSingleStep(m_metrics.cell);
}

void HexView::resizeEvent(QResizeEvent* event)
{
    QAbstractScrollArea::resizeEvent(event);
    updateScrollBars();
}

void HexView::ensureVisible(u64 offset)
{
    if (m_layout.span.empty()) {
        return;
    }
    const u64 row = m_layout.rowOf(offset);
    const u64 first = firstVisibleRow();
    const u64 page = visibleRows();
    if (row < first) {
        verticalScrollBar()->setValue(static_cast<int>(row));
    } else if (row >= first + page) {
        verticalScrollBar()->setValue(static_cast<int>(row - page + 1));
    }
}

void HexView::setSelectionFrom(u64 anchor, u64 head)
{
    const u64 from = std::min(anchor, head);
    const u64 to = std::max(anchor, head);
    m_selection = Span{from, std::min<u64>(to + 1, m_layout.span.end)};
}

void HexView::moveCursor(u64 offset, bool extend)
{
    if (m_layout.span.empty()) {
        return;
    }
    const u64 wanted = m_layout.offsetAt(m_layout.rowOf(offset), m_layout.columnOf(offset));
    m_cursor = wanted;
    if (!extend) {
        m_anchor = m_cursor;
    }
    setSelectionFrom(m_anchor, m_cursor);
    ensureVisible(m_cursor);
    viewport()->update();
    emit cursorMoved(m_cursor);
}

void HexView::scrollToTop(u64 offset)
{
    if (m_layout.span.empty()) {
        return;
    }
    const u64 row = m_layout.rowOf(offset);
    const u64 lead = 2; // a couple of lines of context above the field
    verticalScrollBar()->setValue(static_cast<int>(row > lead ? row - lead : 0));
}

void HexView::highlight(Span span)
{
    m_highlight = span;
    if (!span.empty()) {
        scrollToTop(span.offset);
    }
    viewport()->update();
}

void HexView::clearHighlight()
{
    m_highlight = Span{};
    viewport()->update();
}

u64 HexView::offsetAt(const QPoint& point) const
{
    if (m_layout.span.empty()) {
        return 0;
    }
    const int scrolled = point.x() + horizontalScrollBar()->value();
    const u64 row = firstVisibleRow() + static_cast<u64>(std::max(0, point.y()) / std::max(1, m_metrics.line));
    const int asciiStart = asciiColumnX(0);
    size_t column = 0;
    if (scrolled >= asciiStart) {
        column = static_cast<size_t>(std::max(0, scrolled - asciiStart) / m_metrics.cell);
    } else {
        const int hexStart = hexColumnX(0);
        column = static_cast<size_t>(std::max(0, scrolled - hexStart) / (3 * m_metrics.cell));
    }
    column = std::min<size_t>(column, kBytesPerLine - 1);
    return m_layout.offsetAt(row, column);
}

void HexView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || m_layout.span.empty()) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    m_dragging = true;
    moveCursor(offsetAt(event->position().toPoint()), event->modifiers().testFlag(Qt::ShiftModifier));
}

void HexView::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_dragging) {
        QAbstractScrollArea::mouseMoveEvent(event);
        return;
    }
    if (!event->buttons().testFlag(Qt::LeftButton)) {
        m_dragging = false;
        return;
    }
    moveCursor(offsetAt(event->position().toPoint()), true);
}

void HexView::keyPressEvent(QKeyEvent* event)
{
    if (m_layout.span.empty()) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copyHex();
        return;
    }
    const bool extend = event->modifiers().testFlag(Qt::ShiftModifier);
    const u64 line = kBytesPerLine;
    const u64 page = visibleRows() * line;
    const u64 first = m_layout.span.offset;
    const u64 last = m_layout.span.end - 1;
    u64 target = m_cursor;
    switch (event->key()) {
    case Qt::Key_Left: target = m_cursor > first ? m_cursor - 1 : first; break;
    case Qt::Key_Right: target = m_cursor + 1; break;
    case Qt::Key_Up: target = m_cursor >= first + line ? m_cursor - line : m_cursor; break;
    case Qt::Key_Down: target = m_cursor + line; break;
    case Qt::Key_PageUp: target = m_cursor >= first + page ? m_cursor - page : first; break;
    case Qt::Key_PageDown: target = m_cursor + page; break;
    case Qt::Key_Home:
        target =
            event->modifiers().testFlag(Qt::ControlModifier) ? first : m_layout.offsetAt(m_layout.rowOf(m_cursor), 0);
        break;
    case Qt::Key_End:
        target = event->modifiers().testFlag(Qt::ControlModifier)
                     ? last
                     : m_layout.offsetAt(m_layout.rowOf(m_cursor), kBytesPerLine - 1);
        break;
    default: QAbstractScrollArea::keyPressEvent(event); return;
    }
    moveCursor(std::min(target, last), extend);
}

void HexView::contextMenuEvent(QContextMenuEvent* event)
{
    if (m_layout.span.empty()) {
        return;
    }
    QMenu menu(this);
    QAction* asHex = menu.addAction(QStringLiteral("Copy as &hex"));
    asHex->setToolTip(QStringLiteral("The marked bytes as hex digits"));
    connect(asHex, &QAction::triggered, this, &HexView::copyHex);
    QAction* asText = menu.addAction(QStringLiteral("Copy as &text"));
    asText->setToolTip(QStringLiteral("The marked bytes as printable ASCII"));
    connect(asText, &QAction::triggered, this, &HexView::copyAscii);
    menu.exec(event->globalPos());
}

ByteSpan HexView::selectedBytes() const
{
    if (m_data == nullptr || m_selection.empty()) {
        return {};
    }
    const u64 from = std::max(m_selection.offset, m_layout.span.offset);
    const u64 to = std::min(m_selection.end, m_layout.span.end);
    if (to <= from) {
        return {};
    }
    return ByteSpan(m_data + static_cast<size_t>(from), static_cast<size_t>(to - from));
}

QString HexView::selectedHex() const
{
    const ByteSpan bytes = selectedBytes();
    QString out;
    out.reserve(static_cast<qsizetype>(bytes.size()) * 3);
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (i != 0) {
            out += QLatin1Char(' ');
        }
        out += hexByte(bytes[i]);
    }
    return out;
}

QString HexView::selectedAscii() const
{
    const ByteSpan bytes = selectedBytes();
    QString out;
    out.reserve(static_cast<qsizetype>(bytes.size()));
    for (const u8 byte : bytes) {
        out += QLatin1Char(printable(byte));
    }
    return out;
}

void HexView::copyHex()
{
    QApplication::clipboard()->setText(selectedHex());
}

void HexView::copyAscii()
{
    QApplication::clipboard()->setText(selectedAscii());
}

void HexView::paintEvent(QPaintEvent* event)
{
    QPainter painter(viewport());
    painter.setFont(font());
    const QPalette& colors = palette();
    if (m_data == nullptr || m_layout.span.empty()) {
        painter.setPen(colors.color(QPalette::Disabled, QPalette::Text));
        painter.drawText(viewport()->rect(), Qt::AlignCenter, QStringLiteral("No bytes open"));
        return;
    }

    const QColor highlightFill(0x4f, 0x8c, 0xff, 0x40);
    const QColor selectionFill = colors.color(QPalette::Highlight);
    const QColor offsetInk = colors.color(QPalette::Disabled, QPalette::Text);
    const QColor ink = colors.color(QPalette::Text);

    const int scrollX = horizontalScrollBar()->value();
    painter.translate(-scrollX, 0);
    const u64 first = firstVisibleRow();
    const u64 rows = m_layout.rows();
    const int lineHeight = std::max(1, m_metrics.line);
    const u64 lastRow = std::min<u64>(rows, first + visibleRows() + 1);

    for (u64 row = first; row < lastRow; ++row) {
        const int y = static_cast<int>(row - first) * lineHeight;
        const int baseline = y + m_metrics.ascent;
        const size_t bytes = m_layout.bytesOnRow(row);
        const u64 rowStart = m_layout.offsetAt(row, 0);

        // the field of the selected node first, the marked run over it
        const lab::HexLayout::Cells marked = m_layout.rowCells(row, m_highlight);
        if (!marked.empty()) {
            painter.fillRect(QRect(hexColumnX(marked.first), y,
                                   static_cast<int>(marked.count()) * 3 * m_metrics.cell - m_metrics.cell, lineHeight),
                             highlightFill);
            painter.fillRect(
                QRect(asciiColumnX(marked.first), y, static_cast<int>(marked.count()) * m_metrics.cell, lineHeight),
                highlightFill);
        }
        const lab::HexLayout::Cells picked = m_layout.rowCells(row, m_selection);
        if (!picked.empty()) {
            painter.fillRect(QRect(hexColumnX(picked.first), y,
                                   static_cast<int>(picked.count()) * 3 * m_metrics.cell - m_metrics.cell, lineHeight),
                             selectionFill);
            painter.fillRect(
                QRect(asciiColumnX(picked.first), y, static_cast<int>(picked.count()) * m_metrics.cell, lineHeight),
                selectionFill);
        }

        painter.setPen(offsetInk);
        painter.drawText(kMargin, baseline,
                         QStringLiteral("%1").arg(rowStart, m_metrics.offsetChars, 16, QLatin1Char('0')));

        for (size_t column = 0; column < bytes; ++column) {
            const u64 at = rowStart + column;
            const u8 byte = m_data[static_cast<size_t>(at)];
            const bool inSelection = m_selection.contains(at);
            painter.setPen(inSelection ? colors.color(QPalette::HighlightedText) : ink);
            painter.drawText(hexColumnX(column), baseline, hexByte(byte));
            painter.drawText(asciiColumnX(column), baseline, QString(QLatin1Char(printable(byte))));
        }
    }
    // the cursor sits on one byte and stays visible on top of both fills
    if (m_layout.contains(m_cursor)) {
        const u64 row = m_layout.rowOf(m_cursor);
        if (row >= first && row < lastRow) {
            const int y = static_cast<int>(row - first) * lineHeight;
            const size_t column = m_layout.columnOf(m_cursor);
            painter.setPen(colors.color(QPalette::Text));
            painter.drawRect(QRect(hexColumnX(column) - 1, y, 2 * m_metrics.cell + 1, lineHeight - 1));
        }
    }
    Q_UNUSED(event);
}

} // namespace th::app
