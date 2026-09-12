// The shortcut table of the window: one place both the menus (which set
// their QAction::shortcut from it) and the Help > Keyboard shortcuts dialog
// (which lists it) read, so the two cannot drift apart at the next edit. Free
// of Qt, like layout_state - the table itself never touches QKeySequence.

#include "key_layout.hpp"
#include "shortcut_table.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <map>
#include <set>
#include <string>

using namespace th::app;

TEST_CASE("every Shortcut value has exactly one row", "[app][shortcut]")
{
    const std::span<const ShortcutEntry> table = shortcutTable();
    REQUIRE(table.size() == kShortcutCount);

    std::set<Shortcut> ids;
    for (const ShortcutEntry& entry : table) {
        CHECK(ids.insert(entry.id).second);
    }
    CHECK(ids.size() == kShortcutCount);

    // the lookup finds the same row the table carries
    CHECK(std::string(shortcutEntry(Shortcut::FrameScene).keys) == "F");
    CHECK(std::string(shortcutEntry(Shortcut::Quit).keys) == "Ctrl+Q");
}

TEST_CASE("every row names its keys, its title and where it acts", "[app][shortcut]")
{
    for (const ShortcutEntry& entry : shortcutTable()) {
        CHECK_FALSE(std::string(entry.keys).empty());
        CHECK_FALSE(std::string(entry.title).empty());
        CHECK_FALSE(std::string(entry.where).empty());
    }
}

TEST_CASE("no group repeats a key", "[app][shortcut]")
{
    std::map<std::string, std::set<std::string>> seenByGroup;
    for (const ShortcutEntry& entry : shortcutTable()) {
        CHECK(seenByGroup[entry.where].insert(entry.keys).second);
    }
}

TEST_CASE("a bare letter or digit is one latinKeyForVirtualKey answers", "[app][shortcut]")
{
    // an OEM punctuation key or a modifier name is fine unaccompanied; a bare
    // letter or digit is a real QAction shortcut only where the layout filter
    // (key_layout.hpp) can also read it back on a non-Latin keyboard, or the
    // shortcut is simply dead there
    for (const ShortcutEntry& entry : shortcutTable()) {
        const std::string keys = entry.keys;
        if (keys.size() != 1 || std::isalnum(static_cast<unsigned char>(keys[0])) == 0) {
            continue;
        }
        const auto virtualKey = static_cast<unsigned int>(std::toupper(static_cast<unsigned char>(keys[0])));
        CHECK(latinKeyForVirtualKey(virtualKey) == static_cast<int>(virtualKey));
    }
}
