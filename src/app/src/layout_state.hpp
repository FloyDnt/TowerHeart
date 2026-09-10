#pragma once

#include <cstddef>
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
    Map
};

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

} // namespace th::app
