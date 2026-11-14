#pragma once

#include "src/outliner_tree.hpp"

#include <th/render/map_filter.hpp>

#include <QAbstractItemModel>
#include <QHash>
#include <QIcon>
#include <QWidget>

#include <span>
#include <unordered_map>
#include <vector>

class QAction;
class QCheckBox;
class QLabel;
class QLineEdit;
class QTimer;
class QToolButton;
class QTreeView;

namespace th::app {

class AppContext;

/// The rows of an OutlinerTree as a query leaves them, two columns (the name
/// and the template or count), a check box on every group and entity. The
/// model owns the tree; the check boxes show the switches of the Map panel
/// and the entities hidden one by one, and a click on one asks for a change
/// of them rather than making it.
class OutlinerModel : public QAbstractItemModel
{
    Q_OBJECT
public:
    explicit OutlinerModel(QObject* parent = nullptr);

    /// A new tree and the rows of it to show: the model is made again.
    void setTree(OutlinerTree tree, std::vector<OutlinerViewNode> view);
    /// The same tree, narrowed again.
    void setView(std::vector<OutlinerViewNode> view);
    /// The switches the check boxes and the dimmed rows show.
    void setFilter(const render::MapFilter& filter);
    /// The rows of the groups follow an edit in place: rows taken out, rows
    /// added at the end of their group when `query` lets them through.
    void applyChanges(std::span<const OutlinerGroupChange> changes, const OutlinerQuery& query);
    /// The sections of the layers made again from `sections`, each in place;
    /// false when the set of sections differs, and the model has to be made
    /// again.
    bool replaceSections(std::vector<OutlinerRow> sections, const OutlinerQuery& query);

    [[nodiscard]] const OutlinerTree& tree() const { return m_tree; }
    [[nodiscard]] const std::vector<OutlinerViewNode>& view() const { return m_view; }
    [[nodiscard]] const OutlinerRow* rowAt(const QModelIndex& index) const;
    /// The rows of an entity the view shows: its row in its group and its
    /// rows among the lights and the zones.
    [[nodiscard]] std::vector<QModelIndex> indexesOfEntity(u32 entityId) const;
    /// The top row of the tree row `row` (a group or a section), invalid when
    /// the view leaves it out.
    [[nodiscard]] QModelIndex indexOfTop(size_t row) const;
    /// Whether the switches hide the entity of that row from the viewport.
    [[nodiscard]] bool entityHidden(const OutlinerRow& row) const;

    QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

signals:
    /// The check box of group `group` (its place in map.groups) was clicked.
    void groupCheckClicked(size_t group, bool on);
    /// The check box of an entity was clicked; `shown` is what it asks for.
    void entityCheckClicked(th::u32 entityId, bool shown);

private:
    /// The group of an entity row in the groups, or the group a row is.
    [[nodiscard]] bool groupShown(size_t group) const;
    [[nodiscard]] bool familyShown(map::EntityFamily family) const;
    /// Every row from the first to the last says its check box and colour again.
    void refreshAll();
    void indexSections();
    [[nodiscard]] QIcon iconOf(const OutlinerRow& row) const;

    OutlinerTree m_tree;
    std::vector<OutlinerViewNode> m_view;
    render::MapFilter m_filter;
    /// The places of the entity rows among the lights and the zones, by id:
    /// the tree row of the section and the place among its children.
    std::unordered_map<u32, std::vector<std::pair<u32, u32>>> m_sectionPlaces;
    mutable QHash<int, QIcon> m_icons;
};

/// "Outliner": the open map as a tree, the object groups of the file with
/// their entities, then the layers (spawn groups with their units, cameras,
/// cutscenes and rails, cutscene bodies, point lights, zones). A click selects
/// the way a click in the viewport does (Ctrl toggles, Shift adds), a group
/// row selects its entities, and the selection of the map shows in the rows
/// and reveals them. The check boxes hide a group (the switch of the Map
/// panel, one setting in two places) or one entity from the view; nothing of
/// it is an edit. A search over names, templates and ids, the family switches
/// of the Map panel and "Selected only" narrow the tree.
///
/// The rows are made once per map from the parsed file and follow an edit in
/// place: a copy or a new entity is a row more at the end of its group, a
/// removal a row less, a move nothing; a reload makes them again with the
/// expanded groups kept.
class OutlinerPanel : public QWidget
{
    Q_OBJECT
public:
    explicit OutlinerPanel(AppContext& context, QWidget* parent = nullptr);

    /// The switches of the Map panel (groups, families, hidden entities),
    /// shown by the check boxes and the family menu.
    void setFilter(const render::MapFilter& filter);

    /// Runs the --outliner switch: comma separated steps in order,
    /// "search=<text>", "select=<id>", "ctrl=<id>", "shift=<id>" (a click on
    /// the row of that entity with that key), "group=<name>" (a click on a
    /// group row), "frame=<id>" (a double click; "frame" alone frames the
    /// current entity), "expand=<group>",
    /// "hide=<group>", "show=<group>" (its check box), "hide-entity=<id>",
    /// "show-entity=<id>", "hide-others", "show-all", "selected-only=on|off".
    void applySwitch(const QString& settings);

signals:
    void groupShownChanged(size_t group, bool on);
    /// The family at `index` of render::kEntityFamilies switched.
    void familyShownChanged(size_t index, bool on);
    void hiddenEntitiesChanged(const std::vector<th::u32>& ids);
    /// A double click on an entity, or Frame in the menu: the viewport frames
    /// the selected entity.
    void frameRequested();
    /// The actions of the menu of a row, on the selection of the map.
    void copyBesideRequested();
    void moveRequested();
    void deleteRequested();
    /// A camera row or a cutscene row was clicked: the viewport frames those
    /// cameras of item 102.
    void camerasPicked(const std::vector<th::u32>& cameraIds);
    /// A camera row was double clicked: the viewport stands in it.
    void cameraEntered(th::u32 cameraId);

private:
    void rebuild(bool keepState);
    void onMapPatched();
    void refilter();
    [[nodiscard]] OutlinerQuery query() const;
    void syncSelection();
    void updateCounts();
    /// A click on `row` with `modifiers`, the way the mouse makes one.
    void activateRow(const OutlinerRow& row, Qt::KeyboardModifiers modifiers);
    /// A click on a row, its check box aside: the row is activated and the
    /// tree stays where it is.
    void onClicked(const QModelIndex& index);
    void onDoubleClicked(const QModelIndex& index);
    void showContextMenu(const QPoint& where);
    void setHidden(std::vector<u32> ids);
    /// The entities hidden one by one cut down to the ones the tree carries
    /// (hiddenOnTree()), so the set kept for a map does not hold the ids of
    /// entities an edit took out, nor counts them.
    void pruneHidden();
    [[nodiscard]] TemplateNames templateNames() const;
    [[nodiscard]] std::vector<u32> zoneEntities() const;
    /// The keys of the expanded rows ("g:BASE", "s:3", "p:HALFLING_THROWER")
    /// and the way back.
    [[nodiscard]] QStringList expandedKeys() const;
    void expandKeys(const QStringList& keys);

    AppContext& m_context;
    OutlinerModel* m_model = nullptr;
    QTreeView* m_view = nullptr;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QLineEdit* m_search = nullptr;
    QTimer* m_searchDelay = nullptr;
    QToolButton* m_familyButton = nullptr;
    std::vector<QAction*> m_familyActions; // aligned with render::kEntityFamilies
    QCheckBox* m_selectedOnly = nullptr;
    QLabel* m_counts = nullptr;
    render::MapFilter m_filter;
    /// The text the tree is narrowed by now, which the field may be ahead of
    /// while the delay runs.
    QString m_searchText;
    bool m_loading = false;
    /// A row of this panel was clicked: the selection it makes leaves the
    /// tree where it is (syncSelection()), so the row stays under the pointer.
    bool m_clickedSelection = false;
};

} // namespace th::app
