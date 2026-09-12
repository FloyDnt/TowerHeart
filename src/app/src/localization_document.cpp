#include "localization_document.hpp"

#include "app_context.hpp"

#include <th/core/strings.hpp>

#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

namespace th::app {
namespace {

/// Width of the table list; the grid takes the rest.
constexpr int kListWidth = 220;

/// UTF-8 of the module as a QString.
QString asQt(std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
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

size_t matchCount(const th::text::StringTable& table, const QString& needle)
{
    size_t found = 0;
    for (const th::text::StringRow& row : table.lines) {
        found += matches(row, needle) ? 1 : 0;
    }
    return found;
}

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
    m_rows->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_rows->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_rows->setAlternatingRowColors(true);
    m_rows->setWordWrap(false);
    m_rows->verticalHeader()->setVisible(false);
    m_rows->setColumnCount(2 + static_cast<int>(th::text::kLanguageCount));
    QStringList headers{QStringLiteral("SCENE ID"), QStringLiteral("TEXT ID")};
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
        const size_t found = matchCount(table, needle);
        if (found == 0 && !needle.isEmpty()) {
            continue;
        }
        auto* item = new QListWidgetItem(QStringLiteral("%1  (%2)").arg(asQt(table.tag)).arg(found));
        item->setToolTip(asQt(table.source));
        item->setData(Qt::UserRole, static_cast<int>(i));
        m_tables->addItem(item);
        ++shown;
        if (static_cast<int>(i) == previous) {
            m_tables->setCurrentItem(item);
        }
    }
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

void LocalizationDocument::showRows()
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    const int selected = selectedTable();
    if (m_loading || !loaded || selected < 0) {
        return;
    }
    const th::text::StringTable& table = loaded->strings.tables()[static_cast<size_t>(selected)];
    const QString needle = m_search->text().trimmed();

    m_rows->setSortingEnabled(false);
    m_rows->setRowCount(0);
    int row = 0;
    for (const th::text::StringRow& line : table.lines) {
        if (!matches(line, needle)) {
            continue;
        }
        m_rows->insertRow(row);
        m_rows->setItem(row, 0, new QTableWidgetItem(asQt(line.scene)));
        m_rows->setItem(row, 1, new QTableWidgetItem(asQt(line.id)));
        for (size_t i = 0; i < th::text::kLanguageCount; ++i) {
            auto* item = new QTableWidgetItem(asQt(line.in(static_cast<th::text::Language>(i))));
            if (!line.actor.empty()) {
                item->setToolTip(QStringLiteral("%1: %2").arg(asQt(line.actor), item->text()));
            }
            m_rows->setItem(row, 2 + static_cast<int>(i), item);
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

} // namespace th::app
