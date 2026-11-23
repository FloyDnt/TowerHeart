#include "lab_document.hpp"

#include "app_context.hpp"
#include "hex_view.hpp"

#include <th/container/file_kind.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/lab/address.hpp>
#include <th/lab/find.hpp>
#include <th/lab/values.hpp>
#include <th/map/map.hpp>

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <cstring>
#include <system_error>

namespace th::app {
namespace {

/// One level at a time, and wide enough that a list of records is shown whole
/// rather than cut at an arbitrary row.
container::TreeLimits treeLimits()
{
    container::TreeLimits limits;
    limits.maxDepth = 1;
    limits.maxChildren = 65536;
    limits.maxNodes = 200000;
    return limits;
}

QString asQt(std::string_view text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

bool explorable(const container::Node& node)
{
    return node.kind == container::NodeKind::List || node.kind == container::NodeKind::Record;
}

/// A whole file starts where its structure starts: a pack after its header, a
/// map at its main list. The same rule the bench command follows.
u64 structureStart(ByteSpan bytes, container::FileKind kind)
{
    if (kind == container::FileKind::ResourcePack) {
        return container::PackHeader::kSize;
    }
    if (kind == container::FileKind::MapFile) {
        if (const Result<u64> main = map::mainListOffset(bytes)) {
            return *main;
        }
    }
    return 0;
}

QString grouped(u64 value)
{
    return QString::fromStdString(str::groupDigits(value));
}

/// The numbers of a field the container parser reads as floats, so a box shows
/// its fifteen and a quaternion its four instead of only the byte the cursor
/// happens to stand on. Anything longer than a matrix would be a wall of
/// digits and is left to the hex side.
QString floatsOf(ByteSpan bytes, Span span)
{
    constexpr size_t kMaxShown = 16;
    if (span.size() < 4 || span.size() % 4 != 0 || span.end > bytes.size()) {
        return {};
    }
    const size_t count = static_cast<size_t>(span.size()) / 4;
    if (count > kMaxShown || container::classifyLeaf(bytes, span) != container::NodeKind::FloatArray) {
        return {};
    }
    QString text = QStringLiteral("\n%1 floats: ").arg(count);
    for (size_t i = 0; i < count; ++i) {
        f32 value = 0.0f;
        std::memcpy(&value, bytes.data() + static_cast<size_t>(span.offset) + i * 4, 4);
        text += (i != 0 ? QStringLiteral(", ") : QString()) + QString::number(static_cast<double>(value), 'g', 7);
    }
    return text;
}

} // namespace

// ---------------------------------------------------------------- LabTreeModel

LabTreeModel::LabTreeModel(QObject* parent) : QAbstractItemModel(parent) {}

LabTreeModel::~LabTreeModel() = default;

void LabTreeModel::setRoot(ByteSpan bytes, Span span, const lab::ClassSchema* schema)
{
    beginResetModel();
    m_bytes = bytes;
    m_schema = schema;
    m_root.reset();
    if (!span.empty() && span.end <= bytes.size()) {
        m_root = std::make_unique<Item>();
        m_root->node = container::buildTree(bytes, span, treeLimits());
    }
    endResetModel();
    // the first level is already parsed, so it is published at once: only the
    // levels below it wait for the node above to be opened
    openItem(m_root.get());
}

void LabTreeModel::clear()
{
    beginResetModel();
    m_bytes = {};
    m_schema = nullptr;
    m_root.reset();
    endResetModel();
}

LabTreeModel::Item* LabTreeModel::itemOf(const QModelIndex& index) const
{
    return index.isValid() ? static_cast<Item*>(index.internalPointer()) : m_root.get();
}

QModelIndex LabTreeModel::indexOfItem(Item* item) const
{
    if (item == nullptr || item == m_root.get()) {
        return {};
    }
    return createIndex(item->row, 0, item);
}

void LabTreeModel::openItem(Item* item)
{
    if (item == nullptr || item->opened) {
        return;
    }
    // the parent classified this node but stopped there, so its own entries
    // are taken apart now and the copy inside the parent is let go
    if (item->node.children.empty() && explorable(item->node)) {
        const u32 id = item->node.id;
        item->node = container::buildTree(m_bytes, item->node.span, treeLimits());
        item->node.id = id;
    }
    const QModelIndex index = indexOfItem(item);
    std::vector<container::Node> nodes = std::move(item->node.children);
    item->node.children.clear();
    item->opened = true;
    if (nodes.empty()) {
        return;
    }
    beginInsertRows(index, 0, static_cast<int>(nodes.size()) - 1);
    item->children.reserve(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        auto child = std::make_unique<Item>();
        child->path = lab::joinPath(item->path, nodes[i].id);
        child->parent = item;
        child->row = static_cast<int>(i);
        child->node = std::move(nodes[i]);
        item->children.push_back(std::move(child));
    }
    endInsertRows();
}

const lab::FieldEntry* LabTreeModel::entryOf(const Item& item) const
{
    if (m_schema == nullptr || item.path.empty()) {
        return nullptr;
    }
    // the class bytes of the records on the way down say which classes nested
    // in the one of the file name the rest of the path
    std::vector<lab::RecordOnPath> records;
    for (const Item* up = item.parent; up != nullptr && !up->path.empty(); up = up->parent) {
        if (up->node.record) {
            records.push_back({up->path, up->node.record->flag});
        }
    }
    return lab::nestedField(*m_schema, item.path, records).field;
}

const lab::FieldEntry* LabTreeModel::entryAt(const QModelIndex& index) const
{
    const Item* item = itemOf(index);
    return item != nullptr ? entryOf(*item) : nullptr;
}

Span LabTreeModel::spanOf(const QModelIndex& index) const
{
    const Item* item = itemOf(index);
    return item ? item->node.span : Span{};
}

QString LabTreeModel::unnamedWhy(const QModelIndex& index) const
{
    const Item* item = itemOf(index);
    if (item == nullptr || item->path.empty()) {
        return {};
    }
    if (item->node.record) {
        return QStringLiteral("A record in a list: it has no name to get; its class and its fields say what it is");
    }
    const lab::FieldEntry* parent = item->parent != nullptr ? entryOf(*item->parent) : nullptr;
    if (parent != nullptr && parent->type == lab::FieldType::Records) {
        return QStringLiteral("The list %1 keeps its records in: an entry of a list has no name to get")
            .arg(asQt(parent->name));
    }
    return {};
}

std::string LabTreeModel::pathOf(const QModelIndex& index) const
{
    const Item* item = itemOf(index);
    return item ? item->path : std::string();
}

QModelIndex LabTreeModel::indexAt(u64 offset)
{
    if (!m_root || !m_root->node.span.contains(offset)) {
        return {};
    }
    Item* item = m_root.get();
    while (true) {
        openItem(item);
        Item* next = nullptr;
        for (const std::unique_ptr<Item>& child : item->children) {
            if (child->node.span.contains(offset)) {
                next = child.get();
                break;
            }
        }
        if (next == nullptr) {
            break;
        }
        item = next;
    }
    return indexOfItem(item);
}

QModelIndex LabTreeModel::indexOfPath(std::string_view path)
{
    if (!m_root) {
        return {};
    }
    Item* item = m_root.get();
    for (const std::string& segment : str::split(path, '/')) {
        if (segment.empty()) {
            continue;
        }
        openItem(item);
        Item* next = nullptr;
        for (const std::unique_ptr<Item>& child : item->children) {
            if (std::to_string(child->node.id) == segment) {
                next = child.get();
                break;
            }
        }
        if (next == nullptr) {
            return {};
        }
        item = next;
    }
    return indexOfItem(item);
}

QModelIndex LabTreeModel::index(int row, int column, const QModelIndex& parent) const
{
    Item* item = itemOf(parent);
    if (item == nullptr || row < 0 || row >= static_cast<int>(item->children.size())) {
        return {};
    }
    return createIndex(row, column, item->children[static_cast<size_t>(row)].get());
}

QModelIndex LabTreeModel::parent(const QModelIndex& child) const
{
    Item* item = itemOf(child);
    return (item == nullptr || item == m_root.get()) ? QModelIndex() : indexOfItem(item->parent);
}

int LabTreeModel::rowCount(const QModelIndex& parent) const
{
    if (parent.column() > 0) {
        return 0;
    }
    const Item* item = itemOf(parent);
    return item ? static_cast<int>(item->children.size()) : 0;
}

int LabTreeModel::columnCount(const QModelIndex&) const
{
    return ColumnCount;
}

bool LabTreeModel::hasChildren(const QModelIndex& parent) const
{
    const Item* item = itemOf(parent);
    if (item == nullptr) {
        return false;
    }
    return item->opened ? !item->children.empty() : explorable(item->node);
}

bool LabTreeModel::canFetchMore(const QModelIndex& parent) const
{
    const Item* item = itemOf(parent);
    return item != nullptr && !item->opened && explorable(item->node);
}

void LabTreeModel::fetchMore(const QModelIndex& parent)
{
    openItem(itemOf(parent));
}

QVariant LabTreeModel::data(const QModelIndex& index, int role) const
{
    const Item* item = itemOf(index);
    if (item == nullptr) {
        return {};
    }
    const lab::FieldEntry* named = entryOf(*item);
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case FieldColumn:
            if (item == m_root.get()) {
                return asQt(container::nodeKindName(item->node.kind));
            }
            // the same mark the bench prints: a field with no entry in the
            // schema is a field nobody has explained yet
            return QStringLiteral("[%1] %2").arg(item->node.id).arg(named ? asQt(named->name) : QStringLiteral("?"));
        case TypeColumn:
            if (named == nullptr) {
                return asQt(container::nodeKindName(item->node.kind));
            }
            return QStringLiteral("%1 / %2").arg(QString::fromLatin1(lab::typeName(named->type)),
                                                 asQt(container::nodeKindName(item->node.kind)));
        case SizeColumn: return grouped(item->node.size());
        case PreviewColumn: return asQt(item->node.preview);
        default: break;
        }
        return {};
    }
    if (role == Qt::ToolTipRole && index.column() == FieldColumn) {
        if (named == nullptr) {
            return item->path.empty() ? QVariant()
                                      : QVariant(QStringLiteral("%1 - no name in the schema").arg(asQt(item->path)));
        }
        QString tip = QStringLiteral("%1  %2\n%3").arg(asQt(item->path), asQt(named->name), asQt(named->meaning));
        tip += QStringLiteral("\n(%1").arg(QString::fromLatin1(lab::typeName(named->type)));
        if (named->confidence == lab::Confidence::Hypothesis) {
            tip += QStringLiteral(", hypothesis");
        }
        tip += QLatin1Char(')');
        return tip;
    }
    if (role == Qt::ToolTipRole && index.column() == PreviewColumn) {
        return asQt(item->node.preview);
    }
    if (role == Qt::ForegroundRole && index.column() == FieldColumn && named != nullptr &&
        named->confidence == lab::Confidence::Hypothesis) {
        return QVariant(QColor(0x9a, 0x9e, 0xa5)); // a guess is written more quietly than a fact
    }
    if (role == Qt::TextAlignmentRole && index.column() == SizeColumn) {
        return QVariant(Qt::AlignRight | Qt::AlignVCenter);
    }
    return {};
}

QVariant LabTreeModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
    case FieldColumn: return QStringLiteral("Field");
    case TypeColumn: return QStringLiteral("Type");
    case SizeColumn: return QStringLiteral("Size");
    case PreviewColumn: return QStringLiteral("Preview");
    default: return {};
    }
}

// ----------------------------------------------------------------- LabDocument

LabDocument::LabDocument(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("Nothing open in the Format Lab"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);

    m_tabs = new QTabWidget;
    m_tabs->addTab(buildStructurePage(), QStringLiteral("Structure"));
    m_tabs->addTab(buildStatsPage(), QStringLiteral("Class statistics"));
    m_tabs->addTab(buildFindPage(), QStringLiteral("Find"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(m_placeholder);
    layout->addWidget(buildHead());
    layout->addWidget(m_tabs, 1);
    m_title->setVisible(false);
    m_tabs->setVisible(false);

    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int page) {
        // the survey is the point of its page, so it starts when the page is
        // brought up and not on a button nobody would find
        if (page == StatsPage && isOpen() && m_statsJob == 0 && m_record && m_statsFlag != m_record->flagText()) {
            startStats();
        }
    });
    connect(&m_context, &AppContext::jobFinished, this, [this](quint64 id) { onJobFinished(id); });
    connect(&m_context, &AppContext::catalogReady, this, [this]() {
        if (m_statsWanted) {
            startStats();
        }
    });
    connect(&m_context, &AppContext::projectClosed, this, &LabDocument::closeDocument);
}

LabDocument::~LabDocument() = default;

QWidget* LabDocument::buildHead()
{
    m_title = new QLabel;
    m_title->setObjectName(QStringLiteral("hint"));
    m_title->setWordWrap(true);
    // the data tables of the system pack have a document of their own, which
    // edits them through the session of the file
    m_tablesButton = new QPushButton(QStringLiteral("System tables"));
    m_tablesButton->setToolTip(QStringLiteral("The items 60 to 91 of System.psp as grids that edit through the "
                                              "session of the file"));
    m_tablesButton->setVisible(false);
    connect(m_tablesButton, &QPushButton::clicked, this, &LabDocument::tablesRequested);
    auto* head = new QWidget;
    auto* row = new QHBoxLayout(head);
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(m_title, 1);
    row->addWidget(m_tablesButton);
    return head;
}

QWidget* LabDocument::buildStructurePage()
{
    m_model = new LabTreeModel(this);
    m_tree = new QTreeView;
    m_tree->setModel(m_model);
    m_tree->setUniformRowHeights(true);
    m_tree->setAllColumnsShowFocus(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->header()->setStretchLastSection(true);
    setUpTreeColumns();
    m_tree->setToolTip(QStringLiteral("Fields of the record; the schema names the ones the research has settled"));

    m_hex = new HexView;

    auto* top = new QSplitter(Qt::Horizontal);
    top->addWidget(m_tree);
    top->addWidget(m_hex);
    // the hex side asks for the width of one whole line - the offset, sixteen
    // bytes and the ASCII column - and the tree takes whatever is left over,
    // down to a width where its own first column still reads
    m_tree->setMinimumWidth(220);
    top->setStretchFactor(0, 1);
    top->setStretchFactor(1, 0);

    m_values = new QTableWidget(0, 4);
    m_values->setHorizontalHeaderLabels(
        {QStringLiteral("Reading"), QStringLiteral("Value"), QStringLiteral("Bytes"), QStringLiteral("Looks like")});
    m_values->verticalHeader()->setVisible(false);
    m_values->setSelectionMode(QAbstractItemView::NoSelection);
    m_values->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_values->setShowGrid(false);
    m_values->horizontalHeader()->setStretchLastSection(true);
    m_values->setColumnWidth(0, 110);
    m_values->setColumnWidth(1, 240);
    m_values->setColumnWidth(2, 60);
    m_values->setToolTip(QStringLiteral("Every way the bytes under the cursor can be read"));

    m_card = new QLabel;
    m_card->setWordWrap(true);
    m_card->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_card->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* bottom = new QWidget;
    auto* bottomRow = new QHBoxLayout(bottom);
    bottomRow->setContentsMargins(0, 0, 0, 0);
    bottomRow->addWidget(m_values, 3);
    bottomRow->addWidget(m_card, 2);

    auto* page = new QSplitter(Qt::Vertical);
    page->addWidget(top);
    page->addWidget(bottom);
    page->setStretchFactor(0, 3);
    page->setStretchFactor(1, 1);
    page->setSizes({520, 260}); // room for every reading of a byte without scrolling

    connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& current, const QModelIndex&) { onTreeSelected(current); });
    connect(m_hex, &HexView::cursorMoved, this, [this](quint64 offset) { onCursorMoved(offset); });
    return page;
}

QWidget* LabDocument::buildStatsPage()
{
    m_statsHead = new QLabel;
    m_statsHead->setObjectName(QStringLiteral("hint"));
    m_statsHead->setWordWrap(true);

    m_unknownOnly = new QCheckBox(QStringLiteral("Unknown only"));
    m_unknownOnly->setToolTip(QStringLiteral("Leave only the fields the schema does not name"));

    m_statsRun = new QPushButton(QStringLiteral("Survey the class"));
    m_statsRun->setToolTip(QStringLiteral("Read every record of this class in the installation; runs as a job"));

    m_statsTable = new QTableWidget(0, 6);
    m_statsTable->setHorizontalHeaderLabels({QStringLiteral("Field"), QStringLiteral("Name"), QStringLiteral("Records"),
                                             QStringLiteral("Share"), QStringLiteral("Size"),
                                             QStringLiteral("Values")});
    m_statsTable->verticalHeader()->setVisible(false);
    m_statsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_statsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_statsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_statsTable->setShowGrid(false);
    m_statsTable->horizontalHeader()->setStretchLastSection(true);
    m_statsTable->setColumnWidth(0, 60);
    m_statsTable->setColumnWidth(1, 180);
    m_statsTable->setColumnWidth(2, 90);
    m_statsTable->setColumnWidth(3, 70);
    m_statsTable->setColumnWidth(4, 110);
    m_statsTable->setToolTip(QStringLiteral("One row per field id of the class; a row selects that field in the tree"));

    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(m_statsHead, 1);
    row->addWidget(m_unknownOnly);
    row->addWidget(m_statsRun);

    auto* page = new QWidget;
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);
    column->addLayout(row);
    column->addWidget(m_statsTable, 1);

    connect(m_statsRun, &QPushButton::clicked, this, &LabDocument::startStats);
    connect(m_unknownOnly, &QCheckBox::toggled, this, [this](bool) { showStats(); });
    connect(m_statsTable, &QTableWidget::itemSelectionChanged, this, [this]() {
        const QList<QTableWidgetItem*> picked = m_statsTable->selectedItems();
        if (picked.isEmpty()) {
            return;
        }
        selectPath(m_statsTable->item(picked.front()->row(), 0)->text().toStdString());
    });
    return page;
}

QWidget* LabDocument::buildFindPage()
{
    m_findMode = new QComboBox;
    m_findMode->addItem(QStringLiteral("float"), static_cast<int>(lab::FindQuery::Mode::F32Range));
    m_findMode->addItem(QStringLiteral("int32"), static_cast<int>(lab::FindQuery::Mode::I32Equal));
    m_findMode->addItem(QStringLiteral("bytes"), static_cast<int>(lab::FindQuery::Mode::ByteString));
    m_findMode->addItem(QStringLiteral("text"), static_cast<int>(lab::FindQuery::Mode::Text));
    m_findMode->setToolTip(QStringLiteral("What the value spelled beside it is: a float or a range lo:hi,"
                                          " a signed int32, hex digits, or an ASCII string"));

    m_findValue = new QLineEdit;
    m_findValue->setPlaceholderText(QStringLiteral("16, 0.0001:1000, -1, 4f4e, OUTDOORSET..."));
    m_findValue->setClearButtonEnabled(true);
    m_findValue->setToolTip(QStringLiteral("Value to look for, in the spelling the mode on the left expects"));

    m_findScope = new QComboBox;
    m_findScope->addItem(QStringLiteral("This record"));
    m_findScope->addItem(QStringLiteral("Whole file"));
    m_findScope->setToolTip(QStringLiteral("Search the open record only, or every byte of the file it lives in"));

    m_findRun = new QPushButton(QStringLiteral("Find"));
    m_findRun->setToolTip(QStringLiteral("Run the search and list what it hits"));

    m_findStatus = new QLabel;
    m_findStatus->setObjectName(QStringLiteral("hint"));
    m_findStatus->setWordWrap(true);

    m_hits = new QTableWidget(0, 4);
    m_hits->setHorizontalHeaderLabels(
        {QStringLiteral("Offset"), QStringLiteral("Field path"), QStringLiteral("Value"), QStringLiteral("Context")});
    m_hits->verticalHeader()->setVisible(false);
    m_hits->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_hits->setSelectionMode(QAbstractItemView::SingleSelection);
    m_hits->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_hits->setShowGrid(false);
    m_hits->horizontalHeader()->setStretchLastSection(true);
    m_hits->setColumnWidth(0, 110);
    m_hits->setColumnWidth(1, 180);
    m_hits->setColumnWidth(2, 160);
    m_hits->setToolTip(QStringLiteral("Where the value sits; a row jumps the hex view and the tree to it"));

    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(m_findMode);
    row->addWidget(m_findValue, 1);
    row->addWidget(m_findScope);
    row->addWidget(m_findRun);

    auto* page = new QWidget;
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);
    column->addLayout(row);
    column->addWidget(m_hits, 1);
    column->addWidget(m_findStatus);

    connect(m_findRun, &QPushButton::clicked, this, &LabDocument::runFind);
    connect(m_findValue, &QLineEdit::returnPressed, this, &LabDocument::runFind);
    connect(m_hits, &QTableWidget::itemSelectionChanged, this, [this]() {
        const QList<QTableWidgetItem*> picked = m_hits->selectedItems();
        if (!picked.isEmpty()) {
            jumpToHit(picked.front()->row());
        }
    });
    return page;
}

ByteSpan LabDocument::bytes() const
{
    if (m_pack) {
        return m_pack->bytes();
    }
    return ByteSpan(m_loose);
}

void LabDocument::closeDocument()
{
    m_pack.reset();
    m_loose.clear();
    m_loose.shrink_to_fit();
    m_ref = AssetRef{};
    m_file.clear();
    m_span = Span{};
    m_record.reset();
    m_schema = nullptr;
    // a survey still running belongs to the record that is going away, so its
    // answer must not land on the next one
    m_context.cancelJob(m_statsJob);
    m_statsJob = 0;
    m_stats.reset();
    m_statsSlot.reset();
    m_statsFlag.clear();
    m_statsWanted = false;
    m_model->clear();
    m_hex->clear();
    m_values->setRowCount(0);
    m_statsTable->setRowCount(0);
    m_hits->setRowCount(0);
    m_hitOffsets.clear();
    m_hitPaths.clear();
    m_card->clear();
    m_title->clear();
    m_title->setVisible(false);
    m_tabs->setVisible(false);
    m_placeholder->setVisible(true);
}

void LabDocument::open(const AssetRef& ref)
{
    closeDocument();
    if (!m_context.project()) {
        emit failed(QStringLiteral("no project is open"));
        return;
    }
    const std::filesystem::path root = m_context.project()->gameRoot;
    const std::filesystem::path path = ref.file.is_absolute() ? ref.file : root / ref.file;

    const Result<Bytes> head = file::readHead(path, 512);
    if (!head) {
        m_placeholder->setText(asQt(head.error().message));
        emit failed(asQt(head.error().message));
        return;
    }
    std::error_code failure;
    const auto size = static_cast<u64>(std::filesystem::file_size(path, failure));
    container::FileKind kind = container::detectFileKind(*head, failure ? 0 : size);
    // a pack through the console compressor opens as the pack inside it
    if (kind == container::FileKind::PackedPack) {
        kind = container::FileKind::ResourcePack;
    }

    if (kind == container::FileKind::ResourcePack) {
        Result<std::shared_ptr<const container::Pack>> pack = m_context.packs().open(path);
        if (!pack) {
            m_placeholder->setText(asQt(pack.error().message));
            emit failed(asQt(pack.error().message));
            return;
        }
        m_pack = *pack;
    } else {
        Result<Bytes> whole = file::readAll(path);
        if (!whole) {
            m_placeholder->setText(asQt(whole.error().message));
            emit failed(asQt(whole.error().message));
            return;
        }
        m_loose = std::move(*whole);
    }

    m_ref = ref;
    m_file = path;
    m_scope = kind == container::FileKind::MapFile ? lab::Scope::Map : lab::Scope::Pack;
    const ByteSpan all = bytes();
    Span span{0, all.size()};
    if (!ref.chunk.empty()) {
        // the records the catalog indexes, the namespaces and the script keys
        // among them, found the way the command line finds them, catalog or not
        const std::optional<container::AssetRecord> record =
            m_pack ? lab::recordOfKey(*m_pack, ref.chunk) : std::nullopt;
        if (!record) {
            const QString message = QStringLiteral("no record %1 in %2")
                                        .arg(asQt(ref.chunk), QString::fromStdWString(path.filename().wstring()));
            m_placeholder->setText(message);
            emit failed(message);
            return;
        }
        span = record->span;
    } else {
        span.offset = structureStart(all, kind);
    }
    span.end = std::min<u64>(span.end, all.size());
    m_span = span;

    m_record = container::parseRecord(all, m_span);
    if (m_record && m_record->list.empty()) {
        m_record.reset();
    }
    if (m_record) {
        m_schema = lab::classSchema(m_record->flag, m_scope);
    } else {
        // the main list of a map, the top list of a pack and the bare field
        // list of a .env preset are lists of their own with no class bytes in
        // front, so the schema names them by what the file is. Every other
        // file - a loose picture, a video - carries no named fields at all
        m_schema = lab::fileSchema(kind, file::extension(path));
    }
    showTarget();
}

QString LabDocument::title() const
{
    QString text = QString::fromStdWString(m_file.filename().wstring());
    if (!m_ref.chunk.empty()) {
        text += QLatin1Char('|') + asQt(m_ref.chunk);
    }
    if (m_record) {
        text += QStringLiteral(" - %1").arg(asQt(m_record->flagText()));
    }
    if (m_schema != nullptr) {
        text += QStringLiteral(" %1 (%2)").arg(asQt(m_schema->name), QString::fromLatin1(lab::scopeName(m_scope)));
    }
    text += QStringLiteral(" - %1 bytes at offset %2").arg(grouped(m_span.size()), grouped(m_span.offset));
    return text;
}

void LabDocument::showTarget()
{
    m_placeholder->setVisible(false);
    m_title->setVisible(true);
    m_tabs->setVisible(true);
    m_title->setText(title());
    m_tablesButton->setVisible(m_ref.chunk.empty() && str::iequals(file::toUtf8(m_file.filename()), "System.psp"));

    m_model->setRoot(bytes(), m_span, m_schema);
    m_hex->setData(bytes(), m_span);
    if (m_model->rowCount() > 0) {
        m_tree->setCurrentIndex(m_model->index(0, 0));
    }

    if (m_record) {
        m_statsHead->setText(QStringLiteral("Class %1%2; the survey reads every record of it in the installation")
                                 .arg(asQt(m_record->flagText()),
                                      m_schema ? QStringLiteral(" - %1").arg(asQt(m_schema->name)) : QString()));
        m_statsRun->setEnabled(true);
    } else {
        m_statsHead->setText(QStringLiteral("The open bytes carry no class flag, so there is no class to survey"));
        m_statsRun->setEnabled(false);
    }
    m_findScope->setCurrentIndex(m_ref.chunk.empty() ? 1 : 0);
    m_findStatus->clear();
    emit statusChanged(title());
}

void LabDocument::onTreeSelected(const QModelIndex& index)
{
    if (!index.isValid() || m_syncing) {
        return;
    }
    const Span span = m_model->spanOf(index);
    m_syncing = true;
    m_hex->highlight(span);
    m_hex->moveCursor(span.offset);
    m_syncing = false;
    showValues(span.offset, index);
}

void LabDocument::onCursorMoved(u64 offset)
{
    if (m_syncing) {
        return;
    }
    const QModelIndex index = m_model->indexAt(offset);
    m_syncing = true;
    if (index.isValid()) {
        m_tree->setCurrentIndex(index);
        m_tree->scrollTo(index);
        m_hex->highlight(m_model->spanOf(index));
    }
    m_syncing = false;
    showValues(offset, index);
}

void LabDocument::showValues(u64 offset, const QModelIndex& node)
{
    // the readings stop at the end of the open range: a string counted past a
    // record would report characters that belong to the next one
    const ByteSpan all = bytes();
    const ByteSpan limited(all.data(), static_cast<size_t>(std::min<u64>(m_span.end, all.size())));
    const lab::CursorValues values = lab::interpretAt(limited, offset);

    m_values->setRowCount(static_cast<int>(values.readings.size()));
    for (int row = 0; row < static_cast<int>(values.readings.size()); ++row) {
        const lab::Reading& reading = values.readings[static_cast<size_t>(row)];
        m_values->setItem(row, 0, new QTableWidgetItem(QString::fromLatin1(lab::valueKindName(reading.kind))));
        m_values->setItem(row, 1, new QTableWidgetItem(asQt(reading.text)));
        m_values->setItem(row, 2, new QTableWidgetItem(QString::number(reading.size)));
        m_values->setItem(
            row, 3, new QTableWidgetItem(reading.plausible ? QStringLiteral("plausible") : QStringLiteral("unlikely")));
        if (!reading.plausible) {
            m_values->item(row, 3)->setForeground(QColor(0x9a, 0x9e, 0xa5));
        }
    }

    QString card = QStringLiteral("Offset %1").arg(grouped(offset));
    if (node.isValid()) {
        const std::string path = m_model->pathOf(node);
        const Span span = m_model->spanOf(node);
        card += QStringLiteral("\nField %1 - %2 bytes at %3")
                    .arg(path.empty() ? QStringLiteral("(the record itself)") : asQt(path))
                    .arg(grouped(span.size()), grouped(span.offset));
        const lab::FieldEntry* named = m_model->entryAt(node);
        if (named != nullptr) {
            card += QStringLiteral("\n%1 - %2, %3\n%4")
                        .arg(asQt(named->name), QString::fromLatin1(lab::typeName(named->type)),
                             QString::fromLatin1(lab::confidenceName(named->confidence)), asQt(named->meaning));
        } else if (const QString unnamed = m_model->unnamedWhy(node); !unnamed.isEmpty()) {
            card += QStringLiteral("\n") + unnamed;
        } else if (!path.empty()) {
            card += QStringLiteral("\nNo name in the schema: nobody has explained this field yet");
        }
        card += floatsOf(all, span);
    }
    m_card->setText(card);
}

void LabDocument::selectPath(const std::string& path)
{
    const QModelIndex index = m_model->indexOfPath(path);
    if (!index.isValid()) {
        return;
    }
    m_tree->setCurrentIndex(index);
    m_tree->scrollTo(index);
    widenFieldColumn();
    onTreeSelected(index);
}

void LabDocument::setUpTreeColumns()
{
    m_tree->setColumnWidth(LabTreeModel::FieldColumn, kFieldColumnWidth);
    m_tree->setColumnWidth(LabTreeModel::TypeColumn, 95);
    m_tree->setColumnWidth(LabTreeModel::SizeColumn, 55);
    // each level indents the names; a row opened deeper widens the column to
    // its names, so they read at once (the tree scrolls across instead)
    connect(m_tree, &QTreeView::expanded, this, &LabDocument::widenFieldColumn);
}

void LabDocument::widenFieldColumn()
{
    // the rows laid out after the expansion count; the column never narrows
    QTimer::singleShot(0, this, [this]() {
        const int was = m_tree->columnWidth(LabTreeModel::FieldColumn);
        m_tree->resizeColumnToContents(LabTreeModel::FieldColumn);
        if (m_tree->columnWidth(LabTreeModel::FieldColumn) < was) {
            m_tree->setColumnWidth(LabTreeModel::FieldColumn, was);
        }
        if (const QModelIndex current = m_tree->currentIndex(); current.isValid()) {
            m_tree->scrollTo(current);
            showRowText(current);
        }
    });
}

void LabDocument::showRowText(const QModelIndex& index)
{
    // the cell of the Field column starts past the indent of its level; a
    // deep row in a narrow panel has it beyond the right edge or behind the
    // left one, so the tree scrolls across to it, a step of indent before it
    const QRect cell = m_tree->visualRect(index.siblingAtColumn(LabTreeModel::FieldColumn));
    const int room = m_tree->viewport()->width();
    if (cell.left() < 0 || cell.left() > room / 2) {
        QScrollBar* across = m_tree->horizontalScrollBar();
        across->setValue(across->value() + cell.left() - m_tree->indentation());
    }
}

void LabDocument::startStats()
{
    if (!m_record || m_statsJob != 0) {
        return;
    }
    std::shared_ptr<const project::Catalog> catalog = m_context.sharedCatalog();
    if (!catalog) {
        m_statsWanted = true;
        m_statsHead->setText(
            QStringLiteral("The installation is still being indexed; the survey starts when the catalog is ready"));
        return;
    }
    m_statsWanted = false;
    auto slot = std::make_shared<StatsSlot>();
    m_statsSlot = slot;
    lab::StatsRequest request;
    request.flag = m_record->flag;
    m_statsFlag = m_record->flagText();
    m_statsTable->setRowCount(0);
    m_statsHead->setText(QStringLiteral("Surveying %1...").arg(asQt(m_statsFlag)));
    m_statsJob = m_context.runTracked(
        QStringLiteral("Surveying %1").arg(asQt(m_statsFlag)),
        [catalog, request, slot](const AppContext::JobProgress& progress, const CancelToken& cancel) {
            const lab::Progress report = [&progress](size_t done, size_t total, const std::string& current) {
                progress(total != 0 ? static_cast<float>(done) / static_cast<float>(total) : 1.0f, current);
            };
            Result<lab::ClassStats> stats = lab::fieldStats(*catalog, request, report, &cancel);
            if (!stats) {
                return Status(stats.error());
            }
            slot->stats = std::move(*stats);
            return Status::success();
        });
}

void LabDocument::onJobFinished(u64 id)
{
    if (id != m_statsJob) {
        return;
    }
    m_statsJob = 0;
    const std::shared_ptr<StatsSlot> slot = std::move(m_statsSlot);
    const std::optional<JobInfo> info = m_context.jobRegistry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        m_statsFlag.clear();
        m_statsHead->setText(QStringLiteral("The survey was stopped"));
        return;
    }
    if (info->state == JobState::Failed || !slot) {
        m_statsFlag.clear();
        m_statsHead->setText(info->message.empty() ? QStringLiteral("The survey produced nothing")
                                                   : asQt(info->message));
        return;
    }
    m_stats = std::make_shared<lab::ClassStats>(std::move(slot->stats));
    showStats();
}

void LabDocument::showStats()
{
    if (!m_stats) {
        return;
    }
    const bool unknownOnly = m_unknownOnly->isChecked();
    m_statsTable->setRowCount(0);
    int row = 0;
    for (const lab::FieldStats& field : m_stats->fields) {
        const std::string path = std::to_string(field.id);
        const lab::FieldEntry* named = m_schema ? lab::fieldEntry(*m_schema, path) : nullptr;
        if (unknownOnly && named != nullptr) {
            continue;
        }
        m_statsTable->insertRow(row);
        m_statsTable->setItem(row, 0, new QTableWidgetItem(QString::number(field.id)));
        m_statsTable->setItem(row, 1, new QTableWidgetItem(named ? asQt(named->name) : QStringLiteral("?")));
        m_statsTable->setItem(row, 2, new QTableWidgetItem(grouped(field.present)));
        m_statsTable->setItem(row, 3, new QTableWidgetItem(QStringLiteral("%1%").arg(field.share * 100.0, 0, 'f', 1)));
        m_statsTable->setItem(row, 4,
                              field.minSize == field.maxSize ? new QTableWidgetItem(grouped(field.minSize))
                                                             : new QTableWidgetItem(QStringLiteral("%1 - %2").arg(
                                                                   grouped(field.minSize), grouped(field.maxSize))));

        QString values;
        if (field.bytes != 0) {
            for (const auto& [value, count] : field.byteValues) {
                values += (values.isEmpty() ? QString() : QStringLiteral(", ")) +
                          QStringLiteral("0x%1 x%2").arg(value, 2, 16, QLatin1Char('0')).arg(count);
            }
        } else if (!field.topStrings.empty()) {
            for (const auto& [text, count] : field.topStrings) {
                values += (values.isEmpty() ? QString() : QStringLiteral(", ")) +
                          QStringLiteral("\"%1\" x%2").arg(asQt(text)).arg(count);
            }
        } else if (field.words != 0) {
            values = QStringLiteral("i32 %1 .. %2").arg(field.minI32).arg(field.maxI32);
            if (field.plausibleF32 != 0) {
                values += QStringLiteral("; f32 %1 .. %2 on %3")
                              .arg(field.minF32, 0, 'g', 6)
                              .arg(field.maxF32, 0, 'g', 6)
                              .arg(grouped(field.plausibleF32));
            }
        } else if (field.lists != 0) {
            values = QStringLiteral("%1 lists, %2 .. %3 entries")
                         .arg(grouped(field.lists), grouped(field.minElements), grouped(field.maxElements));
        }
        m_statsTable->setItem(row, 5, new QTableWidgetItem(values));
        for (int column = 0; column < m_statsTable->columnCount(); ++column) {
            m_statsTable->item(row, column)->setToolTip(values.isEmpty() ? QString() : values);
        }
        ++row;
    }
    m_statsHead->setText(QStringLiteral("%1: %2 records in %3 files, %4 field ids%5")
                             .arg(asQt(m_stats->flagText), grouped(m_stats->records), grouped(m_stats->files))
                             .arg(m_stats->fields.size())
                             .arg(unknownOnly ? QStringLiteral(", unnamed ones only") : QString()));
}

void LabDocument::runFind()
{
    if (!isOpen()) {
        return;
    }
    m_hits->setRowCount(0);
    m_hitOffsets.clear();
    m_hitPaths.clear();

    lab::FindQuery query;
    query.mode = static_cast<lab::FindQuery::Mode>(m_findMode->currentData().toInt());
    const std::string value = m_findValue->text().toStdString();
    switch (query.mode) {
    case lab::FindQuery::Mode::F32Range:
        if (!lab::parseFloatRange(value, query.low, query.high)) {
            m_findStatus->setText(
                QStringLiteral("A float or a range lo:hi is expected, for instance 16 or 0.0001:1000"));
            return;
        }
        break;
    case lab::FindQuery::Mode::I32Equal: {
        bool numeric = false;
        query.value = m_findValue->text().trimmed().toInt(&numeric);
        if (!numeric) {
            m_findStatus->setText(QStringLiteral("A signed whole number is expected, for instance -1"));
            return;
        }
        break;
    }
    case lab::FindQuery::Mode::ByteString:
        if (!lab::parseHexBytes(value, query.pattern) || query.pattern.empty()) {
            m_findStatus->setText(QStringLiteral("An even number of hex digits is expected, for instance 4f4e"));
            return;
        }
        break;
    case lab::FindQuery::Mode::Text:
        query.text = value;
        if (query.text.empty()) {
            m_findStatus->setText(QStringLiteral("A string to look for is expected"));
            return;
        }
        break;
    }
    query.maxHits = 2000;

    const ByteSpan all = bytes();
    Span range = m_span;
    if (m_findScope->currentIndex() == 1) {
        range = Span{structureStart(all, container::detectFileKind(all, all.size())), all.size()};
    }
    // the field walk is what turns an offset into the path of the field it
    // sits in; a range that is no list at all is scanned byte by byte instead
    query.fieldsOnly = true;
    Result<lab::FindResult> found = lab::findValues(all, range, query);
    if (!found) {
        query.fieldsOnly = false;
        found = lab::findValues(all, range, query);
    }
    if (!found) {
        m_findStatus->setText(asQt(found.error().message));
        return;
    }
    for (const lab::FindHit& hit : found->hits) {
        m_hitOffsets.push_back(hit.offset);
        m_hitPaths.push_back(hit.fieldPath);
    }
    showHits();
    m_findStatus->setText(QStringLiteral("%1 hit%2%3%4")
                              .arg(grouped(found->total), found->total == 1 ? QString() : QStringLiteral("s"),
                                   found->truncated ? QStringLiteral(", the list below is cut short") : QString(),
                                   query.fieldsOnly ? QString() : QStringLiteral(", scanned byte by byte")));
    if (!m_hitOffsets.empty()) {
        m_hits->selectRow(0);
    }
}

void LabDocument::showHits()
{
    const ByteSpan all = bytes();
    m_hits->setRowCount(static_cast<int>(m_hitOffsets.size()));
    for (int row = 0; row < static_cast<int>(m_hitOffsets.size()); ++row) {
        const u64 offset = m_hitOffsets[static_cast<size_t>(row)];
        m_hits->setItem(row, 0, new QTableWidgetItem(grouped(offset)));
        m_hits->setItem(row, 1, new QTableWidgetItem(asQt(m_hitPaths[static_cast<size_t>(row)])));
        const lab::CursorValues values = lab::interpretAt(all, offset);
        const lab::Reading* asFloat = values.of(lab::ValueKind::F32);
        const lab::Reading* asInt = values.of(lab::ValueKind::I32);
        QString text;
        if (asFloat != nullptr && asInt != nullptr) {
            text = QStringLiteral("f32 %1, i32 %2").arg(asQt(asFloat->text), asQt(asInt->text));
        }
        m_hits->setItem(row, 2, new QTableWidgetItem(text));
        const size_t from = static_cast<size_t>(offset);
        const size_t to = std::min<size_t>(from + 16, all.size());
        m_hits->setItem(row, 3, new QTableWidgetItem(asQt(str::printable(all.subspan(from, to - from), 16))));
    }
}

void LabDocument::jumpToHit(int row)
{
    if (row < 0 || row >= static_cast<int>(m_hitOffsets.size())) {
        return;
    }
    m_hex->moveCursor(m_hitOffsets[static_cast<size_t>(row)]); // the move syncs the tree
}

void LabDocument::applyRequest(const lab::LabRequest& request)
{
    if (!isOpen()) {
        return;
    }
    if (request.find) {
        const lab::FindQuery& query = *request.find;
        m_findMode->setCurrentIndex(m_findMode->findData(static_cast<int>(query.mode)));
        switch (query.mode) {
        case lab::FindQuery::Mode::F32Range:
            m_findValue->setText(
                query.low == query.high
                    ? QString::number(static_cast<double>(query.low))
                    : QStringLiteral("%1:%2").arg(static_cast<double>(query.low)).arg(static_cast<double>(query.high)));
            break;
        case lab::FindQuery::Mode::I32Equal: m_findValue->setText(QString::number(query.value)); break;
        case lab::FindQuery::Mode::ByteString: m_findValue->setText(asQt(str::hex(query.pattern, 64))); break;
        case lab::FindQuery::Mode::Text: m_findValue->setText(asQt(query.text)); break;
        }
        runFind();
    }
    if (!request.select.empty()) {
        selectPath(request.select);
    }
    if (request.offset) {
        m_hex->moveCursor(*request.offset);
    }
    switch (request.view) {
    case lab::LabView::Tree:
        m_tabs->setCurrentIndex(StructurePage);
        m_tree->setFocus();
        break;
    case lab::LabView::Hex:
        m_tabs->setCurrentIndex(StructurePage);
        m_hex->setFocus();
        break;
    case lab::LabView::Stats: m_tabs->setCurrentIndex(StatsPage); break;
    case lab::LabView::Find: m_tabs->setCurrentIndex(FindPage); break;
    }
}

} // namespace th::app
