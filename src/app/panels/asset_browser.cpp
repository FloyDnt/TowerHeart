#include "asset_browser.hpp"

#include "src/app_context.hpp"
#include "src/export_action.hpp"
#include "src/icons.hpp"
#include "src/template_drag.hpp"
#include "src/thumbnail_provider.hpp"

#include <th/core/strings.hpp>

#include <QAction>
#include <QComboBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QSize>
#include <QTableView>
#include <QVBoxLayout>

namespace th::app {

// ---------------------------------------------------------------- AssetModel

AssetModel::AssetModel(AppContext& context, QObject* parent)
    : QAbstractTableModel(parent), m_context(context),
      m_blank(ThumbnailProvider::kIconSize, ThumbnailProvider::kIconSize)
{
    m_blank.fill(Qt::transparent);
    connect(&m_context.thumbnails(), &ThumbnailProvider::thumbnailReady, this, &AssetModel::onThumbnailReady);
}

void AssetModel::setEntries(std::vector<const project::AssetEntry*> entries)
{
    beginResetModel();
    m_entries = std::move(entries);
    m_pending.clear();
    // whatever is queued was asked for by rows that no longer exist
    m_context.thumbnails().dropPending();
    endResetModel();
}

void AssetModel::onThumbnailReady(const QString& key)
{
    const auto row = m_pending.find(key.toStdString());
    if (row == m_pending.end()) {
        return;
    }
    const int index = row->second;
    m_pending.erase(row);
    if (index >= 0 && index < static_cast<int>(m_entries.size())) {
        const QModelIndex cell = createIndex(index, 0);
        emit dataChanged(cell, cell, {Qt::DecorationRole});
    }
}

const project::AssetEntry* AssetModel::at(int row) const
{
    return row >= 0 && row < static_cast<int>(m_entries.size()) ? m_entries[static_cast<size_t>(row)] : nullptr;
}

int AssetModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

Qt::ItemFlags AssetModel::flags(const QModelIndex& index) const
{
    Qt::ItemFlags flags = QAbstractTableModel::flags(index);
    const project::AssetEntry* e = at(index.row());
    if (e != nullptr && (e->kind == AssetKind::Template || (e->kind == AssetKind::Texture && !e->chunk.empty()))) {
        flags |= Qt::ItemIsDragEnabled;
    }
    return flags;
}

QStringList AssetModel::mimeTypes() const
{
    return {QString::fromLatin1(kTemplateMimeType), QString::fromLatin1(kTextureMimeType)};
}

QMimeData* AssetModel::mimeData(const QModelIndexList& indexes) const
{
    // the first template among the rows: its global id as the data, its name
    // as the text; else the first texture of a pack, by its key
    const project::Catalog* catalog = m_context.catalog();
    for (const QModelIndex& index : indexes) {
        const project::AssetEntry* e = at(index.row());
        if (e == nullptr || e->kind != AssetKind::Template || e->globalId == 0) {
            continue;
        }
        auto* mime = new QMimeData;
        mime->setData(QString::fromLatin1(kTemplateMimeType), QByteArray::number(e->globalId));
        mime->setText(QString::fromStdString(e->name));
        return mime;
    }
    for (const QModelIndex& index : indexes) {
        const project::AssetEntry* e = at(index.row());
        if (e == nullptr || e->kind != AssetKind::Texture || e->chunk.empty() || catalog == nullptr) {
            continue;
        }
        auto* mime = new QMimeData;
        mime->setData(QString::fromLatin1(kTextureMimeType), QByteArray::fromStdString(catalog->refOf(*e).toString()));
        mime->setText(QString::fromStdString(e->name));
        return mime;
    }
    return nullptr;
}

Qt::DropActions AssetModel::supportedDragActions() const
{
    return Qt::CopyAction;
}

int AssetModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : 4;
}

QVariant AssetModel::data(const QModelIndex& index, int role) const
{
    const project::AssetEntry* e = at(index.row());
    if (!e) {
        return {};
    }
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case 0: return QString::fromStdString(e->name);
        case 1: return QString::fromLatin1(assetKindName(e->kind));
        case 2: return QString::fromStdString(e->chunk);
        case 3: return QString::fromStdWString(e->file.filename().wstring());
        default: break;
        }
    }
    if (role == Qt::DecorationRole && index.column() == 0) {
        const project::Catalog* catalog = m_context.catalog();
        if (e->kind != AssetKind::Model || catalog == nullptr) {
            return m_blank;
        }
        const AssetRef ref = catalog->refOf(*e);
        const QPixmap icon = m_context.thumbnails().icon(ref);
        if (!icon.isNull()) {
            return icon;
        }
        // not rendered yet (or not renderable): the row waits for the answer
        m_pending[ref.toString()] = index.row();
        return m_context.thumbnails().placeholder();
    }
    if (role == Qt::DecorationRole && index.column() == 1) {
        return iconForKind(e->kind);
    }
    if (role == Qt::ToolTipRole) {
        return QStringLiteral("%1\n%2 bytes at offset %3")
            .arg(QString::fromStdWString(e->file.wstring()))
            .arg(QString::fromStdString(str::groupDigits(e->size)))
            .arg(e->offset);
    }
    return {};
}

QVariant AssetModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
    case 0: return QStringLiteral("Name");
    case 1: return QStringLiteral("Kind");
    case 2: return QStringLiteral("Chunk");
    case 3: return QStringLiteral("File");
    default: return {};
    }
}

// -------------------------------------------------------------- AssetBrowser

AssetBrowser::AssetBrowser(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_model = new AssetModel(context, this);
    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search assets (name or chunk)..."));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Filter the rows below by name or chunk"));

    m_expansionFilter = new QComboBox;
    m_expansionFilter->addItem(QStringLiteral("All"), static_cast<int>(ExpansionFilter::Any));
    m_expansionFilter->addItem(QStringLiteral("Base game"), static_cast<int>(ExpansionFilter::BaseGame));
    m_expansionFilter->addItem(QStringLiteral("Expansion"), static_cast<int>(ExpansionFilter::Expansion));
    m_expansionFilter->setToolTip(QStringLiteral("Narrow the rows to the base game, the expansion, or both"));

    m_view = new QTableView;
    m_view->setModel(m_model);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    // several rows at once, so a batch export takes a selection
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setAlternatingRowColors(true);
    m_view->verticalHeader()->setVisible(false);
    // room for a thumbnail: models show one, the other kinds keep the width
    m_view->setIconSize(QSize(ThumbnailProvider::kIconSize, ThumbnailProvider::kIconSize));
    m_view->verticalHeader()->setDefaultSectionSize(ThumbnailProvider::kIconSize + 4);
    m_view->horizontalHeader()->setStretchLastSection(true);
    m_view->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_view->setColumnWidth(0, 260);
    m_view->setColumnWidth(1, 90);
    m_view->setColumnWidth(2, 260);
    m_view->setShowGrid(false);
    // a template row is dragged onto the viewport of the open map
    m_view->setDragEnabled(true);
    m_view->setDragDropMode(QAbstractItemView::DragOnly);

    m_count = new QLabel;
    m_count->setObjectName(QStringLiteral("hint"));

    auto* searchRow = new QHBoxLayout;
    searchRow->addWidget(m_search, 1);
    searchRow->addWidget(m_expansionFilter);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(searchRow);
    layout->addWidget(m_view, 1);
    layout->addWidget(m_count);

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) { refresh(); });
    connect(m_expansionFilter, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_expansion = static_cast<ExpansionFilter>(m_expansionFilter->itemData(index).toInt());
        refresh();
    });
    connect(m_view->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& current, const QModelIndex&) { m_context.select(m_model->at(current.row())); });
    connect(m_view, &QAbstractItemView::doubleClicked, this, &AssetBrowser::openRow);
    connect(m_view, &QWidget::customContextMenuRequested, this, &AssetBrowser::showContextMenu);
    connect(&m_context, &AppContext::catalogReady, this, &AssetBrowser::refresh);
    connect(&m_context, &AppContext::projectClosed, this, &AssetBrowser::forgetProject);
}

void AssetBrowser::openRow(const QModelIndex& index)
{
    const project::AssetEntry* entry = m_model->at(index.row());
    const project::Catalog* catalog = m_context.catalog();
    if (entry != nullptr && catalog != nullptr) {
        // the context picks the document that fits the kind; a sound plays;
        // browsing takes the preview tab, Ctrl a tab of its own
        const bool own = QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
        m_context.openAssetToPlay(catalog->refOf(*entry), own ? TabUse::Kept : TabUse::Preview);
    }
}

void AssetBrowser::setFilter(const std::filesystem::path& file, project::AssetKind kind, bool anyKind,
                             ExpansionFilter expansion)
{
    m_fileFilter = file;
    m_kind = kind;
    m_anyKind = anyKind;
    m_expansion = expansion;
    const QSignalBlocker blocker(m_expansionFilter);
    m_expansionFilter->setCurrentIndex(m_expansionFilter->findData(static_cast<int>(expansion)));
    refresh();
}

void AssetBrowser::forgetProject()
{
    m_search->clear(); // the table refreshes with no catalog: empty, no count
    m_model->setEntries({});
    m_count->clear();
}

void AssetBrowser::refresh()
{
    const project::Catalog* catalog = m_context.catalog();
    if (!catalog) {
        m_model->setEntries({});
        m_count->clear();
        return;
    }
    const std::string needle = str::toLower(m_search->text().toStdString());
    std::vector<const project::AssetEntry*> entries;
    for (const project::AssetEntry& a : catalog->assets()) {
        if (!m_anyKind && a.kind != m_kind) {
            continue;
        }
        if (!m_fileFilter.empty() && a.file != m_fileFilter) {
            continue;
        }
        if (m_expansion == ExpansionFilter::BaseGame && a.expansion) {
            continue;
        }
        if (m_expansion == ExpansionFilter::Expansion && !a.expansion) {
            continue;
        }
        if (!needle.empty() && str::toLower(a.name).find(needle) == std::string::npos &&
            str::toLower(a.chunk).find(needle) == std::string::npos) {
            continue;
        }
        entries.push_back(&a);
    }
    m_count->setText(QStringLiteral("%1 assets").arg(entries.size()));
    m_model->setEntries(std::move(entries));
}

void AssetBrowser::showContextMenu(const QPoint& where)
{
    const std::vector<AssetRef> assets = selectedAssets();
    if (assets.empty()) {
        return;
    }
    QMenu menu(this);
    // the row the menu was asked on opens, in a tab of its own
    const AssetRef first = assets.front();
    QAction* open = menu.addAction(QStringLiteral("Open in new tab"));
    open->setToolTip(QStringLiteral("Open the asset in a tab of its own, which the next browse leaves alone"));
    connect(open, &QAction::triggered, this, [this, first]() { m_context.openAssetAs(first, TabUse::Kept); });
    menu.addSeparator();
    QAction* action = menu.addAction(assets.size() == 1 ? QStringLiteral("Export selected...")
                                                        : QStringLiteral("Export %1 selected...").arg(assets.size()));
    action->setToolTip(QStringLiteral("Export the selected rows"));
    connect(action, &QAction::triggered, this, [this, assets]() { exportAssetsWithDialog(this, m_context, assets); });
    // the bench reads one record at a time, so a wider selection opens the row
    // the menu was asked on
    QAction* lab = menu.addAction(QStringLiteral("Open in Format Lab"));
    lab->setToolTip(QStringLiteral("Bytes, structure and field names of this record"));
    connect(lab, &QAction::triggered, this, [this, first]() { emit openInLabRequested(first); });
    menu.exec(m_view->viewport()->mapToGlobal(where));
}

std::vector<AssetRef> AssetBrowser::selectedAssets() const
{
    const project::Catalog* catalog = m_context.catalog();
    std::vector<AssetRef> assets;
    if (catalog == nullptr) {
        return assets;
    }
    // one index per selected row: the view selects whole rows, so the column
    // of the index says nothing
    for (const QModelIndex& index : m_view->selectionModel()->selectedRows()) {
        if (const project::AssetEntry* entry = m_model->at(index.row()); entry != nullptr) {
            assets.push_back(catalog->refOf(*entry));
        }
    }
    return assets;
}

} // namespace th::app
