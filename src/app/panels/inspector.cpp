#include "inspector.hpp"

#include "src/app_context.hpp"
#include "src/material_view.hpp"

#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/strings.hpp>

#include <QColor>
#include <QHeaderView>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QRectF>
#include <QSignalBlocker>
#include <QSize>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>
#include <vector>

namespace th::app {
namespace {

/// Frame drawn in a slot row while its picture is still being decoded.
QPixmap slotPlaceholder()
{
    QPixmap pixmap(static_cast<int>(kMaterialThumbnailSize), static_cast<int>(kMaterialThumbnailSize));
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(255, 255, 255, 40)));
    painter.setBrush(QColor(255, 255, 255, 12));
    const qreal inset = 3.5;
    painter.drawRoundedRect(QRectF(inset, inset, pixmap.width() - 2 * inset, pixmap.height() - 2 * inset), 3.0, 3.0);
    return pixmap;
}

} // namespace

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

    m_materialTitle = new QLabel;
    m_materialTitle->setWordWrap(true);
    m_materialTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_materialTitle->setVisible(false);

    m_material = new QTreeWidget;
    m_material->setHeaderLabels({QStringLiteral("Field"), QStringLiteral("Value")});
    m_material->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_material->header()->setStretchLastSection(true);
    m_material->setRootIsDecorated(false);
    m_material->setAlternatingRowColors(true);
    m_material->setIconSize(QSize(kMaterialThumbnailSize, kMaterialThumbnailSize));
    m_material->setVisible(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_title);
    layout->addWidget(m_tree, 2);
    layout->addWidget(m_partsTitle);
    layout->addWidget(m_parts, 1);
    layout->addWidget(m_materialTitle);
    // the slot rows are as tall as their thumbnails, so this list needs the
    // room the property tree gets
    layout->addWidget(m_material, 2);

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
    connect(&m_context, &AppContext::materialChanged, this, &Inspector::showMaterial);
    connect(&m_context, &AppContext::materialThumbnailsChanged, this, &Inspector::showMaterialThumbnails);
    connect(m_material, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) { openSlot(item); });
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

void Inspector::showMaterial()
{
    m_material->clear();
    const std::shared_ptr<const AppContext::OpenMaterial>& open = m_context.material();
    m_materialTitle->setVisible(open != nullptr);
    m_material->setVisible(open != nullptr);
    if (!open) {
        return;
    }
    m_materialTitle->setText(QStringLiteral("Material %1").arg(QString::fromStdString(open->material.name)));
    m_materialTitle->setToolTip(QString::fromStdString(open->material.chunk));

    for (const MaterialRow& row : materialRows(open->material)) {
        QString value = QString::fromStdString(row.value);
        if (!row.note.empty()) {
            value += QStringLiteral(" - %1").arg(QString::fromStdString(row.note));
        }
        auto* item = new QTreeWidgetItem(m_material, {QString::fromStdString(row.key), value});
        // the slot a row opens, set on every row: an unset value reads back as
        // zero, which is a valid slot index
        item->setData(0, Qt::UserRole, -1);
        if (row.kind != MaterialRowKind::Texture) {
            continue;
        }
        const geometry::TextureSlot& slot = open->material.textures[static_cast<size_t>(row.slot)];
        item->setToolTip(1, QString::fromStdString(slot.chunk));
        // only a slot the catalog knows can be opened; the rest of the game's
        // dangling references stay rows that say so
        const bool openable = !open->slotRefs[static_cast<size_t>(row.slot)].file.empty();
        item->setData(0, Qt::UserRole, openable ? row.slot : -1);
        if (openable) {
            item->setIcon(1, QIcon(slotPlaceholder()));
        } else {
            item->setDisabled(true);
        }
    }
    showMaterialThumbnails();
}

void Inspector::showMaterialThumbnails()
{
    const std::shared_ptr<const AppContext::OpenMaterial>& open = m_context.material();
    const std::vector<TextureFrame>& frames = m_context.materialThumbnails();
    if (!open || frames.size() != open->material.textures.size()) {
        return;
    }
    for (int i = 0; i < m_material->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_material->topLevelItem(i);
        const int slot = item->data(0, Qt::UserRole).toInt();
        if (slot < 0) {
            continue;
        }
        const TextureFrame& frame = frames[static_cast<size_t>(slot)];
        if (frame.width == 0 || frame.height == 0) {
            continue;
        }
        const QImage image(frame.pixels.data(), static_cast<int>(frame.width), static_cast<int>(frame.height),
                           static_cast<int>(frame.width) * 4, QImage::Format_RGBA8888);
        // the frame belongs to the context and may be replaced by the next
        // selection, so the row keeps its own copy
        item->setIcon(1, QIcon(QPixmap::fromImage(image.copy())));
    }
}

void Inspector::openSlot(QTreeWidgetItem* item)
{
    const std::shared_ptr<const AppContext::OpenMaterial>& open = m_context.material();
    if (!open || item == nullptr) {
        return;
    }
    const int slot = item->data(0, Qt::UserRole).toInt();
    if (slot < 0 || slot >= static_cast<int>(open->slotRefs.size())) {
        return;
    }
    m_context.openAsset(open->slotRefs[static_cast<size_t>(slot)]);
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
