#pragma once

#include "document_state.hpp"

#include <QString>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;

namespace th::app {

class AppContext;
class XmlHighlighter;

/// Document of one editor XML block: item 28 of a pack (the XML its editor
/// tables were built from) or, in System.psp, one of the extra text items
/// (quests, tower messages, tutorial, credits). Two views sit behind the same
/// kind of combo as the script document: formatted - indented by nesting, one
/// tag per line, syntax highlighted - and "as stored", the bytes of field 12
/// unchanged; search works the same way in both. Neither view can change the
/// data - formatting is display only - which is the whole reason "as stored"
/// exists beside it. The block itself is read by AppContext on the worker
/// pool.
class XmlDocument : public QWidget
{
    Q_OBJECT
public:
    explicit XmlDocument(AppContext& context, QWidget* parent = nullptr);

    /// Types `needle` into the search box, the way the user would. Entry
    /// point of the search behind the --xml switch.
    void setSearch(const QString& needle);

    /// Picks a view by the name the --xml switch spells it with: "formatted"
    /// or "stored".
    void setView(const QString& name);

    /// Shows the open block the way the state says: the view, the search and
    /// the scroll, whatever of them it names. The --xml switch and a tab that
    /// comes back both land here once the block is open.
    void applyState(const SourceState& state);
    /// The view, the search and the scroll of the open block.
    [[nodiscard]] SourceState state() const;

private:
    /// The two views, in the order the combo lists them.
    enum View
    {
        Formatted = 0,
        Stored = 1,
    };

    void showXml();
    void showText();
    /// Colours every match of the search box and counts them in the status.
    void showMatches();
    /// Moves the cursor to the next match, wrapping at the end.
    void jumpToMatch();
    void clear();

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QComboBox* m_view = nullptr;
    QLineEdit* m_search = nullptr;
    QPlainTextEdit* m_text = nullptr;
    XmlHighlighter* m_highlighter = nullptr;
    QLabel* m_status = nullptr;
    /// Status line up to the match count, which the search appends to.
    QString m_statusHead;
    /// showXml() picks the view, which would redraw the text twice.
    bool m_loading = false;
};

} // namespace th::app
