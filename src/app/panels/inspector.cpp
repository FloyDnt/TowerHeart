#include "inspector.hpp"

#include "dock_scroll_area.hpp"
#include "src/app_context.hpp"
#include "src/material_view.hpp"
#include "src/shortcut_table.hpp"
#include "src/slot_dialog.hpp"

#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/effect/effect.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/schema.hpp>
#include <th/lab/slot_edit.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/stage.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/map_zones.hpp>

#include <QAction>
#include <QBrush>
#include <QColor>
#include <QEvent>
#include <QFont>
#include <QHeaderView>
#include <QIcon>
#include <QImage>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPushButton>
#include <QRectF>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSize>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace th::app {
namespace {

/// "[16] boundingBox - 60 bytes" when the schema knows the field, and the
/// plain "[16] 60 bytes" when it does not.
QString fieldLabel(const container::Node& node, const th::lab::ClassSchema* schema, const std::string& path)
{
    const th::lab::FieldEntry* named = schema ? th::lab::fieldEntry(*schema, path) : nullptr;
    if (!named) {
        return QStringLiteral("[%1] %2 bytes").arg(node.id).arg(node.size());
    }
    return QStringLiteral("[%1] %2 - %3 bytes")
        .arg(node.id)
        .arg(QString::fromUtf8(named->name.data(), static_cast<int>(named->name.size())))
        .arg(node.size());
}

/// The meaning of a named field, on the tooltip of its row.
void annotate(QTreeWidgetItem* item, const th::lab::ClassSchema* schema, const std::string& path)
{
    const th::lab::FieldEntry* named = (item && schema) ? th::lab::fieldEntry(*schema, path) : nullptr;
    if (!named) {
        return;
    }
    QString tip = QString::fromUtf8(named->meaning.data(), static_cast<int>(named->meaning.size()));
    tip += QStringLiteral(" (%1").arg(QString::fromLatin1(th::lab::typeName(named->type)));
    if (named->confidence == th::lab::Confidence::Hypothesis) {
        tip += QStringLiteral(", hypothesis");
    }
    tip += QLatin1Char(')');
    item->setToolTip(0, tip);
}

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

/// "12.75, 3.00, -8.25" - the places an entity of a map stands at are read
/// against a grid of whole units, so two decimals say everything.
QString vectorText(const Vec3& value)
{
    return QStringLiteral("%1, %2, %3").arg(value.x, 0, 'f', 2).arg(value.y, 0, 'f', 2).arg(value.z, 0, 'f', 2);
}

/// One angle of the Angles row: a tenth of a degree, and no "-0.0" for a
/// turn that rounds to nothing.
QString angleText(float degrees)
{
    const double tenths = std::round(static_cast<double>(degrees) * 10.0) / 10.0;
    return QString::number(tenths + 0.0, 'f', 1);
}

/// The rotation of an entity as the three angles a person reads, in degrees:
/// yaw, pitch and roll of the quaternion the instance matrix is made of
/// (render::eulerAnglesOf), so this describes the turn the copy on screen
/// actually has.
QString eulerText(const Quat& rotation)
{
    const render::EulerAngles angles = render::eulerAnglesOf(rotation);
    return QStringLiteral("yaw %1, pitch %2, roll %3 deg")
        .arg(angleText(angles.yaw), angleText(angles.pitch), angleText(angles.roll));
}

/// The same angles as the line edit of the rotation opens with: three numbers,
/// yaw, pitch, roll, to a thousandth of a degree.
QString eulerEditText(const Quat& rotation)
{
    const render::EulerAngles angles = render::eulerAnglesOf(rotation);
    const auto number = [](float degrees) {
        return QString::number(std::round(static_cast<double>(degrees) * 1000.0) / 1000.0 + 0.0, 'g', 9);
    };
    return QStringLiteral("%1, %2, %3").arg(number(angles.yaw), number(angles.pitch), number(angles.roll));
}

/// The rotation typed as angles: the three numbers of `text` (any words and
/// separators around them are let pass, so the text of the Angles row reads
/// back as well), yaw, pitch and roll in degrees. None unless there are
/// exactly three.
std::optional<Quat> rotationFromText(const QString& text)
{
    static const QRegularExpression number(QStringLiteral("[-+]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][-+]?\\d+)?"));
    std::vector<float> values;
    for (QRegularExpressionMatchIterator it = number.globalMatch(text); it.hasNext();) {
        bool valid = false;
        const float value = it.next().captured().toFloat(&valid);
        if (!valid || !std::isfinite(value)) {
            return std::nullopt;
        }
        values.push_back(value);
    }
    if (values.size() != 3) {
        return std::nullopt;
    }
    return render::rotationFromEuler(render::EulerAngles{values[0], values[1], values[2]});
}

/// A global template id says which pack made the template and which slot of
/// that pack's namespace it is, so both halves are spelled out beside it.
QString templateIdText(u32 id)
{
    return QStringLiteral("0x%1 (pack %2, index %3)")
        .arg(id, 8, 16, QLatin1Char('0'))
        .arg(id >> 22)
        .arg(id & 0x3FFFFFu);
}

// --- fields edited in place ---

/// Roles of the value cell of a field row that can be edited: the stored value
/// the way lab::valueText() writes it, the schema path of the field, the place
/// of its record and the file.
constexpr int kEditTextRole = Qt::UserRole + 1;
constexpr int kFieldPathRole = Qt::UserRole + 2;
constexpr int kLocatorRole = Qt::UserRole + 3;
constexpr int kFileRole = Qt::UserRole + 4;
/// Set on the rows that take the rotation as yaw, pitch and roll: what is
/// typed is turned into the quaternion of field 21 before it is sent.
constexpr int kAnglesRole = Qt::UserRole + 5;

/// Tint of a row whose field the session of its file holds an edit of.
const QColor kEditedTint(230, 170, 40, 60);

/// The line edit of a value cell. It opens on the stored value and hands what
/// was typed to the inspector instead of the model: the cell keeps the stored
/// value until the session has applied the new one, so a refused value leaves
/// the old text standing.
class FieldDelegate : public QStyledItemDelegate
{
public:
    using Commit = std::function<void(const QModelIndex& index, const QString& text)>;

    FieldDelegate(Commit commit, QObject* parent) : QStyledItemDelegate(parent), m_commit(std::move(commit)) {}

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        if (index.column() != 1 || !index.data(kFieldPathRole).isValid()) {
            return nullptr;
        }
        auto* edit = new QLineEdit(parent);
        edit->setFrame(false);
        edit->setToolTip(QStringLiteral("Enter applies the value to the edit session of the file, Esc leaves it"));
        return edit;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    {
        if (auto* edit = qobject_cast<QLineEdit*>(editor)) {
            edit->setText(index.data(kEditTextRole).toString());
            edit->selectAll();
        }
    }

    void setModelData(QWidget* editor, QAbstractItemModel*, const QModelIndex& index) const override
    {
        if (auto* edit = qobject_cast<QLineEdit*>(editor)) {
            m_commit(index, edit->text());
        }
    }

private:
    Commit m_commit;
};

/// The types a value cell edits: numbers, vectors, quaternions, strings and
/// colours. Arrays and blobs stay with the command line, lists are edited
/// field by field.
bool editableType(lab::FieldType type)
{
    switch (type) {
    case lab::FieldType::Byte:
    case lab::FieldType::Bool8:
    case lab::FieldType::Int32:
    case lab::FieldType::UInt32:
    case lab::FieldType::UInt64:
    case lab::FieldType::Float32:
    case lab::FieldType::Id:
    case lab::FieldType::Vec3:
    case lab::FieldType::Quaternion:
    case lab::FieldType::String:
    case lab::FieldType::Color: return true;
    default: return false;
    }
}

bool listType(lab::FieldType type)
{
    return type == lab::FieldType::List || type == lab::FieldType::Ref || type == lab::FieldType::Record ||
           type == lab::FieldType::Records || type == lab::FieldType::Empty;
}

/// Where the fields of a section are edited: the file (what applyEdit()
/// takes), its key among the sessions and the place of the record in it.
struct FieldTarget
{
    std::filesystem::path file;
    std::string key;
    lab::EditLocator locator;
};

/// The value cell of one field: editable when the schema types the field as a
/// value the cell can hold and its bytes have the shape of the type; the tool
/// tip says why when not.
void describeField(QTreeWidgetItem* row, const container::Node& node, ByteSpan bytes,
                   const th::lab::ClassSchema* schema, const std::string& path, const FieldTarget* target,
                   const EditSessions& edits)
{
    annotate(row, schema, path);
    const th::lab::FieldEntry* named = schema ? th::lab::fieldEntry(*schema, path) : nullptr;
    const QString preview = row->text(1);
    if (named == nullptr) {
        row->setToolTip(1, preview + QStringLiteral("\nRead only: the schema names no type for this field"));
        return;
    }
    const QString type = QString::fromLatin1(th::lab::typeName(named->type));
    if (listType(named->type)) {
        row->setToolTip(1, preview +
                               QStringLiteral("\nRead only: a %1, whose own fields are edited one by one").arg(type));
        return;
    }
    if (!editableType(named->type)) {
        row->setToolTip(
            1, preview + QStringLiteral("\nRead only: typed %1 by the schema; thcli lab set writes it").arg(type));
        return;
    }
    if (target == nullptr) {
        row->setToolTip(1, preview);
        return;
    }
    // the chunk names a record and the id an entity: the next edit, the
    // catalog and every reference find them by it
    const bool record = target->locator.kind == th::lab::EditLocator::Kind::Record;
    if ((record && path == "20") || (!record && path == "10")) {
        row->setToolTip(1, preview + QStringLiteral("\nRead only: the %1 names the %2")
                                         .arg(record ? QStringLiteral("chunk") : QStringLiteral("id"),
                                              record ? QStringLiteral("record") : QStringLiteral("entity")));
        return;
    }
    const Result<std::string> value =
        th::lab::valueText(th::lab::codecOf(*schema, *named),
                           bytes.subspan(static_cast<size_t>(node.span.offset), static_cast<size_t>(node.span.size())));
    if (!value) {
        row->setToolTip(1,
                        preview + QStringLiteral("\nRead only: %1").arg(QString::fromStdString(value.error().message)));
        return;
    }
    const QString text = QString::fromStdString(*value);
    row->setText(1, text);
    row->setData(1, kEditTextRole, text);
    row->setData(1, kFieldPathRole, QString::fromStdString(path));
    row->setData(1, kLocatorRole, QString::fromStdString(target->locator.text()));
    row->setData(1, kFileRole, QString::fromStdString(file::toUtf8(target->file)));
    row->setFlags(row->flags() | Qt::ItemIsEditable);
    QString tip = text + QStringLiteral("\n%1: double click or F2 to edit").arg(type);
    if (edits.edited(target->key, target->locator, path)) {
        // the tint, and the bold face, which a selected row still shows
        QFont font = row->font(0);
        font.setBold(true);
        row->setFont(0, font);
        row->setFont(1, font);
        row->setBackground(0, kEditedTint);
        row->setBackground(1, kEditedTint);
        tip += QStringLiteral("\nEdited in this session; Edit > Undo takes it back");
    }
    row->setToolTip(1, tip);
}

/// One row per field of the record at `record`, named after the schema where
/// it knows the name, and a row of its own for a named field one level down
/// (the box of a mesh and the rest of its geometry sit there).
void addFieldRows(QTreeWidgetItem* parent, ByteSpan bytes, Span record, const th::lab::ClassSchema* schema,
                  const FieldTarget* target, const EditSessions& edits)
{
    container::TreeLimits limits;
    limits.maxDepth = 2;
    limits.maxChildren = 64;
    const container::Node root = container::buildTree(bytes, record, limits);
    for (const container::Node& child : root.children) {
        const std::string path = th::lab::joinPath(std::string(), child.id);
        auto* row =
            new QTreeWidgetItem(parent, {fieldLabel(child, schema, path), QString::fromStdString(child.preview)});
        describeField(row, child, bytes, schema, path, target, edits);
        if (!schema) {
            continue;
        }
        for (const container::Node& leaf : child.children) {
            const std::string leafPath = th::lab::joinPath(path, leaf.id);
            if (!th::lab::fieldEntry(*schema, leafPath)) {
                continue;
            }
            auto* item =
                new QTreeWidgetItem(row, {fieldLabel(leaf, schema, leafPath), QString::fromStdString(leaf.preview)});
            describeField(item, leaf, bytes, schema, leafPath, target, edits);
            row->setExpanded(true);
        }
    }
}

/// Makes a row of the Entity section edit field `field` of the entity through
/// the line edit of its value cell, opened on `editText`; `angles` says the
/// text is yaw, pitch and roll for field 21. The row is tinted like a field
/// row once the session holds an edit of that field.
/// Keeps the name column of a tree whose first column is sized to its contents
/// from taking the whole width: the column stops where a share of the view is
/// left to the values, the header is as wide as the view, so the values end
/// at the edge of the scroll bar, and a name or a value too long is elided.
class NameColumnLimit : public QObject
{
public:
    explicit NameColumnLimit(QTreeView* tree) : QObject(tree), m_tree(tree)
    {
        // a stretched last section never shrinks below the size it had when
        // the stretch was set, the default 100 px: set again from the least
        // size, it ends at the edge of the view however narrow
        QHeaderView* header = tree->header();
        header->setStretchLastSection(false);
        header->resizeSection(header->count() - 1, header->minimumSectionSize());
        header->setStretchLastSection(true);
        tree->viewport()->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Resize) {
            QHeaderView* header = m_tree->header();
            const int names = m_tree->viewport()->width() * 3 / 5;
            header->setMaximumSectionSize(std::max(names, header->minimumSectionSize()));
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QTreeView* m_tree;
};

/// The first column of `tree` sized to its contents, as far as NameColumnLimit
/// lets it.
void sizeNamesToContents(QTreeView* tree)
{
    tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    new NameColumnLimit(tree); // owned by the tree
}

void makeEntityRowEditable(QTreeWidgetItem* row, const QString& editText, const std::string& field, bool angles,
                           const FieldTarget& target, const EditSessions& edits, QString tip)
{
    row->setData(1, kEditTextRole, editText);
    row->setData(1, kFieldPathRole, QString::fromStdString(field));
    row->setData(1, kLocatorRole, QString::fromStdString(target.locator.text()));
    row->setData(1, kFileRole, QString::fromStdString(file::toUtf8(target.file)));
    row->setData(1, kAnglesRole, angles);
    row->setFlags(row->flags() | Qt::ItemIsEditable);
    if (edits.edited(target.key, target.locator, field)) {
        QFont font = row->font(0);
        font.setBold(true);
        row->setFont(0, font);
        row->setFont(1, font);
        row->setBackground(0, kEditedTint);
        row->setBackground(1, kEditedTint);
        tip += QStringLiteral("\nEdited in this session; Edit > Undo takes it back");
    }
    row->setToolTip(1, tip);
}

} // namespace

Inspector::Inspector(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_title = new QLabel(QStringLiteral("Nothing selected"));
    m_title->setWordWrap(true);
    m_title->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));

    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({QStringLiteral("Property"), QStringLiteral("Value")});
    sizeNamesToContents(m_tree);
    m_tree->header()->setStretchLastSection(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->setVisible(false); // until an asset is selected

    m_entityTitle = new QLabel;
    m_entityTitle->setWordWrap(true);
    m_entityTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_entityTitle->setVisible(false);

    m_entity = new QTreeWidget;
    m_entity->setHeaderLabels({QStringLiteral("Field"), QStringLiteral("Value")});
    sizeNamesToContents(m_entity);
    m_entity->header()->setStretchLastSection(true);
    // the Fields row folds the fields of the record under it
    m_entity->setRootIsDecorated(true);
    m_entity->setAlternatingRowColors(true);
    m_entity->setVisible(false);

    m_scriptsTitle = new QLabel;
    m_scriptsTitle->setWordWrap(true);
    m_scriptsTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_scriptsTitle->setVisible(false);

    m_scripts = new QListWidget;
    m_scripts->setAlternatingRowColors(true);
    m_scripts->setToolTip(QStringLiteral("Scripts of this map whose string constants name the entity; "
                                         "a double click opens one"));
    m_scripts->setVisible(false);

    m_callsTitle = new QLabel;
    m_callsTitle->setWordWrap(true);
    m_callsTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_callsTitle->setVisible(false);

    m_calls = new QListWidget;
    m_calls->setAlternatingRowColors(true);
    m_calls->setToolTip(QStringLiteral("Calls of the scripts of this map that name the entity in an argument, or "
                                       "that start an arrow from it because the script hangs on it; a double "
                                       "click opens the script"));
    m_calls->setVisible(false);

    m_cutsceneTitle = new QLabel;
    m_cutsceneTitle->setWordWrap(true);
    m_cutsceneTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_cutsceneTitle->setVisible(false);

    m_cutscene = new QTreeWidget;
    m_cutscene->setHeaderLabels({QStringLiteral("Field"), QStringLiteral("Value")});
    sizeNamesToContents(m_cutscene);
    m_cutscene->header()->setStretchLastSection(true);
    m_cutscene->setRootIsDecorated(false);
    m_cutscene->setAlternatingRowColors(true);
    m_cutscene->setToolTip(QStringLiteral("The event picked in the Cutscenes panel: what it plays, who it happens "
                                          "to, and the line it speaks"));
    m_cutscene->setVisible(false);

    m_partsTitle = new QLabel;
    m_partsTitle->setWordWrap(true);
    m_partsTitle->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
    m_partsTitle->setVisible(false);

    m_parts = new QTreeWidget;
    m_parts->setHeaderLabels({QStringLiteral("Part"), QStringLiteral("Verts"), QStringLiteral("Tris"),
                              QStringLiteral("Material"), QStringLiteral("Hierarchy")});
    // the name takes what the counts and the material leave: the dock is
    // narrow and the numbers are what a part list is read for
    m_parts->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 5; ++column) {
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
    sizeNamesToContents(m_material);
    m_material->header()->setStretchLastSection(true);
    m_material->setRootIsDecorated(false);
    m_material->setAlternatingRowColors(true);
    m_material->setIconSize(QSize(kMaterialThumbnailSize, kMaterialThumbnailSize));
    m_material->setVisible(false);

    auto* contents = new QWidget;
    auto* layout = new QVBoxLayout(contents);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_title);
    layout->addWidget(m_tree, 2);
    layout->addWidget(m_entityTitle);
    layout->addWidget(m_entity, 2);
    layout->addWidget(m_scriptsTitle);
    layout->addWidget(m_scripts, 1);
    layout->addWidget(m_callsTitle);
    layout->addWidget(m_calls, 1);
    layout->addWidget(m_cutsceneTitle);
    layout->addWidget(m_cutscene, 2);
    layout->addWidget(m_partsTitle);
    layout->addWidget(m_parts, 1);
    layout->addWidget(m_materialTitle);
    // the slot rows are as tall as their thumbnails, so this list needs the
    // room the property tree gets
    addMaterialSection(*layout);
    // an entity shows four sections at once, and the Map panel stands under
    // this dock: the sections scroll rather than push the window past the
    // screen
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(new DockScrollArea(contents));

    connect(&m_context, &AppContext::selectionChanged, this, &Inspector::show);
    connect(&m_context, &AppContext::projectClosed, this, [this]() { show(nullptr); });
    connect(&m_context, &AppContext::modelShown, this, &Inspector::showParts);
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
    connect(&m_context, &AppContext::mapEntitySelected, this, [this](unsigned) { showEntity(); });
    connect(&m_context, &AppContext::mapClosed, this, &Inspector::showEntity);
    connect(m_entity, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
        // only the template row of an entity that draws a model carries a key
        const QString key = item != nullptr ? item->data(0, Qt::UserRole).toString() : QString();
        if (!key.isEmpty()) {
            m_context.openAssetAs(AssetRef::fromString(key.toStdString()), TabUse::Step);
        }
    });
    connect(m_scripts, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (item != nullptr) {
            openMapScript(item->text());
        }
    });
    connect(m_calls, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        // the row carries the name of its script; the text is the call
        if (item != nullptr) {
            openMapScript(item->data(Qt::UserRole).toString());
        }
    });
    connect(&m_context, &AppContext::cutsceneSelected, this, &Inspector::showCutsceneEvent);
    connect(&m_context, &AppContext::mapClosed, this, &Inspector::showCutsceneEvent);
    // the keys of the lines become the lines themselves once the tables land
    connect(&m_context, &AppContext::textOpened, this, &Inspector::showCutsceneEvent);
    connect(&m_context, &AppContext::materialChanged, this, &Inspector::showMaterial);
    connect(&m_context, &AppContext::materialThumbnailsChanged, this, &Inspector::showMaterialThumbnails);
    connect(m_material, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) { openSlot(item); });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
        // only the rows of the Links and Sounds sections carry a key
        const QString key = item != nullptr ? item->data(0, Qt::UserRole).toString() : QString();
        if (!key.isEmpty()) {
            m_context.openAssetAs(AssetRef::fromString(key.toStdString()), TabUse::Step);
        }
    });

    // the value cells of the Structure and Fields rows: a double click or F2
    // opens the line edit of the value column, whichever column was clicked
    for (QTreeWidget* tree : {m_tree, m_entity}) {
        tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
        tree->setItemDelegate(new FieldDelegate(
            [this](const QModelIndex& index, const QString& text) { commitField(index, text); }, tree));
        connect(tree, &QTreeWidget::itemDoubleClicked, this, [tree](QTreeWidgetItem* item, int) {
            if (item != nullptr && (item->flags() & Qt::ItemIsEditable)) {
                tree->editItem(item, 1);
            }
        });
        auto* edit = new QAction(QStringLiteral("Edit value"), tree);
        edit->setShortcut(QKeySequence::fromString(QString::fromLatin1(shortcutEntry(Shortcut::EditField).keys),
                                                   QKeySequence::PortableText));
        edit->setShortcutContext(Qt::WidgetShortcut);
        edit->setToolTip(QStringLiteral("Edit the value of the selected field"));
        connect(edit, &QAction::triggered, this, [this, tree]() { editCurrent(tree); });
        tree->addAction(edit);
    }
    // the row of the edit last applied is brought into view when the section
    // is shown again with the new value
    connect(&m_context, &AppContext::editApplied, this, [this](const QString& file, const QString&) {
        const EditSessions::Session session = m_context.edits().find(file.toStdString());
        if (!session || session->edits().empty()) {
            return;
        }
        const lab::EditRequest& request = session->edits().back().request;
        m_lastEditLocator = QString::fromStdString(request.locator.text());
        m_lastEditField = QString::fromStdString(
            request.locator.kind == lab::EditLocator::Kind::Walk ? request.locator.path : request.field);
    });
    connect(&m_context, &AppContext::editsChanged, this, &Inspector::onEditsChanged);
}

void Inspector::editCurrent(QTreeWidget* tree)
{
    QTreeWidgetItem* item = tree->currentItem();
    if (item != nullptr && (item->flags() & Qt::ItemIsEditable)) {
        tree->editItem(item, 1);
    }
}

void Inspector::commitField(const QModelIndex& index, const QString& text)
{
    if (text == index.data(kEditTextRole).toString()) {
        return; // nothing changed, and an edit to the same value is no edit
    }
    Result<lab::EditLocator> locator = lab::EditLocator::parse(index.data(kLocatorRole).toString().toStdString());
    if (!locator) {
        return;
    }
    std::string value = text.toStdString();
    if (index.data(kAnglesRole).toBool()) {
        // the angles become the quaternion of field 21, as the file stores it
        const std::optional<Quat> rotation = rotationFromText(text);
        if (!rotation) {
            emit m_context.statusMessage(
                QStringLiteral("The rotation takes three angles in degrees: yaw, pitch, roll (\"%1\" is not that)")
                    .arg(text),
                8000);
            return;
        }
        value = render::rotationValueText(*rotation);
    }
    lab::EditRequest request;
    request.locator = std::move(*locator);
    if (request.locator.kind != lab::EditLocator::Kind::Walk) {
        request.field = index.data(kFieldPathRole).toString().toStdString();
    }
    request.value.text = std::move(value);
    m_context.applyEdit(file::fromUtf8(index.data(kFileRole).toString().toStdString()), std::move(request));
}

void Inspector::onEditsChanged(const QString& file)
{
    // the entity follows the map, which is read again from its session and
    // selects the entity again; a record of a pack is shown again here
    if (const project::AssetEntry* asset = m_context.selected();
        asset != nullptr && (file.isEmpty() || QString::fromStdString(m_context.editKey(asset->file)) == file)) {
        show(asset);
    }
}

void Inspector::showCutsceneEvent()
{
    m_cutscene->clear();
    const map::CutsceneEvent* event = m_context.cutsceneEvent();
    const map::CutsceneBody* body = m_context.cutsceneBody();
    const bool shown = event != nullptr && body != nullptr;
    m_cutsceneTitle->setVisible(shown);
    m_cutscene->setVisible(shown);
    showEmptyTitle();
    if (!shown) {
        return;
    }
    const exporter::CutsceneEventView view = exporter::viewCutsceneEvent(m_context.cutsceneContext(), *event);
    const auto row = [this](const QString& key, const QString& value) {
        auto* item = new QTreeWidgetItem(m_cutscene, {key, value});
        item->setToolTip(1, value);
        return item;
    };
    m_cutsceneTitle->setText(QStringLiteral("%1 - %2").arg(QString::fromStdString(body->name),
                                                           event->name.empty() ? QString::fromStdString(view.kind)
                                                                               : QString::fromStdString(event->name)));
    row(QStringLiteral("Class"), QStringLiteral("%1 (%2)")
                                     .arg(QString::fromStdString(view.kind))
                                     .arg(static_cast<unsigned>(event->recordClass)));
    row(QStringLiteral("Time"),
        event->hasTime ? QStringLiteral("%1 s").arg(QString::fromStdString(exporter::cutsceneSeconds(event->time)))
                       : QStringLiteral("none"));
    row(QStringLiteral("What"), QString::fromStdString(view.detail));
    if (!view.actor.empty()) {
        row(QStringLiteral("Actor"), QString::fromStdString(view.actor));
    }
    if (!view.textKey.empty()) {
        row(QStringLiteral("Key"), QString::fromStdString(view.textKey));
        if (!view.text.empty()) {
            row(QStringLiteral("Text"), QString::fromStdString(view.text));
        } else if (m_context.textData() == nullptr) {
            row(QStringLiteral("Text"), QStringLiteral("the string tables are not read yet"));
        }
        row(QStringLiteral("Voice"),
            view.voice.empty() ? QStringLiteral("no file") : QString::fromStdString(view.voice));
    }
    if (view.camera != nullptr) {
        row(QStringLiteral("Camera"), QString::fromStdString(view.camera->name));
        row(QStringLiteral("Position"), vectorText(view.camera->position));
        row(QStringLiteral("Forward"), vectorText(view.camera->forward));
        row(QStringLiteral("Up"), vectorText(view.camera->up));
    }
    if (!event->chunk.empty()) {
        row(QStringLiteral("Record"),
            QStringLiteral("%1 %2").arg(QString::fromStdString(event->chunk), QString::fromStdString(event->subject)));
    }
    if (event->recordClass == map::cutsceneEvent::kScript && !event->script.source.empty()) {
        QTreeWidgetItem* source = row(QStringLiteral("Lua"), QString::fromStdString(view.detail));
        source->setToolTip(1, QString::fromStdString(event->script.source));
    }
    if (!view.unresolved.empty()) {
        row(QStringLiteral("Unresolved"), QString::fromStdString(view.unresolved));
    }
}

namespace {

/// The entity the Entity section shows and what its rows read beside it: the
/// pick of it on screen, the scene and the file of the map, its template
/// (null without one) and where its fields are edited (none when the bytes
/// of the map do not hold its record).
struct EntityView
{
    QTreeWidget* tree;
    const map::Entity& entity;
    const render::MapPick& pick;
    const render::MapScene& scene;
    const map::Map& file;
    const map::ObjectTemplate* tpl;
    std::optional<FieldTarget> target;
    const EditSessions& edits;
};

QTreeWidgetItem* entityRow(QTreeWidget* tree, const QString& key, const QString& value)
{
    auto* item = new QTreeWidgetItem(tree, {key, value});
    item->setToolTip(1, value);
    return item;
}

/// Why a piece draws nothing (pick.undrawn), as the Model and the Pivot rows
/// both say it: its model holds helper boxes alone, it draws the stand-in, a
/// helper box, its state shown has no model, or it is a prop whose template
/// names the stand-in while no stage gives it a state.
QString undrawnReason(const EntityView& view)
{
    const render::MapObjects& objects = view.scene.objects;
    const size_t undrawn = static_cast<size_t>(std::max(view.pick.undrawn, 0));
    const std::string helperBoxModel = undrawn < objects.undrawn.size() ? objects.undrawn[undrawn].helperBoxModel : "";
    const std::optional<int> shown = objects.shownState(view.entity);
    if (!helperBoxModel.empty()) {
        return QStringLiteral("%1 holds helper boxes alone (View > Helper Boxes draws it)")
            .arg(QString::fromStdString(helperBoxModel));
    }
    if (view.tpl != nullptr && !map::standInModel(*view.tpl, shown).empty()) {
        return QStringLiteral("the stand-in, a helper box (View > Helper Boxes draws it)");
    }
    return shown ? QStringLiteral("no model in the state shown (%1)").arg(*shown)
                 : QStringLiteral("no model until a stage gives it a state");
}

/// Who the entity is: the selection it heads, its id, template, model, family,
/// group and position.
void addIdentityRows(const EntityView& view, const AppContext& context)
{
    const map::Entity& entity = view.entity;
    const render::MapPick& pick = view.pick;
    const render::MapScene& scene = view.scene;
    const map::Map& file = view.file;
    const map::ObjectTemplate* tpl = view.tpl;
    const auto row = [&view](const QString& key, const QString& value) { return entityRow(view.tree, key, value); };
    // the inspector shows the current entity of a selection of several
    if (const size_t selected = context.mapSelection().size(); selected > 1) {
        QTreeWidgetItem* more = row(QStringLiteral("Selection"), QStringLiteral("and %1 more").arg(selected - 1));
        more->setToolTip(1, QStringLiteral("%1 entities are selected; a drag, a nudge, an arrow or a ring of the "
                                           "gizmo, Ctrl+D, Delete and Move to... take them all, the rows below are "
                                           "the current one's")
                                .arg(selected));
    }
    row(QStringLiteral("Id"), QString::number(entity.id));

    if (pick.templateId == render::kNoTemplateId) {
        row(QStringLiteral("Template"), QStringLiteral("none"));
    } else {
        QTreeWidgetItem* templateRow = row(
            QStringLiteral("Template"), tpl != nullptr ? QString::fromStdString(tpl->name) : QStringLiteral("missing"));
        if (tpl == nullptr) {
            // the id names a pack of the installation but a template that was
            // taken out of it; the row says so instead of pretending
            templateRow->setDisabled(true);
        }
        row(QStringLiteral("Template id"), templateIdText(pick.templateId));
    }

    if (pick.model >= 0 && static_cast<size_t>(pick.model) < scene.objects.models.size()) {
        const render::MapModel& model = scene.objects.models[static_cast<size_t>(pick.model)];
        QTreeWidgetItem* modelRow = row(QStringLiteral("Model"), QString::fromStdString(model.chunk));
        modelRow->setToolTip(1, QString::fromStdString(model.name.empty() ? model.chunk : model.name));
        // a click opens the record in the model viewer, the bridge from a map
        // to the model one of its entities draws
        if (const AssetRef ref = context.mapModelRef(); !ref.file.empty()) {
            modelRow->setData(0, Qt::UserRole, QString::fromStdString(ref.toString()));
            modelRow->setForeground(1, QBrush(QColor(120, 180, 250)));
        }
    } else {
        row(QStringLiteral("Model"),
            pick.undrawn < 0 ? QStringLiteral("marker") : QStringLiteral("none: %1").arg(undrawnReason(view)));
    }

    row(QStringLiteral("Family"), QString::fromLatin1(render::familyLabel(entity.family())));
    row(QStringLiteral("Group"), pick.group < file.groups.size() ? QString::fromStdString(file.groups[pick.group].name)
                                                                 : QString::number(pick.group));
    row(QStringLiteral("Position"), vectorText(entity.position));
}

/// How far the position the entity turns about lies from the middle of what it
/// draws.
void addPivotRow(const EntityView& view)
{
    const map::Entity& entity = view.entity;
    const render::MapPick& pick = view.pick;
    const auto row = [&view](const QString& key, const QString& value) { return entityRow(view.tree, key, value); };
    if (pick.undrawn >= 0) {
        row(QStringLiteral("Pivot"), QStringLiteral("its position; it draws nothing: %1").arg(undrawnReason(view)));
        return;
    }
    // an entity turns about its position: how far that lies from the middle
    // of what it draws says how far a turn swings the model
    const geometry::Obb box = render::mapPickBounds(view.scene, pick);
    const double dx = static_cast<double>(box.center.x) - entity.position.x;
    const double dy = static_cast<double>(box.center.y) - entity.position.y;
    const double dz = static_cast<double>(box.center.z) - entity.position.z;
    const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    QTreeWidgetItem* pivot = row(QStringLiteral("Pivot"), QStringLiteral("%1 units from the centre of %2")
                                                              .arg(distance, 0, 'f', 2)
                                                              .arg(pick.model >= 0 ? QStringLiteral("its model")
                                                                                   : QStringLiteral("its marker")));
    pivot->setToolTip(
        1, QStringLiteral("The entity turns about its position, which lies %1 units from the centre of the box of "
                          "its model (%2). A ring of the gizmo turns it about its position, as the game does; with "
                          "Alt held it turns in place, about that centre, its position carried round it")
               .arg(distance, 0, 'f', 2)
               .arg(vectorText(Vec3{box.center.x, box.center.y, box.center.z})));
}

/// Which script of the stage drawn set the state of a piece, while a stage is.
void addStageRow(const EntityView& view, const render::MapObjects& objects)
{
    if (objects.stage.scripts.empty()) {
        return;
    }
    const map::PieceState* piece = objects.stage.find(view.entity.id);
    QTreeWidgetItem* stage = nullptr;
    if (piece != nullptr && piece->script < objects.stage.scripts.size()) {
        stage = entityRow(view.tree, QStringLiteral("Stage"),
                          QStringLiteral("state %1 set by %2")
                              .arg(piece->state)
                              .arg(QString::fromStdString(objects.stage.scripts[piece->script])));
    } else {
        stage = entityRow(view.tree, QStringLiteral("Stage"),
                          QStringLiteral("set by no script of the stage: the Structure state %1").arg(objects.state));
    }
    QStringList scripts;
    for (const std::string& script : objects.stage.scripts) {
        scripts << QString::fromStdString(script);
    }
    stage->setToolTip(1, QStringLiteral("The scripts of the stage checked in the Map panel, laid in this order: %1")
                             .arg(scripts.join(QStringLiteral(", "))));
}

/// The states the template of a structure piece or a destructible prop lists,
/// state n being entry 40 + n of its field 70: the model link of each, the one
/// the view shows marked. A prop whose list links nothing lists none. The row
/// Stage stands first, for every piece the stage sets whatever its list: the
/// states below it fill the height of the dock.
void addStateRows(const EntityView& view)
{
    const map::ObjectTemplate* tpl = view.tpl;
    const render::MapObjects& objects = view.scene.objects;
    const bool listed = tpl != nullptr && map::listsStates(*tpl);
    if (listed || objects.stage.find(view.entity.id) != nullptr) {
        addStageRow(view, objects);
    }
    if (!listed) {
        return;
    }
    const std::optional<int> shown = objects.shownState(view.entity);
    auto* states = entityRow(view.tree, QStringLiteral("States"),
                             shown ? QStringLiteral("state %1 shown").arg(*shown)
                                   : QStringLiteral("none given: the model of the template"));
    states->setToolTip(1, QStringLiteral("The states field 70 of the template lists, each with the model its link "
                                         "names; the one shown is marked: the one the Stage of the Map panel gives "
                                         "the piece, else the Structure state for a structure piece; a destructible "
                                         "prop keeps the model of its template (field 31) until the Stage gives it "
                                         "a state. A link without a chunk leaves the model of the template (field "
                                         "50 or 31), and the stand-in of the tower draws nothing"));
    for (size_t n = 0; n < tpl->states.size(); ++n) {
        const map::TemplateState& link = tpl->states[n];
        const QString name = QString::fromStdString(link.name);
        const QString text = !link.chunk.empty()  ? name
                             : !link.name.empty() ? QStringLiteral("%1 (a name alone)").arg(name)
                                                  : QStringLiteral("none");
        const bool current = shown && static_cast<int>(n) == *shown;
        auto* state =
            new QTreeWidgetItem(states, {current ? QStringLiteral("%1 shown").arg(n) : QString::number(n), text});
        const std::string model = map::stateModel(*tpl, static_cast<int>(n));
        state->setToolTip(1, model.empty() ? QStringLiteral("draws nothing")
                                           : QStringLiteral("draws %1").arg(QString::fromStdString(model)));
        if (current) {
            QFont bold = state->font(0);
            bold.setBold(true);
            state->setFont(0, bold);
            state->setFont(1, bold);
        }
    }
    states->setExpanded(true);
}

/// The rotation, its angles and the quarter turns of a structure piece, edited
/// as field 21 (typed as angles) or field 61.
void addRotationRows(const EntityView& view)
{
    const map::Entity& entity = view.entity;
    const auto row = [&view](const QString& key, const QString& value) { return entityRow(view.tree, key, value); };
    const QString quaternion = QStringLiteral("%1, %2, %3, %4")
                                   .arg(entity.rotation.x, 0, 'f', 4)
                                   .arg(entity.rotation.y, 0, 'f', 4)
                                   .arg(entity.rotation.z, 0, 'f', 4)
                                   .arg(entity.rotation.w, 0, 'f', 4);
    // a structure piece turns in the game by its quarter turns about y, field
    // 61; one without field 21 is shown turned as 61 says
    const bool piece = entity.family() == map::EntityFamily::Structure && entity.quarterTurns >= 0;
    QTreeWidgetItem* rotation = row(QStringLiteral("Rotation"),
                                    entity.rotationPresent     ? quaternion
                                    : entity.rotationFromTurns ? QStringLiteral("%1 (from field 61)").arg(quaternion)
                                                               : QStringLiteral("none"));
    QTreeWidgetItem* angles = row(QStringLiteral("Angles"), eulerText(entity.rotation));
    const QString anglesMeaning =
        QStringLiteral("Yaw about y, pitch about x, roll about z, in degrees: the stored quaternion turns the model by "
                       "the roll first, then the pitch, then the yaw, each about the world axes");
    angles->setToolTip(0, anglesMeaning);
    QTreeWidgetItem* turns = nullptr;
    if (piece) {
        turns = row(
            QStringLiteral("Quarter turns"),
            QStringLiteral("%1 (field 61, %2 degrees about y)").arg(entity.quarterTurns).arg(entity.quarterTurns * 90));
        turns->setToolTip(0, QStringLiteral("The quarter turns about y the game turns a structure piece by, about its "
                                            "position, the corner of its block"));
    }
    if (view.target) {
        // a record without field 21 gets one from the edit, put in where the
        // records of its family store it; a structure piece gets its quarter
        // turns instead
        const QString how =
            piece ? QStringLiteral("\nA structure piece turns by whole quarter turns about y alone. Double click or "
                                   "F2: type the yaw in degrees, a multiple of 90; Enter writes it as field 61%1")
                        .arg(entity.rotationPresent ? QStringLiteral(" and field 21") : QString())
            : entity.rotationPresent
                ? QStringLiteral("\nDouble click or F2: type yaw, pitch and roll in degrees; Enter applies them as "
                                 "one edit of field 21")
                : QStringLiteral("\nThe record carries no field 21 and stands unturned. Double click or F2: type "
                                 "yaw, pitch and roll in degrees; Enter puts field 21 into the record as one edit");
        makeEntityRowEditable(rotation, eulerEditText(entity.rotation), "21", true, *view.target, view.edits,
                              QStringLiteral("x, y, z, w as field 21 stores them") + how);
        makeEntityRowEditable(angles, eulerEditText(entity.rotation), "21", true, *view.target, view.edits,
                              anglesMeaning + how);
        if (turns != nullptr) {
            makeEntityRowEditable(turns, QString::number(entity.quarterTurns), "61", false, *view.target, view.edits,
                                  QStringLiteral("Field 61, 0 to 3\nDouble click or F2 to type another; field 21 "
                                                 "follows where the piece carries it"));
        }
    } else if (!entity.rotationPresent) {
        rotation->setToolTip(1, entity.rotationFromTurns
                                    ? QStringLiteral("The record carries no field 21: the piece stands turned by the "
                                                     "quarter turns of field 61")
                                    : QStringLiteral("The record carries no field 21: the entity stands unturned"));
    }
}

/// The seed of field 41, edited here, and the scale the hypothesis reads off
/// the template and the seed.
void addScaleRows(const EntityView& view)
{
    const map::Entity& entity = view.entity;
    const map::ObjectTemplate* tpl = view.tpl;
    const auto row = [&view](const QString& key, const QString& value) { return entityRow(view.tree, key, value); };
    QTreeWidgetItem* seed =
        row(QStringLiteral("Seed"), entity.seedPresent ? QString::number(entity.seed) : QStringLiteral("none"));
    if (view.target && entity.seedPresent) {
        makeEntityRowEditable(seed, QString::number(entity.seed), "41", false, *view.target, view.edits,
                              QStringLiteral("The seed byte of field 41, 0 to 255, which the scale below is read from "
                                             "(hypothesis)\nDouble click or F2 to type another; the map is read again "
                                             "with the new scale"));
    } else if (!entity.seedPresent) {
        seed->setToolTip(1, QStringLiteral("The record carries no field 41: there is no seed to edit, and the model "
                                           "stands at its plain size"));
    }

    // the scale is not stored: the hypothesis reads it off the range of the
    // template and the seed, which is what the scene was built with
    QString scale = QStringLiteral("1.000");
    QString scaleTip = QStringLiteral("No template: the model, or the marker, stands at its plain size");
    if (tpl != nullptr && tpl->scaleMax > tpl->scaleMin) {
        const float value = render::instanceScale(*tpl, entity);
        if (entity.seedPresent) {
            scale = QStringLiteral("%1 = %2 + (%3 - %2) * %4 / 255, hypothesis")
                        .arg(value, 0, 'f', 3)
                        .arg(tpl->scaleMin, 0, 'g', 4)
                        .arg(tpl->scaleMax, 0, 'g', 4)
                        .arg(entity.seed);
        } else {
            scale = QStringLiteral("%1, no seed: the plain size within %2 .. %3, hypothesis")
                        .arg(value, 0, 'f', 3)
                        .arg(tpl->scaleMin, 0, 'g', 4)
                        .arg(tpl->scaleMax, 0, 'g', 4);
        }
        scaleTip = QStringLiteral("The scale of an entity is not stored. Hypothesis: the template's range (fields "
                                  "36 and 37) is sampled by the seed byte, min + (max - min) * seed / 255; an "
                                  "entity without a seed stands at its plain size held within the range");
    } else if (tpl != nullptr) {
        scale = QStringLiteral("1.000 (the template stores no range)");
        scaleTip = QStringLiteral("The template carries no scale range (fields 36 and 37 equal), so the seed changes "
                                  "nothing (hypothesis)");
    }
    QTreeWidgetItem* scaleRow = row(QStringLiteral("Scale"), scale);
    scaleRow->setToolTip(0, scaleTip);
    scaleRow->setToolTip(1, scale + QLatin1Char('\n') + scaleTip);
}

/// The entities of the map field 42 and the link of the entity name: the
/// target of a spawner, the spawn group or the next point of a path.
void addLinkRows(const EntityView& view)
{
    const map::Entity& entity = view.entity;
    const map::Map& file = view.file;
    const auto row = [&view](const QString& key, const QString& value) { return entityRow(view.tree, key, value); };
    // the entity an id of this map names, written the way the map knows it:
    // a logic entity by its display name, a placed one by its script name,
    // and the bare id when it carries neither
    const auto namedEntity = [&file](u32 id) {
        for (const map::EntityGroup& group : file.groups) {
            for (const map::Entity& other : group.entities) {
                if (other.id != id) {
                    continue;
                }
                const std::string& name = !other.displayName.empty() ? other.displayName : other.scriptName;
                if (name.empty()) {
                    return QStringLiteral("%1").arg(id);
                }
                return QStringLiteral("%1 (%2)").arg(QString::fromStdString(name)).arg(id);
            }
        }
        return QStringLiteral("%1 (not in the map)").arg(id);
    };
    if (entity.targetId != 0) {
        // spawners alone carry field 42 as an id, and it always names another
        // entity of the same map: the side, squad or script agent the spawner
        // belongs to, which stands nowhere, so the line of the links layer
        // cannot reach it and the name stands here instead
        row(QStringLiteral("Target"), namedEntity(entity.targetId));
    }
    if (entity.linkId != 0) {
        const map::SpawnGroup* spawn = nullptr;
        for (const map::SpawnGroup& group : file.spawnGroups) {
            if (group.id == entity.linkId) {
                spawn = &group;
                break;
            }
        }
        if (spawn != nullptr) {
            row(QStringLiteral("Spawn group"),
                QStringLiteral("%1, %2 points").arg(QString::fromStdString(spawn->name)).arg(spawn->points.size()));
        } else {
            // a waypoint marker names the next point of its path this way
            row(QStringLiteral("Next"), namedEntity(entity.linkId));
        }
    }
}

/// The light block, the environment zone and the script name of the entity.
void addLightAndZoneRows(const EntityView& view)
{
    const map::Entity& entity = view.entity;
    const render::MapScene& scene = view.scene;
    const auto row = [&view](const QString& key, const QString& value) { return entityRow(view.tree, key, value); };
    if (entity.hasLight) {
        // the light block of field 3080: colour bytes as stored, the radius,
        // the falloff the flag picks and the effect the type number names
        const map::PointLight& light = entity.light;
        const char* effect = light.effect == map::LightEffect::Flicker ? "flicker"
                             : light.effect == map::LightEffect::Fade  ? "fade"
                                                                       : "none";
        row(QStringLiteral("Light"), QStringLiteral("colour %1 %2 %3, radius %4, %5 falloff, %6 above")
                                         .arg(light.color & 0xFF)
                                         .arg((light.color >> 8) & 0xFF)
                                         .arg((light.color >> 16) & 0xFF)
                                         .arg(QString::number(light.radius, 'f', 1))
                                         .arg(light.quadratic ? QStringLiteral("quadratic") : QStringLiteral("linear"))
                                         .arg(QString::number(light.offset.y, 'f', 1)));
        row(QStringLiteral("Light effect"), QStringLiteral("%1, speed %2, value %3")
                                                .arg(QLatin1String(effect))
                                                .arg(QString::number(light.effectSpeed, 'g', 4))
                                                .arg(QString::number(light.effectValue, 'g', 4)));
    }
    if (const render::MapZone* zone = render::findZone(scene.zones, entity.id)) {
        // an environment zone: the preset its template switches the map to
        // and the two radii, the entity's own or the ones of the preset
        row(QStringLiteral("Environment zone"),
            zone->presetFound ? QString::fromStdString(zone->presetName)
                              : QStringLiteral("preset %1 (not in the packs)").arg(zone->zone.environmentId));
        row(QStringLiteral("Zone range"),
            QStringLiteral("%1 .. %2 (%3)")
                .arg(QString::number(zone->zone.rangeStart, 'g', 5))
                .arg(QString::number(zone->zone.rangeEnd, 'g', 5))
                .arg(zone->zone.ownRange ? QStringLiteral("fields 63 and 64")
                                         : QStringLiteral("Range Start/End of the preset")));
    }
    row(QStringLiteral("Script"),
        entity.scriptName.empty() ? QStringLiteral("none") : QString::fromStdString(entity.scriptName));
}

} // namespace

void Inspector::showEntity()
{
    m_entity->clear();
    const map::Entity* entity = m_context.mapEntity();
    const render::MapPick* pick = m_context.mapPick();
    const std::shared_ptr<render::MapScene>& built = m_context.mapScene();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const bool shown = entity != nullptr && pick != nullptr && built && file;
    m_entityTitle->setVisible(shown);
    m_entity->setVisible(shown);
    showEmptyTitle();
    if (!shown) {
        showEntityScripts();
        return;
    }

    const QString name = QString::fromStdString(entity->displayName);
    m_entityTitle->setText(name.isEmpty() ? QStringLiteral("Entity %1").arg(entity->id)
                                          : QStringLiteral("Entity %1 - %2").arg(entity->id).arg(name));
    const std::shared_ptr<const Bytes>& bytes = m_context.mapBytes();
    const std::optional<AssetRef>& map = m_context.mapRef();
    std::optional<FieldTarget> target;
    if (bytes && map && entity->span.end <= bytes->size()) {
        target = FieldTarget{map->file, m_context.editKey(map->file), lab::EditLocator::ofEntity(entity->id)};
    }
    const EntityView view{m_entity, *entity, *pick, *built, *file, m_context.mapTemplate(), target, m_context.edits()};
    addIdentityRows(view, m_context);
    addStateRows(view);
    addPivotRow(view);
    // the rotation and the seed are edited here as well, as one request on
    // field 21 (typed as angles) and on field 41
    addRotationRows(view);
    addScaleRows(view);
    addLinkRows(view);
    addLightAndZoneRows(view);

    // the record itself, field by field: what the rows above are read from,
    // and where a value is edited
    if (target) {
        auto* fields = new QTreeWidgetItem(m_entity, {QStringLiteral("Fields"), QString()});
        fields->setToolTip(0, QStringLiteral("The fields of the entity record; a value the schema types as a number, "
                                             "a vector, a string or a colour is edited with a double click or F2"));
        addFieldRows(fields, ByteSpan(*bytes), entity->span, lab::classSchema(entity->flag, lab::Scope::Map), &*target,
                     m_context.edits());
        fields->setExpanded(true);
        revealLastEdit(m_entity);
    }
    showEntityScripts();
}

void Inspector::showEntityScripts()
{
    m_scripts->clear();
    m_calls->clear();
    const map::Entity* entity = m_context.mapEntity();
    const std::shared_ptr<const map::MapScriptIndex>& index = m_context.mapScripts();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const std::shared_ptr<render::MapScene>& scene = m_context.mapScene();
    const bool shown = entity != nullptr && index && file;
    m_scriptsTitle->setVisible(shown);
    m_scripts->setVisible(shown);
    m_callsTitle->setVisible(shown && scene != nullptr);
    m_calls->setVisible(shown && scene != nullptr);
    if (!shown) {
        return;
    }
    // the link is the name in a string constant, so an entity carrying no
    // name is named by nothing
    const std::vector<size_t> scripts = index->scriptsOf(*entity);
    for (const size_t script : scripts) {
        if (script < file->scripts.size()) {
            m_scripts->addItem(QString::fromStdString(file->scripts[script].name));
        }
    }
    m_scriptsTitle->setText(
        QStringLiteral("Scripts naming it (%1 of %2)").arg(scripts.size()).arg(index->scriptCount()));
    if (scene == nullptr) {
        return;
    }
    // the calls that name the entity in an argument, and the ones whose
    // arrow starts here because the script hangs on this entity
    const std::vector<size_t> named = map::callsOf(scene->calls, entity->id);
    for (const size_t call : named) {
        const map::ScriptCall& site = scene->calls.calls[call];
        const QString script =
            site.script < file->scripts.size() ? QString::fromStdString(file->scripts[site.script].name) : QString();
        auto* item = new QListWidgetItem(
            QStringLiteral("%1: %2").arg(script, QString::fromStdString(script::callText(site.site))));
        item->setData(Qt::UserRole, script);
        m_calls->addItem(item);
    }
    m_callsTitle->setText(QStringLiteral("Script calls (%1 of %2)").arg(named.size()).arg(scene->calls.calls.size()));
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
        // what the record carries beside the geometry: the triangle hierarchy
        // of element 15, the volumes of field 50 and the local nodes of element 13
        QString hierarchy;
        if (part.mesh) {
            QStringList pieces;
            if (!part.mesh->bvh.empty()) {
                pieces << QStringLiteral("bvh %1 nodes, depth %2")
                              .arg(part.mesh->bvh.nodes.size())
                              .arg(part.mesh->bvh.depth());
            }
            if (!part.mesh->boxes.empty()) {
                pieces << QStringLiteral("%1 volumes").arg(part.mesh->boxes.size());
            }
            if (!part.mesh->localNodes.empty()) {
                pieces << QStringLiteral("%1 local nodes").arg(part.mesh->localNodes.size());
            }
            hierarchy = pieces.join(QStringLiteral(", "));
        }
        auto* item = new QTreeWidgetItem(m_parts, {label, part.drawable ? QString::number(part.vertexCount) : QString(),
                                                   part.drawable ? QString::number(part.triangleCount) : QString(),
                                                   QString::fromStdString(part.materialChunk), hierarchy});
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
    m_setSlot->setVisible(open != nullptr);
    if (!open) {
        return;
    }
    if (m_wantedSlot) {
        // after the rows are on screen, as a click on the button would come
        QTimer::singleShot(0, this, [this, wanted = *std::exchange(m_wantedSlot, std::nullopt)]() { setSlot(wanted); });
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

void Inspector::openMapScript(const QString& name)
{
    if (const std::optional<AssetRef>& map = m_context.mapRef()) {
        m_context.openScript(AppContext::scriptRef(map->file, name.toStdString()), TabUse::Step);
    }
}

void Inspector::addMaterialSection(QVBoxLayout& layout)
{
    // the slot rows are as tall as their thumbnails, so this list needs the
    // room the property tree gets
    layout.addWidget(m_material, 2);
    m_setSlot = new QPushButton(QStringLiteral("Set a slot..."));
    m_setSlot->setToolTip(QStringLiteral("Points a slot of this material at a texture of its pack or of a system pack, "
                                         "a step of the edit session of its pack"));
    m_setSlot->setVisible(false);
    layout.addWidget(m_setSlot);
    connect(m_setSlot, &QPushButton::clicked, this, [this]() { setSlot(std::nullopt); });
}

void Inspector::applyMaterialSwitch(const QString& settings)
{
    Result<MaterialSwitch> wanted = readMaterialSwitch(settings.toStdString());
    if (!wanted) {
        log::warning("app", "{}", wanted.error().message);
        return;
    }
    if (m_context.material()) {
        setSlot(*wanted);
        return;
    }
    m_wantedSlot = *wanted;
}

std::vector<SlotChoice> Inspector::materialChoices() const
{
    const std::shared_ptr<const AppContext::OpenMaterial>& open = m_context.material();
    const std::optional<project::ProjectFile>& project = m_context.project();
    if (!open || !project) {
        return {};
    }
    std::optional<container::Pack> edited;
    if (const EditSessions::Session session = m_context.editSession(open->ref.file)) {
        Result<container::Pack> pack =
            container::Pack::fromMemory(Bytes(session->bytes().begin(), session->bytes().end()));
        edited = pack ? std::optional<container::Pack>(std::move(*pack)) : std::nullopt;
    }
    const Result<std::shared_ptr<const container::Pack>> installed =
        m_context.packs().open(project->gameRoot / open->ref.file);
    const container::Pack* own = edited ? &*edited : installed ? installed->get() : nullptr;
    if (own == nullptr) {
        return {};
    }
    std::vector<std::shared_ptr<const container::Pack>> held;
    std::vector<std::pair<std::string, const container::Pack*>> system;
    for (const char* relative :
         {"Resources/System.psp", "Resources/System Content1.prp", "Resources/System Content2.prp"}) {
        const Result<std::shared_ptr<const container::Pack>> pack =
            m_context.packs().open(project->gameRoot / relative);
        if (pack) {
            held.push_back(*pack);
            system.emplace_back(relative, pack->get());
        }
    }
    return slotChoices(*own, system);
}

void Inspector::setSlot(const std::optional<MaterialSwitch>& wanted)
{
    const std::shared_ptr<const AppContext::OpenMaterial>& open = m_context.material();
    if (!open) {
        return;
    }
    std::vector<std::pair<lab::MaterialSlot, std::string>> rows;
    for (const lab::MaterialSlot& slot : lab::slotsOfClass(open->material.shaderClass)) {
        const geometry::TextureSlot* stored = open->material.slot(slot.field);
        rows.emplace_back(slot, stored ? str::format("{} {}", stored->chunk, stored->name) : std::string("empty"));
    }
    std::vector<SlotChoice> choices = materialChoices();
    SlotDialog dialog(open->material.shaderClass, std::move(rows), choices, this);
    Result<lab::MaterialSlot> asked = wanted ? lab::slotOfWord(open->material.shaderClass, wanted->slot)
                                             : Result<lab::MaterialSlot>(Error("no slot asked"));
    if (wanted && !asked) {
        log::warning("app", "--material: {}", asked.error().message);
    }
    const SlotChoice* named = wanted ? choiceNamed(choices, wanted->texture) : nullptr;
    if (asked) {
        dialog.preselect(asked->field, named);
    }
    const bool confirmed = wanted && wanted->confirm && asked && named != nullptr;
    if (!confirmed && dialog.exec() != QDialog::Accepted) {
        return;
    }
    const std::optional<lab::MaterialSlot> slot = confirmed ? std::optional(*asked) : dialog.slot();
    const SlotChoice* choice = confirmed ? named : dialog.choice();
    if (!slot || choice == nullptr) {
        return;
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Slot;
    request.locator = lab::EditLocator::record(open->material.chunk);
    request.field = std::to_string(slot->field);
    request.slotTexture = choice->texture;
    m_context.applyEdit(open->ref.file, std::move(request));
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
    m_context.openAssetAs(open->slotRefs[static_cast<size_t>(slot)], TabUse::Step);
}

QTreeWidgetItem* Inspector::addRow(const QString& key, const QString& value, const QString& group)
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
    return item;
}

void Inspector::showEmptyTitle()
{
    // the tree of the asset part is hidden exactly while no asset is shown
    if (!m_tree->isHidden()) {
        return;
    }
    const bool other = !m_entity->isHidden() || !m_cutscene->isHidden();
    m_title->setText(other ? QStringLiteral("No asset selected") : QStringLiteral("Nothing selected"));
}

QString Inspector::title() const
{
    return m_title->text();
}

void Inspector::show(const project::AssetEntry* asset)
{
    m_tree->clear();
    // an empty tree would only take the room of the entity below it
    m_tree->setVisible(asset != nullptr);
    if (!asset) {
        showEmptyTitle();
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
        QTreeWidgetItem* offset = addRow(QStringLiteral("Offset"), QString::number(asset->offset), general);
        if (const EditSessions::Session session = m_context.editSession(asset->file)) {
            // the catalog offset holds for the file as installed; the edited
            // bytes keep the record wherever the edits before moved it
            if (const Result<container::AssetRecord> record = session->record(asset->chunk)) {
                // a record an edit added is not in the file as installed
                const project::Catalog* catalog = m_context.catalog();
                const bool installed = catalog != nullptr && catalog->find(catalog->refOf(*asset)) != nullptr;
                offset->setText(
                    1, installed ? QStringLiteral("%1 in the edited file (%2 as installed)")
                                       .arg(record->span.offset)
                                       .arg(asset->offset)
                                 : QStringLiteral("%1 in the edited file (added by an edit)").arg(record->span.offset));
                offset->setToolTip(1, offset->text(1));
            }
        }

        showStructure(*asset);
        if (asset->kind == AssetKind::Template) {
            showTemplateLinks(*asset);
        } else if (asset->kind == AssetKind::Action) {
            showActionSounds(*asset);
        }
    }
}

namespace {

/// The bytes a catalog entry is read from: the bytes of the session of its
/// pack, where the record is found by its chunk, or the pack as the window
/// shows it, where the record of the catalog entry is found again
/// (project::recordSpanIn). `owner` keeps them alive.
struct RecordView
{
    std::shared_ptr<const void> owner;
    ByteSpan bytes;
    container::AssetRecord record;
};

std::optional<RecordView> recordView(AppContext& context, const project::AssetEntry& asset)
{
    RecordView view;
    if (const EditSessions::Session session = context.editSession(asset.file)) {
        Result<container::AssetRecord> record = session->record(asset.chunk);
        if (!record) {
            return std::nullopt;
        }
        view.owner = session;
        view.bytes = session->bytes();
        view.record = std::move(*record);
        return view;
    }
    Result<std::shared_ptr<const container::Pack>> pack = context.packs().open(asset.file);
    if (!pack) {
        return std::nullopt;
    }
    // a pack the window shows with the pictures of a session may lay out
    // otherwise than the file the catalog read
    const Result<Span> found = project::recordSpanIn(**pack, asset);
    const Span span = found ? *found : Span{};
    const std::optional<container::Record> record =
        found ? container::parseRecord((*pack)->bytes(), span) : std::nullopt;
    if (!record) {
        return std::nullopt;
    }
    view.owner = *pack;
    view.bytes = (*pack)->bytes();
    view.record.record = *record;
    view.record.span = span;
    view.record.chunk = asset.chunk;
    view.record.name = asset.name;
    return view;
}

QString numberText(const effect::Field* field)
{
    if (field == nullptr || field->kind != effect::Field::Kind::Number) {
        return {};
    }
    const bool smallInt = field->asInt > -100000 && field->asInt < 100000;
    const bool plausibleFloat = std::isfinite(field->asFloat) && std::fabs(field->asFloat) < 1e6f &&
                                (field->asFloat == 0.0f || std::fabs(field->asFloat) > 1e-5f);
    if (!smallInt && plausibleFloat) {
        return QString::number(static_cast<double>(field->asFloat), 'g', 4);
    }
    return QString::number(field->asInt);
}

} // namespace

const project::AssetEntry* Inspector::namespaceEntry(u32 globalId, const std::filesystem::path& file)
{
    const project::Catalog* catalog = m_context.catalog();
    if (catalog == nullptr) {
        return nullptr;
    }
    if (m_namespaceIndexOf != catalog) {
        m_namespaceIndex.clear();
        for (const project::AssetEntry& entry : catalog->assets()) {
            if (entry.kind == AssetKind::Effect || entry.kind == AssetKind::Action) {
                m_namespaceIndex[entry.globalId].push_back(&entry);
            }
        }
        m_namespaceIndexOf = catalog;
    }
    const auto found = m_namespaceIndex.find(globalId);
    if (found == m_namespaceIndex.end()) {
        return nullptr;
    }
    for (const project::AssetEntry* entry : found->second) {
        if (entry->file == file) {
            return entry;
        }
    }
    return found->second.front();
}

void Inspector::showTemplateLinks(const project::AssetEntry& asset)
{
    const std::optional<RecordView> view = recordView(m_context, asset);
    if (!view) {
        return;
    }
    const container::AssetRecord* record = &view->record;
    const project::Catalog* catalog = m_context.catalog();
    const QString links = QStringLiteral("Links");
    for (const effect::EffectLink& link : effect::effectLinksOf(view->bytes, *record)) {
        QString key = QStringLiteral("field %1").arg(link.hostField);
        if (!link.bone.empty()) {
            key += QStringLiteral(" at %1").arg(QString::fromStdString(link.bone));
        }
        QString value = QStringLiteral("%1 %2").arg(link.sound ? QStringLiteral("action") : QStringLiteral("effect"),
                                                    QString::fromStdString(link.name));
        const project::AssetEntry* target = namespaceEntry(link.globalId, asset.file);
        if (target == nullptr) {
            value += QStringLiteral("  (id %1, not in the installation)").arg(link.globalId);
        } else {
            value += QStringLiteral("  (%1)").arg(QString::fromStdWString(target->file.filename().wstring()));
            if (target->name != link.name) {
                value += QStringLiteral(" now named %1").arg(QString::fromStdString(target->name));
            }
        }
        QTreeWidgetItem* row = addRow(key, value, links);
        if (target != nullptr && catalog != nullptr && row != nullptr) {
            row->setData(0, Qt::UserRole, QString::fromStdString(catalog->refOf(*target).toString()));
            row->setToolTip(0, QStringLiteral("Click to open the record"));
        }
    }

    // the chase and guard behaviours of a character name a target priority
    // set of the system pack by id
    const std::vector<effect::PriorityLink> priorities = effect::priorityLinksOf(view->bytes, *record);
    if (priorities.empty() || !m_context.project()) {
        return;
    }
    std::optional<effect::TargetPriorities> sets;
    if (Result<std::shared_ptr<const container::Pack>> system =
            m_context.packs().open(m_context.project()->gameRoot / "Resources" / "System.psp")) {
        if (Result<effect::TargetPriorities> loaded = effect::loadTargetPriorities(**system)) {
            sets = std::move(*loaded);
        }
    }
    const QString group = QStringLiteral("Target priorities");
    for (const effect::PriorityLink& link : priorities) {
        const effect::TargetPrioritySet* set = sets ? sets->set(link.setId) : nullptr;
        QString value = set != nullptr ? QString::fromStdString(set->name)
                                       : QStringLiteral("set %1 (not in System.psp item 71)").arg(link.setId);
        if (set != nullptr) {
            const auto weight = [](const std::optional<i32>& w) {
                return w ? QString::number(*w) : QStringLiteral("-");
            };
            value += QStringLiteral("  brown %1, red %2, green %3, blue %4, others %5, overlord %6")
                         .arg(weight(set->brown), weight(set->red), weight(set->green), weight(set->blue),
                              weight(set->others), weight(set->overlord));
        }
        addRow(QString::fromStdString(link.behaviourName), value, group);
    }
}

void Inspector::showActionSounds(const project::AssetEntry& asset)
{
    const std::optional<RecordView> view = recordView(m_context, asset);
    if (!view) {
        return;
    }
    const Result<effect::Action> action = effect::parseAction(view->bytes, view->record);
    if (!action) {
        return;
    }
    const project::Catalog* catalog = m_context.catalog();
    const QString sounds = QStringLiteral("Sounds");
    QString summary = QStringLiteral("%1 events, next id %2").arg(action->events.size()).arg(action->nextEventId);
    if (action->maxSimultaneous) {
        summary += QStringLiteral(", max simultaneous %1").arg(*action->maxSimultaneous);
    }
    if (action->nextDelay) {
        summary += QStringLiteral(", next delay %1 s").arg(static_cast<double>(*action->nextDelay));
        if (action->nextDelaySpread) {
            summary += QStringLiteral(" +- %1").arg(static_cast<double>(*action->nextDelaySpread));
        }
    }
    addRow(QStringLiteral("Action"), summary, sounds);
    AssetRef packRef = catalog != nullptr ? catalog->refOf(asset) : AssetRef{};
    for (const effect::Event& event : action->events) {
        QString value = QString::fromStdString(event.soundName);
        if (!event.soundChunk.empty()) {
            value += QStringLiteral("  %1").arg(QString::fromStdString(event.soundChunk));
        }
        QStringList numbers;
        if (const QString volume = numberText(event.field(63)); !volume.isEmpty()) {
            numbers << QStringLiteral("volume %1").arg(volume);
        }
        if (const QString frequency = numberText(event.field(61)); !frequency.isEmpty() && frequency != "-1") {
            QString text = QStringLiteral("frequency %1").arg(frequency);
            if (const QString spread = numberText(event.field(62)); !spread.isEmpty()) {
                text += QStringLiteral(" +- %1").arg(spread);
            }
            numbers << text;
        }
        const QString near = numberText(event.field(65));
        const QString far = numberText(event.field(66));
        if (!near.isEmpty() && !far.isEmpty()) {
            numbers << QStringLiteral("distance %1..%2").arg(near, far);
        }
        if (!numbers.isEmpty()) {
            value += QStringLiteral("  (%1)").arg(numbers.join(QStringLiteral(", ")));
        }
        QTreeWidgetItem* row =
            addRow(QStringLiteral("event %1 %2").arg(event.id).arg(QString::fromStdString(event.name)), value, sounds);
        // the sound record lies in the main list of the same pack on most actions
        if (catalog != nullptr && row != nullptr && !event.soundChunk.empty()) {
            AssetRef soundRef = packRef;
            soundRef.kind = AssetKind::Sound;
            soundRef.chunk = event.soundChunk;
            soundRef.name = event.soundName;
            if (catalog->find(soundRef) != nullptr) {
                row->setData(0, Qt::UserRole, QString::fromStdString(soundRef.toString()));
                row->setToolTip(0, QStringLiteral("Click to open the sound"));
            }
        }
    }
}

void Inspector::showStructure(const project::AssetEntry& asset)
{
    const std::optional<RecordView> view = recordView(m_context, asset);
    const QString structure = QStringLiteral("Structure");
    if (!view) {
        // an edit renamed the chunk the catalog knows the record by
        addRow(QStringLiteral("Record"), QStringLiteral("not in the edited file under this chunk"), structure);
        return;
    }
    container::TreeLimits limits;
    limits.maxDepth = 0;
    const container::Node root = container::buildTree(view->bytes, view->record.span, limits);
    const lab::ClassSchema* schema = lab::classSchema(asset.flag);

    QTreeWidgetItem* head = addRow(QStringLiteral("Record"), QString::fromStdString(root.preview), structure);
    if (schema && head) {
        head->setToolTip(0, QString::fromUtf8(schema->summary.data(), static_cast<int>(schema->summary.size())));
    }
    if (head == nullptr || head->parent() == nullptr) {
        return;
    }
    FieldTarget target;
    target.file = asset.file;
    target.key = m_context.editKey(asset.file);
    target.locator = lab::EditLocator::record(asset.chunk);
    addFieldRows(head->parent(), view->bytes, view->record.span, schema, &target, m_context.edits());
    revealLastEdit(m_tree);
}

void Inspector::revealLastEdit(QTreeWidget* tree)
{
    if (m_lastEditLocator.isEmpty()) {
        return;
    }
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
        QTreeWidgetItem* item = *it;
        if (item->data(1, kLocatorRole).toString() == m_lastEditLocator &&
            item->data(1, kFieldPathRole).toString() == m_lastEditField) {
            tree->scrollToItem(item);
            return;
        }
    }
}

} // namespace th::app
