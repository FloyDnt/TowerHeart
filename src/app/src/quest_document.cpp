#include "quest_document.hpp"

#include "app_context.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>

#include <QColor>
#include <QComboBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace th::app {
namespace {

/// What a row of the tree carries beside its three cells.
constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kQuestRole = Qt::UserRole + 2;    // the quest a double click goes to
constexpr int kFileRole = Qt::UserRole + 3;     // the file of the chunk a double click opens
constexpr int kSelectorRole = Qt::UserRole + 4; // what opens the chunk in that file
constexpr int kLineRole = Qt::UserRole + 5;
constexpr int kPathRole = Qt::UserRole + 6;     // the labels from the top down, the key of a row across two builds
constexpr int kPropertyRole = Qt::UserRole + 7; // the property the value cell edits
constexpr int kStoredRole = Qt::UserRole + 8;   // the value its editor starts from
constexpr int kChoicesRole = Qt::UserRole + 9;  // what its editor offers: a value and a label, in turn
constexpr int kEntityRole = Qt::UserRole + 10;  // the spawner of a condition, by its id in its map

/// The columns: what the row is, its value, and the text or the place behind it.
constexpr int kValueColumn = 1;
constexpr int kDetailColumn = 2;
constexpr int kLabelWidth = 340;
constexpr int kValueWidth = 360;

/// A row that only says something of the tree is written more quietly.
const QColor kQuiet(0x9a, 0x9e, 0xa5);
/// The tint of a value the session holds an edit of, the one of the inspector.
const QColor kEditedTint(230, 170, 40, 60);

QString asQt(std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

QuestRow::Kind kindOf(const QTreeWidgetItem* item)
{
    return static_cast<QuestRow::Kind>(item->data(0, kKindRole).toInt());
}

/// What a double click on a row of this kind does, as its tool tip says it.
QString tipOf(const QuestRow& row)
{
    if (row.property == "Name") {
        return QStringLiteral("The scripts call a quest by its name: a rename is refused");
    }
    if (!row.property.empty()) {
        return QStringLiteral("Double click or F2 on the value edits it through the session of the quest file: "
                              "walk=%1")
            .arg(asQt(row.walk));
    }
    switch (row.kind) {
    case QuestRow::Kind::Site:
        if (row.entity != 0) {
            return QStringLiteral("Double click: the spawner %1 selected in its map").arg(row.entity);
        }
        return row.scriptSelector.empty()
                   ? QStringLiteral("A chunk of the map no script name reaches yet: it cannot be opened from here")
                   : QStringLiteral("Double click: the script at line %1").arg(row.line);
    case QuestRow::Kind::Other:
    case QuestRow::Kind::Call:
        if (!row.quest.empty()) {
            return QStringLiteral("Double click: the quest %1").arg(asQt(row.quest));
        }
        return row.scriptSelector.empty() ? QString()
                                          : QStringLiteral("Double click: the script at line %1").arg(row.line);
    case QuestRow::Kind::Script:
        return row.scriptSelector.empty() ? QString() : QStringLiteral("Double click: the OnCompleted script");
    default: return QString();
    }
}

/// Opens an editor on the value of a property row, a list where the row
/// offers choices and a line where the value is typed, and hands what Enter
/// leaves to `commit` instead of the model: the cell keeps the stored value
/// until the session has applied the new one.
class ValueDelegate : public QStyledItemDelegate
{
public:
    using Commit = std::function<void(const QModelIndex& index, const QString& value)>;

    ValueDelegate(Commit commit, QObject* parent) : QStyledItemDelegate(parent), m_commit(std::move(commit)) {}

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        const QModelIndex row = index.siblingAtColumn(0);
        if (index.column() != kValueColumn || row.data(kPropertyRole).toString().isEmpty()) {
            return nullptr;
        }
        const QStringList choices = row.data(kChoicesRole).toStringList();
        if (choices.isEmpty()) {
            auto* edit = new QLineEdit(parent);
            edit->setFrame(false);
            edit->setToolTip(QStringLiteral("Enter sends the value to the edit session of the quest file, Esc "
                                            "leaves it"));
            return edit;
        }
        auto* box = new QComboBox(parent);
        for (qsizetype i = 0; i + 1 < choices.size(); i += 2) {
            box->addItem(choices[i + 1], choices[i]);
        }
        box->setToolTip(QStringLiteral("Enter sends the choice to the edit session of the quest file, Esc leaves it"));
        return box;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    {
        const QString stored = index.siblingAtColumn(0).data(kStoredRole).toString();
        if (auto* edit = qobject_cast<QLineEdit*>(editor)) {
            edit->setText(stored);
            edit->selectAll();
        } else if (auto* box = qobject_cast<QComboBox*>(editor)) {
            box->setCurrentIndex(std::max(0, box->findData(stored)));
        }
    }

    void setModelData(QWidget* editor, QAbstractItemModel*, const QModelIndex& index) const override
    {
        if (auto* edit = qobject_cast<QLineEdit*>(editor)) {
            m_commit(index, edit->text());
        } else if (auto* box = qobject_cast<QComboBox*>(editor)) {
            m_commit(index, box->currentData().toString());
        }
    }

private:
    Commit m_commit;
};

} // namespace

QuestDocument::QuestDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No quests read yet"));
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

QWidget* QuestDocument::buildBody()
{
    m_language = new QComboBox;
    for (size_t i = 0; i < th::text::kLanguageCount; ++i) {
        m_language->addItem(asQt(th::text::languageName(static_cast<th::text::Language>(i))));
    }
    m_language->setToolTip(QStringLiteral("Column of the string tables the quest strings are read from"));

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search the names and the strings"));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Show only the quests whose name, key or string holds this"));

    m_tree = new QTreeWidget;
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({QStringLiteral("Quest"), QStringLiteral("Value"), QStringLiteral("Text / where")});
    m_tree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_tree->setItemDelegate(new ValueDelegate(
        [this](const QModelIndex& index, const QString& value) { commitValue(m_tree->itemFromIndex(index), value); },
        m_tree));
    m_tree->setAlternatingRowColors(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setColumnWidth(0, kLabelWidth);
    m_tree->setColumnWidth(kValueColumn, kValueWidth);
    m_tree->setToolTip(QStringLiteral("The quests by domain and sub map; under a quest its texts, its properties and "
                                      "the calls of the quest functions that tie it"));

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
    column->addWidget(m_tree, 1);
    column->addWidget(m_status);
    return body;
}

void QuestDocument::connectSignals()
{
    connect(&m_context, &AppContext::textOpened, this, [this]() {
        showQuests();
        startLinks();
    });
    // the quests follow the session of their file: a step reads them again
    connect(&m_context, &AppContext::textEdited, this, [this](const QStringList&) {
        m_stepLanding = false;
        m_note.stepLanded();
        m_followCurrent = true;
        showQuests();
    });
    // a step of another file reads no quest again: the steps of --quest go on
    connect(&m_context, &AppContext::editsChanged, this, [this](const QString& file) {
        if (m_stepLanding && file.compare(asQt(AppContext::kQuestFile), Qt::CaseInsensitive) != 0) {
            m_stepLanding = false;
            QMetaObject::invokeMethod(this, [this]() { runSteps(); }, Qt::QueuedConnection);
        }
    });
    connect(&m_context, &AppContext::textClosed, this, &QuestDocument::clear);
    connect(&m_context, &AppContext::projectClosed, this, &QuestDocument::clear);
    connect(&m_context, &AppContext::textFailed, this, [this](const QString& message) {
        m_placeholder->setText(message);
        m_placeholder->setVisible(true);
        m_body->setVisible(false);
    });
    connect(&m_context, &AppContext::editFailed, this, [this](const QString& file, const QString& message) {
        if (file.compare(asQt(AppContext::kQuestFile), Qt::CaseInsensitive) == 0) {
            m_note.refused(message.toStdString());
            m_stepLanding = false;
            showQuests();
        }
    });
    connect(&m_context, &AppContext::jobFinished, this, [this](quint64 id) { onJobFinished(id); });
    connect(m_language, &QComboBox::currentIndexChanged, this, [this](int) { showQuests(); });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) {
        m_note.clear();
        showQuests();
    });
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) { noteRow(item, true); });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) { noteRow(item, false); });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) { activate(item); });
}

void QuestDocument::open()
{
    if (m_context.textData()) {
        showQuests();
        startLinks();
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
    m_tree->clear();
    m_status->clear();
    m_links.reset();
    m_slot.reset();
    m_job = 0;
    m_linkError.clear();
    m_note.clear();
    m_open.clear();
    m_stepLanding = false;
    m_followCurrent = false;
    m_placeholder->setText(QStringLiteral("No quests read yet"));
    m_placeholder->setVisible(true);
    m_body->setVisible(false);
}

void QuestDocument::startLinks()
{
    if (m_links || m_job != 0 || !m_context.project()) {
        return;
    }
    const std::filesystem::path root = m_context.project()->gameRoot;
    auto slot = std::make_shared<LinkSlot>();
    m_slot = slot;
    m_linkError.clear();
    // every map and the templates of every pack are read: work for a worker
    m_job = m_context.runTracked(
        QStringLiteral("Reading the links of the quests"),
        [root, slot](const AppContext::JobProgress& progress, const CancelToken& cancel) {
            QElapsedTimer clock;
            clock.start();
            Result<std::vector<quest::Quest>> quests = quest::loadQuests(root / file::fromUtf8(AppContext::kQuestFile));
            if (!quests) {
                return Status(quests.error());
            }
            Result<std::vector<lab::ScriptChunk>> chunks = lab::installationChunks(
                root, [&progress](float fraction, const std::string& file) { progress(fraction * 0.95f, file); },
                &cancel);
            if (!chunks) {
                return Status(chunks.error());
            }
            slot->links = lab::questLinks(*quests, *chunks);
            for (const quest::Quest& each : *quests) {
                slot->names.push_back(each.name);
            }
            // the names of the domains: an installation without them shows the ids
            if (Result<Bytes> pack = file::readAll(root / "Resources" / "System.psp")) {
                if (Result<std::vector<lab::CampaignDomain>> domains = lab::campaignDomains(*pack)) {
                    slot->domains = std::move(*domains);
                }
            }
            slot->seconds = static_cast<double>(clock.elapsed()) / 1000.0;
            progress(1.0f, "done");
            return Status::success();
        });
    showQuests();
}

void QuestDocument::onJobFinished(quint64 id)
{
    if (id != m_job) {
        return;
    }
    m_job = 0;
    const std::shared_ptr<LinkSlot> slot = std::move(m_slot);
    const std::optional<JobInfo> info = m_context.jobRegistry().find(id);
    if (info && info->state == JobState::Finished && slot) {
        m_links = slot;
        log::info("quests", "the links of the quests: {} call sites in {} chunks of {}, read in {} s",
                  slot->links.sites.size(), slot->links.chunks.size(), slot->links.chunksRead,
                  QString::number(slot->seconds, 'f', 2).toStdString());
    } else if (info && info->state == JobState::Failed) {
        m_linkError = asQt(info->message);
        log::error("quests", "the links of the quests do not read: {}", info->message);
    }
    showQuests();
}

void QuestDocument::fillRow(QTreeWidgetItem* item, const QuestRow& row)
{
    item->setText(0, asQt(row.label));
    item->setText(kValueColumn, asQt(row.value));
    item->setText(kDetailColumn, asQt(row.detail));
    item->setData(0, kKindRole, static_cast<int>(row.kind));
    item->setData(0, kQuestRole, asQt(row.quest));
    item->setData(0, kFileRole, asQt(row.scriptFile));
    item->setData(0, kSelectorRole, asQt(row.scriptSelector));
    item->setData(0, kLineRole, row.line);
    item->setData(0, kEntityRole, row.entity);
    item->setData(0, kPropertyRole, asQt(row.property));
    item->setData(0, kStoredRole, asQt(row.stored));
    QStringList choices;
    for (const auto& [value, label] : row.choices) {
        choices << asQt(value) << asQt(label);
    }
    item->setData(0, kChoicesRole, choices);
    if (!row.property.empty()) {
        item->setFlags(item->flags() | Qt::ItemIsEditable);
    }
    const QString tip = tipOf(row);
    for (int column = 0; column < 3 && !tip.isEmpty(); ++column) {
        item->setToolTip(column, tip);
    }
    const bool unreached = row.kind == QuestRow::Kind::Site && row.scriptSelector.empty() && row.entity == 0;
    if (row.kind == QuestRow::Kind::Note || unreached) {
        item->setForeground(kValueColumn, kQuiet);
        item->setForeground(kDetailColumn, kQuiet);
    }
    const bool edited = !row.walk.empty() && m_context.edits().edited(m_context.editKey(AppContext::kQuestFile),
                                                                      lab::EditLocator::walk(row.walk), {});
    if (row.kind == QuestRow::Kind::Quest || row.kind == QuestRow::Kind::Domain || edited) {
        QFont font = item->font(0);
        font.setBold(true);
        item->setFont(edited ? kValueColumn : 0, font);
    }
    if (edited) {
        item->setBackground(kValueColumn, kEditedTint);
    }
}

void QuestDocument::addRows(QTreeWidgetItem* parent, const std::vector<QuestRow>& rows, const QString& path)
{
    for (const QuestRow& row : rows) {
        auto* item = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
        fillRow(item, row);
        // a quest by its name, a domain or a sub map by its number (its name
        // comes with the links), a property by its label (its value changes
        // with an edit), any other row by its two cells below its parent
        const bool place = row.kind == QuestRow::Kind::Domain || row.kind == QuestRow::Kind::SubMap;
        const QString cells =
            row.property.empty() ? asQt(row.label) + QLatin1Char('|') + asQt(row.value) : asQt(row.label);
        const QString own = path + QLatin1Char('/') + (place ? asQt(row.value) : cells);
        item->setData(0, kPathRole, row.kind == QuestRow::Kind::Quest ? asQt(row.quest) : own);
        addRows(item, row.children, item->data(0, kPathRole).toString());
    }
}

void QuestDocument::showQuests()
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    if (!loaded) {
        return;
    }
    m_placeholder->setVisible(false);
    m_body->setVisible(true);

    // the current row and where the view stood; what is open is kept by the
    // document, since a row a search drops is not in the tree to be asked
    const QString current = m_tree->currentItem() ? m_tree->currentItem()->data(0, kPathRole).toString() : QString();
    const int scroll = m_tree->verticalScrollBar()->value();

    // the index is shared and const, so the language of this document lives
    // here and not in it
    const std::string needle = m_search->text().trimmed().toStdString();
    QuestTreeSource source;
    source.quests = &loaded->quests;
    source.strings = &loaded->strings;
    source.language = static_cast<th::text::Language>(m_language->currentIndex());
    source.domains = m_links ? &m_links->domains : nullptr;
    source.links = m_links ? &m_links->links : nullptr;
    source.linkedNames = m_links ? &m_links->names : nullptr;
    source.needle = needle;
    const std::vector<QuestRow> rows = questTree(source);

    m_building = true;
    m_tree->setUpdatesEnabled(false);
    m_tree->clear();
    addRows(nullptr, rows, QString());
    QTreeWidgetItem* kept = restoreRows(current, !needle.empty());
    m_building = false;
    m_tree->setUpdatesEnabled(true);
    m_tree->verticalScrollBar()->setValue(scroll);
    if (std::exchange(m_followCurrent, false) && kept != nullptr) {
        keepInView(kept);
    }
    m_shownQuests = questRowCount(rows);
    showStatus(m_shownQuests);
    runSteps();
}

QTreeWidgetItem* QuestDocument::restoreRows(const QString& current, bool searching)
{
    QTreeWidgetItem* kept = nullptr;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        const QuestRow::Kind kind = kindOf(*it);
        const bool place = kind == QuestRow::Kind::Domain || kind == QuestRow::Kind::SubMap;
        const QString key = (*it)->data(0, kPathRole).toString();
        (*it)->setExpanded(m_open.open(key.toStdString(), place, searching));
        kept = !current.isEmpty() && key == current ? *it : kept;
    }
    if (kept != nullptr) {
        m_tree->setCurrentItem(kept);
    }
    return kept;
}

void QuestDocument::keepInView(QTreeWidgetItem* item)
{
    // an edit may have moved the quest under another domain: the rows above
    // its current row are opened, as a user would, and the row is shown
    for (QTreeWidgetItem* above = item->parent(); above != nullptr; above = above->parent()) {
        above->setExpanded(true);
    }
    // a row the build left in view stays where it is; one that went out of
    // view comes to the middle, its quest above it
    if (!m_tree->viewport()->rect().contains(m_tree->visualItemRect(item))) {
        m_tree->scrollToItem(item, QAbstractItemView::PositionAtCenter);
    }
}

void QuestDocument::noteRow(QTreeWidgetItem* item, bool open)
{
    if (m_building || item == nullptr) {
        return;
    }
    const QuestRow::Kind kind = kindOf(item);
    m_open.note(item->data(0, kPathRole).toString().toStdString(),
                kind == QuestRow::Kind::Domain || kind == QuestRow::Kind::SubMap, open);
}

void QuestDocument::setHistoryChecks(HistoryCheck canUndo, HistoryCheck canRedo)
{
    m_canUndo = std::move(canUndo);
    m_canRedo = std::move(canRedo);
}

void QuestDocument::showStatus(size_t shown)
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    QString links = QStringLiteral("the links are being read off the chunks of the installation...");
    if (m_links) {
        links = QStringLiteral("%1 call sites in %2 chunks of %3, read in %4 s")
                    .arg(m_links->links.sites.size())
                    .arg(m_links->links.chunks.size())
                    .arg(asQt(str::groupDigits(m_links->links.chunksRead)))
                    .arg(m_links->seconds, 0, 'f', 2);
    } else if (!m_linkError.isEmpty()) {
        links = QStringLiteral("the links do not read: %1").arg(m_linkError);
    }
    QString text = QStringLiteral("%1 of %2 quests, strings in %3; %4")
                       .arg(shown)
                       .arg(loaded ? loaded->quests.size() : 0)
                       .arg(m_language->currentText(), links);
    if (!m_note.text().empty()) {
        text += QStringLiteral(" | ") + asQt(m_note.text());
    }
    m_status->setText(text);
}

void QuestDocument::activate(QTreeWidgetItem* item)
{
    if (item == nullptr) {
        return;
    }
    const QuestRow::Kind kind = kindOf(item);
    const QString quest = item->data(0, kQuestRole).toString();
    if (!quest.isEmpty() && kind != QuestRow::Kind::Quest) {
        if (revealQuest(quest) == nullptr) {
            m_status->setText(QStringLiteral("The quest %1 is not in the tree: the search hides it").arg(quest));
        }
        return;
    }
    const QString selector = item->data(0, kSelectorRole).toString();
    if (!selector.isEmpty()) {
        const std::filesystem::path file = file::fromUtf8(item->data(0, kFileRole).toString().toStdString());
        emit scriptRequested(AppContext::scriptRef(file, selector.toStdString()), item->data(0, kLineRole).toInt());
        return;
    }
    if (const uint entity = item->data(0, kEntityRole).toUInt(); entity != 0) {
        emit entityRequested(item->data(0, kFileRole).toString(), entity);
        return;
    }
    if (kind == QuestRow::Kind::Site) {
        m_status->setText(QStringLiteral("%1 of %2: no script name reaches this chunk yet")
                              .arg(item->text(kValueColumn), item->text(kDetailColumn)));
    }
}

bool QuestDocument::commitValue(QTreeWidgetItem* item, const QString& value)
{
    const std::shared_ptr<const AppContext::TextData>& loaded = m_context.textData();
    QTreeWidgetItem* above = item != nullptr ? item->parent() : nullptr;
    if (!loaded || above == nullptr || !m_context.project()) {
        return false;
    }
    const std::string name = above->data(0, kQuestRole).toString().toStdString();
    const auto quest = std::find_if(loaded->quests.begin(), loaded->quests.end(),
                                    [&name](const quest::Quest& each) { return each.name == name; });
    const QString label = item->data(0, kPropertyRole).toString();
    if (quest == loaded->quests.end() || label.isEmpty() || value == item->data(0, kStoredRole).toString()) {
        return false; // left as it was
    }
    Result<lab::EditRequest> request = Error("no request");
    if (label == QLatin1String("Name")) {
        request = Error(renameRefusal(*quest, sitesNaming(name)));
    } else if (const std::optional<QuestProperty> property = questPropertyLabelled(label.toStdString())) {
        request = questRequest(*quest, *property, value.toStdString(), m_links ? &m_links->domains : nullptr);
    }
    if (!request) {
        // the tree stays as it is: the editor that asked is still closing
        m_note.refused(request.error().message);
        log::warning("quests", "{}", request.error().message);
        showStatus(m_shownQuests);
        return false;
    }
    m_note.sent(
        QStringLiteral("%1 of %2 set through the edit session of the quest file").arg(label, asQt(name)).toStdString());
    m_context.applyEdit(m_context.project()->gameRoot / file::fromUtf8(AppContext::kQuestFile), std::move(*request));
    return true;
}

std::optional<size_t> QuestDocument::sitesNaming(const std::string& name) const
{
    const auto linked = m_links ? std::find(m_links->names.begin(), m_links->names.end(), name)
                                : std::vector<std::string>::const_iterator();
    if (!m_links || linked == m_links->names.end()) {
        return std::nullopt;
    }
    const lab::QuestTies& ties = m_links->links.quests[static_cast<size_t>(linked - m_links->names.begin())];
    return ties.enabledBy.size() + ties.completedBy.size() + ties.countedBy.size() + ties.readBy.size();
}

QTreeWidgetItem* QuestDocument::revealQuest(const QString& name)
{
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if (kindOf(*it) != QuestRow::Kind::Quest || (*it)->data(0, kQuestRole).toString() != name) {
            continue;
        }
        for (QTreeWidgetItem* above = (*it)->parent(); above != nullptr; above = above->parent()) {
            above->setExpanded(true);
        }
        (*it)->setExpanded(true);
        m_tree->setCurrentItem(*it);
        m_tree->scrollToItem(*it, QAbstractItemView::PositionAtTop);
        return *it;
    }
    return nullptr;
}

QTreeWidgetItem* QuestDocument::groupOf(QTreeWidgetItem* quest, const QString& group) const
{
    // "enabled" names "Enabled by", "completion" names "Its completion sets"
    for (int i = 0; i < quest->childCount(); ++i) {
        QTreeWidgetItem* child = quest->child(i);
        if (kindOf(child) == QuestRow::Kind::Group && child->text(0).contains(group, Qt::CaseInsensitive)) {
            return child;
        }
    }
    return nullptr;
}

QTreeWidgetItem* QuestDocument::propertyOf(QTreeWidgetItem* quest, const QString& label) const
{
    const std::optional<QuestProperty> wanted = questPropertyLabelled(label.toStdString());
    for (int i = 0; i < quest->childCount(); ++i) {
        QTreeWidgetItem* child = quest->child(i);
        const QString own = child->data(0, kPropertyRole).toString();
        if (!own.isEmpty() && (own.compare(label, Qt::CaseInsensitive) == 0 ||
                               (wanted && questPropertyLabelled(own.toStdString()) == wanted))) {
            return child;
        }
    }
    return nullptr;
}

void QuestDocument::applySwitch(const QString& steps)
{
    QStringList parts = steps.split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return;
    }
    m_wantedQuest = parts.takeFirst().trimmed();
    m_steps = parts;
    runSteps();
}

void QuestDocument::runSteps()
{
    if (m_wantedQuest.isEmpty() || !m_context.textData() || m_stepLanding) {
        return;
    }
    QTreeWidgetItem* quest = revealQuest(m_wantedQuest);
    if (quest == nullptr) {
        log::warning("quests", "--quest: no quest {} in the tree", m_wantedQuest.toStdString());
        m_wantedQuest.clear();
        m_steps.clear();
        return;
    }
    // the steps name the groups of the links and the sites a rename counts
    if (!m_steps.isEmpty() && !m_links && m_linkError.isEmpty()) {
        return;
    }
    while (!m_steps.isEmpty()) {
        if (runStep(quest, m_steps.takeFirst())) {
            m_stepLanding = true; // the steps behind it follow the tree it leaves
            return;
        }
    }
    m_wantedQuest.clear();
}

bool QuestDocument::runStep(QTreeWidgetItem* quest, const QString& step)
{
    const QString name = step.section(QLatin1Char('='), 0, 0).trimmed();
    const QString value = step.section(QLatin1Char('='), 1);
    if (name == QLatin1String("undo") || name == QLatin1String("redo")) {
        // a step with nothing behind it would never land: it is passed over
        const HistoryCheck& possible = name == QLatin1String("undo") ? m_canUndo : m_canRedo;
        if (!possible || !possible()) {
            log::warning("quests", "--quest: {}: the Edit menu has nothing for it", name.toStdString());
            return false;
        }
        if (name == QLatin1String("undo")) {
            emit undoRequested();
        } else {
            emit redoRequested();
        }
        return true;
    }
    if (name == QLatin1String("save")) {
        emit saveRequested(value.trimmed());
        return false;
    }
    if (name == QLatin1String("set") || name == QLatin1String("rename")) {
        const bool rename = name == QLatin1String("rename");
        QTreeWidgetItem* row =
            propertyOf(quest, rename ? QStringLiteral("Name") : value.section(QLatin1Char(':'), 0, 0));
        if (row == nullptr) {
            log::warning("quests", "--quest: no property for {}", step.toStdString());
            return false;
        }
        m_tree->setCurrentItem(row);
        return commitValue(row, rename ? value.trimmed() : value.section(QLatin1Char(':'), 1));
    }
    QTreeWidgetItem* group = groupOf(quest, value.section(QLatin1Char(':'), 0, 0).trimmed());
    if (group == nullptr || (name != QLatin1String("expand") && name != QLatin1String("open"))) {
        log::warning("quests", "--quest: unknown step {}", step.toStdString());
        return false;
    }
    const int row = value.section(QLatin1Char(':'), 1).toInt();
    group->setExpanded(true);
    m_tree->scrollToItem(group, QAbstractItemView::PositionAtCenter);
    if (name == QLatin1String("open") && row >= 0 && row < group->childCount()) {
        m_tree->setCurrentItem(group->child(row));
        activate(group->child(row));
    }
    return false;
}

} // namespace th::app
