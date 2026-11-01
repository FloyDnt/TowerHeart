#include "tables_document.hpp"

#include "app_context.hpp"
#include "cell_text.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>

#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace th::app {
namespace {

/// Width of the table list; the grid takes the rest.
constexpr int kListWidth = 280;

/// The walk a cell edit sends and the value the cell holds, on the item of
/// the cell; the path of a table on an item of the list.
constexpr int kWalkRole = Qt::UserRole + 1;
constexpr int kStoredRole = Qt::UserRole + 2;
constexpr int kTableRole = Qt::UserRole + 3;

/// The columns of the property grid; a value wider than this is elided.
constexpr int kValueColumn = 2;
constexpr int kValueWidth = 600;

/// The tint of a cell the session holds an edit of, the one of the inspector.
const QColor kEditedTint(230, 170, 40, 60);
/// A hypothesis of the schema is written more quietly than a fact.
const QColor kHypothesis(0x9a, 0x9e, 0xa5);

QString asQt(std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

/// Opens a line editor on a cell that carries a walk and hands what Enter
/// leaves to `commit` instead of the model, so the cell keeps the stored value
/// until the session has applied the new one.
class CellDelegate : public QStyledItemDelegate
{
public:
    using Commit = std::function<void(const QModelIndex& index, const QString& text)>;

    CellDelegate(Commit commit, QObject* parent) : QStyledItemDelegate(parent), m_commit(std::move(commit)) {}

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        if (index.data(kWalkRole).toString().isEmpty()) {
            return nullptr;
        }
        auto* edit = new QLineEdit(parent);
        edit->setFrame(false);
        edit->setToolTip(QStringLiteral("Enter sends the value to the edit session of System.psp, Esc leaves it"));
        return edit;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    {
        if (auto* edit = qobject_cast<QLineEdit*>(editor)) {
            edit->setText(index.data(Qt::DisplayRole).toString());
            edit->selectAll();
        }
    }

    void setModelData(QWidget* editor, QAbstractItemModel*, const QModelIndex& index) const override
    {
        if (auto* edit = qobject_cast<QLineEdit*>(editor)) {
            m_commit(index, edit->text());
        }
    }

private:
    Commit m_commit;
};

/// "60  minionSettings", the count beside it, a * while the session of the
/// file holds an edit of the table no mod folder holds.
QString tableLabel(const SystemTable& table, bool edited)
{
    return QStringLiteral("%1  %2%3")
        .arg(asQt(table.path), asQt(table.name), edited ? QStringLiteral(" *") : QString());
}

QString countLabel(const SystemTable& table)
{
    return table.records ? QStringLiteral("%1 records").arg(table.count) : QStringLiteral("%1 fields").arg(table.count);
}

/// The tool tip of a field: its path, the walk a cell edit sends, the meaning.
QString fieldTip(const TableRow& row)
{
    QString tip = asQt(row.path);
    if (!row.name.empty()) {
        tip += QStringLiteral("  %1 (%2, %3)").arg(asQt(row.name), asQt(row.type), asQt(row.confidence));
    }
    if (!row.meaning.empty()) {
        tip += QLatin1Char('\n') + asQt(row.meaning);
    }
    if (!row.walk.empty()) {
        tip += QStringLiteral("\nDouble click or F2 edits it: walk=%1").arg(asQt(row.walk));
    } else if (!row.table.empty()) {
        tip += QStringLiteral("\nDouble click opens the table %1").arg(asQt(row.table));
    }
    return tip;
}

void tint(QTreeWidgetItem* item, int column)
{
    QFont font = item->font(column);
    font.setBold(true);
    item->setFont(column, font);
    item->setBackground(column, kEditedTint);
}

void tint(QTableWidgetItem* item)
{
    QFont font = item->font();
    font.setBold(true);
    item->setFont(font);
    item->setBackground(kEditedTint);
}

} // namespace

TablesDocument::TablesDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No project open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);
    m_body = buildBody();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);
    m_body->setVisible(false);
    connectSignals();
}

QWidget* TablesDocument::buildBody()
{
    m_list = new QTreeWidget;
    m_list->setColumnCount(2);
    m_list->setHeaderLabels({QStringLiteral("Table"), QStringLiteral("Count")});
    m_list->setMinimumWidth(kListWidth);
    m_list->setToolTip(QStringLiteral("The items 60 to 91 of System.psp and the lists of records inside them"));

    const auto commit = [this](const QModelIndex& index, const QString& typed) { commitCell(index, typed); };
    m_fields = new QTreeWidget;
    m_fields->setColumnCount(4);
    m_fields->setHeaderLabels(
        {QStringLiteral("Field"), QStringLiteral("Type"), QStringLiteral("Value"), QStringLiteral("Confidence")});
    m_fields->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_fields->setItemDelegate(new CellDelegate(commit, m_fields));
    m_fields->setAlternatingRowColors(true);

    m_grid = new QTableWidget;
    m_grid->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_grid->setItemDelegate(new CellDelegate(commit, m_grid));
    m_grid->setAlternatingRowColors(true);
    m_grid->setWordWrap(false);

    m_view = new QStackedWidget;
    m_view->addWidget(m_fields);
    m_view->addWidget(m_grid);
    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("hint"));

    auto* right = new QWidget;
    auto* rightColumn = new QVBoxLayout(right);
    rightColumn->setContentsMargins(0, 0, 0, 0);
    rightColumn->addWidget(m_view, 1);
    rightColumn->addWidget(m_status);
    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(m_list);
    splitter->addWidget(right);
    splitter->setStretchFactor(1, 1);
    return splitter;
}

void TablesDocument::connectSignals()
{
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr && !m_loading) {
            m_current = item->data(0, kTableRole).toString();
            showCurrent();
        }
    });
    // a row that stands for a list of records opens its table
    connect(m_fields, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
        if (!item->data(1, kTableRole).toString().isEmpty()) {
            showTable(item->data(1, kTableRole).toString());
        }
    });
    connect(&m_context, &AppContext::jobFinished, this, [this](quint64 id) { onJobFinished(id); });
    connect(&m_context, &AppContext::projectClosed, this, &TablesDocument::clear);
    // the tables follow the session of the file: every step reads them again
    connect(&m_context, &AppContext::editsChanged, this, [this](const QString& file) {
        if ((m_tables || m_job != 0) &&
            (file.isEmpty() || file.compare(asQt(kSystemPackFile), Qt::CaseInsensitive) == 0)) {
            startRead();
        }
    });
}

void TablesDocument::open()
{
    if (m_tables) {
        showList();
        return;
    }
    m_placeholder->setText(m_context.project() ? QStringLiteral("Reading the tables of System.psp...")
                                               : QStringLiteral("No project open"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
    startRead();
}

void TablesDocument::showTable(const QString& wanted)
{
    if (!m_tables) {
        m_wanted = wanted;
        return;
    }
    const SystemTable* table = findSystemTable(*m_tables, wanted.toStdString());
    if (table == nullptr) {
        log::warning("tables", "no table of System.psp is {}", wanted.toStdString());
        return;
    }
    m_current = asQt(table->path);
    showList();
}

void TablesDocument::startRead()
{
    if (!m_context.project()) {
        return;
    }
    if (m_job != 0) {
        m_stale = true;
        return;
    }
    const std::filesystem::path relative = file::fromUtf8(std::string(kSystemPackFile));
    const EditSessions::Session session = m_context.editSession(relative);
    const std::filesystem::path path = m_context.project()->gameRoot / relative;
    auto slot = std::make_shared<ReadSlot>();
    m_slot = slot;
    // the bytes of the session, or the file while it reads as installed
    m_job = m_context.runTracked(QStringLiteral("Reading the System tables"),
                                 [session, path, slot](const AppContext::JobProgress& progress, const CancelToken&) {
                                     Bytes read;
                                     if (!session) {
                                         Result<Bytes> bytes = file::readAll(path);
                                         if (!bytes) {
                                             return Status(bytes.error());
                                         }
                                         read = std::move(*bytes);
                                     }
                                     progress(0.5f, "reading the tables");
                                     Result<std::vector<SystemTable>> tables =
                                         readSystemTables(session ? session->bytes() : ByteSpan(read));
                                     if (!tables) {
                                         return Status(tables.error());
                                     }
                                     slot->tables = std::move(*tables);
                                     progress(1.0f, "done");
                                     return Status::success();
                                 });
}

void TablesDocument::onJobFinished(quint64 id)
{
    if (id != m_job) {
        return;
    }
    m_job = 0;
    const std::shared_ptr<ReadSlot> slot = std::move(m_slot);
    const std::optional<JobInfo> info = m_context.jobRegistry().find(id);
    if (info && info->state == JobState::Finished && slot) {
        const bool first = !m_tables;
        m_tables = std::make_shared<const std::vector<SystemTable>>(std::move(slot->tables));
        if (first && !m_wanted.isEmpty()) {
            showTable(std::exchange(m_wanted, QString()));
        } else {
            refresh();
        }
    } else if (info && info->state == JobState::Failed) {
        m_placeholder->setText(asQt(info->message));
        log::error("tables", "System.psp: {}", info->message);
    }
    if (std::exchange(m_stale, false)) {
        startRead();
    }
}

void TablesDocument::refresh()
{
    QElapsedTimer clock;
    clock.start();
    const bool grid = m_view->currentWidget() == m_grid;
    const int row = grid ? m_grid->currentRow() : -1;
    const int column = grid ? m_grid->currentColumn() : -1;
    QAbstractScrollArea* view = grid ? static_cast<QAbstractScrollArea*>(m_grid) : m_fields;
    const int down = view->verticalScrollBar()->value();
    const int across = view->horizontalScrollBar()->value();
    const QTreeWidgetItem* field = m_fields->currentItem();
    const QString fieldPath = field ? field->data(0, kTableRole).toString() : QString();
    showList();
    if (grid && row >= 0 && row < m_grid->rowCount() && column >= 0) {
        m_grid->setCurrentCell(row, column);
    }
    for (QTreeWidgetItemIterator it(m_fields); !grid && *it; ++it) {
        if ((*it)->data(0, kTableRole).toString() == fieldPath && !fieldPath.isEmpty()) {
            m_fields->setCurrentItem(*it, kValueColumn);
        }
    }
    view->verticalScrollBar()->setValue(down);
    view->horizontalScrollBar()->setValue(across);
    log::info("tables", "the System tables shown again in {} ms", clock.elapsed());
}

void TablesDocument::showList()
{
    if (!m_tables) {
        return;
    }
    m_placeholder->setVisible(false);
    m_body->setVisible(true);
    m_loading = true;
    m_list->clear();
    QTreeWidgetItem* item = nullptr;
    QTreeWidgetItem* current = nullptr;
    for (const SystemTable& table : *m_tables) {
        auto* entry = table.records && item != nullptr ? new QTreeWidgetItem(item) : new QTreeWidgetItem(m_list);
        item = table.records ? item : entry;
        entry->setText(1, countLabel(table));
        entry->setData(0, kTableRole, asQt(table.path));
        entry->setToolTip(0, table.records
                                 ? QStringLiteral("%1 records of %2").arg(table.count).arg(asQt(table.className))
                                 : QStringLiteral("Item %1 of the top list of System.psp").arg(asQt(table.path)));
        if (asQt(table.path) == m_current) {
            current = entry;
        }
    }
    m_list->expandAll();
    markEdited();
    m_list->resizeColumnToContents(0);
    if (current == nullptr && m_list->topLevelItemCount() > 0) {
        current = m_list->topLevelItem(0);
        m_current = current->data(0, kTableRole).toString();
    }
    m_list->setCurrentItem(current);
    m_loading = false;
    showCurrent();
}

void TablesDocument::markEdited()
{
    const std::string key(kSystemPackFile);
    const EditSessions::Session session = m_context.edits().find(key);
    const std::vector<std::string> dirty = m_context.edits().dirtyFiles();
    const bool open = session && std::any_of(dirty.begin(), dirty.end(),
                                             [&key](const std::string& each) { return str::iequals(each, key); });
    for (QTreeWidgetItemIterator it(m_list); *it; ++it) {
        const SystemTable* table =
            m_tables ? findSystemTable(*m_tables, (*it)->data(0, kTableRole).toString().toStdString()) : nullptr;
        if (table != nullptr) {
            (*it)->setText(0, tableLabel(*table, open && holdsEditUnder(*session, table->path)));
        }
    }
}

const SystemTable* TablesDocument::currentTable() const
{
    return m_tables ? findSystemTable(*m_tables, m_current.toStdString()) : nullptr;
}

void TablesDocument::showCurrent()
{
    const SystemTable* table = currentTable();
    if (table == nullptr) {
        return;
    }
    if (table->records) {
        showRecords(*table);
    } else {
        showRows(*table);
    }
    const QString status = QStringLiteral("%1 %2 - %3%4; System.psp, edited through its session")
                               .arg(asQt(table->path), asQt(table->name), countLabel(*table),
                                    table->records ? QStringLiteral(" of %1").arg(asQt(table->className)) : QString());
    m_status->setText(status);
    emit statusChanged(status);
}

void TablesDocument::showRows(const SystemTable& table)
{
    const std::string key(kSystemPackFile);
    m_fields->clear();
    std::vector<QTreeWidgetItem*> parents;
    for (const TableRow& row : table.rows) {
        parents.resize(std::min(parents.size(), static_cast<size_t>(row.depth)));
        auto* item = parents.empty() ? new QTreeWidgetItem(m_fields) : new QTreeWidgetItem(parents.back());
        item->setText(
            0, QStringLiteral("[%1] %2").arg(row.id).arg(row.name.empty() ? QStringLiteral("?") : asQt(row.name)));
        item->setText(1, asQt(row.type));
        item->setText(kValueColumn, asQt(shownCellText(row.value)));
        item->setText(3, asQt(row.confidence));
        item->setData(0, kTableRole, asQt(row.path));
        item->setData(1, kTableRole, asQt(row.table));
        item->setData(kValueColumn, kWalkRole, asQt(row.walk));
        item->setData(kValueColumn, kStoredRole, asQt(row.value));
        const QString tip = fieldTip(row);
        for (int column = 0; column < 4; ++column) {
            item->setToolTip(column, tip);
        }
        if (!row.walk.empty()) {
            item->setFlags(item->flags() | Qt::ItemIsEditable);
        }
        if (row.confidence == "hypothesis") {
            item->setForeground(0, kHypothesis);
        }
        if (!row.walk.empty() && m_context.edits().edited(key, lab::EditLocator::walk(row.walk), {})) {
            tint(item, kValueColumn);
        }
        parents.push_back(item);
    }
    m_fields->expandAll();
    for (int column = 0; column < kValueColumn + 1; ++column) {
        m_fields->resizeColumnToContents(column);
    }
    m_fields->setColumnWidth(kValueColumn, std::min(m_fields->columnWidth(kValueColumn), kValueWidth));
    m_view->setCurrentWidget(m_fields);
}

void TablesDocument::showRecords(const SystemTable& table)
{
    const std::string key(kSystemPackFile);
    m_grid->clear();
    m_grid->setColumnCount(static_cast<int>(table.columns.size()));
    m_grid->setRowCount(static_cast<int>(table.recordRows.size()));
    for (size_t c = 0; c < table.columns.size(); ++c) {
        const RecordColumn& column = table.columns[c];
        auto* header = new QTableWidgetItem(QStringLiteral("[%1] %2").arg(asQt(column.path), asQt(column.name)));
        header->setToolTip(
            QStringLiteral("%1 %2 (%3)\n%4")
                .arg(asQt(column.name), asQt(column.type), asQt(column.confidence), asQt(column.meaning)));
        m_grid->setHorizontalHeaderItem(static_cast<int>(c), header);
    }
    for (size_t r = 0; r < table.recordRows.size(); ++r) {
        const RecordRow& row = table.recordRows[r];
        m_grid->setVerticalHeaderItem(static_cast<int>(r), new QTableWidgetItem(asQt(row.key)));
        for (size_t c = 0; c < row.cells.size(); ++c) {
            const RecordCell& cell = row.cells[c];
            auto* item = new QTableWidgetItem(asQt(shownCellText(cell.value)));
            item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled |
                           (cell.walk.empty() ? Qt::NoItemFlags : Qt::ItemIsEditable));
            item->setData(kWalkRole, asQt(cell.walk));
            item->setData(kStoredRole, asQt(cell.value));
            item->setToolTip(cell.walk.empty()
                                 ? QStringLiteral("Read only")
                                 : QStringLiteral("Double click or F2 edits it: walk=%1").arg(asQt(cell.walk)));
            if (!cell.walk.empty() && m_context.edits().edited(key, lab::EditLocator::walk(cell.walk), {})) {
                tint(item);
            }
            m_grid->setItem(static_cast<int>(r), static_cast<int>(c), item);
        }
    }
    m_grid->resizeColumnsToContents();
    m_view->setCurrentWidget(m_grid);
}

void TablesDocument::clear()
{
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    m_fields->clear();
    m_grid->clear();
    m_tables.reset();
    m_current.clear();
    m_placeholder->setText(QStringLiteral("No project open"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
}

void TablesDocument::commitCell(const QModelIndex& index, const QString& typed)
{
    const std::string walk = index.data(kWalkRole).toString().toStdString();
    std::string value = typedCellText(typed.toStdString());
    if (walk.empty() || !m_context.project() || value == index.data(kStoredRole).toString().toStdString()) {
        return; // left as it was
    }
    m_status->setText(
        QStringLiteral("Setting walk=%1 to %2 through the edit session of System.psp...").arg(asQt(walk), typed));
    m_context.applyEdit(m_context.project()->gameRoot / file::fromUtf8(std::string(kSystemPackFile)),
                        cellRequest(walk, std::move(value)));
}

} // namespace th::app
