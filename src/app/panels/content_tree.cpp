#include "content_tree.hpp"

#include "src/app_context.hpp"

#include <QHeaderView>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <map>

namespace th::app {

namespace {

constexpr int kRoleFile = Qt::UserRole + 1;
constexpr int kRoleKind = Qt::UserRole + 2;
constexpr int kRoleAnyKind = Qt::UserRole + 3;

} // namespace

ContentTree::ContentTree(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({QStringLiteral("Content"), QStringLiteral("Items")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->setUniformRowHeights(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_tree);

    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onCurrentChanged(current); });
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
        item->setData(0, kRoleKind, static_cast<int>(kind));
        item->setData(0, kRoleAnyKind, false);
    }

    auto* packs =
        new QTreeWidgetItem(m_tree, {QStringLiteral("Resource packs"), QString::number(catalog->packs().size())});
    std::map<QString, QTreeWidgetItem*> folders;
    for (const project::PackSummary& pack : catalog->packs()) {
        const QString title = pack.title.empty() ? QString::fromStdWString(pack.file.stem().wstring())
                                                 : QString::fromStdString(pack.title);
        auto* item = new QTreeWidgetItem(packs, {title, QString::number(pack.recordCount)});
        item->setToolTip(0, QString::fromStdWString(pack.file.wstring()));
        item->setData(0, kRoleFile, QString::fromStdWString(pack.file.wstring()));
        item->setData(0, kRoleAnyKind, true);
    }

    auto addFileGroup = [&](const QString& label, project::AssetKind kind) {
        const std::vector<const project::AssetEntry*> entries = catalog->byKind(kind);
        if (entries.empty()) {
            return;
        }
        auto* group = new QTreeWidgetItem(m_tree, {label, QString::number(entries.size())});
        group->setData(0, kRoleKind, static_cast<int>(kind));
        group->setData(0, kRoleAnyKind, false);
        for (const project::AssetEntry* e : entries) {
            auto* item = new QTreeWidgetItem(group, {QString::fromStdString(e->name), QString()});
            item->setData(0, kRoleFile, QString::fromStdWString(e->file.wstring()));
            item->setData(0, kRoleKind, static_cast<int>(kind));
            item->setData(0, kRoleAnyKind, false);
        }
    };
    addFileGroup(QStringLiteral("Maps"), project::AssetKind::Map);
    addFileGroup(QStringLiteral("Videos"), project::AssetKind::Video);
    addFileGroup(QStringLiteral("Fonts"), project::AssetKind::Font);
    addFileGroup(QStringLiteral("Text"), project::AssetKind::Text);

    all->setExpanded(true);
    kinds->setExpanded(true);
    packs->setExpanded(true);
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
    emit fileFilterChanged(std::filesystem::path(file.toStdWString()), kind, anyKind);
}

} // namespace th::app
