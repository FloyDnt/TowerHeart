#include "content_tree.hpp"

#include "src/app_context.hpp"
#include "src/icons.hpp"

#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <QAction>
#include <QGuiApplication>
#include <QHeaderView>
#include <QMenu>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <unordered_map>

namespace th::app {

namespace {

constexpr int kRoleFile = Qt::UserRole + 1;
constexpr int kRoleKind = Qt::UserRole + 2;
constexpr int kRoleAnyKind = Qt::UserRole + 3;
constexpr int kRoleExpansion = Qt::UserRole + 4;

} // namespace

ContentTree::ContentTree(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({QStringLiteral("Content"), QStringLiteral("Items")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->setUniformRowHeights(true);
    m_tree->setIconSize(smallIconSize(*this));
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_tree);

    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onCurrentChanged(current); });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int) { onItemDoubleClicked(item); });
    connect(m_tree, &QWidget::customContextMenuRequested, this, &ContentTree::showContextMenu);
    connect(&m_context, &AppContext::catalogReady, this, &ContentTree::rebuild);
    connect(&m_context, &AppContext::projectClosed, this, [this]() { m_tree->clear(); });
}

void ContentTree::rebuild()
{
    m_tree->clear();
    const project::Catalog* catalog = m_context.catalog();
    if (!catalog) {
        return;
    }

    auto* all = new QTreeWidgetItem(m_tree, {QStringLiteral("All assets"), QString::number(catalog->assets().size())});
    all->setData(0, kRoleAnyKind, true);

    auto* kinds = new QTreeWidgetItem(m_tree, {QStringLiteral("By kind"), QString()});
    for (const auto& [kind, count] : catalog->kindHistogram()) {
        auto* item = new QTreeWidgetItem(kinds, {QString::fromLatin1(assetKindName(kind)), QString::number(count)});
        item->setIcon(0, iconForKind(kind));
        item->setData(0, kRoleKind, static_cast<int>(kind));
        item->setData(0, kRoleAnyKind, false);
    }

    // PackSummary carries no expansion flag of its own; any asset record read
    // from the same pack file does, so borrow it from there.
    std::unordered_map<std::wstring, bool> packExpansion;
    for (const project::AssetEntry& a : catalog->assets()) {
        packExpansion[a.file.wstring()] = a.expansion;
    }
    auto isExpansionPack = [&](const project::PackSummary& pack) {
        const auto it = packExpansion.find(pack.file.wstring());
        return it != packExpansion.end() && it->second;
    };

    auto addPackGroup = [&](QTreeWidgetItem* parent, const QString& label, bool expansionOnly) {
        std::vector<const project::PackSummary*> matching;
        for (const project::PackSummary& pack : catalog->packs()) {
            if (isExpansionPack(pack) == expansionOnly) {
                matching.push_back(&pack);
            }
        }
        auto* group = new QTreeWidgetItem(parent, {label, QString::number(matching.size())});
        group->setData(0, kRoleAnyKind, true);
        group->setData(0, kRoleExpansion,
                       static_cast<int>(expansionOnly ? ExpansionFilter::Expansion : ExpansionFilter::BaseGame));
        for (const project::PackSummary* pack : matching) {
            const QString title = pack->title.empty() ? QString::fromStdWString(pack->file.stem().wstring())
                                                      : QString::fromStdString(pack->title);
            auto* item = new QTreeWidgetItem(group, {title, QString::number(pack->recordCount)});
            item->setToolTip(0, QString::fromStdWString(pack->file.wstring()));
            item->setData(0, kRoleFile, QString::fromStdWString(pack->file.wstring()));
            item->setData(0, kRoleAnyKind, true);
        }
        return group;
    };

    auto addFileGroup = [&](QTreeWidgetItem* parent, const QString& label, project::AssetKind kind,
                            bool expansionOnly) {
        std::vector<const project::AssetEntry*> entries;
        for (const project::AssetEntry* e : catalog->byKind(kind)) {
            if (e->expansion == expansionOnly) {
                entries.push_back(e);
            }
        }
        if (entries.empty()) {
            return;
        }
        auto* group = new QTreeWidgetItem(parent, {label, QString::number(entries.size())});
        group->setIcon(0, iconForKind(kind));
        group->setData(0, kRoleKind, static_cast<int>(kind));
        group->setData(0, kRoleAnyKind, false);
        group->setData(0, kRoleExpansion,
                       static_cast<int>(expansionOnly ? ExpansionFilter::Expansion : ExpansionFilter::BaseGame));
        for (const project::AssetEntry* e : entries) {
            auto* item = new QTreeWidgetItem(group, {QString::fromStdString(e->name), QString()});
            item->setIcon(0, iconForKind(kind));
            item->setData(0, kRoleFile, QString::fromStdWString(e->file.wstring()));
            item->setData(0, kRoleKind, static_cast<int>(kind));
            item->setData(0, kRoleAnyKind, false);
        }
    };

    QTreeWidgetItem* root = m_tree->invisibleRootItem();
    QTreeWidgetItem* packs = addPackGroup(root, QStringLiteral("Resource packs"), false);
    addFileGroup(root, QStringLiteral("Maps"), project::AssetKind::Map, false);
    addFileGroup(root, QStringLiteral("Videos"), project::AssetKind::Video, false);
    addFileGroup(root, QStringLiteral("Fonts"), project::AssetKind::Font, false);
    addFileGroup(root, QStringLiteral("Text"), project::AssetKind::Text, false);
    addFileGroup(root, QStringLiteral("Peripheral lighting"), project::AssetKind::Peripheral, false);

    auto* expansion = new QTreeWidgetItem(root, {QStringLiteral("Expansion"), QString()});
    expansion->setData(0, kRoleAnyKind, true);
    expansion->setData(0, kRoleExpansion, static_cast<int>(ExpansionFilter::Expansion));
    addPackGroup(expansion, QStringLiteral("Resource packs"), true);
    addFileGroup(expansion, QStringLiteral("Maps"), project::AssetKind::Map, true);
    addFileGroup(expansion, QStringLiteral("Videos"), project::AssetKind::Video, true);
    addFileGroup(expansion, QStringLiteral("Fonts"), project::AssetKind::Font, true);
    addFileGroup(expansion, QStringLiteral("Text"), project::AssetKind::Text, true);
    addFileGroup(expansion, QStringLiteral("Peripheral lighting"), project::AssetKind::Peripheral, true);

    all->setExpanded(true);
    kinds->setExpanded(true);
    if (packs) {
        packs->setExpanded(true);
    }
    m_tree->setCurrentItem(all);
}

void ContentTree::onCurrentChanged(QTreeWidgetItem* current)
{
    if (!current) {
        return;
    }
    const QString file = current->data(0, kRoleFile).toString();
    const QVariant kindValue = current->data(0, kRoleKind);
    const bool anyKind = current->data(0, kRoleAnyKind).toBool() || !kindValue.isValid();
    const auto kind =
        kindValue.isValid() ? static_cast<project::AssetKind>(kindValue.toInt()) : project::AssetKind::Unknown;
    const QVariant expansionValue = current->data(0, kRoleExpansion);
    const auto expansion =
        expansionValue.isValid() ? static_cast<ExpansionFilter>(expansionValue.toInt()) : ExpansionFilter::Any;
    emit fileFilterChanged(std::filesystem::path(file.toStdWString()), kind, anyKind, expansion);
}

void ContentTree::onItemDoubleClicked(QTreeWidgetItem* item)
{
    if (!item) {
        return;
    }
    // a pack row carries kRoleFile without kRoleKind; every other row either
    // carries no file (a group header) or carries both (a Maps/Videos/Fonts/
    // Text leaf, which no document reads by double click yet)
    const QString file = item->data(0, kRoleFile).toString();
    if (file.isEmpty() || item->data(0, kRoleKind).isValid() || !m_context.project()) {
        return;
    }
    const AssetRef ref = AssetRef::makeRef(project::AssetKind::Text, std::filesystem::path(file.toStdWString()),
                                           std::string(AppContext::kXmlChunkPrefix), item->text(0).toStdString(),
                                           m_context.project()->gameRoot);
    // browsing takes the preview tab, Ctrl a tab of its own
    const bool own = QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
    m_context.openAssetAs(ref, own ? TabUse::Kept : TabUse::Preview);
}

void ContentTree::showContextMenu(const QPoint& where)
{
    QTreeWidgetItem* item = m_tree->itemAt(where);
    if (item == nullptr || !m_context.project()) {
        return;
    }
    const QString file = item->data(0, kRoleFile).toString();
    if (file.isEmpty()) {
        return; // a group header stands for many files, the bench reads one
    }
    const QVariant kindValue = item->data(0, kRoleKind);
    const auto kind =
        kindValue.isValid() ? static_cast<project::AssetKind>(kindValue.toInt()) : project::AssetKind::Unknown;
    // a row of this panel names a file, never a record inside one, so the
    // bench opens the whole file: the top list of a pack, the main list of a map
    const AssetRef ref = AssetRef::makeRef(kind, std::filesystem::path(file.toStdWString()), std::string(),
                                           item->text(0).toStdString(), m_context.project()->gameRoot);
    QMenu menu(this);
    if (!kindValue.isValid()) {
        // a pack row: its XML block, the document a double click opens
        const AssetRef xml = AssetRef::makeRef(project::AssetKind::Text, std::filesystem::path(file.toStdWString()),
                                               std::string(AppContext::kXmlChunkPrefix), item->text(0).toStdString(),
                                               m_context.project()->gameRoot);
        QAction* open = menu.addAction(QStringLiteral("Open in new tab"));
        open->setToolTip(QStringLiteral("The XML block of the pack in a tab of its own"));
        connect(open, &QAction::triggered, this, [this, xml]() { m_context.openAssetAs(xml, TabUse::Kept); });
    }
    QAction* lab = menu.addAction(QStringLiteral("Open in Format Lab"));
    lab->setToolTip(QStringLiteral("Bytes and structure of the whole file"));
    connect(lab, &QAction::triggered, this, [this, ref]() { emit openInLabRequested(ref); });
    if (str::iequals(file::toUtf8(ref.file.filename()), "System.psp")) {
        QAction* tables = menu.addAction(QStringLiteral("Open System tables"));
        tables->setToolTip(QStringLiteral("The items 60 to 91 as grids that edit through the session of the file"));
        connect(tables, &QAction::triggered, this, &ContentTree::tablesRequested);
    }
    menu.exec(m_tree->viewport()->mapToGlobal(where));
}

} // namespace th::app
