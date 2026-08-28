#include "inspector.hpp"

#include "src/app_context.hpp"

#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/strings.hpp>

#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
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

    m_partsTitle = new QLabel;
    m_partsTitle->setWordWrap(true);
    m_partsTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_partsTitle->setVisible(false);

    m_parts = new QTreeWidget;
    m_parts->setHeaderLabels(
        {QStringLiteral("Part"), QStringLiteral("Verts"), QStringLiteral("Tris"), QStringLiteral("Material")});
    // the name takes what the counts and the material leave: the dock is
    // narrow and the numbers are what a part list is read for
    m_parts->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 4; ++column) {
        m_parts->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    }
    m_parts->header()->setStretchLastSection(false);
    m_parts->setRootIsDecorated(false);
    m_parts->setAlternatingRowColors(true);
    m_parts->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_parts->setSelectionMode(QAbstractItemView::SingleSelection);
    m_parts->setVisible(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_title);
    layout->addWidget(m_tree, 2);
    layout->addWidget(m_partsTitle);
    layout->addWidget(m_parts, 1);

    connect(&m_context, &AppContext::selectionChanged, this, &Inspector::show);
    connect(&m_context, &AppContext::projectClosed, this, [this]() { show(nullptr); });
    connect(&m_context, &AppContext::modelOpened, this, [this](const QString&) { showParts(); });
    connect(&m_context, &AppContext::modelClosed, this, &Inspector::showParts);
    connect(&m_context, &AppContext::modelPartSelected, this, &Inspector::highlightPart);
    connect(m_parts, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (column == 0) {
            m_context.setPartVisible(m_parts->indexOfTopLevelItem(item), item->checkState(0) == Qt::Checked);
        }
    });
    connect(m_parts, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
        m_context.selectPart(current ? m_parts->indexOfTopLevelItem(current) : -1);
    });
}

void Inspector::showParts()
{
    // the rows are filled in, not edited: itemChanged would read every one of
    // them back as a visibility the user asked for
    const QSignalBlocker blocker(m_parts);
    m_parts->clear();
    const std::shared_ptr<render::ModelScene>& model = m_context.modelScene();
    m_partsTitle->setVisible(model != nullptr);
    m_parts->setVisible(model != nullptr);
    if (!model) {
        return;
    }
    const std::optional<AssetRef>& ref = m_context.modelRef();
    m_partsTitle->setText(QStringLiteral("Parts of %1 (%2)")
                              .arg(QString::fromStdString(ref ? ref->name : model->model.name))
                              .arg(model->parts.size()));
    for (const render::ModelPart& part : model->parts) {
        QString label = QString::fromStdString(part.name.empty() ? part.chunk : part.name);
        if (part.skinned) {
            label += QStringLiteral(" (skinned)");
        }
        if (!part.note.empty()) {
            label += QStringLiteral(" - %1").arg(QString::fromStdString(part.note));
        }
        auto* item = new QTreeWidgetItem(m_parts, {label, part.drawable ? QString::number(part.vertexCount) : QString(),
                                                   part.drawable ? QString::number(part.triangleCount) : QString(),
                                                   QString::fromStdString(part.materialChunk)});
        if (part.drawable) {
            item->setCheckState(0, part.visible ? Qt::Checked : Qt::Unchecked);
        } else {
            // nothing to switch off, so no box; the note in the label says why
            item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
            item->setDisabled(true);
        }
        item->setToolTip(0, QString::fromStdString(part.chunk));
        item->setToolTip(3, QString::fromStdString(part.textureChunk));
    }
    highlightPart(m_context.selectedPart());
}

void Inspector::highlightPart(int index)
{
    const QSignalBlocker blocker(m_parts);
    m_parts->setCurrentItem(index >= 0 && index < m_parts->topLevelItemCount() ? m_parts->topLevelItem(index)
                                                                               : nullptr);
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
