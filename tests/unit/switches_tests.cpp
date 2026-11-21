// The switches of the window read off the command line: every name the README
// lists lands in its field, an unknown name is refused while the switches
// around it still parse, and the arguments are read the way main() always read
// them (each one looked at as a name, the value of a switch included).

#include "switches.hpp"

#include <catch2/catch_test_macros.hpp>
#include <functional>
#include <string>
#include <vector>

using namespace th::app;

namespace {

ParsedSwitches parse(std::vector<std::string> arguments)
{
    arguments.insert(arguments.begin(), "TowerHeart.exe");
    return parseSwitches(arguments);
}

struct NamedSwitch
{
    std::string name;
    std::function<std::string(const Switches&)> value;
};

std::string firstMove(const Switches& switches)
{
    return switches.moves.empty() ? std::string() : switches.moves.front().first + "=" + switches.moves.front().second;
}

const std::vector<NamedSwitch>& namedSwitches()
{
    static const std::vector<NamedSwitch> all = {
        {"--open", [](const Switches& s) { return s.opens.empty() ? std::string() : s.opens.back(); }},
        {"--tab", [](const Switches& s) { return s.tab; }},
        {"--layout-preset", [](const Switches& s) { return s.layoutPreset; }},
        {"--map-show", [](const Switches& s) { return s.mapShow; }},
        {"--map-env", [](const Switches& s) { return s.mapEnvironment; }},
        {"--map-structure-state", [](const Switches& s) { return s.mapStructureState; }},
        {"--map-stage", [](const Switches& s) { return s.mapStage; }},
        {"--map-ints", [](const Switches& s) { return s.mapInts; }},
        {"--map-save-slot", [](const Switches& s) { return s.mapSaveSlot; }},
        {"--gizmo", [](const Switches& s) { return s.gizmo; }},
        {"--helper-boxes", [](const Switches& s) { return s.helperBoxes; }},
        {"--map-select", [](const Switches& s) { return s.mapSelect; }},
        {"--view", [](const Switches& s) { return s.view; }},
        {"--outliner", [](const Switches& s) { return s.outliner; }},
        {"--lab", [](const Switches& s) { return s.lab; }},
        {"--document", [](const Switches& s) { return s.document; }},
        {"--quest", [](const Switches& s) { return s.quest; }},
        {"--hover", [](const Switches& s) { return s.hover; }},
        {"--save-mod", [](const Switches& s) { return s.saveMod; }},
        {"--play", [](const Switches& s) { return s.play; }},
        {"--part", [](const Switches& s) { return s.part.value_or(std::string()); }},
        {"--overlays", [](const Switches& s) { return s.overlays; }},
        {"--texture", [](const Switches& s) { return s.texture; }},
        {"--window", [](const Switches& s) { return s.window; }},
        {"--sound", [](const Switches& s) { return s.sound; }},
        {"--video", [](const Switches& s) { return s.video; }},
        {"--script", [](const Switches& s) { return s.script; }},
        {"--xml", [](const Switches& s) { return s.xml; }},
        {"--console", [](const Switches& s) { return s.console; }},
        {"--settings", [](const Switches& s) { return s.settings; }},
        {"--export", [](const Switches& s) { return s.exportTo; }},
        {"--audit", [](const Switches& s) { return s.audit; }},
        {"--edit", [](const Switches& s) { return s.edits.empty() ? std::string() : s.edits.front(); }},
    };
    return all;
}

} // namespace

TEST_CASE("every switch with a value of its own lands in its field", "[app][switches]")
{
    for (const NamedSwitch& named : namedSwitches()) {
        INFO(named.name);
        const ParsedSwitches parsed = parse({"Overlord.thproj", named.name, "value of " + named.name});
        CHECK(parsed.refused.empty());
        CHECK(named.value(parsed.switches) == "value of " + named.name);
    }
}

TEST_CASE("the switches of the selection and of the moves keep their names and order", "[app][switches]")
{
    for (const std::string name : {"--select", "--box", "--drag", "--nudge", "--rotate", "--move-axis"}) {
        INFO(name);
        const ParsedSwitches parsed = parse({name, "33554756 2,0"});
        CHECK(parsed.refused.empty());
        CHECK(firstMove(parsed.switches) == name + "=33554756 2,0");
    }
    const Switches switches = parse({"--select", "1,2", "--drag", "1 2,0", "--box", "0,0,9,9"}).switches;
    REQUIRE(switches.moves.size() == 3);
    CHECK(switches.moves[0].first == "--select");
    CHECK(switches.moves[1].first == "--drag");
    CHECK(switches.moves[2].first == "--box");

    const Switches added = parse({"--edit", "remove entity=7", "--add", "template=5 position=1,2,3"}).switches;
    CHECK(added.edits == std::vector<std::string>{"remove entity=7", "add template=5 position=1,2,3"});
}

TEST_CASE("an unknown switch is refused and the switches around it still parse", "[app][switches]")
{
    const ParsedSwitches parsed =
        parse({"Overlord.thproj", "--frobnicate", "x", "--open", "Maps/Tower/Tower.omp", "--undo", "--nonesuch"});
    REQUIRE(parsed.refused.size() == 2);
    CHECK(parsed.refused[0].message == "unknown switch: --frobnicate");
    CHECK(parsed.refused[1].message == "unknown switch: --nonesuch");
    CHECK(parsed.switches.project == "Overlord.thproj");
    CHECK(parsed.switches.opens == std::vector<std::string>{"Maps/Tower/Tower.omp"});
    CHECK(parsed.switches.undo == 1);

    // the argument behind an unknown switch is no value of it: it is read as
    // a name in its turn
    const ParsedSwitches behind = parse({"--frobnicate", "--open", "a"});
    CHECK(behind.refused.size() == 1);
    CHECK(behind.switches.opens == std::vector<std::string>{"a"});

    // a single dash and a plain word are no switch to refuse
    CHECK(parse({"-style", "fusion", "word"}).refused.empty());
}

TEST_CASE("the command line is read as main always read it", "[app][switches]")
{
    // the value of a switch is a value whatever it looks like, and still read
    // as a name in its turn; a switch with a value standing last takes none
    const ParsedSwitches values = parse({"--edit", "--frobnicate", "--edit", "--undo", "--open"});
    CHECK(values.refused.empty());
    CHECK(values.switches.edits == std::vector<std::string>{"--frobnicate", "--undo"});
    CHECK(values.switches.undo == 1);
    CHECK(values.switches.opens.empty());

    // the last value of a repeated switch, every --open kept in its order and
    // every --undo counted
    const Switches repeated =
        parse({"--tab", "1", "--open", "a", "--undo", "--open", "b", "--undo", "--tab", "3"}).switches;
    CHECK(repeated.opens == std::vector<std::string>{"a", "b"});
    CHECK(repeated.tab == "3");
    CHECK(repeated.undo == 2);
    CHECK_FALSE(repeated.part.has_value());
    CHECK(parse({"--part", ""}).switches.part == std::string());

    // the project is the first argument when it names a .thproj file
    CHECK(parse({"D:/Projects/Overlord.THPROJ"}).switches.project == "D:/Projects/Overlord.THPROJ");
    CHECK(parse({"--open", "Overlord.thproj"}).switches.project.empty());
    CHECK(parse({}).switches.project.empty());
}
