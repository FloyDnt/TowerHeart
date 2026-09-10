#include "layout_state.hpp"

#include <th/core/types.hpp>

#include <algorithm>
#include <array>

namespace th::app {

namespace {

constexpr std::array<DockPanel, 8> kPanels = {{
    {"Content", "dockContent", DockSide::Left},
    {"Assets", "dockAssets", DockSide::Bottom},
    {"Dialogue", "dockDialogue", DockSide::Bottom},
    {"Console", "dockConsole", DockSide::Bottom},
    {"Inspector", "dockInspector", DockSide::Right},
    {"Jobs", "dockJobs", DockSide::Left},
    {"Timeline", "dockTimeline", DockSide::Right},
    {"Map", "dockMap", DockSide::Right},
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

} // namespace th::app
