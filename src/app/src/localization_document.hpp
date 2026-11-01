#pragma once

#include <th/text/localisation.hpp>

#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QModelIndex;
class QTableWidget;

namespace th::app {

class AppContext;

/// Document of the text of the game: every string table of the installation on
/// the left, each with the file it lives in, the rows of the chosen one on the
/// right, one column per language. A search narrows both, so a phrase in any
/// language finds the table it lives in. The tables come from AppContext, which
/// reads them once for this document and for the quests.
///
/// The grid is an editor: a cell of a language column opens on a double click
/// or F2 (Esc leaves it, an empty text is a value), and Enter hands the string
/// to the edit session of the file of the table, a pack or a .8ld file, as one
/// text request. The cell shows the stored string until the session has applied
/// the new one and the table is read again from its bytes; a cell the session
/// holds an edit of is tinted, and its row stays in view whatever the search.
/// The key, scene and id columns and the header stay as they are. A line feed of
/// a cell shows as \n and a backslash as \\.
class LocalizationDocument : public QWidget
{
    Q_OBJECT
public:
    explicit LocalizationDocument(AppContext& context, QWidget* parent = nullptr);

    /// Shows what is there and starts the read when nothing has read the
    /// tables yet.
    void open();

    /// Types `needle` into the search box, the way the user would. Entry point
    /// of the text behind the --document switch.
    void setSearch(const QString& needle);

    /// Picks the table that answers `key`, clears a search that hides the row,
    /// and makes the cell of the language the current one: what the --edit
    /// switches show before the edit lands. False when no table carries it.
    bool revealKey(const QString& key, text::Language language);

private:
    void showTables();
    void showRows();
    void clear();
    /// The table list and the grid again after the tables changed, the table,
    /// the current cell and the scroll position kept.
    void refresh();
    /// The marks of the edited files in the table list.
    void markEditedTables();
    /// The string typed into the cell at `index` goes to the session of the
    /// file of the table; the cell itself keeps the stored string.
    void commitCell(const QModelIndex& index, const QString& typed);
    /// Index of the selected table in the index, or -1.
    [[nodiscard]] int selectedTable() const;

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QListWidget* m_tables = nullptr;
    QLineEdit* m_search = nullptr;
    QTableWidget* m_rows = nullptr;
    QLabel* m_status = nullptr;
    /// showTables() moves the selection, which would rebuild the grid twice.
    bool m_loading = false;
};

} // namespace th::app
