#pragma once

#include "document_state.hpp"

#include <QString>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;

namespace th::app {

class AppContext;
class LuaHighlighter;

/// Document of one Lua 5.0 chunk: the source rebuilt from the byte code, the
/// listing of that byte code, and the source the editor stored beside a record
/// of a map. Beside the text stands "Mentions": the string constants of the
/// chunk that name an entity of the open map, which is the link back to the
/// viewport - a click there selects the entity. The chunk itself is read,
/// listed and decompiled by AppContext on the worker pool.
class ScriptDocument : public QWidget
{
    Q_OBJECT
public:
    explicit ScriptDocument(AppContext& context, QWidget* parent = nullptr);

    /// Types `needle` into the search box, the way the user would. Entry point
    /// of the search behind the --script switch.
    void setSearch(const QString& needle);

    /// Picks a view by the name the --script switch spells it with: "source",
    /// "listing" or "stored". A view the open chunk has nothing for is
    /// reported and left alone.
    void setView(const QString& name);

    /// Clicks the row of the Mentions list carrying that name, which selects
    /// the entity it stands for. Entry point of the --script switch.
    void selectMention(const QString& name);

    /// Shows the open chunk the way the state says: the view, the search, the
    /// mention clicked and the scroll, whatever of them it names. The --script
    /// switch and a tab that comes back both land here once the chunk is open.
    void applyState(const SourceState& state);
    /// The view, the search and the scroll of the open chunk.
    [[nodiscard]] SourceState state() const;

private:
    /// The three views, in the order the combo lists them.
    enum View
    {
        Source = 0,
        Listing = 1,
        Stored = 2,
    };

    /// A row of the Mentions list selects the entity it stands for.
    void openMention(QListWidgetItem* item);
    void showScript();
    void showText();
    void showMentions();
    /// Colours every match of the search box and counts them in the status.
    void showMatches();
    /// Moves the cursor to the next match, wrapping at the end.
    void jumpToMatch();
    /// Greys out a view the open chunk has nothing to show for.
    void setViewEnabled(int index, bool enabled);
    void clear();

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QComboBox* m_view = nullptr;
    QLineEdit* m_search = nullptr;
    QPlainTextEdit* m_text = nullptr;
    LuaHighlighter* m_highlighter = nullptr;
    QLabel* m_mentionsTitle = nullptr;
    QListWidget* m_mentions = nullptr;
    QLabel* m_status = nullptr;
    /// Status line up to the match count, which the search appends to.
    QString m_statusHead;
    /// showScript() rebuilds the combo, which would redraw the text twice.
    bool m_loading = false;
};

} // namespace th::app
