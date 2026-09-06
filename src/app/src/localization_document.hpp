#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QTableWidget;

namespace th::app {

class AppContext;

/// Document of the text of the game: every string table of the installation on
/// the left, the rows of the chosen one on the right, one column per language.
/// A search narrows both, so a phrase in any language finds the table it lives
/// in. The tables come from AppContext, which reads them once for this document
/// and for the quests.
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

private:
    void showTables();
    void showRows();
    void clear();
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
