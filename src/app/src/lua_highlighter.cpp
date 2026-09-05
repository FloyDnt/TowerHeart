#include "lua_highlighter.hpp"

#include <QColor>
#include <QTextDocument>

namespace th::app {
namespace {

/// The reserved words of Lua 5.0. The list gained nothing in 5.1, so it is
/// the whole set the scripts of the game can use.
const QSet<QString>& keywords()
{
    static const QSet<QString> words{QStringLiteral("and"),    QStringLiteral("break"),  QStringLiteral("do"),
                                     QStringLiteral("else"),   QStringLiteral("elseif"), QStringLiteral("end"),
                                     QStringLiteral("false"),  QStringLiteral("for"),    QStringLiteral("function"),
                                     QStringLiteral("if"),     QStringLiteral("in"),     QStringLiteral("local"),
                                     QStringLiteral("nil"),    QStringLiteral("not"),    QStringLiteral("or"),
                                     QStringLiteral("repeat"), QStringLiteral("return"), QStringLiteral("then"),
                                     QStringLiteral("true"),   QStringLiteral("until"),  QStringLiteral("while")};
    return words;
}

bool isWordStart(QChar c)
{
    return c.isLetter() || c == QLatin1Char('_');
}

bool isWordPart(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

} // namespace

LuaHighlighter::LuaHighlighter(QTextDocument* document) : QSyntaxHighlighter(document)
{
    m_keyword.setForeground(QColor(0x7f, 0xa8, 0xff));
    m_keyword.setFontWeight(QFont::DemiBold);
    m_string.setForeground(QColor(0xc8, 0xa4, 0x6a));
    m_number.setForeground(QColor(0x9d, 0xd6, 0x8c));
    m_comment.setForeground(QColor(0x74, 0x7c, 0x88));
    m_comment.setFontItalic(true);
    m_global.setForeground(QColor(0x62, 0xd0, 0xc0));
}

void LuaHighlighter::setGlobals(const QSet<QString>& globals)
{
    m_globals = globals;
    rehighlight();
}

void LuaHighlighter::setLua(bool lua)
{
    if (m_lua == lua) {
        return;
    }
    m_lua = lua;
    rehighlight();
}

int LuaHighlighter::colourLong(const QString& text, int from, const QTextCharFormat& format, State state)
{
    const int close = text.indexOf(QStringLiteral("]]"), from);
    if (close < 0) {
        setFormat(from, text.size() - from, format);
        setCurrentBlockState(state);
        return text.size();
    }
    setFormat(from, close + 2 - from, format);
    return close + 2;
}

void LuaHighlighter::highlightBlock(const QString& text)
{
    setCurrentBlockState(Normal);
    if (!m_lua) {
        return;
    }
    int i = 0;
    if (previousBlockState() == LongString || previousBlockState() == LongComment) {
        const bool comment = previousBlockState() == LongComment;
        i = colourLong(text, 0, comment ? m_comment : m_string, comment ? LongComment : LongString);
    }

    while (i < text.size()) {
        const QChar c = text.at(i);
        const QChar next = i + 1 < text.size() ? text.at(i + 1) : QChar();
        if (c == QLatin1Char('-') && next == QLatin1Char('-')) {
            if (text.mid(i + 2, 2) == QLatin1String("[[")) {
                i = colourLong(text, i, m_comment, LongComment);
                continue;
            }
            setFormat(i, text.size() - i, m_comment);
            return;
        }
        if (c == QLatin1Char('[') && next == QLatin1Char('[')) {
            i = colourLong(text, i, m_string, LongString);
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            const int start = i;
            ++i;
            while (i < text.size() && text.at(i) != c) {
                // a backslash takes the next character with it, so an escaped
                // quote does not end the string
                i += text.at(i) == QLatin1Char('\\') ? 2 : 1;
            }
            i = i < text.size() ? i + 1 : text.size();
            setFormat(start, i - start, m_string);
            continue;
        }
        if (c.isDigit() || (c == QLatin1Char('.') && next.isDigit())) {
            const int start = i;
            while (i < text.size() && (text.at(i).isLetterOrNumber() || text.at(i) == QLatin1Char('.'))) {
                // an exponent sign belongs to the number: 1e-3
                const QChar here = text.at(i);
                ++i;
                if ((here == QLatin1Char('e') || here == QLatin1Char('E')) && i < text.size() &&
                    (text.at(i) == QLatin1Char('-') || text.at(i) == QLatin1Char('+'))) {
                    ++i;
                }
            }
            setFormat(start, i - start, m_number);
            continue;
        }
        if (isWordStart(c)) {
            const int start = i;
            while (i < text.size() && isWordPart(text.at(i))) {
                ++i;
            }
            const QString word = text.mid(start, i - start);
            if (keywords().contains(word)) {
                setFormat(start, i - start, m_keyword);
            } else if (m_globals.contains(word)) {
                setFormat(start, i - start, m_global);
            }
            continue;
        }
        ++i;
    }
}

} // namespace th::app
