#include "localization_document.hpp"

#include "app_context.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>

#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>

#include <functional>

namespace th::app {
namespace {

/// Width of the table list, which names the file of every table; the grid
/// takes the rest.
constexpr int kListWidth = 300;

/// Columns of the grid: the key, the two ids, then the five languages.
constexpr int kKeyColumn = 0;
constexpr int kFirstLanguageColumn = 3;

/// The line of the table a row of the grid shows, on the item of the key.
constexpr int kLineRole = Qt::UserRole + 1;
/// The rows of a table the search leaves, on an item of the table list.
constexpr int kCountRole = Qt::UserRole + 2;

/// The tint of a cell the session holds an edit of, the one of the inspector.
const QColor kEditedTint(230, 170, 40, 60);

/// UTF-8 of the module as a QString.
QString asQt(std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

/// A string as a one line cell shows and edits it: a line feed as \n, a
/// backslash as \\, so both come back from the editor as they were.
QString shownText(std::string_view value)
{
    QString out = asQt(value);
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    return out;
}

/// The string a typed cell stands for: \n a line feed, \\ a backslash, any
/// other backslash as it is.
std::string typedText(const QString& shown)
{
    QString out;
    out.reserve(shown.size());
    for (qsizetype i = 0; i < shown.size(); ++i) {
        if (shown[i] == QLatin1Char('\\') && i + 1 < shown.size() &&
            (shown[i + 1] == QLatin1Char('n') || shown[i + 1] == QLatin1Char('\\'))) {
            out += shown[i + 1] == QLatin1Char('n') ? QLatin1Char('\n') : QLatin1Char('\\');
            ++i;
        } else {
            out += shown[i];
        }
    }
    const QByteArray utf8 = out.toUtf8();
    return {utf8.constData(), static_cast<size_t>(utf8.size())};
}

/// True when the row carries `needle` anywhere a reader would look: its two
/// ids or any of the five languages.
bool matches(const th::text::StringRow& row, const QString& needle)
{
    if (needle.isEmpty()) {
        return true;
    }
    if (asQt(row.scene).contains(needle, Qt::CaseInsensitive) || asQt(row.id).contains(needle, Qt::CaseInsensitive)) {
        return true;
    }
    for (const std::string& value : row.text) {
        if (asQt(value).contains(needle, Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

/// The row stays in view: it carries the needle, or the session of the file
/// of its table holds an edit of it, which would otherwise take the row away
/// from the search that found it.
bool shown(const th::text::StringTable& table, const th::text::StringRow& row, const QString& needle,
           const EditSessions& edits, std::string_view file)
{
    return matches(row, needle) || edits.editedText(file, table.tag + "@" + row.scene + "@" + row.id);
}

size_t matchCount(const th::text::StringTable& table, const QString& needle, const EditSessions& edits,
                  std::string_view file)
{
    size_t found = 0;
    for (const th::text::StringRow& row : table.lines) {
        found += shown(table, row, needle, edits, file) ? 1 : 0;
    }
    return found;
}

/// "D1_MAIN  (199)  Language/D1_MAIN.8ld", a star behind a file whose session
/// holds edits no mod folder holds.
QString tableLabel(const th::text::StringTable& table, qsizetype found, bool dirty)
{
    return QStringLiteral("%1  (%2)  %3%4")
        .arg(asQt(table.tag))
        .arg(found)
        .arg(asQt(table.source), dirty ? QStringLiteral(" *") : QString());
}

/// Opens a line editor on a cell of a language column alone and hands what
/// Enter leaves to `commit` instead of the model, so the cell keeps showing
/// what the file holds until the session has applied the string.
class CellDelegate : public QStyledItemDelegate
{
public:
    using Commit = std::function<void(const QModelIndex& index, const QString& text)>;

    CellDelegate(Commit commit, QObject* parent) : QStyledItemDelegate(parent), m_commit(std::move(commit)) {}

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        if (index.column() < kFirstLanguageColumn) {
            return nullptr;
        }
        auto* edit = new QLineEdit(parent);
        edit->setFrame(false);
        edit->setToolTip(QStringLiteral("Enter sends the string to the edit session of the file of the table, Esc "
                                        "leaves it; \\n is a line break"));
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

} // namespace

LocalizationDocument::LocalizationDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No string tables read yet"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);

    m_tables = new QListWidget;
    m_tables->setAlternatingRowColors(true);
    m_tables->setMinimumWidth(kListWidth);

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search the tables and every language"));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Filter the tables below by key or string, in any language"));

    m_rows = new QTableWidget;
    // a cell of a language column opens on a double click or F2; the key, the
    // ids and the header are what the game addresses the string by
    m_rows->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_rows->setItemDelegate(
        new CellDelegate([this](const QModelIndex& index, const QString& typed) { commitCell(index, typed); }, m_rows));
    m_rows->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_rows->setAlternatingRowColors(true);
    m_rows->setWordWrap(false);
    m_rows->verticalHeader()->setVisible(false);
    m_rows->setColumnCount(kFirstLanguageColumn + static_cast<int>(th::text::kLanguageCount));
    QStringList headers{QStringLiteral("KEY"), QStringLiteral("SCENE ID"), QStringLiteral("TEXT ID")};
    for (size_t i = 0; i < th::text::kLanguageCount; ++i) {
        headers << asQt(th::text::languageColumn(static_cast<th::text::Language>(i)));
    }
    m_rows->setHorizontalHeaderLabels(headers);
    m_rows->horizontalHeader()->setStretchLastSection(true);

    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("hint"));

    auto* right = new QWidget;
    auto* rightColumn = new QVBoxLayout(right);
    rightColumn->setContentsMargins(0, 0, 0, 0);
    rightColumn->setSpacing(4);
    rightColumn->addWidget(m_search);
    rightColumn->addWidget(m_rows, 1);
    rightColumn->addWidget(m_status);

    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(m_tables);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);

    m_body = splitter;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);
    m_body->setVisible(false);

    connect(&m_context, &AppContext::textOpened, this, &LocalizationDocument::showTables);
    connect(&m_context, &AppContext::textClosed, this, &LocalizationDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &LocalizationDocument::clear);
    connect(&m_context, &AppContext::textFailed, this, [this](const QString& message) {
        m_placeholder->setText(message);
        m_placeholder->setVisible(true);
        m_body->setVisible(false);
    });
    // the tables of an edited file were read again from its session
    connect(&m_context, &AppContext::textEdited, this, [this](const QStringList&) { refresh(); });
    connect(&m_context, &AppContext::editsChanged, this, [this](const QString&) { markEditedTables(); });
    connect(m_tables, &QListWidget::currentRowChanged, this, [this](int) { showRows(); });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) { showTables(); });
}

void LocalizationDocument::open()
{
    if (m_context.textData()) {
        showTables();
        return;
    }
    m_placeholder->setText(m_context.project() ? QStringLiteral("Reading the string tables of the installation...")
                                               : QStringLiteral("No project open"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
    m_context.openText();
}

void LocalizationDocument::setSearch(const QString& needle)
{
    m_search->setText(needle);
}

void LocalizationDocument::clear()
{
    const QSignalBlocker blocker(m_tables);
    m_tables->clear();
    m_rows->setRowCount(0);
    m_status->clear();
    m_placeholder->setText(QStringLiteral("No string tables read yet"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
}

int LocalizationDocument::selectedTable() const
{
    const QListWidgetItem* item = m_tables->currentItem();
    return item ? item->data(Qt::UserRole).toInt() : -1;
}

void LocalizationDocument::showTables()
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    if (!loaded) {
        return;
    }
    m_placeholder->setVisible(false);
    m_body->setVisible(true);

    const QString needle = m_search->text().trimmed();
    const int previous = selectedTable();
    m_loading = true;
    m_tables->clear();
    const std::vector<th::text::StringTable>& tables = loaded->strings.tables();
    size_t shown = 0;
    for (size_t i = 0; i < tables.size(); ++i) {
        const th::text::StringTable& table = tables[i];
        const size_t found = matchCount(table, needle, m_context.edits(), m_context.tableFile(table));
        if (found == 0 && !needle.isEmpty()) {
            continue;
        }
        auto* item = new QListWidgetItem;
        item->setToolTip(QStringLiteral("%1, read from %2; a string edited in the grid goes to the edit session of "
                                        "that file")
                             .arg(asQt(table.tag), asQt(table.source)));
        item->setData(Qt::UserRole, static_cast<int>(i));
        item->setData(kCountRole, static_cast<qlonglong>(found));
        m_tables->addItem(item);
        ++shown;
        if (static_cast<int>(i) == previous) {
            m_tables->setCurrentItem(item);
        }
    }
    markEditedTables();
    if (m_tables->currentRow() < 0 && m_tables->count() > 0) {
        // 116 of the tables are the empty templates of the packs, so the
        // document opens on the first one that carries rows
        int first = 0;
        for (int i = 0; i < m_tables->count(); ++i) {
            const int table = m_tables->item(i)->data(Qt::UserRole).toInt();
            if (!tables[static_cast<size_t>(table)].lines.empty()) {
                first = i;
                break;
            }
        }
        m_tables->setCurrentRow(first);
    }
    m_loading = false;
    if (shown == 0) {
        m_rows->setRowCount(0);
        m_status->setText(QStringLiteral("No table carries \"%1\"").arg(needle));
        return;
    }
    showRows();
}

void LocalizationDocument::markEditedTables()
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    if (!loaded) {
        return;
    }
    const std::vector<std::string> dirty = m_context.edits().dirtyFiles();
    for (int i = 0; i < m_tables->count(); ++i) {
        QListWidgetItem* item = m_tables->item(i);
        const th::text::StringTable& table =
            loaded->strings.tables()[static_cast<size_t>(item->data(Qt::UserRole).toInt())];
        const std::string file = m_context.tableFile(table);
        const bool edited = std::any_of(dirty.begin(), dirty.end(),
                                        [&file](const std::string& each) { return str::iequals(each, file); });
        item->setText(tableLabel(table, item->data(kCountRole).toLongLong(), edited));
    }
}

void LocalizationDocument::showRows()
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    const int selected = selectedTable();
    if (m_loading || !loaded || selected < 0) {
        return;
    }
    const th::text::StringTable& table = loaded->strings.tables()[static_cast<size_t>(selected)];
    const QString needle = m_search->text().trimmed();
    const std::string file = m_context.tableFile(table);
    const EditSessions& edits = m_context.edits();
    const QString editHint =
        QStringLiteral("Double click or F2 edits the string; Enter sends it to the edit session of %1")
            .arg(QString::fromStdString(file));

    m_rows->setSortingEnabled(false);
    m_rows->setRowCount(0);
    int row = 0;
    for (size_t l = 0; l < table.lines.size(); ++l) {
        const th::text::StringRow& line = table.lines[l];
        if (!shown(table, line, needle, edits, file)) {
            continue;
        }
        const std::string key = table.tag + "@" + line.scene + "@" + line.id;
        m_rows->insertRow(row);
        const Qt::ItemFlags fixed = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
        auto* keyItem = new QTableWidgetItem(asQt(key));
        keyItem->setFlags(fixed);
        keyItem->setData(kLineRole, static_cast<int>(l));
        m_rows->setItem(row, kKeyColumn, keyItem);
        auto* scene = new QTableWidgetItem(asQt(line.scene));
        scene->setFlags(fixed);
        m_rows->setItem(row, kKeyColumn + 1, scene);
        auto* id = new QTableWidgetItem(asQt(line.id));
        id->setFlags(fixed);
        m_rows->setItem(row, kKeyColumn + 2, id);
        for (size_t i = 0; i < th::text::kLanguageCount; ++i) {
            const auto language = static_cast<th::text::Language>(i);
            auto* item = new QTableWidgetItem(shownText(line.in(language)));
            item->setFlags(fixed | Qt::ItemIsEditable);
            QString tip = line.actor.empty()
                              ? editHint
                              : QStringLiteral("%1: %2\n%3").arg(asQt(line.actor), item->text(), editHint);
            if (edits.editedText(file, key, language)) {
                QFont font = item->font();
                font.setBold(true);
                item->setFont(font);
                item->setBackground(kEditedTint);
                tip += QStringLiteral("\nEdited in this session; Edit > Undo takes it back");
            }
            item->setToolTip(tip);
            m_rows->setItem(row, kFirstLanguageColumn + static_cast<int>(i), item);
        }
        ++row;
    }
    m_rows->resizeColumnsToContents();

    const size_t total = loaded->strings.lineCount();
    QString status = QStringLiteral("%1 - %2, %3 of %4 rows with a key; %5 tables, %6 rows in all")
                         .arg(asQt(table.tag), asQt(table.source))
                         .arg(row)
                         .arg(table.lines.size())
                         .arg(loaded->strings.tables().size())
                         .arg(QString::fromStdString(str::groupDigits(total)));
    if (table.lines.empty()) {
        status = QStringLiteral("%1 - %2: %3 rows on the sheet, none of them carry both a SCENE ID and a TEXT ID")
                     .arg(asQt(table.tag), asQt(table.source))
                     .arg(table.sheet.rows.size());
    }
    m_status->setText(status);
}

void LocalizationDocument::refresh()
{
    QElapsedTimer clock;
    clock.start();
    const int row = m_rows->currentRow();
    const int column = m_rows->currentColumn();
    const int scroll = m_rows->verticalScrollBar()->value();
    const int across = m_rows->horizontalScrollBar()->value();
    showTables();
    if (row >= 0 && row < m_rows->rowCount() && column >= 0) {
        m_rows->setCurrentCell(row, column);
    }
    m_rows->verticalScrollBar()->setValue(scroll);
    m_rows->horizontalScrollBar()->setValue(across);
    log::info("text", "the table list and {} rows of the grid shown again in {} ms", m_rows->rowCount(),
              clock.elapsed());
}

void LocalizationDocument::commitCell(const QModelIndex& index, const QString& typed)
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    const int selected = selectedTable();
    const QTableWidgetItem* keyItem = m_rows->item(index.row(), kKeyColumn);
    if (!loaded || selected < 0 || keyItem == nullptr || index.column() < kFirstLanguageColumn) {
        return;
    }
    const th::text::StringTable& table = loaded->strings.tables()[static_cast<size_t>(selected)];
    const int line = keyItem->data(kLineRole).toInt();
    if (line < 0 || static_cast<size_t>(line) >= table.lines.size()) {
        return;
    }
    const th::text::StringRow& row = table.lines[static_cast<size_t>(line)];
    const auto language = static_cast<th::text::Language>(index.column() - kFirstLanguageColumn);
    std::string value = typedText(typed);
    if (value == row.in(language)) {
        return; // left as it was
    }
    lab::EditRequest request = EditSessions::textRequest(table, row, language, std::move(value));
    m_status->setText(QStringLiteral("Setting %1 in %2 through the edit session of %3...")
                          .arg(asQt(request.key), asQt(th::text::languageColumn(language)),
                               QString::fromStdString(m_context.tableFile(table))));
    m_context.applyEdit(table.path, std::move(request));
}

bool LocalizationDocument::revealKey(const QString& key, th::text::Language language)
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    if (!loaded) {
        return false;
    }
    const std::string wanted = key.toStdString();
    const th::text::StringTable* table = loaded->strings.tableOf(wanted);
    const th::text::StringRow* row = loaded->strings.find(wanted);
    if (table == nullptr || row == nullptr) {
        return false;
    }
    if (!m_search->text().isEmpty()) {
        m_search->clear(); // shows every table and row again
    }
    const int tableIndex = static_cast<int>(table - loaded->strings.tables().data());
    for (int i = 0; i < m_tables->count(); ++i) {
        if (m_tables->item(i)->data(Qt::UserRole).toInt() == tableIndex) {
            m_tables->setCurrentRow(i);
            break;
        }
    }
    const int line = static_cast<int>(row - table->lines.data());
    for (int r = 0; r < m_rows->rowCount(); ++r) {
        if (m_rows->item(r, kKeyColumn)->data(kLineRole).toInt() == line) {
            const int column = kFirstLanguageColumn + static_cast<int>(language);
            m_rows->setCurrentCell(r, column);
            m_rows->scrollToItem(m_rows->item(r, column), QAbstractItemView::PositionAtCenter);
            // the key stays in view beside the English text
            if (language == th::text::Language::English) {
                m_rows->horizontalScrollBar()->setValue(0);
            }
            return true;
        }
    }
    return false;
}

} // namespace th::app
