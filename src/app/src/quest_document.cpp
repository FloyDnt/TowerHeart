#include "quest_document.hpp"

#include "app_context.hpp"

#include <th/core/file.hpp>

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QTableWidget>
#include <QVBoxLayout>

namespace th::app {
namespace {

/// UTF-8 of the module as a QString.
QString asQt(std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

/// The properties a record sets, as one line: a field left at a single zero
/// byte is a property the record does not carry.
QString properties(const th::quest::Quest& quest)
{
    QStringList parts;
    for (const th::quest::Field& field : quest.fields) {
        const bool shown = field.id != 1 && field.id != 2 && field.id != 43 && field.id != 44 && field.id != 52;
        if (!shown || (field.kind == th::quest::ValueKind::Byte && field.number == 0)) {
            continue;
        }
        const QString name = field.name.empty() ? QStringLiteral("field %1").arg(field.id) : asQt(field.name);
        const QString value = field.kind == th::quest::ValueKind::Script
                                  ? QStringLiteral("%1 bytes of byte code").arg(field.number)
                                  : QString::number(field.number);
        parts << QStringLiteral("%1 %2").arg(name, value);
    }
    return parts.join(QStringLiteral(", "));
}

/// Field 48 of a quest, the byte code run when it completes; null when the
/// record leaves it at a single zero byte.
const th::quest::Field* completedScript(const th::quest::Quest& quest)
{
    const th::quest::Field* field = quest.field(48);
    return field != nullptr && field->kind == th::quest::ValueKind::Script && field->number > 0 ? field : nullptr;
}

} // namespace

QuestDocument::QuestDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No quests read yet"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);

    m_language = new QComboBox;
    for (size_t i = 0; i < th::text::kLanguageCount; ++i) {
        m_language->addItem(asQt(th::text::languageName(static_cast<th::text::Language>(i))));
    }
    m_language->setToolTip(QStringLiteral("Column of the string tables the quest strings are read from"));

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search the names and the strings"));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Filter the quests below by key, name or string"));

    m_quests = new QTableWidget;
    m_quests->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_quests->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_quests->setAlternatingRowColors(true);
    m_quests->setWordWrap(false);
    m_quests->verticalHeader()->setVisible(false);
    m_quests->setColumnCount(6);
    m_quests->setHorizontalHeaderLabels({QStringLiteral("ID"), QStringLiteral("NAME"), QStringLiteral("OBJECTIVE"),
                                         QStringLiteral("DONE"), QStringLiteral("DONE EVIL"),
                                         QStringLiteral("PROPERTIES")});
    m_quests->horizontalHeader()->setStretchLastSection(true);

    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("hint"));

    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(new QLabel(QStringLiteral("Language")));
    top->addWidget(m_language);
    top->addWidget(m_search, 1);

    auto* body = new QWidget;
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);
    column->addLayout(top);
    column->addWidget(m_quests, 1);
    column->addWidget(m_status);
    m_body = body;

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);
    m_body->setVisible(false);

    connect(&m_context, &AppContext::textOpened, this, &QuestDocument::showQuests);
    connect(&m_context, &AppContext::textClosed, this, &QuestDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &QuestDocument::clear);
    connect(&m_context, &AppContext::textFailed, this, [this](const QString& message) {
        m_placeholder->setText(message);
        m_placeholder->setVisible(true);
        m_body->setVisible(false);
    });
    connect(m_language, &QComboBox::currentIndexChanged, this, [this](int) { showQuests(); });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) { showQuests(); });
    connect(m_quests, &QTableWidget::itemDoubleClicked, this, [this](QTableWidgetItem* item) {
        // the chunks of the file stand in record order, so the script of a
        // quest is the one numbered by the quests with a script before it
        const QVariant chunk = item != nullptr ? m_quests->item(item->row(), 0)->data(Qt::UserRole) : QVariant();
        if (chunk.isValid()) {
            m_context.openScript(
                AppContext::scriptRef(file::fromUtf8(AppContext::kQuestFile), std::to_string(chunk.toInt())));
        }
    });
}

void QuestDocument::open()
{
    if (m_context.textData()) {
        showQuests();
        return;
    }
    m_placeholder->setText(m_context.project() ? QStringLiteral("Reading the quests of the campaign...")
                                               : QStringLiteral("No project open"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
    m_context.openText();
}

void QuestDocument::setSearch(const QString& needle)
{
    m_search->setText(needle);
}

void QuestDocument::clear()
{
    m_quests->setRowCount(0);
    m_status->clear();
    m_placeholder->setText(QStringLiteral("No quests read yet"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
}

void QuestDocument::showQuests()
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    if (!loaded) {
        return;
    }
    m_placeholder->setVisible(false);
    m_body->setVisible(true);

    // the index is shared and const, so the language of this document lives
    // here and not in it
    const auto language = static_cast<th::text::Language>(m_language->currentIndex());
    const auto textOf = [&loaded, language](const std::string& key) {
        const th::text::StringRow* row = loaded->strings.find(key);
        return row ? asQt(row->in(language)) : QString();
    };
    const QString needle = m_search->text().trimmed();

    m_quests->setRowCount(0);
    int row = 0;
    int chunk = 0;
    for (const th::quest::Quest& quest : loaded->quests) {
        const th::quest::Field* script = completedScript(quest);
        const int scriptChunk = script != nullptr ? chunk++ : -1;
        const QString name = asQt(quest.name);
        const QString objective = textOf(quest.descriptionKey);
        const QString done = textOf(quest.doneKey);
        const QString evil = textOf(quest.doneEvilKey);
        if (!needle.isEmpty() && !name.contains(needle, Qt::CaseInsensitive) &&
            !objective.contains(needle, Qt::CaseInsensitive) && !done.contains(needle, Qt::CaseInsensitive) &&
            !evil.contains(needle, Qt::CaseInsensitive)) {
            continue;
        }
        m_quests->insertRow(row);
        auto* id = new QTableWidgetItem;
        id->setData(Qt::DisplayRole, quest.id);
        if (scriptChunk >= 0) {
            id->setData(Qt::UserRole, scriptChunk);
            id->setToolTip(
                QStringLiteral("Double click: the OnCompleted script, %1 bytes of byte code").arg(script->number));
        }
        m_quests->setItem(row, 0, id);
        auto* nameItem = new QTableWidgetItem(name);
        nameItem->setToolTip(asQt(quest.descriptionKey));
        m_quests->setItem(row, 1, nameItem);
        m_quests->setItem(row, 2, new QTableWidgetItem(objective));
        m_quests->setItem(row, 3, new QTableWidgetItem(done));
        m_quests->setItem(row, 4, new QTableWidgetItem(evil));
        m_quests->setItem(row, 5, new QTableWidgetItem(properties(quest)));
        ++row;
    }
    m_quests->resizeColumnsToContents();
    m_status->setText(QStringLiteral("%1 of %2 quests, strings in %3")
                          .arg(row)
                          .arg(loaded->quests.size())
                          .arg(asQt(th::text::languageName(language))));
}

} // namespace th::app
