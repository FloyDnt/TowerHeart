#include "switches.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>

namespace th::app {
namespace {

/// How a switch takes its value.
enum class SwitchKind
{
    Text,   // a text of its own, the last one given
    Open,   // one more asset of --open
    Part,   // the text of --part
    Undo,   // no value: counted
    Edit,   // one more edit line
    Add,    // one more edit line, "add <value>"
    Entity, // one more step of `moves`, by name
};

struct SwitchRow
{
    std::string_view name;
    SwitchKind kind = SwitchKind::Text;
    std::string Switches::* text = nullptr;
};

/// Every switch the window reads.
constexpr SwitchRow kSwitchRows[] = {
    {"--open", SwitchKind::Open},
    {"--tab", SwitchKind::Text, &Switches::tab},
    {"--play", SwitchKind::Text, &Switches::play},
    {"--part", SwitchKind::Part},
    {"--overlays", SwitchKind::Text, &Switches::overlays},
    {"--texture", SwitchKind::Text, &Switches::texture},
    {"--material", SwitchKind::Text, &Switches::material},
    {"--window", SwitchKind::Text, &Switches::window},
    {"--view", SwitchKind::Text, &Switches::view},
    {"--map-show", SwitchKind::Text, &Switches::mapShow},
    {"--map-env", SwitchKind::Text, &Switches::mapEnvironment},
    {"--map-structure-state", SwitchKind::Text, &Switches::mapStructureState},
    {"--map-stage", SwitchKind::Text, &Switches::mapStage},
    {"--map-ints", SwitchKind::Text, &Switches::mapInts},
    {"--gizmo", SwitchKind::Text, &Switches::gizmo},
    {"--helper-boxes", SwitchKind::Text, &Switches::helperBoxes},
    {"--map-save-slot", SwitchKind::Text, &Switches::mapSaveSlot},
    {"--sound", SwitchKind::Text, &Switches::sound},
    {"--video", SwitchKind::Text, &Switches::video},
    {"--map-select", SwitchKind::Text, &Switches::mapSelect},
    {"--outliner", SwitchKind::Text, &Switches::outliner},
    {"--script", SwitchKind::Text, &Switches::script},
    {"--xml", SwitchKind::Text, &Switches::xml},
    {"--lab", SwitchKind::Text, &Switches::lab},
    {"--document", SwitchKind::Text, &Switches::document},
    {"--quest", SwitchKind::Text, &Switches::quest},
    {"--layout-preset", SwitchKind::Text, &Switches::layoutPreset},
    {"--console", SwitchKind::Text, &Switches::console},
    {"--settings", SwitchKind::Text, &Switches::settings},
    {"--export", SwitchKind::Text, &Switches::exportTo},
    {"--audit", SwitchKind::Text, &Switches::audit},
    {"--edit", SwitchKind::Edit},
    {"--add", SwitchKind::Add},
    {"--drag", SwitchKind::Entity},
    {"--nudge", SwitchKind::Entity},
    {"--rotate", SwitchKind::Entity},
    {"--move-axis", SwitchKind::Entity},
    {"--select", SwitchKind::Entity},
    {"--box", SwitchKind::Entity},
    {"--hover", SwitchKind::Text, &Switches::hover},
    {"--save-mod", SwitchKind::Text, &Switches::saveMod},
    {"--undo", SwitchKind::Undo},
};

/// The row that names a switch; a name no row carries is refused.
Result<const SwitchRow*> findSwitch(std::string_view name)
{
    const auto found = std::find_if(std::begin(kSwitchRows), std::end(kSwitchRows),
                                    [name](const SwitchRow& row) { return row.name == name; });
    if (found == std::end(kSwitchRows)) {
        return Error("unknown switch: " + std::string(name));
    }
    return &*found;
}

/// Takes `value` as the value of the switch of `row`.
void takeSwitch(Switches& switches, const SwitchRow& row, const std::string& value)
{
    switch (row.kind) {
    case SwitchKind::Text: switches.*row.text = value; break;
    case SwitchKind::Open: switches.opens.push_back(value); break;
    case SwitchKind::Part: switches.part = value; break;
    case SwitchKind::Undo: break;
    case SwitchKind::Edit: switches.edits.push_back(value); break;
    case SwitchKind::Add: switches.edits.push_back("add " + value); break;
    case SwitchKind::Entity: switches.moves.emplace_back(std::string(row.name), value); break;
    }
}

/// Whether `text` ends in `suffix`, the letters compared without case.
bool endsWithNoCase(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() &&
           std::equal(suffix.begin(), suffix.end(), text.end() - static_cast<std::ptrdiff_t>(suffix.size()),
                      [](char a, char b) {
                          return std::tolower(static_cast<unsigned char>(a)) ==
                                 std::tolower(static_cast<unsigned char>(b));
                      });
}

} // namespace

ParsedSwitches parseSwitches(const std::vector<std::string>& arguments)
{
    ParsedSwitches parsed;
    Switches& switches = parsed.switches;
    if (arguments.size() > 1 && endsWithNoCase(arguments[1], ".thproj")) {
        switches.project = arguments[1];
    }
    bool valueOfSwitch = false; // the argument is the value of the switch before it
    for (size_t i = 1; i < arguments.size(); ++i) {
        const std::string& argument = arguments[i];
        const bool isValue = std::exchange(valueOfSwitch, false);
        if (!argument.starts_with("--")) {
            continue;
        }
        const Result<const SwitchRow*> row = findSwitch(argument);
        if (!row) {
            if (!isValue) {
                parsed.refused.push_back(row.error());
            }
            continue;
        }
        if ((*row)->kind == SwitchKind::Undo) {
            ++switches.undo;
        } else if (i + 1 < arguments.size()) {
            takeSwitch(switches, **row, arguments[i + 1]);
            valueOfSwitch = true;
        }
    }
    return parsed;
}

} // namespace th::app
