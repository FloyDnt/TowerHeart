#include "xml_highlighter.hpp"

#include <QColor>
#include <QTextDocument>

namespace th::app {
namespace {

bool isNameChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-') || c == QLatin1Char('.') ||
           c == QLatin1Char(':');
}

} // namespace

XmlHighlighter::XmlHighlighter(QTextDocument* document) : QSyntaxHighlighter(document)
{
    m_tag.setForeground(QColor(0x7f, 0xa8, 0xff));
    m_tag.setFontWeight(QFont::DemiBold);
    m_attribute.setForeground(QColor(0x62, 0xd0, 0xc0));
    m_value.setForeground(QColor(0xc8, 0xa4, 0x6a));
    m_comment.setForeground(QColor(0x74, 0x7c, 0x88));
    m_comment.setFontItalic(true);
}

int XmlHighlighter::colourAttributes(const QString& text, int from)
{
    int i = from;
    while (i < text.size()) {
        while (i < text.size() && text.at(i).isSpace()) {
            ++i;
        }
        if (i >= text.size()) {
            break;
        }
        if (text.at(i) == QLatin1Char('>')) {
            setFormat(i, 1, m_tag);
            return i + 1;
        }
        if (text.at(i) == QLatin1Char('/') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('>')) {
            setFormat(i, 2, m_tag);
            return i + 2;
        }
        if (text.at(i) == QLatin1Char('?') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('>')) {
            setFormat(i, 2, m_tag);
            return i + 2;
        }
        const int nameStart = i;
        while (i < text.size() && isNameChar(text.at(i))) {
            ++i;
        }
        if (i == nameStart) {
            // neither an attribute nor the end of the tag: a line the parser
            // would reject too; stop trying to make sense of it
            break;
        }
        setFormat(nameStart, i - nameStart, m_attribute);
        while (i < text.size() && text.at(i).isSpace()) {
            ++i;
        }
        if (i >= text.size() || text.at(i) != QLatin1Char('=')) {
            continue;
        }
        ++i;
        while (i < text.size() && text.at(i).isSpace()) {
            ++i;
        }
        if (i >= text.size() || (text.at(i) != QLatin1Char('"') && text.at(i) != QLatin1Char('\''))) {
            continue;
        }
        const QChar quote = text.at(i);
        const int valueStart = i;
        ++i;
        while (i < text.size() && text.at(i) != quote) {
            ++i;
        }
        i = i < text.size() ? i + 1 : text.size();
        setFormat(valueStart, i - valueStart, m_value);
    }
    setCurrentBlockState(InTag); // the tag runs on to the next line
    return text.size();
}

void XmlHighlighter::highlightBlock(const QString& text)
{
    setCurrentBlockState(Normal);
    int i = 0;
    if (previousBlockState() == InComment) {
        const int close = text.indexOf(QStringLiteral("-->"));
        if (close < 0) {
            setFormat(0, text.size(), m_comment);
            setCurrentBlockState(InComment);
            return;
        }
        setFormat(0, close + 3, m_comment);
        i = close + 3;
    } else if (previousBlockState() == InTag) {
        i = colourAttributes(text, 0);
        if (currentBlockState() == InTag) {
            return; // still open past this line too
        }
    }

    while (i < text.size()) {
        const int open = text.indexOf(QLatin1Char('<'), i);
        if (open < 0) {
            break;
        }
        if (text.mid(open, 4) == QLatin1String("<!--")) {
            const int close = text.indexOf(QStringLiteral("-->"), open + 4);
            if (close < 0) {
                setFormat(open, text.size() - open, m_comment);
                setCurrentBlockState(InComment);
                return;
            }
            setFormat(open, close + 3 - open, m_comment);
            i = close + 3;
            continue;
        }
        const bool closing = text.mid(open, 2) == QLatin1String("</");
        const bool instruction = text.mid(open, 2) == QLatin1String("<?");
        const int nameStart = open + (closing || instruction ? 2 : 1);
        int name = nameStart;
        while (name < text.size() && isNameChar(text.at(name))) {
            ++name;
        }
        setFormat(open, name - open, m_tag);
        i = colourAttributes(text, name);
        if (currentBlockState() == InTag) {
            return;
        }
    }
}

} // namespace th::app
