#pragma once

#include <th/render/map_filter.hpp>

#include <QHash>
#include <QIcon>
#include <QWidget>
#include <glm/glm.hpp>

#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QVBoxLayout;

namespace th::map {
struct Map;
} // namespace th::map
namespace th::render {
struct MapScene;
}

namespace th::app {

class AppContext;

/// The diamond the viewport draws for a family or a layer, in its colour, as
/// a small icon: the swatch in front of a switch and of an outliner row.
[[nodiscard]] QIcon colorSwatch(const glm::vec4& color);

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
    /// Picks the variant at that place the way the combo box would; a place
    /// the map does not have moves nothing.
    void setEnvironmentIndex(int index);

    /// Moves the switch of group `index` of the open map the way its check
    /// box would: the Outliner shows the same switches, one setting in two
    /// places. BASE stays on.
    void setGroupShown(size_t index, bool on);
    /// Moves the switches of every group at once, one per group of the open
    /// map in its order, and publishes the filter once; BASE stays on and a
    /// group past the list keeps its switch.
    void setGroupsShown(const std::vector<bool>& shown);
    /// Moves the switch of the family at `index` of render::kEntityFamilies.
    void setFamilyShown(size_t index, bool on);
    /// The entities hidden one by one (sorted, each once), a setting of the
    /// view kept for each map file while the window lives; never written to
    /// the file and no edit.
    void setHiddenEntities(std::vector<u32> ids);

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
    /// The boxes that pick one of a list: the map state that moves the group
    /// switches, the state the structure pieces are drawn in, the stage and its
    /// meta ints, then the lighting variant. They head the panel: the dock of
    /// the layout map is some 290 pixels tall, and the switches below scroll.
    void addChoiceBoxes(QVBoxLayout* switches);
    /// The list of the scripts of a stage, under them.
    void addStageList(QVBoxLayout* switches);
    /// Their lists for the open map; `file` and `scene` null while none is.
    void refreshChoices(const map::Map* file, const render::MapScene* scene);
    /// The list of the structure states alone, after a map was read again.
    void refreshStructureStates(const render::MapScene* scene);
    /// The scripts of a stage, checked as the scene was drawn.
    void refreshStage(const render::MapScene* scene);
    /// The rows of the Stage list are `names`, in their order.
    [[nodiscard]] bool stageRowsAre(const std::vector<std::string>& names) const;
    /// Draws the open map at the stage the checks name, laid in the order of
    /// the map (map::layStage), not in the order of the rows.
    void publishStage();
    /// The meta ints under the list: a line of name=number pairs and the
    /// button that reads them from a save slot.
    void addMetaInts(QVBoxLayout* switches);
    /// The line of the ints the stage was laid with, shown while the scripts
    /// of the map read one.
    void refreshMetaInts(const render::MapScene* scene);
    /// Lays the stage with the ints of the line; a line that does not read
    /// says why and changes nothing.
    void publishMetaInts();
    /// The ints of a save slot picked in a file dialog, in the line and laid.
    void readSaveSlot();
    /// A map state picked: the script of its name with a leading _ checked,
    /// the others unchecked, where the list holds one. True when it did.
    bool checkStageOf(const std::string& stateName);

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
    /// The states the structure pieces can be drawn in (MapObjects::stateCounts),
    /// hidden with its label on a map without such pieces.
    QComboBox* m_structureStates = nullptr;
    QLabel* m_structureLabel = nullptr;
    /// The scripts of the map a stage of the story is made of
    /// (MapObjects::stageScripts), each with a check, a base before what is
    /// laid over it; hidden with its label on a map without one.
    QListWidget* m_stage = nullptr;
    QLabel* m_stageLabel = nullptr;
    /// The meta ints the stage is laid with (map::MetaInts as text), with the
    /// button of a save slot; hidden while no script of the map reads one.
    QWidget* m_metaRow = nullptr;
    QLineEdit* m_metaInts = nullptr;
    QListWidget* m_groups = nullptr;
    QLabel* m_counts = nullptr;
    /// "3 entities selected" while the map has a selection.
    QLabel* m_selection = nullptr;
    /// refresh() moves every switch, and each move would publish a filter the
    /// user never asked for.
    bool m_loading = false;
    /// The entities hidden on each map opened in this window, by the path of
    /// its file, and the path of the open one.
    QHash<QString, std::vector<u32>> m_hiddenByMap;
    QString m_mapKey;
};

} // namespace th::app
