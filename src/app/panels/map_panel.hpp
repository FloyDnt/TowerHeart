#pragma once

#include <th/render/map_filter.hpp>

#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;

namespace th::app {

class AppContext;

/// "Map": what the viewport draws of the open map. One switch per entity
/// family, one for the stand-in models the map editor draws for itself, one
/// per layer of the file (spawn points, cutscene cameras) and one per object
/// group. The panel owns no state of its own worth the name: it builds a
/// render::MapFilter and hands it over, and the viewport answers with the
/// counts.
///
/// The BASE group is the one switch the user cannot move: it holds the static
/// level, and every map of the game has exactly one group of that name.
class MapPanel : public QWidget
{
    Q_OBJECT
public:
    explicit MapPanel(AppContext& context, QWidget* parent = nullptr);

    /// Rebuilds the switches from the open map. The window calls this before
    /// it hands the viewport the filter, so the two never disagree about how
    /// many groups the file has.
    void refresh();

    /// What the last filter left on screen.
    void setCounts(const render::MapFilterCounts& counts);

    [[nodiscard]] const render::MapFilter& filter() const { return m_filter; }

    /// Moves one of the family switches, the way the panel would. Entry point
    /// of the --map-show switch; an unknown name is reported and ignored.
    void applyShow(const QString& names);

    /// Picks the environment variant whose preset name contains `name`, the
    /// way the combo box would. Entry point of the --map-env switch; no match
    /// is reported and ignored.
    void applyEnvironment(const QString& name);

    /// The environment variant the combo box shows, a place in
    /// MapScene::environments; -1 while no map is open.
    [[nodiscard]] int environmentIndex() const;

signals:
    /// The user moved a switch; the viewport fills its batches again.
    void filterChanged(const th::render::MapFilter& filter);

    /// The user picked another environment variant of the open map; the index
    /// points into MapScene::environments.
    void environmentSelected(int index);

private:
    void publish();
    /// Collects the switches into m_filter without emitting anything.
    void readSwitches();
    void setAllGroups(bool on);
    /// Moves the group switches the way map state `index` of the open map
    /// does; a negative index moves nothing.
    void applyState(int index);

    AppContext& m_context;
    render::MapFilter m_filter;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    std::vector<QCheckBox*> m_families; // aligned with render::kEntityFamilies
    QCheckBox* m_helpers = nullptr;
    QCheckBox* m_spawns = nullptr;
    QCheckBox* m_cameras = nullptr;
    QCheckBox* m_links = nullptr;
    QCheckBox* m_calls = nullptr;
    QCheckBox* m_lights = nullptr;
    QCheckBox* m_zones = nullptr;
    QComboBox* m_environment = nullptr;
    /// The map states of item 35; picking one moves the group switches the
    /// way the state does (1 on, 0 off, -1 as they are).
    QComboBox* m_states = nullptr;
    QListWidget* m_groups = nullptr;
    QLabel* m_counts = nullptr;
    /// "3 entities selected" while the map has a selection.
    QLabel* m_selection = nullptr;
    /// refresh() moves every switch, and each move would publish a filter the
    /// user never asked for.
    bool m_loading = false;
};

} // namespace th::app
