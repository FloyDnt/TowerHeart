#include "shortcut_table.hpp"

#include <array>

namespace th::app {

namespace {

constexpr std::array<ShortcutEntry, kShortcutCount> kShortcuts = {{
    {Shortcut::FrameScene, "F", "Frame scene", "Viewport"},
    {Shortcut::CameraFront, "1", "Front", "Viewport"},
    {Shortcut::CameraSide, "3", "Side", "Viewport"},
    {Shortcut::CameraTop, "7", "Top", "Viewport"},
    {Shortcut::FlyMode, "F5", "Fly mode", "Viewport"},
    {Shortcut::Settings, "Ctrl+,", "Settings...", "Window"},
    {Shortcut::Quit, "Ctrl+Q", "Exit", "Window"},
    {Shortcut::KeyboardShortcuts, "F1", "Keyboard shortcuts...", "Window"},
    {Shortcut::Undo, "Ctrl+Z", "Undo the last edit", "Window"},
    {Shortcut::Redo, "Ctrl+Y", "Redo the edit undone last", "Window"},
    {Shortcut::EditField, "F2", "Edit the value of the field", "Inspector"},
    {Shortcut::SelectAllAssets, "Ctrl+A", "Select all rows", "Assets"},
    {Shortcut::FlyForward, "W", "Move forward", "Fly camera"},
    {Shortcut::FlyBackward, "S", "Move backward", "Fly camera"},
    {Shortcut::FlyLeft, "A", "Strafe left", "Fly camera"},
    {Shortcut::FlyRight, "D", "Strafe right", "Fly camera"},
    {Shortcut::FlyUp, "E", "Move up", "Fly camera"},
    {Shortcut::FlyDown, "Q", "Move down", "Fly camera"},
    {Shortcut::FlyBoost, "Shift", "Move faster while held", "Fly camera"},
    {Shortcut::FrameSelected, "Shift+F", "Frame the selected entity of the map", "Viewport"},
    {Shortcut::CopyEntity, "Ctrl+D", "Copy the selected entity one unit along x", "Map"},
    {Shortcut::DeleteEntity, "Del", "Delete the selected entity", "Map"},
    {Shortcut::AddEntity, "Ctrl+Shift+A", "Add an entity from a template at the centre of the view", "Map"},
    {Shortcut::DragEntity, "Left drag", "Move the selected entity over the ground (Shift: height, Ctrl: whole units)",
     "Map"},
    {Shortcut::NudgeEntity, "Arrows", "Move the selected entity one unit (Shift: a tenth)", "Map"},
    {Shortcut::NudgeHeight, "PgUp, PgDown", "Raise or lower the selected entity one unit", "Map"},
    {Shortcut::MoveEntityAlong, "Arrow drag", "Move the selected entity along one world axis (Ctrl: whole units)",
     "Map"},
    {Shortcut::TurnEntity, "Ring drag",
     "Turn the selected entity about one world axis (Ctrl: 15 degrees, Shift: 90; a structure piece: 90)", "Map"},
    {Shortcut::CancelEntityMove, "Esc", "Put an entity being dragged, nudged or turned back", "Map"},
    {Shortcut::CloseTab, "Ctrl+W", "Close the tab in front", "Window"},
    {Shortcut::NextTab, "Ctrl+Tab", "Bring the next tab of the strip to the front", "Window"},
    {Shortcut::PreviousTab, "Ctrl+Shift+Tab", "Bring the tab before it in the strip to the front", "Window"},
}};

} // namespace

std::span<const ShortcutEntry> shortcutTable()
{
    return kShortcuts;
}

const ShortcutEntry& shortcutEntry(Shortcut id)
{
    return kShortcuts.at(static_cast<std::size_t>(id));
}

} // namespace th::app
