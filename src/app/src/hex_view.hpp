#pragma once

#include <th/core/types.hpp>
#include <th/lab/hex_layout.hpp>

#include <QAbstractScrollArea>
#include <QString>

namespace th::app {

/// Hex view of a byte range: the absolute offset, sixteen bytes and the same
/// bytes as printable ASCII. Only the lines the viewport shows are painted, so
/// the largest pack of the game costs the same as a single record. The bytes
/// are borrowed, never copied: whoever calls setData() keeps them alive for as
/// long as the view shows them.
class HexView : public QAbstractScrollArea
{
    Q_OBJECT
public:
    static constexpr size_t kBytesPerLine = 16;

    explicit HexView(QWidget* parent = nullptr);

    /// Shows [span.offset, span.end) of `bytes`. The cursor goes to the first
    /// byte of the range and the field highlight is dropped.
    void setData(ByteSpan bytes, Span span);
    void clear();

    [[nodiscard]] u64 cursor() const { return m_cursor; }
    /// The bytes the user marked; one byte wide when nothing was dragged.
    [[nodiscard]] Span selection() const { return m_selection; }

    /// Moves the cursor and brings its line into view. `extend` grows the
    /// selection from the anchor instead of starting a new one.
    void moveCursor(u64 offset, bool extend = false);

    /// Tints the bytes of a field and scrolls to its first line.
    void highlight(Span span);
    void clearHighlight();
    [[nodiscard]] Span highlighted() const { return m_highlight; }

    [[nodiscard]] QString selectedHex() const;
    [[nodiscard]] QString selectedAscii() const;

    /// The width a whole line needs, so a splitter can hand the view the room
    /// for sixteen bytes and the ASCII column instead of guessing.
    [[nodiscard]] QSize sizeHint() const override;

signals:
    /// The cursor sits on this byte now; the offset is absolute in the file.
    void cursorMoved(quint64 offset);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    /// Pixel geometry of one line, recomputed whenever the font changes.
    struct Metrics
    {
        int cell = 8;  // width of one character
        int line = 14; // height of one line
        int ascent = 11;
        int offsetChars = 8; // hex digits of the offset column
    };

    void updateMetrics();
    void updateScrollBars();
    /// First byte the point stands on, or the end of the range when it stands
    /// past the last line.
    [[nodiscard]] u64 offsetAt(const QPoint& point) const;
    [[nodiscard]] int hexColumnX(size_t column) const;
    [[nodiscard]] int asciiColumnX(size_t column) const;
    [[nodiscard]] int contentWidth() const;
    [[nodiscard]] u64 firstVisibleRow() const;
    [[nodiscard]] u64 visibleRows() const;
    void ensureVisible(u64 offset);
    /// Puts the line of `offset` near the top of the viewport instead of just
    /// inside it: a field the tree points at is read from its first byte down.
    void scrollToTop(u64 offset);
    void setSelectionFrom(u64 anchor, u64 head);
    /// The bytes of the selection, cut to what the range actually holds.
    [[nodiscard]] ByteSpan selectedBytes() const;
    void copyHex();
    void copyAscii();

    const u8* m_data = nullptr;
    size_t m_size = 0;
    lab::HexLayout m_layout{Span{}, kBytesPerLine};
    Metrics m_metrics;
    u64 m_cursor = 0;
    u64 m_anchor = 0;
    Span m_selection;
    Span m_highlight;
    bool m_dragging = false;
};

} // namespace th::app
