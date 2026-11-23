// The tabs of the centre of the window as a plain list, free of Qt: the
// preview tab, the kept ones, the tab in front after every step, the mark of
// unsaved edits and the title.

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <document_tabs.hpp>
#include <string>
#include <vector>

using th::app::DocumentTab;
using th::app::DocumentTabs;
using th::app::TabKind;
using th::app::TabOpening;
using th::app::TabUse;

namespace {

/// An asset tab whose file is the key before the bar.
TabOpening openAsset(DocumentTabs& tabs, const std::string& key, const std::string& name, TabUse use)
{
    return tabs.open({TabKind::Asset, key, name, key.substr(0, key.find('|'))}, use);
}

/// The names of the strip in its order.
std::vector<std::string> names(const DocumentTabs& tabs)
{
    std::vector<std::string> out;
    for (const DocumentTab& tab : tabs.tabs()) {
        out.push_back(tab.name);
    }
    return out;
}

std::string frontName(const DocumentTabs& tabs)
{
    const DocumentTab* tab = tabs.front() ? tabs.find(*tabs.front()) : nullptr;
    return tab != nullptr ? tab->name : std::string();
}

} // namespace

TEST_CASE("browsing takes the preview tab, a kept open adds a tab", "[app][tabs]")
{
    DocumentTabs tabs;
    const TabOpening first = openAsset(tabs, "Sounds/a.psp|1", "a", TabUse::Preview);
    CHECK(first.added);
    CHECK_FALSE(first.dropped);
    CHECK_FALSE(tabs.find(first.id)->kept);
    // thirty sounds listened through leave one tab
    const TabOpening second = openAsset(tabs, "Sounds/a.psp|2", "b", TabUse::Preview);
    CHECK(second.added);
    REQUIRE(second.dropped);
    CHECK(*second.dropped == first.id);
    CHECK(names(tabs) == std::vector<std::string>{"b"});
    CHECK(frontName(tabs) == "b");
    // a kept open stands beside the preview, at the end of the strip
    const TabOpening kept = openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower", TabUse::Kept);
    CHECK(kept.added);
    CHECK_FALSE(kept.dropped);
    CHECK(tabs.find(kept.id)->kept);
    CHECK(names(tabs) == std::vector<std::string>{"b", "Tower"});
    // the next browse replaces the preview where it stands, in front
    openAsset(tabs, "Sounds/a.psp|3", "c", TabUse::Preview);
    CHECK(names(tabs) == std::vector<std::string>{"c", "Tower"});
    CHECK(frontName(tabs) == "c");
}

TEST_CASE("opening what has a tab brings that tab to the front, never a second one", "[app][tabs]")
{
    DocumentTabs tabs;
    const TabOpening tower = openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower", TabUse::Kept);
    const TabOpening sound = openAsset(tabs, "Sounds/a.psp|1", "a", TabUse::Preview);
    CHECK(frontName(tabs) == "a");
    const TabOpening again = openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower", TabUse::Preview);
    CHECK_FALSE(again.added);
    CHECK(again.id == tower.id);
    CHECK(frontName(tabs) == "Tower");
    // a browse of a kept tab leaves the preview where it was
    CHECK(tabs.find(sound.id) != nullptr);
    CHECK(tabs.tabs().size() == 2);
    // a kept open of the preview keeps it
    const TabOpening keptAgain = openAsset(tabs, "Sounds/a.psp|1", "a", TabUse::Kept);
    CHECK(keptAgain.id == sound.id);
    CHECK(tabs.find(sound.id)->kept);
    CHECK(tabs.tabs().size() == 2);
}

TEST_CASE("the four documents of the installation have one tab each", "[app][tabs]")
{
    DocumentTabs tabs;
    const TabOpening lab =
        tabs.open({TabKind::Lab, "Resources/a.psp|1", "Format Lab", "Resources/a.psp"}, TabUse::Kept);
    const TabOpening labAgain =
        tabs.open({TabKind::Lab, "Resources/b.psp|2", "Format Lab", "Resources/b.psp"}, TabUse::Kept);
    CHECK(labAgain.id == lab.id);
    CHECK_FALSE(labAgain.added);
    CHECK(tabs.find(lab.id)->key.empty());
    // the file follows what the lab shows now
    CHECK(tabs.find(lab.id)->file == "Resources/b.psp");
    tabs.open({TabKind::Localization, "", "Localization", ""}, TabUse::Kept);
    tabs.open({TabKind::Quests, "", "Quests", ""}, TabUse::Kept);
    tabs.open({TabKind::Tables, "", "System Tables", "Resources/System.psp"}, TabUse::Kept);
    tabs.open({TabKind::Localization, "", "Localization", ""}, TabUse::Kept);
    CHECK(tabs.tabs().size() == 4);
    CHECK(frontName(tabs) == "Localization");
    CHECK(tabs.find(TabKind::Quests, "") != nullptr);
}

TEST_CASE("after a close the tab used before it comes to the front", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t a = openAsset(tabs, "a.psp|1", "a", TabUse::Kept).id;
    const std::uint64_t b = openAsset(tabs, "b.psp|1", "b", TabUse::Kept).id;
    const std::uint64_t c = openAsset(tabs, "c.psp|1", "c", TabUse::Kept).id;
    tabs.bringToFront(a);
    tabs.bringToFront(c);
    // used: b, a, c; closing c brings a back, not its neighbour b
    CHECK(tabs.close(c));
    CHECK(tabs.front() == a);
    // a tab behind the front closes and the front stays
    CHECK(tabs.close(b));
    CHECK(tabs.front() == a);
    CHECK(tabs.close(a));
    CHECK_FALSE(tabs.front());
    CHECK(tabs.empty());
    CHECK_FALSE(tabs.close(a));
}

TEST_CASE("parked tabs stay behind the front until they are brought to it", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t first = openAsset(tabs, "Maps/a.omp|0", "a", TabUse::Parked).id;
    CHECK_FALSE(tabs.front());
    CHECK(tabs.find(first)->kept);
    const std::uint64_t second = openAsset(tabs, "Maps/b.omp|0", "b", TabUse::Parked).id;
    const std::uint64_t last = openAsset(tabs, "Maps/c.omp|0", "c", TabUse::Kept).id;
    CHECK(tabs.front() == last);
    CHECK(names(tabs) == std::vector<std::string>{"a", "b", "c"});
    // nothing was in front before the last: the tab beside it comes
    CHECK(tabs.close(last));
    CHECK(tabs.front() == second);
    // a parked open of a tab that is there leaves the front alone
    openAsset(tabs, "Maps/a.omp|0", "a", TabUse::Parked);
    CHECK(tabs.front() == second);
    CHECK(tabs.find(first) != nullptr);
}

TEST_CASE("close others and close all", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t a = openAsset(tabs, "a.psp|1", "a", TabUse::Kept).id;
    const std::uint64_t b = openAsset(tabs, "b.psp|1", "b", TabUse::Kept).id;
    const std::uint64_t c = openAsset(tabs, "c.psp|1", "c", TabUse::Preview).id;
    const std::vector<std::uint64_t> closed = tabs.closeOthers(a);
    CHECK(closed == std::vector<std::uint64_t>{b, c});
    CHECK(tabs.front() == a);
    CHECK(names(tabs) == std::vector<std::string>{"a"});
    CHECK(tabs.closeOthers(99).empty());
    openAsset(tabs, "d.psp|1", "d", TabUse::Kept);
    CHECK(tabs.closeAll().size() == 2);
    CHECK(tabs.empty());
    CHECK_FALSE(tabs.front());
    // a close of a tab that went with close all is refused
    CHECK_FALSE(tabs.close(b));
}

TEST_CASE("a tab moves along the strip and Ctrl+Tab walks its order", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t a = openAsset(tabs, "a.psp|1", "a", TabUse::Kept).id;
    const std::uint64_t b = openAsset(tabs, "b.psp|1", "b", TabUse::Kept).id;
    const std::uint64_t c = openAsset(tabs, "c.psp|1", "c", TabUse::Kept).id;
    CHECK(tabs.move(2, 0));
    CHECK(names(tabs) == std::vector<std::string>{"c", "a", "b"});
    CHECK_FALSE(tabs.move(3, 0));
    // the front is a tab, not a place: moving does not change it
    CHECK(tabs.front() == c);
    CHECK(tabs.neighbour(c, 1) == a);
    CHECK(tabs.neighbour(b, 1) == c);
    CHECK(tabs.neighbour(c, -1) == b);
    CHECK(tabs.neighbour(a, -4) == c);
    CHECK_FALSE(tabs.neighbour(99, 1));
    CHECK(tabs.indexOf(b) == 2u);
}

TEST_CASE("a tab is kept by a double click, its menu and the edits of its file", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t preview = openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower", TabUse::Preview).id;
    CHECK(tabs.keep(preview));
    CHECK_FALSE(tabs.keep(preview));
    // the next browse adds a tab rather than replacing the one kept
    const std::uint64_t next = openAsset(tabs, "Maps/a.omp|0", "a", TabUse::Preview).id;
    CHECK(tabs.tabs().size() == 2);
    // unsaved edits of its file mark the preview and keep it
    tabs.setDirtyFiles({"Maps/a.omp"});
    CHECK(tabs.find(next)->dirty);
    CHECK(tabs.find(next)->kept);
    CHECK_FALSE(tabs.find(preview)->dirty);
    // the mark goes with the save, the tab stays kept
    tabs.setDirtyFiles({});
    CHECK_FALSE(tabs.find(next)->dirty);
    CHECK(tabs.find(next)->kept);
    // a tab opened later on a dirty file comes marked and kept
    tabs.setDirtyFiles({"Maps/b.omp"});
    const std::uint64_t dirty = openAsset(tabs, "Maps/b.omp|0", "b", TabUse::Preview).id;
    CHECK(tabs.find(dirty)->dirty);
    CHECK(tabs.find(dirty)->kept);
    CHECK(tabs.tabs().size() == 3);
}

TEST_CASE("the title adds the file when two names are equal", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t a =
        tabs.open({TabKind::Asset, "Resources/Tower.psp|7", "Rock", "Resources/Tower.psp"}, TabUse::Kept).id;
    CHECK(tabs.title(a) == "Rock");
    const std::uint64_t b =
        tabs.open({TabKind::Asset, "Resources/Halfling.psp|9", "Rock", "Resources/Halfling.psp"}, TabUse::Kept).id;
    CHECK(tabs.title(a) == "Rock (Tower.psp)");
    CHECK(tabs.title(b) == "Rock (Halfling.psp)");
    // the same name in the same file: the whole key tells them apart
    const std::uint64_t c =
        tabs.open({TabKind::Asset, "Resources/Tower.psp|8", "Rock", "Resources/Tower.psp"}, TabUse::Kept).id;
    CHECK(tabs.title(c) == "Rock (Resources/Tower.psp|8)");
    CHECK(tabs.title(a) == "Rock (Resources/Tower.psp|7)");
    CHECK(tabs.title(b) == "Rock (Halfling.psp)");
    tabs.close(c);
    tabs.close(b);
    CHECK(tabs.title(a) == "Rock");
    CHECK(tabs.title(99).empty());
}

TEST_CASE("a tab keeps the status line it left the front with", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t map = openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower", TabUse::Kept).id;
    const std::uint64_t preview = openAsset(tabs, "a.psp|1", "a", TabUse::Preview).id;
    tabs.setStatus(map, "The Tower - 512 x 512 cells");
    tabs.setStatus(preview, "a - 512 x 512, DXT3");
    tabs.setStatus(99, "nothing");
    CHECK(tabs.find(map)->status == "The Tower - 512 x 512 cells");
    // kept and moved, the line stays with its tab
    tabs.keep(preview);
    tabs.move(1, 0);
    CHECK(tabs.find(preview)->status == "a - 512 x 512, DXT3");
    // a preview taken over is a new tab with no line of its own
    const std::uint64_t next = openAsset(tabs, "b.psp|1", "b", TabUse::Preview).id;
    CHECK(tabs.find(next)->status.empty());
    // the same document opened again keeps its tab and its line
    openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower", TabUse::Preview);
    CHECK(tabs.find(map)->status == "The Tower - 512 x 512 cells");
}

TEST_CASE("the tab of an edited file that was in front last", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t record = openAsset(tabs, "Resources/Tower.psp|7", "Rock", TabUse::Parked).id;
    CHECK(tabs.lastUsedOf("Resources/Tower.psp")->id == record);
    const std::uint64_t other = openAsset(tabs, "Resources/Tower.psp|8", "Stone", TabUse::Kept).id;
    const std::uint64_t map = openAsset(tabs, "Maps/a.omp|0", "a", TabUse::Kept).id;
    CHECK(tabs.lastUsedOf("Resources/Tower.psp")->id == other);
    tabs.bringToFront(record);
    tabs.bringToFront(map);
    CHECK(tabs.lastUsedOf("Resources/Tower.psp")->id == record);
    CHECK(tabs.lastUsedOf("Maps/b.omp") == nullptr);
    CHECK(tabs.lastUsedOf("") == nullptr);
}

TEST_CASE("a screen reader names a tab by its title, its mark and the preview", "[app][tabs]")
{
    DocumentTabs tabs;
    const std::uint64_t map = openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower.omp", TabUse::Kept).id;
    const std::uint64_t preview = openAsset(tabs, "Resources/Env Elf.prp|4", "Sacred_grass1.dds", TabUse::Preview).id;
    CHECK(tabs.spokenTitle(map) == "Tower.omp");
    CHECK(tabs.spokenTitle(preview) == "Sacred_grass1.dds, preview");
    tabs.setDirtyFiles({"Maps/Tower/Tower.omp"});
    CHECK(tabs.spokenTitle(map) == "Tower.omp *");
    // a second tab of the same name: the file comes into the name as into the title
    const std::uint64_t other = openAsset(tabs, "Maps/b.omp|0", "Tower.omp", TabUse::Preview).id;
    CHECK(tabs.spokenTitle(other) == "Tower.omp (b.omp), preview");
    CHECK(tabs.spokenTitle(map) == "Tower.omp (Tower.omp) *");
    CHECK(tabs.spokenTitle(99).empty());
}

TEST_CASE("a link followed from the tab in front keeps that tab", "[app][tabs]")
{
    DocumentTabs tabs;
    // a map opened by browsing stands in the preview
    const std::uint64_t map = openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower.omp", TabUse::Preview).id;
    // a script of it opened from the Inspector: the map is kept, the script is a preview beside it
    const TabOpening script = openAsset(tabs, "Maps/Tower/Tower.omp|script:PQ_R2", "PQ_R2", TabUse::Step);
    CHECK(script.added);
    CHECK_FALSE(script.dropped);
    CHECK(tabs.find(map)->kept);
    CHECK_FALSE(tabs.find(script.id)->kept);
    CHECK(frontName(tabs) == "PQ_R2");
    // a link of the preview in its turn keeps it
    const std::uint64_t picture = openAsset(tabs, "Resources/Env Elf.prp|4", "grass", TabUse::Step).id;
    CHECK(tabs.find(script.id)->kept);
    CHECK(names(tabs) == std::vector<std::string>{"Tower.omp", "PQ_R2", "grass"});
    // from a kept tab a link takes the preview tab where it stands
    tabs.bringToFront(map);
    const TabOpening other = openAsset(tabs, "Maps/Tower/Tower.omp|script:PQ_R3", "PQ_R3", TabUse::Step);
    REQUIRE(other.dropped);
    CHECK(*other.dropped == picture);
    CHECK(names(tabs) == std::vector<std::string>{"Tower.omp", "PQ_R2", "PQ_R3"});
    // browsing replaces the preview as before
    openAsset(tabs, "Sounds/a.psp|1", "wind", TabUse::Preview);
    CHECK(names(tabs) == std::vector<std::string>{"Tower.omp", "PQ_R2", "wind"});
    // a link to the document in front leaves its preview a preview
    openAsset(tabs, "Sounds/a.psp|1", "wind", TabUse::Step);
    CHECK_FALSE(tabs.find(TabKind::Asset, "Sounds/a.psp|1")->kept);
    // a link to a document with a tab brings that tab and keeps the one it came from
    openAsset(tabs, "Maps/Tower/Tower.omp|0", "Tower.omp", TabUse::Step);
    CHECK(frontName(tabs) == "Tower.omp");
    CHECK(tabs.find(TabKind::Asset, "Sounds/a.psp|1")->kept);
    CHECK(tabs.tabs().size() == 3);
}

TEST_CASE("a long tab name is cut at a character with dots behind it", "[app][tabs]")
{
    CHECK(th::app::shortTabName("BUYABLE_CS / Script - SetBannerState 0") == "BUYABLE_CS / Script - SetBannerState 0");
    const std::string longName(60, 'a');
    CHECK(th::app::shortTabName(longName) == std::string(45, 'a') + "...");
    CHECK(th::app::shortTabName(longName).size() == th::app::kTabNameLongest);
    // a two byte character across the cut stays whole
    const std::string accented = std::string(44, 'a') + "\xC3\xA9" + std::string(20, 'b');
    CHECK(th::app::shortTabName(accented) == std::string(44, 'a') + "...");
}
