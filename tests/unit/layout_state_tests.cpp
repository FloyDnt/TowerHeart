// The panel set of the main window and the fingerprint the saved layout is
// stamped with. QMainWindow::restoreState of a blob written by a build with
// another set of panels walks off the docks it has, so the window only reads a
// blob whose fingerprint is the one of this set; the table of panels is free of
// Qt, which is what lets the names be counted and the decision be pinned here
// rather than in a scenario of the application.

#include "layout_state.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <set>
#include <string>
#include <vector>

using namespace th::app;

TEST_CASE("every dock of the window carries a unique name", "[app][layout]")
{
    const std::span<const DockPanel> panels = dockPanels();
    REQUIRE(panels.size() == 10);

    std::set<std::string> names;
    for (const DockPanel& panel : panels) {
        CHECK_FALSE(std::string(panel.title).empty());
        // without an objectName Qt saves nothing of a dock and restores
        // nothing of it either
        CHECK_FALSE(std::string(panel.objectName).empty());
        CHECK(names.insert(panel.objectName).second);
    }
    CHECK(names == std::set<std::string>{"dockAssets", "dockConsole", "dockContent", "dockCutscenes", "dockDialogue",
                                         "dockInspector", "dockJobs", "dockMap", "dockOutliner", "dockTimeline"});

    // the enum and the table name the same panels
    CHECK(std::string(dockPanel(Dock::Content).objectName) == "dockContent");
    CHECK(std::string(dockPanel(Dock::Map).objectName) == "dockMap");
    CHECK(std::string(dockPanel(Dock::Cutscenes).objectName) == "dockCutscenes");
    CHECK(std::string(dockPanel(Dock::Outliner).objectName) == "dockOutliner");
    CHECK(dockPanel(Dock::Outliner).side == DockSide::Left);
    CHECK(dockPanel(Dock::Content).side == DockSide::Left);
    CHECK(dockPanel(Dock::Assets).side == DockSide::Bottom);
    CHECK(dockPanel(Dock::Inspector).side == DockSide::Right);

    // the tool bar is saved by name as well, and shares the space of names
    const std::vector<std::string> saved = layoutStateNames();
    CHECK(saved.size() == panels.size() + 1);
    CHECK(std::find(saved.begin(), saved.end(), std::string(kMainToolBarName)) != saved.end());
    CHECK(std::set<std::string>(saved.begin(), saved.end()).size() == saved.size());
}

TEST_CASE("the fingerprint of a layout follows the set of panels", "[app][layout]")
{
    const std::string current = layoutFingerprint();
    CHECK(current.size() == 16);
    CHECK(current.find_first_not_of("0123456789abcdef") == std::string::npos);
    CHECK(layoutFingerprint() == current);
    CHECK(layoutFingerprint(layoutStateNames()) == current);

    // the order the panels are created in is not part of the set
    std::vector<std::string> shuffled = layoutStateNames();
    std::reverse(shuffled.begin(), shuffled.end());
    CHECK(layoutFingerprint(shuffled) == current);

    // a panel dropped, a panel added, a panel renamed: three other sets
    std::vector<std::string> without = layoutStateNames();
    without.erase(std::find(without.begin(), without.end(), std::string("dockJobs")));
    const std::string olderSet = layoutFingerprint(without);
    CHECK(olderSet != current);
    std::vector<std::string> with = layoutStateNames();
    with.emplace_back("dockHistory");
    CHECK(layoutFingerprint(with) != current);
    CHECK(layoutFingerprint(with) != olderSet);
    std::vector<std::string> renamed = without;
    renamed.emplace_back("dockTasks");
    CHECK(layoutFingerprint(renamed) != current);

    // one name is one name: the separator keeps two sets of the same letters apart
    CHECK(layoutFingerprint({"dockA", "dockB"}) != layoutFingerprint({"dockAdockB"}));
}

TEST_CASE("a saved layout is read only when it is of this panel set", "[app][layout]")
{
    const std::string current = layoutFingerprint();
    std::vector<std::string> older = layoutStateNames();
    older.erase(std::find(older.begin(), older.end(), std::string("dockJobs")));

    // the blob of this build
    CHECK(layoutStateUsable(current, 512));
    // the blob of the build before a panel was added: the one that walks Qt off
    // its docks, dropped in favour of the default layout
    CHECK_FALSE(layoutStateUsable(layoutFingerprint(older), 512));
    // nothing saved yet, and a blob from before the fingerprint was written
    CHECK_FALSE(layoutStateUsable(current, 0));
    CHECK_FALSE(layoutStateUsable("", 512));
    CHECK_FALSE(layoutStateUsable("", 0));
    // a stamp of the right shape but of no set
    CHECK_FALSE(layoutStateUsable("0123456789abcdef", 512));
}

TEST_CASE("the four layout presets are named in menu order", "[app][layout]")
{
    const std::span<const LayoutPreset> presets = layoutPresets();
    REQUIRE(presets.size() == 4);
    CHECK(presets[0] == LayoutPreset::Default);
    CHECK(presets[1] == LayoutPreset::Models);
    CHECK(presets[2] == LayoutPreset::Map);
    CHECK(presets[3] == LayoutPreset::Text);

    std::set<std::string> names;
    for (const LayoutPreset preset : presets) {
        CHECK_FALSE(std::string(presetName(preset)).empty());
        CHECK(names.insert(presetName(preset)).second);
    }
}

TEST_CASE("a layout preset is found by name without regard to case", "[app][layout]")
{
    CHECK(findLayoutPreset("models") == LayoutPreset::Models);
    CHECK(findLayoutPreset("MODELS") == LayoutPreset::Models);
    CHECK(findLayoutPreset("Models") == LayoutPreset::Models);
    CHECK_FALSE(findLayoutPreset("foo").has_value());
    CHECK_FALSE(findLayoutPreset("").has_value());
}

TEST_CASE("every layout preset shows the Content panel", "[app][layout]")
{
    for (const LayoutPreset preset : layoutPresets()) {
        const std::span<const DockVisibility> decisions = presetDocks(preset);
        CHECK(decisions[static_cast<size_t>(Dock::Content)] != DockVisibility::Hidden);
    }
}

TEST_CASE("the Default preset shows every panel with two raised", "[app][layout]")
{
    const std::span<const DockVisibility> decisions = presetDocks(LayoutPreset::Default);
    int raised = 0;
    for (const DockVisibility decision : decisions) {
        CHECK(decision != DockVisibility::Hidden);
        raised += decision == DockVisibility::Raised ? 1 : 0;
    }
    CHECK(raised == 2);
    CHECK(decisions[static_cast<size_t>(Dock::Assets)] == DockVisibility::Raised);
    CHECK(decisions[static_cast<size_t>(Dock::Timeline)] == DockVisibility::Raised);
}

TEST_CASE("every tab group panel is a panel of the table, in one group only", "[app][layout]")
{
    std::set<std::string> seen;
    for (const TabGroup& group : tabGroups()) {
        for (const Dock which : group.docks) {
            const std::string name = dockPanel(which).objectName;
            CHECK(seen.insert(name).second);
        }
    }
}

TEST_CASE("no layout preset raises more than one dock of a tab group", "[app][layout]")
{
    for (const LayoutPreset preset : layoutPresets()) {
        const std::span<const DockVisibility> decisions = presetDocks(preset);
        for (const TabGroup& group : tabGroups()) {
            int raised = 0;
            for (const Dock which : group.docks) {
                const DockVisibility decision = decisions[static_cast<size_t>(which)];
                raised += decision == DockVisibility::Raised ? 1 : 0;
                // a raised dock has to be visible, or the tab it names is
                // brought forward in a group nobody can see
                if (decision == DockVisibility::Raised) {
                    CHECK(decision != DockVisibility::Hidden);
                }
            }
            CHECK(raised <= 1);
        }
    }
}

TEST_CASE("Models and Map show opposite panels of the model/map pair", "[app][layout]")
{
    const std::span<const DockVisibility> models = presetDocks(LayoutPreset::Models);
    CHECK(models[static_cast<size_t>(Dock::Timeline)] == DockVisibility::Raised);
    CHECK(models[static_cast<size_t>(Dock::Map)] == DockVisibility::Hidden);

    const std::span<const DockVisibility> map = presetDocks(LayoutPreset::Map);
    CHECK(map[static_cast<size_t>(Dock::Map)] == DockVisibility::Raised);
    CHECK(map[static_cast<size_t>(Dock::Timeline)] == DockVisibility::Hidden);
    // the cutscenes of the open map are a tab beside its filters, not instead
    // of them
    CHECK(map[static_cast<size_t>(Dock::Cutscenes)] == DockVisibility::Visible);
    CHECK(models[static_cast<size_t>(Dock::Cutscenes)] == DockVisibility::Hidden);
    // the outliner of the open map stands beside its filters
    CHECK(map[static_cast<size_t>(Dock::Outliner)] == DockVisibility::Visible);
    CHECK(models[static_cast<size_t>(Dock::Outliner)] == DockVisibility::Hidden);

    const std::span<const DockVisibility> text = presetDocks(LayoutPreset::Text);
    CHECK(text[static_cast<size_t>(Dock::Dialogue)] == DockVisibility::Raised);
}
