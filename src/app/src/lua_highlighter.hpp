#pragma once

#include <QSet>
#include <QString>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>

class QTextDocument;

namespace th::app {

/// Colours Lua 5.0 source: keywords, strings (both quotes and the long
/// bracket form), numbers, comments, and the globals the chunk names. Lua 5.0
/// has no long bracket levels ([=[ came with 5.1), so the scanner knows one
/// opener and one closer.
class LuaHighlighter : public QSyntaxHighlighter
{
    Q_OBJECT
public:
    explicit LuaHighlighter(QTextDocument* document);

    /// The names the byte code reads or writes through GETGLOBAL / SETGLOBAL;
    /// they are what a reader looks for in the text. Rehighlights.
    void setGlobals(const QSet<QString>& globals);

    /// Off while the view shows the byte code listing, which is not Lua.
    void setLua(bool lua);

protected:
    void highlightBlock(const QString& text) override;

private:
    /// What the previous line left open.
    enum State
    {
        Normal = 0,
        LongString = 1,
        LongComment = 2,
    };

    /// Colours the long bracket run that starts at `from` and says where it
    /// ended, leaving `state` behind for the next line.
    int colourLong(const QString& text, int from, const QTextCharFormat& format, State state);

    QTextCharFormat m_keyword;
    QTextCharFormat m_string;
    QTextCharFormat m_number;
    QTextCharFormat m_comment;
    QTextCharFormat m_global;
    QSet<QString> m_globals;
    bool m_lua = true;
};

} // namespace th::app
