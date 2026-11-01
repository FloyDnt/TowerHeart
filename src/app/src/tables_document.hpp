#pragma once

#include "system_tables.hpp"

#include <QString>
#include <QWidget>

#include <memory>
#include <vector>

class QLabel;
class QModelIndex;
class QStackedWidget;
class QTableWidget;
class QTreeWidget;

namespace th::app {

class AppContext;

/// Document of the data tables of System.psp, the items 60 to 91: the list of
/// the tables on the left, each item with the lists of records inside it, the
/// grid of the chosen one on the right. An item is a property grid, one row
/// per field with the name, the type, the value and the confidence the schema
/// gives it (the meaning as a tool tip), a block as a sub tree; a list of
/// records is a grid with a row per record and a column per field of its
/// class. The tables are read on a worker from the bytes of the session of the
/// file, or from the file while it has none.
///
/// The grids are editors: a cell of a typed value opens on a double click or
/// F2 (Esc leaves it), and Enter sends one walk request through the session of
/// System.psp (the record named by its id, "70/92/#7/44"). The cell shows the
/// stored value until the session has applied the new one and the tables are
/// read again; the table, the cell and the scroll stay. A cell the session
/// holds an edit of is tinted, and a table that holds one is marked with a *
/// while the session is dirty. Ids, names, Lua chunks and blocks stay as they
/// are.
class TablesDocument : public QWidget
{
    Q_OBJECT
public:
    explicit TablesDocument(AppContext& context, QWidget* parent = nullptr);

    /// Shows what is read and starts the read when nothing has read the
    /// tables yet.
    void open();

    /// Picks the table `wanted` names: an item by its number, a table by its
    /// path or its name. Remembered until the tables are read.
    void showTable(const QString& wanted);

signals:
    /// One line about the table on screen, for the status bar of the window.
    void statusChanged(const QString& text);

private:
    /// The table list, the two grids and the status line, side by side.
    QWidget* buildBody();
    void connectSignals();
    void startRead();
    void onJobFinished(quint64 id);
    /// The list and the grid again after a read, the table, the current cell
    /// and the scroll kept.
    void refresh();
    void showList();
    void showCurrent();
    void showRows(const SystemTable& table);
    void showRecords(const SystemTable& table);
    void markEdited();
    void clear();
    /// The value typed into a cell goes to the session as a walk request; the
    /// cell keeps the stored value.
    void commitCell(const QModelIndex& index, const QString& typed);
    [[nodiscard]] const SystemTable* currentTable() const;

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QTreeWidget* m_list = nullptr;
    QStackedWidget* m_view = nullptr;
    QTreeWidget* m_fields = nullptr;
    QTableWidget* m_grid = nullptr;
    QLabel* m_status = nullptr;

    std::shared_ptr<const std::vector<SystemTable>> m_tables;
    struct ReadSlot
    {
        std::vector<SystemTable> tables;
    };
    std::shared_ptr<ReadSlot> m_slot;
    quint64 m_job = 0;
    /// A step of the session landed while a read ran: read once more.
    bool m_stale = false;
    QString m_current; // the path of the table on screen
    QString m_wanted;  // the table asked for before the tables were read
    /// showList() moves the selection, which would show the grid twice.
    bool m_loading = false;
};

} // namespace th::app
