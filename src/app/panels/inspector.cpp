#include "inspector.hpp"

#include "src/app_context.hpp"

#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/strings.hpp>

#include <QHeaderView>
#include <QLabel>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>

namespace th::app {

Inspector::Inspector(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_title = new QLabel(QStringLiteral("Nothing selected"));
    m_title->setWordWrap(true);
    m_title->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));

    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({QStringLiteral("Property"), QStringLiteral("Value")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->header()->setStretchLastSection(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setAlternatingRowColors(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_title);
    layout->addWidget(m_tree, 1);

    connect(&m_context, &AppContext::selectionChanged, this, &Inspector::show);
    connect(&m_context, &AppContext::projectClosed, this, [this]() { show(nullptr); });
}

void Inspector::addRow(const QString& key, const QString& value, const QString& group)
{
    QTreeWidgetItem* parent = nullptr;
    if (!group.isEmpty()) {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            if (m_tree->topLevelItem(i)->text(0) == group) {
                parent = m_tree->topLevelItem(i);
                break;
            }
        }
        if (!parent) {
            parent = new QTreeWidgetItem(m_tree, {group, QString()});
            parent->setExpanded(true);
        }
    }
    auto* item = parent ? new QTreeWidgetItem(parent, {key, value}) : new QTreeWidgetItem(m_tree, {key, value});
    item->setToolTip(1, value);
}

void Inspector::show(const project::AssetEntry* asset)
{
    m_tree->clear();
    if (!asset) {
        m_title->setText(QStringLiteral("Nothing selected"));
        return;
    }
    m_title->setText(QString::fromStdString(asset->name));

    const QString general = QStringLiteral("General");
    addRow(QStringLiteral("Kind"), QString::fromLatin1(assetKindName(asset->kind)), general);
    addRow(QStringLiteral("File"), QString::fromStdWString(asset->file.filename().wstring()), general);
    addRow(QStringLiteral("Size"), QString::fromStdString(str::groupDigits(asset->size)) + QStringLiteral(" bytes"),
           general);
    if (!asset->chunk.empty()) {
        addRow(QStringLiteral("Chunk"), QString::fromStdString(asset->chunk), general);
        addRow(QStringLiteral("Pack id"), QString::number(asset->packId), general);
        addRow(QStringLiteral("Class"),
               QStringLiteral("(%1,%2,%3,%4)")
                   .arg(asset->flag[0])
                   .arg(asset->flag[1])
                   .arg(asset->flag[2])
                   .arg(asset->flag[3]),
               general);
        addRow(QStringLiteral("Offset"), QString::number(asset->offset), general);

        // structure of the record: the first two levels of fields
        Result<std::shared_ptr<const container::Pack>> pack = m_context.packs().open(asset->file);
        if (pack) {
            container::TreeLimits limits;
            limits.maxDepth = 2;
            limits.maxChildren = 64;
            const container::Node root =
                container::buildTree((*pack)->bytes(), Span{asset->offset, asset->offset + asset->size}, limits);
            const QString structure = QStringLiteral("Structure");
            addRow(QStringLiteral("Record"), QString::fromStdString(root.preview), structure);
            for (const container::Node& child : root.children) {
                addRow(QStringLiteral("[%1] %2 bytes").arg(child.id).arg(child.size()),
                       QString::fromStdString(child.preview), structure);
            }
        }
    }
}

} // namespace th::app
