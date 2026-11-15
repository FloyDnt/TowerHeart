#include "outliner_panel.hpp"

#include "map_panel.hpp"
#include "src/app_context.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>
#include <th/map/template_index.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/map_zones.hpp>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPalette>
#include <QScopedValueRollback>
#include <QSet>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <unordered_set>

namespace th::app {

namespace {

// The internal id of an index says where its parent stands in the view: 0 for
// a top row, the place of its top row plus one for a row under a top row, and
// the places of both above it for a row two levels down.
constexpr quintptr kGrandchild = quintptr(1) << 40;
constexpr quintptr kSlot = 0xFFFFF;

quintptr childId(size_t top)
{
    return static_cast<quintptr>(top) + 1;
}

quintptr grandchildId(size_t top, size_t child)
{
    return kGrandchild | ((static_cast<quintptr>(top) + 1) << 20) | (static_cast<quintptr>(child) + 1);
}

size_t topOf(quintptr id)
{
    return (id & kGrandchild) != 0 ? static_cast<size_t>(((id >> 20) & kSlot) - 1) : static_cast<size_t>(id - 1);
}

size_t childOf(quintptr id)
{
    return static_cast<size_t>((id & kSlot) - 1);
}

/// The place of the view node standing for tree row `row` among `nodes`,
/// which are in the order of the tree.
std::vector<OutlinerViewNode>::const_iterator findNode(const std::vector<OutlinerViewNode>& nodes, size_t row)
{
    const auto found = std::lower_bound(nodes.begin(), nodes.end(), row,
                                        [](const OutlinerViewNode& node, size_t want) { return node.row < want; });
    return found != nodes.end() && found->row == row ? found : nodes.end();
}

std::vector<OutlinerViewNode>::iterator findNode(std::vector<OutlinerViewNode>& nodes, size_t row)
{
    const auto found = std::lower_bound(nodes.begin(), nodes.end(), row,
                                        [](const OutlinerViewNode& node, size_t want) { return node.row < want; });
    return found != nodes.end() && found->row == row ? found : nodes.end();
}

/// Whether two sections hold the same rows, so a step that left the layer
/// as it was leaves its rows (and their expanded state) alone.
bool sameRows(const OutlinerRow& a, const OutlinerRow& b)
{
    if (a.children.size() != b.children.size() || a.name != b.name || a.detail != b.detail || a.id != b.id) {
        return false;
    }
    for (size_t i = 0; i < a.children.size(); ++i) {
        if (!sameRows(a.children[i], b.children[i])) {
            return false;
        }
    }
    return true;
}

QString counted(size_t count)
{
    return QString::fromStdString(str::groupDigits(count));
}

QString milliseconds(qint64 nanoseconds)
{
    return QString::number(static_cast<double>(nanoseconds) / 1.0e6, 'f', 1);
}

/// The delegate of the rows, which says where it draws the check box of one.
class OutlinerDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    /// Whether `point` falls on the check box of `index` laid out in
    /// `option`: the rect by which the delegate switches the box.
    [[nodiscard]] bool onCheckBox(QStyleOptionViewItem option, const QModelIndex& index, const QPoint& point) const
    {
        initStyleOption(&option, index);
        if (!option.features.testFlag(QStyleOptionViewItem::HasCheckIndicator)) {
            return false;
        }
        const QWidget* widget = option.widget;
        const QStyle* style = widget != nullptr ? widget->style() : QApplication::style();
        return style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &option, widget).contains(point);
    }
};

/// The tree under it moves the current row with the keys and the mouse as
/// any tree does, but never its selection: the selection of the map is the
/// one the rows show, set from the context, and a click asks the context
/// for a change of it.
class OutlinerTreeView final : public QTreeView
{
public:
    OutlinerTreeView() : m_delegate(new OutlinerDelegate(this)) { setItemDelegate(m_delegate); }

    /// The current row moved by a key that walks the rows.
    std::function<void(const QModelIndex&)> keyMoved;

    /// Whether the mouse event the view is handling fell on the check box of
    /// a row: the click and the double click it makes belong to the box.
    [[nodiscard]] bool onCheckBox() const { return m_onCheckBox; }

protected:
    // QAbstractItemView emits clicked() after the delegate has switched the
    // box in the same release, and doubleClicked() for a double click on it
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        m_onCheckBox = hitsCheckBox(event->position().toPoint());
        QTreeView::mouseReleaseEvent(event);
        m_onCheckBox = false;
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        m_onCheckBox = hitsCheckBox(event->position().toPoint());
        QTreeView::mouseDoubleClickEvent(event);
        m_onCheckBox = false;
    }

    QItemSelectionModel::SelectionFlags selectionCommand(const QModelIndex&, const QEvent*) const override
    {
        return QItemSelectionModel::NoUpdate;
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        const QModelIndex before = currentIndex();
        QTreeView::keyPressEvent(event);
        const int key = event->key();
        const bool walk = key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp ||
                          key == Qt::Key_PageDown || key == Qt::Key_Home || key == Qt::Key_End;
        if (walk && currentIndex().isValid() && currentIndex() != before && keyMoved) {
            keyMoved(currentIndex());
        }
    }

private:
    /// Whether `point` falls on the check box of the row under it, laid out
    /// with the option the view hands the delegate a mouse event with.
    [[nodiscard]] bool hitsCheckBox(const QPoint& point) const
    {
        const QModelIndex index = indexAt(point);
        if (!index.isValid()) {
            return false;
        }
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = visualRect(index);
        return m_delegate->onCheckBox(option, index, point);
    }

    OutlinerDelegate* m_delegate = nullptr;
    bool m_onCheckBox = false;
};

} // namespace

// -------------------------------------------------------------- OutlinerModel

OutlinerModel::OutlinerModel(QObject* parent) : QAbstractItemModel(parent) {}

void OutlinerModel::setTree(OutlinerTree tree, std::vector<OutlinerViewNode> view)
{
    beginResetModel();
    m_tree = std::move(tree);
    m_view = std::move(view);
    indexSections();
    endResetModel();
}

void OutlinerModel::setView(std::vector<OutlinerViewNode> view)
{
    beginResetModel();
    m_view = std::move(view);
    endResetModel();
}

void OutlinerModel::setFilter(const render::MapFilter& filter)
{
    m_filter = filter;
    refreshAll();
}

void OutlinerModel::indexSections()
{
    m_sectionPlaces.clear();
    for (size_t r = m_tree.groupCount; r < m_tree.rows.size(); ++r) {
        const OutlinerRow& section = m_tree.rows[r];
        if (section.section != OutlinerSection::Lights && section.section != OutlinerSection::Zones) {
            continue;
        }
        for (size_t c = 0; c < section.children.size(); ++c) {
            m_sectionPlaces[section.children[c].id].emplace_back(static_cast<u32>(r), static_cast<u32>(c));
        }
    }
}

void OutlinerModel::refreshAll()
{
    if (m_view.empty()) {
        return;
    }
    const QList<int> roles{Qt::CheckStateRole, Qt::ForegroundRole};
    emit dataChanged(index(0, 0), index(static_cast<int>(m_view.size()) - 1, 1), roles);
    for (size_t t = 0; t < m_view.size(); ++t) {
        const size_t count = m_view[t].children.size();
        if (count == 0) {
            continue;
        }
        const QModelIndex parent = createIndex(static_cast<int>(t), 0, quintptr(0));
        emit dataChanged(index(0, 0, parent), index(static_cast<int>(count) - 1, 1, parent), roles);
    }
}

void OutlinerModel::applyChanges(std::span<const OutlinerGroupChange> changes, const OutlinerQuery& query)
{
    for (const OutlinerGroupChange& change : changes) {
        if (change.group >= m_tree.groupCount) {
            continue;
        }
        const auto top = findNode(m_view, change.group);
        OutlinerViewNode* node = top != m_view.end() ? &*top : nullptr;
        const int topRow = node != nullptr ? static_cast<int>(top - m_view.begin()) : -1;
        const QModelIndex parent = node != nullptr ? createIndex(topRow, 0, quintptr(0)) : QModelIndex();

        // the rows taken out leave the view one at a time, from the back, while
        // the tree still holds them
        if (node != nullptr) {
            for (auto removed = change.removed.rbegin(); removed != change.removed.rend(); ++removed) {
                const auto at = findNode(node->children, *removed);
                if (at == node->children.end()) {
                    continue;
                }
                const int row = static_cast<int>(at - node->children.begin());
                beginRemoveRows(parent, row, row);
                node->children.erase(at);
                endRemoveRows();
            }
        }
        // a view row keeps its entity: its place in the tree drops by the
        // rows taken out before it
        const size_t before = m_tree.rows[change.group].children.size();
        applyOutlinerChanges(m_tree, std::span(&change, 1));
        if (node == nullptr) {
            continue;
        }
        for (OutlinerViewNode& child : node->children) {
            const auto below = std::lower_bound(change.removed.begin(), change.removed.end(), child.row);
            child.row -= static_cast<u32>(below - change.removed.begin());
        }
        // the rows added stand at the end of the group
        const OutlinerRow& group = m_tree.rows[change.group];
        for (size_t k = before - change.removed.size(); k < group.children.size(); ++k) {
            if (!outlinerKeepsEntity(group, group.children[k], query)) {
                continue;
            }
            const int row = static_cast<int>(node->children.size());
            beginInsertRows(parent, row, row);
            node->children.push_back({static_cast<u32>(k), {}});
            endInsertRows();
        }
        const QModelIndex count = createIndex(topRow, 1, quintptr(0));
        emit dataChanged(count, count, {Qt::DisplayRole});
    }
}

bool OutlinerModel::replaceSections(std::vector<OutlinerRow> sections, const OutlinerQuery& query)
{
    const size_t first = m_tree.groupCount;
    if (sections.size() != m_tree.rows.size() - first) {
        return false;
    }
    for (size_t i = 0; i < sections.size(); ++i) {
        if (sections[i].section != m_tree.rows[first + i].section) {
            return false;
        }
    }
    for (size_t i = 0; i < sections.size(); ++i) {
        const size_t r = first + i;
        if (sameRows(sections[i], m_tree.rows[r])) {
            continue;
        }
        const std::optional<OutlinerViewNode> wanted = filterOutlinerRow(sections[i], r, query);
        const auto top = findNode(m_view, r);
        if ((top != m_view.end()) != wanted.has_value()) {
            // a top row would come or go and move the rows after it
            return false;
        }
        if (top == m_view.end()) {
            m_tree.rows[r] = std::move(sections[i]);
            continue;
        }
        const int topRow = static_cast<int>(top - m_view.begin());
        const QModelIndex parent = createIndex(topRow, 0, quintptr(0));
        if (!top->children.empty()) {
            beginRemoveRows(parent, 0, static_cast<int>(top->children.size()) - 1);
            top->children.clear();
            endRemoveRows();
        }
        m_tree.rows[r] = std::move(sections[i]);
        if (!wanted->children.empty()) {
            beginInsertRows(parent, 0, static_cast<int>(wanted->children.size()) - 1);
            top->children = wanted->children;
            endInsertRows();
        }
        const QModelIndex count = createIndex(topRow, 1, quintptr(0));
        emit dataChanged(count, count, {Qt::DisplayRole});
    }
    indexSections();
    return true;
}

const OutlinerRow* OutlinerModel::rowAt(const QModelIndex& index) const
{
    if (!index.isValid() || index.model() != this) {
        return nullptr;
    }
    const quintptr id = index.internalId();
    const size_t row = static_cast<size_t>(index.row());
    if (id == 0) {
        if (row >= m_view.size() || m_view[row].row >= m_tree.rows.size()) {
            return nullptr;
        }
        return &m_tree.rows[m_view[row].row];
    }
    const size_t top = topOf(id);
    if (top >= m_view.size() || m_view[top].row >= m_tree.rows.size()) {
        return nullptr;
    }
    const OutlinerViewNode& topNode = m_view[top];
    const OutlinerRow& topRow = m_tree.rows[topNode.row];
    if ((id & kGrandchild) == 0) {
        if (row >= topNode.children.size() || topNode.children[row].row >= topRow.children.size()) {
            return nullptr;
        }
        return &topRow.children[topNode.children[row].row];
    }
    const size_t child = childOf(id);
    if (child >= topNode.children.size() || topNode.children[child].row >= topRow.children.size()) {
        return nullptr;
    }
    const OutlinerViewNode& childNode = topNode.children[child];
    const OutlinerRow& childRow = topRow.children[childNode.row];
    if (row >= childNode.children.size() || childNode.children[row].row >= childRow.children.size()) {
        return nullptr;
    }
    return &childRow.children[childNode.children[row].row];
}

QModelIndex OutlinerModel::indexOfTop(size_t row) const
{
    const auto top = findNode(m_view, row);
    return top != m_view.end() ? createIndex(static_cast<int>(top - m_view.begin()), 0, quintptr(0)) : QModelIndex();
}

std::vector<QModelIndex> OutlinerModel::indexesOfEntity(u32 entityId) const
{
    std::vector<QModelIndex> out;
    const auto add = [this, &out](size_t topRow, size_t child) {
        const auto top = findNode(m_view, topRow);
        if (top == m_view.end()) {
            return;
        }
        const auto at = findNode(top->children, child);
        if (at != top->children.end()) {
            out.push_back(createIndex(static_cast<int>(at - top->children.begin()), 0,
                                      childId(static_cast<size_t>(top - m_view.begin()))));
        }
    };
    if (const std::optional<OutlinerPlace> place = m_tree.placeOf(entityId)) {
        add(place->group, place->child);
    }
    if (const auto found = m_sectionPlaces.find(entityId); found != m_sectionPlaces.end()) {
        for (const auto& [section, child] : found->second) {
            add(section, child);
        }
    }
    return out;
}

bool OutlinerModel::groupShown(size_t group) const
{
    return m_filter.showsGroup(static_cast<u32>(group));
}

bool OutlinerModel::familyShown(map::EntityFamily family) const
{
    return m_filter.showsFamily(family);
}

bool OutlinerModel::entityHidden(const OutlinerRow& row) const
{
    if (!m_filter.showsEntity(row.id) || !familyShown(row.family)) {
        return true;
    }
    const std::optional<OutlinerPlace> place = m_tree.placeOf(row.id);
    return place && !groupShown(place->group);
}

QIcon OutlinerModel::iconOf(const OutlinerRow& row) const
{
    // one swatch per colour, keyed by what picks the colour
    int key = -1;
    glm::vec4 color(0.0f);
    switch (row.kind) {
    case OutlinerKind::Entity:
        key = 1000 + static_cast<int>(row.family);
        color = render::familyColor(row.family);
        break;
    case OutlinerKind::SpawnGroup: key = 1; break;
    case OutlinerKind::Camera:
    case OutlinerKind::Cutscene: key = 2; break;
    case OutlinerKind::Section:
        switch (row.section) {
        case OutlinerSection::SpawnGroups: key = 1; break;
        case OutlinerSection::Cameras:
        case OutlinerSection::Cutscenes: key = 2; break;
        case OutlinerSection::Lights: key = 3; break;
        case OutlinerSection::Zones: key = 4; break;
        case OutlinerSection::Bodies: break;
        }
        break;
    case OutlinerKind::Group:
    case OutlinerKind::SpawnUnit:
    case OutlinerKind::Body: break;
    }
    if (key < 0) {
        return {};
    }
    if (const auto cached = m_icons.constFind(key); cached != m_icons.constEnd()) {
        return *cached;
    }
    switch (key) {
    case 1: color = render::spawnPointColor(); break;
    case 2: color = render::cameraColor(); break;
    case 3: color = render::pointLightColor(); break;
    case 4: color = render::zoneColor(); break;
    default: break;
    }
    const QIcon icon = colorSwatch(color);
    m_icons.insert(key, icon);
    return icon;
}

QModelIndex OutlinerModel::index(int row, int column, const QModelIndex& parent) const
{
    if (row < 0 || column < 0 || column > 1) {
        return {};
    }
    const size_t at = static_cast<size_t>(row);
    if (!parent.isValid()) {
        return at < m_view.size() ? createIndex(row, column, quintptr(0)) : QModelIndex();
    }
    if (parent.column() != 0) {
        return {};
    }
    const quintptr id = parent.internalId();
    if (id == 0) {
        const size_t top = static_cast<size_t>(parent.row());
        if (top >= m_view.size() || at >= m_view[top].children.size()) {
            return {};
        }
        return createIndex(row, column, childId(top));
    }
    if ((id & kGrandchild) != 0) {
        return {};
    }
    const size_t top = topOf(id);
    const size_t child = static_cast<size_t>(parent.row());
    if (top >= m_view.size() || child >= m_view[top].children.size() ||
        at >= m_view[top].children[child].children.size()) {
        return {};
    }
    return createIndex(row, column, grandchildId(top, child));
}

QModelIndex OutlinerModel::parent(const QModelIndex& child) const
{
    if (!child.isValid()) {
        return {};
    }
    const quintptr id = child.internalId();
    if (id == 0) {
        return {};
    }
    if ((id & kGrandchild) == 0) {
        return createIndex(static_cast<int>(topOf(id)), 0, quintptr(0));
    }
    return createIndex(static_cast<int>(childOf(id)), 0, childId(topOf(id)));
}

int OutlinerModel::rowCount(const QModelIndex& parent) const
{
    if (!parent.isValid()) {
        return static_cast<int>(m_view.size());
    }
    if (parent.column() != 0) {
        return 0;
    }
    const quintptr id = parent.internalId();
    const size_t row = static_cast<size_t>(parent.row());
    if (id == 0) {
        return row < m_view.size() ? static_cast<int>(m_view[row].children.size()) : 0;
    }
    if ((id & kGrandchild) != 0) {
        return 0;
    }
    const size_t top = topOf(id);
    if (top >= m_view.size() || row >= m_view[top].children.size()) {
        return 0;
    }
    return static_cast<int>(m_view[top].children[row].children.size());
}

int OutlinerModel::columnCount(const QModelIndex&) const
{
    return 2;
}

QVariant OutlinerModel::data(const QModelIndex& index, int role) const
{
    const OutlinerRow* row = rowAt(index);
    if (row == nullptr) {
        return {};
    }
    const bool first = index.column() == 0;
    switch (role) {
    case Qt::DisplayRole: return QString::fromStdString(first ? row->name : row->detail);
    case Qt::DecorationRole: return first ? QVariant(iconOf(*row)) : QVariant();
    case Qt::CheckStateRole:
        if (!first) {
            return {};
        }
        if (row->kind == OutlinerKind::Group) {
            return groupShown(row->index) ? Qt::Checked : Qt::Unchecked;
        }
        if (row->kind == OutlinerKind::Entity) {
            return m_filter.showsEntity(row->id) ? Qt::Checked : Qt::Unchecked;
        }
        return {};
    case Qt::ForegroundRole: {
        const bool dimmed = (row->kind == OutlinerKind::Group && !groupShown(row->index)) ||
                            (row->kind == OutlinerKind::Entity && entityHidden(*row));
        return dimmed ? QVariant(QGuiApplication::palette().brush(QPalette::Disabled, QPalette::Text)) : QVariant();
    }
    case Qt::ToolTipRole:
        switch (row->kind) {
        case OutlinerKind::Entity: {
            QString text =
                QStringLiteral("Entity %1, %2").arg(row->id).arg(QString::fromLatin1(render::familyLabel(row->family)));
            if (!row->detail.empty()) {
                text += QStringLiteral(", template %1").arg(QString::fromStdString(row->detail));
            }
            if (!row->placed) {
                text += QStringLiteral("\nStands nowhere: the record carries no position, so the viewport cannot "
                                       "select or show it");
            }
            text += QStringLiteral("\nThe check box hides it from the viewport (a view setting, not an edit)");
            return text;
        }
        case OutlinerKind::Group:
            return row->base ? QStringLiteral("BASE holds the static level and is always drawn")
                             : QStringLiteral("Object group of the map file. A click selects its entities; the check "
                                              "box draws or hides it, the same switch as in the Map panel");
        case OutlinerKind::SpawnGroup:
            return QStringLiteral("Spawn group %1: a click selects the entities that spawn it").arg(row->id);
        case OutlinerKind::Camera:
            return QStringLiteral("Camera %1: a click frames it in the viewport, a double click stands in it")
                .arg(row->id);
        case OutlinerKind::Cutscene: return QStringLiteral("A click frames the cameras it cuts between");
        case OutlinerKind::Body: return QStringLiteral("A click picks the body in the Cutscenes panel");
        case OutlinerKind::Section:
        case OutlinerKind::SpawnUnit: break;
        }
        return {};
    default: break;
    }
    return {};
}

bool OutlinerModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    const OutlinerRow* row = rowAt(index);
    if (row == nullptr || role != Qt::CheckStateRole || index.column() != 0) {
        return false;
    }
    // the box shows the switch, which comes back through setFilter(): a click
    // asks for the change and leaves the row as it is until then
    const bool on = value.toInt() == Qt::Checked;
    if (row->kind == OutlinerKind::Group) {
        emit groupCheckClicked(row->index, on);
        return true;
    }
    if (row->kind == OutlinerKind::Entity) {
        emit entityCheckClicked(row->id, on);
        return true;
    }
    return false;
}

Qt::ItemFlags OutlinerModel::flags(const QModelIndex& index) const
{
    const OutlinerRow* row = rowAt(index);
    if (row == nullptr) {
        return Qt::NoItemFlags;
    }
    Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    const bool checkable = (row->kind == OutlinerKind::Group && !row->base) || row->kind == OutlinerKind::Entity;
    if (index.column() == 0 && checkable) {
        flags |= Qt::ItemIsUserCheckable;
    }
    return flags;
}

QVariant OutlinerModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    return section == 0 ? QStringLiteral("Name") : QStringLiteral("Template");
}

// -------------------------------------------------------------- OutlinerPanel

OutlinerPanel::OutlinerPanel(AppContext& context, QWidget* parent) : QWidget(parent), m_context(context)
{
    m_placeholder = new QLabel(QStringLiteral("No map open"));
    m_placeholder->setObjectName(QStringLiteral("hint"));
    m_placeholder->setAlignment(Qt::AlignHCenter | Qt::AlignTop);

    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search names, templates, ids..."));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Narrow the tree to the entities whose name, template or id holds the "
                                        "text; a group whose name holds it keeps all its entities"));
    m_searchDelay = new QTimer(this);
    m_searchDelay->setSingleShot(true);
    m_searchDelay->setInterval(200);

    m_familyButton = new QToolButton;
    m_familyButton->setText(QStringLiteral("Families"));
    m_familyButton->setPopupMode(QToolButton::InstantPopup);
    m_familyButton->setToolTip(QStringLiteral("The entity families shown: the same switches as in the Map panel, "
                                              "for the viewport and the rows alike"));
    auto* families = new QMenu(m_familyButton);
    for (size_t i = 0; i < render::kEntityFamilies.size(); ++i) {
        const map::EntityFamily family = render::kEntityFamilies[i];
        QAction* action = families->addAction(colorSwatch(render::familyColor(family)),
                                              QString::fromLatin1(render::familyLabel(family)));
        action->setCheckable(true);
        action->setChecked(true);
        action->setToolTip(QStringLiteral("Show the entities of this family"));
        connect(action, &QAction::toggled, this, [this, i](bool on) {
            if (!m_loading) {
                emit familyShownChanged(i, on);
            }
        });
        m_familyActions.push_back(action);
    }
    m_familyButton->setMenu(families);

    m_selectedOnly = new QCheckBox(QStringLiteral("Selected only"));
    m_selectedOnly->setToolTip(QStringLiteral("List the selected entities of the map alone"));

    m_model = new OutlinerModel(this);
    auto* view = new OutlinerTreeView;
    m_view = view;
    m_view->setModel(m_model);
    m_view->setUniformRowHeights(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setAlternatingRowColors(true);
    m_view->header()->setStretchLastSection(true);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_view->setColumnWidth(0, 220);
    m_view->setToolTip(QStringLiteral("The map as a tree: a click selects (Ctrl toggles, Shift adds), a double "
                                      "click frames, the check boxes hide from the viewport"));

    m_counts = new QLabel;
    m_counts->setObjectName(QStringLiteral("hint"));
    m_counts->setWordWrap(true);

    // the search gets a line of its own: the dock is narrow beside the viewport
    auto* tools = new QHBoxLayout;
    tools->setContentsMargins(0, 0, 0, 0);
    tools->addWidget(m_familyButton);
    tools->addWidget(m_selectedOnly);
    tools->addStretch(1);

    auto* bodyLayout = new QVBoxLayout;
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(4);
    bodyLayout->addWidget(m_search);
    bodyLayout->addLayout(tools);
    bodyLayout->addWidget(m_view, 1);
    bodyLayout->addWidget(m_counts);
    m_body = new QWidget;
    m_body->setLayout(bodyLayout);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_placeholder);
    layout->addWidget(m_body, 1);

    connect(m_search, &QLineEdit::textChanged, m_searchDelay, qOverload<>(&QTimer::start));
    connect(m_searchDelay, &QTimer::timeout, this, [this]() {
        m_searchText = m_search->text();
        refilter();
    });
    connect(m_selectedOnly, &QCheckBox::toggled, this, [this](bool) { refilter(); });
    // a click on a check box hides or shows and nothing else: the selection
    // stays as it is
    connect(m_view, &QAbstractItemView::clicked, this, [this, view](const QModelIndex& index) {
        if (!view->onCheckBox()) {
            onClicked(index);
        }
    });
    connect(m_view, &QAbstractItemView::doubleClicked, this, [this, view](const QModelIndex& index) {
        if (!view->onCheckBox()) {
            onDoubleClicked(index);
        }
    });
    connect(m_view, &QWidget::customContextMenuRequested, this, &OutlinerPanel::showContextMenu);
    view->keyMoved = [this](const QModelIndex& index) {
        const OutlinerRow* row = m_model->rowAt(index);
        // a key walks entity to entity; a group row it passes over is not a
        // click that selects thousands
        if (row != nullptr && row->kind == OutlinerKind::Entity) {
            activateRow(*row, Qt::NoModifier);
        }
    };
    connect(m_model, &OutlinerModel::groupCheckClicked, this,
            [this](size_t group, bool on) { emit groupShownChanged(group, on); });
    connect(m_model, &OutlinerModel::entityCheckClicked, this, [this](u32 id, bool shown) {
        const std::vector<u32> one{id};
        setHidden(withHidden(m_filter.hiddenEntities, one, !shown));
    });

    connect(&m_context, &AppContext::mapOpened, this, [this](const QString&) { rebuild(false); });
    connect(&m_context, &AppContext::mapClosed, this, [this]() { rebuild(false); });
    connect(&m_context, &AppContext::projectClosed, this, [this]() { rebuild(false); });
    connect(&m_context, &AppContext::mapReloaded, this, [this]() { rebuild(true); });
    connect(&m_context, &AppContext::mapPatched, this, &OutlinerPanel::onMapPatched);
    connect(&m_context, &AppContext::mapEntitySelected, this, [this](unsigned) {
        if (m_selectedOnly->isChecked()) {
            refilter();
        } else {
            syncSelection();
        }
    });

    rebuild(false);
}

TemplateNames OutlinerPanel::templateNames() const
{
    const std::shared_ptr<const map::TemplateIndex> index = m_context.templateIndex();
    if (!index) {
        return {};
    }
    return [index](u32 id) {
        const map::ObjectTemplate* found = index->find(id);
        return found != nullptr ? found->name : std::string();
    };
}

std::vector<u32> OutlinerPanel::zoneEntities() const
{
    std::vector<u32> ids;
    if (const std::shared_ptr<render::MapScene>& scene = m_context.mapScene()) {
        for (const render::MapZone& entry : scene->zones) {
            ids.push_back(entry.zone.entityId);
        }
    }
    return ids;
}

OutlinerQuery OutlinerPanel::query() const
{
    OutlinerQuery out;
    out.text = m_searchText.toStdString();
    for (size_t i = 0; i < render::kEntityFamilies.size(); ++i) {
        if (!m_filter.families[i]) {
            out.hiddenFamilies.push_back(render::kEntityFamilies[i]);
        }
    }
    out.selectedOnly = m_selectedOnly->isChecked();
    if (out.selectedOnly) {
        out.selection = m_context.mapSelection();
        std::sort(out.selection.begin(), out.selection.end());
    }
    return out;
}

void OutlinerPanel::rebuild(bool keepState)
{
    const QStringList expanded = keepState ? expandedKeys() : QStringList();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const bool open = file != nullptr;
    m_placeholder->setVisible(!open);
    m_body->setVisible(open);
    if (!open) {
        m_model->setTree({}, {});
        updateCounts();
        return;
    }
    QElapsedTimer timer;
    timer.start();
    OutlinerTree tree = buildOutlinerTree(*file, templateNames(), zoneEntities());
    const qint64 rowsMade = timer.nsecsElapsed();
    const size_t groups = tree.groupCount;
    const size_t layers = tree.rows.size() - tree.groupCount;
    const size_t entities = tree.entityCount;
    std::vector<OutlinerViewNode> view = filterOutliner(tree, query());
    m_model->setTree(std::move(tree), std::move(view));
    m_model->setFilter(m_filter);
    expandKeys(expanded);
    if (!m_searchText.isEmpty()) {
        m_view->expandToDepth(0);
    }
    syncSelection();
    updateCounts();
    log::info("app", "outliner: {} entities in {} groups and {} layers, rows made in {} ms, tree filled in {} ms",
              str::groupDigits(entities), groups, layers, milliseconds(rowsMade).toStdString(),
              milliseconds(timer.nsecsElapsed()).toStdString());
    // the same map read again; a map just opened has not had its own
    // switches handed over yet, and its set is cut by its next edit
    if (keepState) {
        pruneHidden();
    }
}

void OutlinerPanel::pruneHidden()
{
    std::vector<u32> kept = hiddenOnTree(m_filter.hiddenEntities, m_model->tree());
    if (kept.size() == m_filter.hiddenEntities.size()) {
        return;
    }
    log::info("app", "outliner: {} of {} entities hidden one by one are no longer on the map",
              m_filter.hiddenEntities.size() - kept.size(), m_filter.hiddenEntities.size());
    setHidden(std::move(kept));
}

void OutlinerPanel::onMapPatched()
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file || m_model->tree().rows.empty()) {
        rebuild(true);
        return;
    }
    const TemplateNames names = templateNames();
    const std::optional<std::vector<OutlinerGroupChange>> changes = outlinerGroupChanges(m_model->tree(), *file, names);
    if (!changes) {
        rebuild(true);
        return;
    }
    const OutlinerQuery wanted = query();
    m_model->applyChanges(*changes, wanted);
    if (!m_model->replaceSections(buildOutlinerSections(*file, names, zoneEntities()), wanted)) {
        rebuild(true);
        return;
    }
    if (!changes->empty()) {
        size_t added = 0;
        size_t removed = 0;
        for (const OutlinerGroupChange& change : *changes) {
            added += change.added.size();
            removed += change.removed.size();
        }
        log::info("app", "outliner: {} rows added, {} taken out in place", added, removed);
    }
    updateCounts();
    pruneHidden();
}

void OutlinerPanel::refilter()
{
    if (!m_context.mapFile()) {
        return;
    }
    const QStringList expanded = expandedKeys();
    m_model->setView(filterOutliner(m_model->tree(), query()));
    expandKeys(expanded);
    if (!m_searchText.isEmpty() || m_selectedOnly->isChecked()) {
        m_view->expandToDepth(0);
    }
    syncSelection();
    updateCounts();
}

void OutlinerPanel::setFilter(const render::MapFilter& filter)
{
    const bool familiesChanged = filter.families != m_filter.families;
    m_filter = filter;
    m_loading = true;
    size_t shown = 0;
    for (size_t i = 0; i < m_familyActions.size() && i < filter.families.size(); ++i) {
        m_familyActions[i]->setChecked(filter.families[i]);
        shown += filter.families[i] ? 1 : 0;
    }
    m_loading = false;
    m_familyButton->setText(shown == m_familyActions.size()
                                ? QStringLiteral("Families")
                                : QStringLiteral("Families (%1 of %2)").arg(shown).arg(m_familyActions.size()));
    m_model->setFilter(filter);
    if (familiesChanged) {
        refilter();
    } else {
        updateCounts();
    }
}

void OutlinerPanel::syncSelection()
{
    QItemSelectionModel* selectionModel = m_view->selectionModel();
    std::vector<QModelIndex> rows;
    for (const u32 id : m_context.mapSelection()) {
        const std::vector<QModelIndex> found = m_model->indexesOfEntity(id);
        rows.insert(rows.end(), found.begin(), found.end());
    }
    // runs of rows under one parent make one range each, so a whole group
    // selected is a handful of ranges rather than thousands
    std::sort(rows.begin(), rows.end(), [](const QModelIndex& a, const QModelIndex& b) {
        return a.internalId() != b.internalId() ? a.internalId() < b.internalId() : a.row() < b.row();
    });
    QItemSelection selection;
    std::unordered_set<quintptr> parents;
    for (size_t i = 0; i < rows.size();) {
        size_t last = i;
        while (last + 1 < rows.size() && rows[last + 1].internalId() == rows[i].internalId() &&
               rows[last + 1].row() == rows[last].row() + 1) {
            ++last;
        }
        selection.append(QItemSelectionRange(rows[i], rows[last].siblingAtColumn(1)));
        parents.insert(rows[i].internalId());
        i = last + 1;
    }
    selectionModel->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    // a click on a row of this panel leaves the tree as it is: a group opened
    // above that row, or a scroll to the first point of a spawn group, moves
    // the rows under the pointer, and the next click lands on another row
    if (m_clickedSelection) {
        return;
    }
    // the rows of the selection are revealed: their groups opened, the
    // current one scrolled to and made the current row
    for (const quintptr parent : parents) {
        if (parent != 0 && (parent & kGrandchild) == 0) {
            m_view->expand(m_model->index(static_cast<int>(topOf(parent)), 0));
        }
    }
    const render::MapPick* pick = m_context.mapPick();
    if (pick != nullptr) {
        const std::vector<QModelIndex> current = m_model->indexesOfEntity(pick->entityId);
        if (!current.empty()) {
            selectionModel->setCurrentIndex(current.front(), QItemSelectionModel::NoUpdate);
            m_view->scrollTo(current.front());
        }
    }
}

void OutlinerPanel::updateCounts()
{
    const OutlinerTree& tree = m_model->tree();
    if (!m_context.mapFile()) {
        m_counts->clear();
        return;
    }
    size_t listed = 0;
    for (const OutlinerViewNode& node : m_model->view()) {
        if (node.row < tree.groupCount) {
            listed += node.children.size();
        }
    }
    QString text =
        listed == tree.entityCount
            ? QStringLiteral("%1 entities in %2 groups").arg(counted(tree.entityCount), counted(tree.groupCount))
            : QStringLiteral("%1 of %2 entities listed").arg(counted(listed), counted(tree.entityCount));
    if (!m_filter.hiddenEntities.empty()) {
        text += QStringLiteral(", %1 hidden one by one").arg(counted(m_filter.hiddenEntities.size()));
    }
    m_counts->setText(text);
}

void OutlinerPanel::activateRow(const OutlinerRow& row, Qt::KeyboardModifiers modifiers)
{
    const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
    const bool shift = modifiers.testFlag(Qt::ShiftModifier);
    switch (row.kind) {
    case OutlinerKind::Camera: emit camerasPicked({row.id}); return;
    case OutlinerKind::Cutscene: emit camerasPicked(row.members); return;
    case OutlinerKind::Body: m_context.selectCutscene({static_cast<int>(row.index), -1, -1}); return;
    case OutlinerKind::SpawnUnit: return;
    case OutlinerKind::Entity: {
        const u32 pick = m_context.pickOfEntity(row.id);
        if (pick == 0) {
            // says in the status bar that it stands nowhere
            m_context.selectMapEntityById(row.id);
            return;
        }
        if (ctrl) {
            m_context.toggleMapSelection(pick);
        } else if (shift) {
            m_context.extendMapSelection(pick);
        } else {
            m_context.selectMapEntity(pick);
        }
        return;
    }
    case OutlinerKind::Section:
        if (row.section == OutlinerSection::Cameras) {
            std::vector<u32> cameras;
            for (const OutlinerRow& camera : row.children) {
                cameras.push_back(camera.id);
            }
            emit camerasPicked(cameras);
            return;
        }
        break;
    case OutlinerKind::Group:
    case OutlinerKind::SpawnGroup: break;
    }
    const std::vector<u32> ids = outlinerSelectionOf(row);
    if (!ids.empty()) {
        m_context.selectMapEntities(ids, ctrl || shift);
    } else if (const std::string nothing = outlinerNothingText(row); !nothing.empty()) {
        // the selection stays as it was, and the status bar says why
        emit m_context.statusMessage(QString::fromStdString(nothing), 5000);
    }
}

void OutlinerPanel::onClicked(const QModelIndex& index)
{
    if (const OutlinerRow* row = m_model->rowAt(index)) {
        const QScopedValueRollback<bool> clicked(m_clickedSelection, true);
        activateRow(*row, QGuiApplication::keyboardModifiers());
    }
}

void OutlinerPanel::onDoubleClicked(const QModelIndex& index)
{
    const OutlinerRow* row = m_model->rowAt(index);
    if (row == nullptr) {
        return;
    }
    if (row->kind == OutlinerKind::Entity && row->placed) {
        // the click before it selected the entity
        emit frameRequested();
    } else if (row->kind == OutlinerKind::Camera) {
        emit cameraEntered(row->id);
    }
}

void OutlinerPanel::setHidden(std::vector<u32> ids)
{
    emit hiddenEntitiesChanged(ids);
}

void OutlinerPanel::showContextMenu(const QPoint& where)
{
    const OutlinerRow* row = m_model->rowAt(m_view->indexAt(where));
    if (row == nullptr) {
        return;
    }
    const std::vector<u32>& selection = m_context.mapSelection();
    // a hidden entity is never selected: its menu leaves the selection be and
    // hides or keeps the entity alone
    const bool hiddenEntity = row->kind == OutlinerKind::Entity && m_model->entityHidden(*row);
    if (row->kind == OutlinerKind::Entity && row->placed && !hiddenEntity &&
        std::find(selection.begin(), selection.end(), row->id) == selection.end()) {
        const QScopedValueRollback<bool> clicked(m_clickedSelection, true);
        activateRow(*row, Qt::NoModifier);
    }
    // the menu of an entity acts on the selection it is in; the one of a
    // group, a spawn group or a layer hides or keeps what the row stands for
    const std::vector<u32> targets = row->kind != OutlinerKind::Entity ? outlinerSelectionOf(*row)
                                     : hiddenEntity                    ? std::vector<u32>{row->id}
                                                                       : m_context.mapSelection();
    const map::Entity* current = m_context.mapEntity();
    const bool placed = !hiddenEntity && current != nullptr && current->hasTransform;

    QMenu menu(this);
    QAction* frame = menu.addAction(QStringLiteral("Frame"));
    frame->setToolTip(QStringLiteral("Fit the camera to the selected entity"));
    frame->setEnabled(placed);
    connect(frame, &QAction::triggered, this, &OutlinerPanel::frameRequested);
    QAction* copy = menu.addAction(QStringLiteral("Copy beside"));
    copy->setToolTip(QStringLiteral("A copy of each selected entity one unit beside it"));
    copy->setEnabled(placed);
    connect(copy, &QAction::triggered, this, &OutlinerPanel::copyBesideRequested);
    QAction* move = menu.addAction(QStringLiteral("Move to..."));
    move->setToolTip(QStringLiteral("Type the position the selected entity is moved to"));
    move->setEnabled(placed);
    connect(move, &QAction::triggered, this, &OutlinerPanel::moveRequested);
    QAction* remove = menu.addAction(QStringLiteral("Delete..."));
    remove->setToolTip(QStringLiteral("Take the selected entities out of the map"));
    remove->setEnabled(!hiddenEntity && !selection.empty());
    connect(remove, &QAction::triggered, this, &OutlinerPanel::deleteRequested);
    menu.addSeparator();
    QAction* hide = menu.addAction(QStringLiteral("Hide"));
    hide->setToolTip(QStringLiteral("Hide these entities from the viewport (a view setting, not an edit)"));
    hide->setEnabled(!targets.empty());
    connect(hide, &QAction::triggered, this,
            [this, targets]() { setHidden(withHidden(m_filter.hiddenEntities, targets, true)); });
    QAction* others = menu.addAction(QStringLiteral("Hide others"));
    others->setToolTip(QStringLiteral("Hide every other entity of the map from the viewport"));
    others->setEnabled(!targets.empty());
    connect(others, &QAction::triggered, this,
            [this, targets]() { setHidden(hiddenAllBut(m_model->tree(), targets)); });
    QAction* all = menu.addAction(QStringLiteral("Show all"));
    all->setToolTip(QStringLiteral("Show every entity hidden one by one again"));
    all->setEnabled(!m_filter.hiddenEntities.empty());
    connect(all, &QAction::triggered, this, [this]() { setHidden({}); });
    menu.exec(m_view->viewport()->mapToGlobal(where));
}

QStringList OutlinerPanel::expandedKeys() const
{
    QStringList keys;
    const OutlinerTree& tree = m_model->tree();
    const std::vector<OutlinerViewNode>& view = m_model->view();
    for (size_t t = 0; t < view.size(); ++t) {
        const QModelIndex top = m_model->index(static_cast<int>(t), 0);
        const OutlinerRow& row = tree.rows[view[t].row];
        if (m_view->isExpanded(top)) {
            keys << (row.kind == OutlinerKind::Group ? QStringLiteral("g:%1").arg(QString::fromStdString(row.name))
                                                     : QStringLiteral("s:%1").arg(static_cast<int>(row.section)));
        }
        if (row.kind != OutlinerKind::Section) {
            continue;
        }
        for (size_t c = 0; c < view[t].children.size(); ++c) {
            const OutlinerRow& child = row.children[view[t].children[c].row];
            if (!child.children.empty() && m_view->isExpanded(m_model->index(static_cast<int>(c), 0, top))) {
                keys << QStringLiteral("p:%1").arg(QString::fromStdString(child.name));
            }
        }
    }
    return keys;
}

void OutlinerPanel::expandKeys(const QStringList& keys)
{
    if (keys.isEmpty()) {
        return;
    }
    const QSet<QString> wanted(keys.begin(), keys.end());
    const OutlinerTree& tree = m_model->tree();
    const std::vector<OutlinerViewNode>& view = m_model->view();
    for (size_t t = 0; t < view.size(); ++t) {
        const QModelIndex top = m_model->index(static_cast<int>(t), 0);
        const OutlinerRow& row = tree.rows[view[t].row];
        const QString key = row.kind == OutlinerKind::Group
                                ? QStringLiteral("g:%1").arg(QString::fromStdString(row.name))
                                : QStringLiteral("s:%1").arg(static_cast<int>(row.section));
        if (wanted.contains(key)) {
            m_view->expand(top);
        }
        if (row.kind != OutlinerKind::Section) {
            continue;
        }
        for (size_t c = 0; c < view[t].children.size(); ++c) {
            const OutlinerRow& child = row.children[view[t].children[c].row];
            if (wanted.contains(QStringLiteral("p:%1").arg(QString::fromStdString(child.name)))) {
                m_view->expand(m_model->index(static_cast<int>(c), 0, top));
            }
        }
    }
}

void OutlinerPanel::applySwitch(const QString& settings)
{
    const OutlinerTree& tree = m_model->tree();
    const auto groupNamed = [&tree](const QString& name) -> const OutlinerRow* {
        for (size_t g = 0; g < tree.groupCount; ++g) {
            if (QString::fromStdString(tree.rows[g].name).compare(name, Qt::CaseInsensitive) == 0) {
                return &tree.rows[g];
            }
        }
        return nullptr;
    };
    for (const QString& raw : settings.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString step = raw.trimmed();
        const qsizetype equals = step.indexOf(QLatin1Char('='));
        const QString key = (equals < 0 ? step : step.left(equals)).trimmed().toLower();
        const QString value = equals < 0 ? QString() : step.mid(equals + 1).trimmed();
        bool numeric = false;
        const u32 id = value.toUInt(&numeric);
        if (key == QLatin1String("search")) {
            {
                const QSignalBlocker blocker(m_search);
                m_search->setText(value);
            }
            m_searchText = value;
            refilter();
            log::info("app", "--outliner search=\"{}\": {}", value.toStdString(), m_counts->text().toStdString());
        } else if (key == QLatin1String("frame") && value.isEmpty()) {
            emit frameRequested();
        } else if (key == QLatin1String("select") || key == QLatin1String("ctrl") || key == QLatin1String("shift") ||
                   key == QLatin1String("frame")) {
            const OutlinerRow* row = numeric ? tree.entityRow(id) : nullptr;
            if (row == nullptr) {
                log::warning("app", "--outliner {}: no entity {} on the open map", key.toStdString(),
                             value.toStdString());
                continue;
            }
            const Qt::KeyboardModifiers modifiers = key == QLatin1String("ctrl")    ? Qt::ControlModifier
                                                    : key == QLatin1String("shift") ? Qt::ShiftModifier
                                                                                    : Qt::NoModifier;
            activateRow(*row, modifiers);
            if (key == QLatin1String("frame")) {
                emit frameRequested();
            }
            log::info("app", "--outliner {}={}: {} selected", key.toStdString(), id, m_context.mapSelection().size());
        } else if (key == QLatin1String("group")) {
            const OutlinerRow* row = groupNamed(value);
            if (row == nullptr) {
                log::warning("app", "--outliner group: no group {} on the open map", value.toStdString());
                continue;
            }
            activateRow(*row, Qt::NoModifier);
            log::info("app", "--outliner group={}: {} selected", value.toStdString(), m_context.mapSelection().size());
        } else if (key == QLatin1String("expand")) {
            const OutlinerRow* row = groupNamed(value);
            if (row != nullptr) {
                m_view->expand(m_model->indexOfTop(row->index));
            }
        } else if (key == QLatin1String("hide") || key == QLatin1String("show")) {
            const OutlinerRow* row = groupNamed(value);
            if (row == nullptr || row->base) {
                log::warning("app", "--outliner {}: no group {} that can be switched", key.toStdString(),
                             value.toStdString());
                continue;
            }
            emit groupShownChanged(row->index, key == QLatin1String("show"));
            log::info("app", "--outliner {}={}: {} entities of the group, {} selected", key.toStdString(),
                      value.toStdString(), row->children.size(), m_context.mapSelection().size());
        } else if (key == QLatin1String("hide-entity") || key == QLatin1String("show-entity")) {
            if (!numeric) {
                log::warning("app", "--outliner {}: \"{}\" is no entity id", key.toStdString(), value.toStdString());
                continue;
            }
            const std::vector<u32> one{id};
            setHidden(withHidden(m_filter.hiddenEntities, one, key == QLatin1String("hide-entity")));
            log::info("app", "--outliner {}={}: {} hidden one by one, {} selected", key.toStdString(), id,
                      m_filter.hiddenEntities.size(), m_context.mapSelection().size());
        } else if (key == QLatin1String("hide-others")) {
            setHidden(hiddenAllBut(tree, m_context.mapSelection()));
            log::info("app", "--outliner hide-others: {} entities hidden, {} selected", m_filter.hiddenEntities.size(),
                      m_context.mapSelection().size());
        } else if (key == QLatin1String("show-all")) {
            setHidden({});
        } else if (key == QLatin1String("selected-only")) {
            m_selectedOnly->setChecked(value.compare(QLatin1String("off"), Qt::CaseInsensitive) != 0);
        } else {
            log::warning("app", "unknown --outliner step: {}", step.toStdString());
        }
    }
}

} // namespace th::app
