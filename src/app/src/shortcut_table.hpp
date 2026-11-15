#pragma once

#include <cstddef>
#include <span>

namespace th::app {

/// Every shortcut the window answers to, in one place. FrameScene through
/// SelectAllAssets, FrameSelected, CopyEntity, DeleteEntity and the three keys of
/// the tabs each carry a real QAction, set from shortcutEntry(id).keys; the fly camera keys, the drag and nudge keys
/// of a map entity and Ctrl+A of the asset browser are read where the key
/// itself arrives (ViewportWidget::setFlyKey and nudgeKey, QTableView's own
/// key handling) and bind no QAction at all, so their row here is their only
/// documentation - the reason the help dialog reads this table rather than
/// walking QAction::shortcut() of the window.
enum class Shortcut
{
    FrameScene,
    CameraFront,
    CameraSide,
    CameraTop,
    FlyMode,
    Settings,
    Quit,
    KeyboardShortcuts,
    Undo,
    Redo,
    EditField,
    SelectAllAssets,
    FlyForward,
    FlyBackward,
    FlyLeft,
    FlyRight,
    FlyUp,
    FlyDown,
    FlyBoost,
    FrameSelected,
    CopyEntity,
    DeleteEntity,
    AddEntity,
    DragEntity,
    NudgeEntity,
    NudgeHeight,
    MoveEntityAlong,
    TurnEntity,
    CancelEntityMove,
    CloseTab,
    NextTab,
    PreviousTab,
};

/// Count of Shortcut values, so the table below is sized from one place
/// instead of a repeated literal. The static_assert ties it to
/// PreviousTab, the last value, so a Shortcut appended without a row fails to
/// build here rather than quietly leaving the table short.
inline constexpr std::size_t kShortcutCount = 32;
static_assert(kShortcutCount == static_cast<std::size_t>(Shortcut::PreviousTab) + 1,
              "kShortcutCount must count every Shortcut value - update it with the enum");

/// One shortcut: `keys` in the form QKeySequence::fromString(...,
/// QKeySequence::PortableText) reads ("Ctrl+,", "F", "F1", "W"); `title` is
/// what a tooltip or the help dialog shows next to it; `where` is one of
/// "Window", "Viewport", "Map", "Assets", "Inspector" or "Fly camera" - the group
/// the help dialog lists it under.
struct ShortcutEntry
{
    Shortcut id;
    const char* keys = "";
    const char* title = "";
    const char* where = "";
};

[[nodiscard]] std::span<const ShortcutEntry> shortcutTable();
[[nodiscard]] const ShortcutEntry& shortcutEntry(Shortcut id);

} // namespace th::app
