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
