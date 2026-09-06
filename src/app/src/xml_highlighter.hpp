#pragma once

#include <QSyntaxHighlighter>
#include <QTextCharFormat>

class QTextDocument;

namespace th::app {

/// Colours XML text: tags, attribute names, attribute values and comments. A
/// lexical pass only, the way LuaHighlighter is - it does not parse, so it
/// colours whatever a line looks like even when the block as a whole is not
/// well formed (the XML document falls back to showing such a block
/// unchanged, not to switching this off).
class XmlHighlighter : public QSyntaxHighlighter
{
    Q_OBJECT
public:
    explicit XmlHighlighter(QTextDocument* document);

protected:
    void highlightBlock(const QString& text) override;

private:
    /// What the previous line left open: a tag whose attributes run on, or a
    /// comment that has not met "-->" yet.
    enum State
    {
        Normal = 0,
        InTag = 1,
        InComment = 2,
    };

    /// Colours the attributes of a tag starting at `from`, up to and
    /// including the '>', "/>" or "?>" that ends it; leaves InTag behind when
    /// the tag runs past the end of the line.
    int colourAttributes(const QString& text, int from);

    QTextCharFormat m_tag;
    QTextCharFormat m_attribute;
    QTextCharFormat m_value;
    QTextCharFormat m_comment;
};

} // namespace th::app
