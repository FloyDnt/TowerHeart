#include "layout_state.hpp"

#include <th/core/types.hpp>

#include <algorithm>
#include <array>
#include <cctype>

namespace th::app {

namespace {

constexpr std::array<DockPanel, kDockCount> kPanels = {{
    {"Content", "dockContent", DockSide::Left},
    {"Assets", "dockAssets", DockSide::Bottom},
    {"Dialogue", "dockDialogue", DockSide::Bottom},
    {"Console", "dockConsole", DockSide::Bottom},
    {"Inspector", "dockInspector", DockSide::Right},
    {"Jobs", "dockJobs", DockSide::Left},
    {"Timeline", "dockTimeline", DockSide::Right},
    {"Map", "dockMap", DockSide::Right},
    {"Cutscenes", "dockCutscenes", DockSide::Right},
    {"Outliner", "dockOutliner", DockSide::Left},
}};

constexpr std::array<Dock, 3> kAssetsGroup = {Dock::Assets, Dock::Dialogue, Dock::Console};
constexpr std::array<Dock, 3> kTimelineGroup = {Dock::Timeline, Dock::Map, Dock::Cutscenes};

constexpr std::array<TabGroup, 2> kTabGroups = {{
    {kAssetsGroup},
    {kTimelineGroup},
}};

constexpr std::array<LayoutPreset, 4> kPresets = {
    LayoutPreset::Default,
    LayoutPreset::Models,
    LayoutPreset::Map,
    LayoutPreset::Text,
};

using V = DockVisibility;
// indexed like Dock: Content, Assets, Dialogue, Console, Inspector, Jobs, Timeline, Map, Cutscenes,
// Outliner. A row short of kDockCount entries leaves its tail at V::Hidden (see
// the honest warning on presetDocks() in the header) rather than failing to build.
constexpr std::array<std::array<DockVisibility, kDockCount>, 4> kPresetDocks = {{
    // Default: every panel visible, Assets and Timeline raised - the layout
    // the window opens with
    {V::Visible, V::Raised, V::Visible, V::Visible, V::Visible, V::Visible, V::Raised, V::Visible, V::Visible,
     V::Visible},
    // Models: the model workflow - content, its assets, the inspector, the
    // timeline that plays its animations
    {V::Visible, V::Raised, V::Hidden, V::Hidden, V::Visible, V::Hidden, V::Raised, V::Hidden, V::Hidden, V::Hidden},
    // Map: content and the outliner of the map under it, its assets, the
    // console for script output, the inspector, the map panel with its filters
    // and the cutscenes beside it
    {V::Visible, V::Raised, V::Hidden, V::Visible, V::Visible, V::Hidden, V::Hidden, V::Raised, V::Visible, V::Visible},
    // Text: content, the dialogue browser raised over assets, the console,
    // the inspector - no model or map to time or place
    {V::Visible, V::Visible, V::Raised, V::Visible, V::Visible, V::Hidden, V::Hidden, V::Hidden, V::Hidden, V::Hidden},
}};

} // namespace

const DockPanel& dockPanel(Dock dock)
{
    return kPanels.at(static_cast<size_t>(dock));
}

std::span<const DockPanel> dockPanels()
{
    return kPanels;
}

std::vector<std::string> layoutStateNames()
{
    std::vector<std::string> names;
    names.reserve(kPanels.size() + 1);
    for (const DockPanel& panel : kPanels) {
        names.emplace_back(panel.objectName);
    }
    names.emplace_back(kMainToolBarName);
    return names;
}

std::string layoutFingerprint(std::vector<std::string> names)
{
    std::sort(names.begin(), names.end());
    u64 hash = 0xcbf29ce484222325ull;
    const auto eat = [&hash](char c) {
        hash ^= static_cast<u64>(static_cast<unsigned char>(c));
        hash *= 0x100000001b3ull;
    };
    for (const std::string& name : names) {
        for (const char c : name) {
            eat(c);
        }
        eat('\n'); // so {"ab", "c"} and {"a", "bc"} are two sets, not one
    }
    std::string text(16, '0');
    for (int i = 15; i >= 0; --i) {
        text[static_cast<size_t>(i)] = "0123456789abcdef"[hash & 0xf];
        hash >>= 4;
    }
    return text;
}

std::string layoutFingerprint()
{
    return layoutFingerprint(layoutStateNames());
}

bool layoutStateUsable(std::string_view fingerprint, std::size_t stateBytes)
{
    return stateBytes != 0 && fingerprint == layoutFingerprint();
}

std::span<const TabGroup> tabGroups()
{
    return kTabGroups;
}

std::span<const LayoutPreset> layoutPresets()
{
    return kPresets;
}

const char* presetName(LayoutPreset preset)
{
    switch (preset) {
    case LayoutPreset::Default: return "Default";
    case LayoutPreset::Models: return "Models";
    case LayoutPreset::Map: return "Map";
    case LayoutPreset::Text: return "Text";
    }
    return "";
}

std::optional<LayoutPreset> findLayoutPreset(std::string_view name)
{
    const auto lower = [](std::string_view text) {
        std::string result(text);
        std::transform(result.begin(), result.end(), result.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return result;
    };
    const std::string target = lower(name);
    for (const LayoutPreset preset : kPresets) {
        if (lower(presetName(preset)) == target) {
            return preset;
        }
    }
    return std::nullopt;
}

std::span<const DockVisibility> presetDocks(LayoutPreset preset)
{
    return kPresetDocks.at(static_cast<size_t>(preset));
}

} // namespace th::app
