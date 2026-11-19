#pragma once

#include "document_state.hpp"

#include <QString>
#include <QWidget>

#include <optional>
#include <string>

class QComboBox;
class QHBoxLayout;
class QLabel;
class QPushButton;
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
///
/// *Edit* makes the text editable, starting from the stored source when it
/// compiles to the stored byte code and else from the decompiled text; *Apply*
/// (Ctrl+Enter) compiles the text and, when it compiles, sends it as a script
/// request to the session of the file, after which the chunk is read again
/// from the session; an error stands under the text with its line marked and
/// the text stays. *Revert* drops the text typed. The text typed is part of
/// the state of the tab (SourceState::draft).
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
    /// The view, the search and the scroll of the open chunk, and the text typed.
    [[nodiscard]] SourceState state() const;

    /// The text typed into the editor and not applied, if any.
    [[nodiscard]] std::optional<std::string> draft() const;

signals:
    /// The editor opened on the open chunk: its tab is kept, so a browse does
    /// not take the text typed away with the preview.
    void editingStarted();

private:
    /// The three views, in the order the combo lists them.
    enum View
    {
        Source = 0,
        Listing = 1,
        Stored = 2,
    };

    /// The view, the search, the edit buttons, the text and the line of an
    /// error under it; the Mentions list beside them.
    QWidget* textColumn();
    void addEditButtons(QHBoxLayout* bar);
    QWidget* mentionsColumn();
    void connectEditor();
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

    /// The text the editor starts from and the sentence that says which.
    struct StartText
    {
        QString text;
        QString note;
        bool available = false; // none: the decompiler refuses the chunk and the file keeps no source
    };
    [[nodiscard]] StartText startText() const;
    /// Opens the editor on `text`, or on startText() when none is given.
    void startEditing(const std::optional<QString>& text);
    /// The --script switch: edit=start or edit=@<path>.
    void startEditingAsAsked(const std::string& edit);
    void stopEditing();
    /// Compiles the text: an error is marked, a text that compiles goes to the
    /// session of the file.
    void applyText();
    void revertText();
    /// The line of an error marked in the text and the message under it;
    /// a line of 0 marks none.
    void showError(int line, const QString& message);
    void clearError();
    /// The cursor on the start of a line of the text, in view.
    void goToLine(int line);
    /// The same with the line tinted: the line of a call a row of the Quests
    /// document opened the chunk at (SourceState::line).
    void markLine(int line);
    /// While the text is edited the status line says where the cursor stands.
    void showCursor();
    /// The answer of the session to the request Apply sent.
    void stepAnswered(const QString& file, const QString& message, bool applied);
    void syncEditButtons();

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
    QPushButton* m_edit = nullptr;
    QPushButton* m_apply = nullptr;
    QPushButton* m_revert = nullptr;
    QLabel* m_editNote = nullptr;
    QLabel* m_error = nullptr;
    /// The editor is open on the open chunk, which it started from m_startText.
    bool m_editing = false;
    std::string m_editKey; // the key of the chunk the editor is open on
    QString m_startText;
    /// Apply sent a request to the session of this file (its key) and waits for the answer.
    QString m_applyingFile;
    /// The line of the error under the text, 0 while none is shown.
    int m_errorLine = 0;
    /// Status line up to the match count, which the search appends to.
    QString m_statusHead;
    /// showScript() rebuilds the combo, which would redraw the text twice.
    bool m_loading = false;
};

} // namespace th::app
