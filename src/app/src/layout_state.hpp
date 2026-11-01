#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// Side of the window a dockable panel starts on.
enum class DockSide
{
    Left,
    Right,
    Bottom
};

/// The dockable panels of the main window, in the order they are created.
enum class Dock
{
    Content,
    Assets,
    Dialogue,
    Console,
    Inspector,
    Jobs,
    Timeline,
    Map,
    Cutscenes,
    Outliner
};

/// Count of Dock values, so the panel table, the preset table and the
/// window's dock array are all sized from one place instead of the same
/// literal typed three times. The static_assert ties it to Dock::Outliner,
/// the last value, so a Dock appended without updating this line fails to
/// build here rather than quietly under-sizing every table below.
inline constexpr std::size_t kDockCount = 10;
static_assert(kDockCount == static_cast<std::size_t>(Dock::Outliner) + 1,
              "kDockCount must count every Dock value - update it with the enum");

/// One dockable panel: the title of its bar, the objectName the saved layout
/// keys it by, and the side it starts on. Qt leaves a dock without an
/// objectName out of the saved state altogether and restores nothing of it, and
/// two docks under one name restore over each other, so every panel is named
/// here, the window builds its docks from this table, and a test holds the
/// names unique.
struct DockPanel
{
    const char* title = "";
    const char* objectName = "";
    DockSide side = DockSide::Left;
};

/// objectName of the one tool bar, saved and restored the same way.
inline constexpr const char* kMainToolBarName = "mainToolBar";

[[nodiscard]] const DockPanel& dockPanel(Dock dock);
[[nodiscard]] std::span<const DockPanel> dockPanels();

/// Every name the saved layout is keyed by: the panels above and the tool bar.
[[nodiscard]] std::vector<std::string> layoutStateNames();

/// Fingerprint of a set of layout names: 16 hex digits of FNV-1a over the
/// sorted names, so the order the panels are created in does not enter it.
[[nodiscard]] std::string layoutFingerprint(std::vector<std::string> names);

/// The fingerprint of the panel set this build has.
[[nodiscard]] std::string layoutFingerprint();

/// Whether a saved layout blob may be handed to QMainWindow::restoreState: it
/// has to be there and it has to carry the fingerprint of this panel set.
/// restoreState places the docks the blob names and leaves the rest wherever
/// they happen to sit, so a blob of another set comes up as a window nobody
/// laid out: panels squeezed to a sliver, tabs pulled apart, a panel the blob
/// never knew about wedged into a corner. A blob without the current
/// fingerprint is dropped instead, and the default layout stands.
[[nodiscard]] bool layoutStateUsable(std::string_view fingerprint, std::size_t stateBytes);

/// One group of panels tabified together: the first dock is the one the
/// others are tabified onto (the base QMainWindow::tabifyDockWidget takes).
struct TabGroup
{
    std::span<const Dock> docks;
};

/// The two groups of tabbed panels: Assets/Dialogue/Console at the bottom,
/// Timeline/Map/Cutscenes on the right. buildDocks() tabifies from this table so it
/// is named once, and a preset's raised dock is checked against it.
[[nodiscard]] std::span<const TabGroup> tabGroups();

/// Whether a panel is hidden, visible, or visible and raised to the front of
/// its tab group, under a layout preset.
enum class DockVisibility
{
    Hidden,
    Visible,
    Raised
};

/// A named layout preset: what a window built for one occasion (models, a
/// map, text) wants each panel to be, on top of the geometry of the default
/// layout - a preset only ever decides visibility and which tab is raised.
enum class LayoutPreset
{
    Default,
    Models,
    Map,
    Text
};

/// The four presets, in the order the Window > Layout menu lists them.
[[nodiscard]] std::span<const LayoutPreset> layoutPresets();

/// Display name of a preset, as the menu and the --layout-preset switch spell it.
[[nodiscard]] const char* presetName(LayoutPreset preset);

/// Finds the preset named `name`, case-insensitively; nullopt if there is none.
[[nodiscard]] std::optional<LayoutPreset> findLayoutPreset(std::string_view name);

/// The visibility decision of `preset` for every panel, indexed by `Dock`.
/// Appending a `Dock` without extending every row below is not a compile
/// error: a missing initializer in a std::array row default-constructs to
/// DockVisibility{}, which is Hidden. The Default row is what actually catches
/// it - its test checks every panel visible, so a forgotten panel shows up
/// there as a hole rather than at compile time.
[[nodiscard]] std::span<const DockVisibility> presetDocks(LayoutPreset preset);

} // namespace th::app
