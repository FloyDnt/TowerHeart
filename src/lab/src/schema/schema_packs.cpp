#include "tables.hpp"

// Resource packs: the top level list of a pack, the namespace items that hold
// the templates, and the data tables that only System.psp carries. The fixed
// 176 byte header in front of the list is not a list, so it has no entry here.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kPack[] = {
    {"19", "saveCounter", FieldType::Int32,
     "1 to 4307, absent in 34 packs; it matches no count of the pack, so a counter of editor saves is the reading "
     "that is left.",
     Confidence::Hypothesis},
    {"20", "packId", FieldType::Int32, "Id of the pack, the same number as the header; System.psp leaves it out.",
     Confidence::Fact},
    {"22", "title", FieldType::String, "Title of the pack.", Confidence::Fact, true},
    {"26", "records", FieldType::Records, "The main asset list: meshes, models, textures, materials and sounds.",
     Confidence::Fact, true},
    {"28", "editorXml", FieldType::List, "The XML block of the editor, a string table of the pack.", Confidence::Fact},
    {"28/10", "sourcePath", FieldType::String, "Path the XML was written from on the machine of the editor.",
     Confidence::Fact},
    {"28/11", "size", FieldType::Int32, "Size of the text that follows.", Confidence::Fact},
    {"28/12", "text", FieldType::String, "The XML text itself.", Confidence::Fact},
};

// A namespace is an item of the pack list with no class bytes of its own, so
// a sweep that walks every item reaches the other items too and none of the
// three fields can be asked for in full.
constexpr FieldEntry kNamespace[] = {
    {"20", "number", FieldType::String,
     "Number of the namespace, the same one the chunks of its records carry; every namespace has it.",
     Confidence::Fact},
    {"21", "records", FieldType::Records, "The templates and editor objects of the namespace; every namespace has it.",
     Confidence::Fact},
    {"30", "groups", FieldType::Records,
     "The editor folders its records are sorted into, empty in most namespaces; every namespace has it.",
     Confidence::Fact},
};

constexpr FieldEntry kEditorGroup[] = {
    {"10", "name", FieldType::String, "Name of the editor folder, Trees or Dwarf SFX.", Confidence::Fact, true},
    {"11", "id", FieldType::Int32, "Id of the folder, 0 to 16; the middle part of the chunk of its records.",
     Confidence::Fact, true},
};

constexpr FieldEntry kSystemTables[] = {
    {"27", "animationBanks", FieldType::Strings, "34 paths of the .CLB animation banks.", Confidence::Fact},
    {"60", "levelTable", FieldType::List,
     "Nine sub lists of thresholds that grow with the level; what the columns cost or award is a guess.",
     Confidence::Hypothesis},
    {"69", "forge", FieldType::List,
     "The forge and the armoury of the tower: the price of every upgrade step and the string keys of its "
     "description.",
     Confidence::Fact},
    {"70", "campaign", FieldType::List,
     "The campaign: domains and their sub maps, gates, story variables, morality forks, minion names, the buyables "
     "of the tower and the debug commands.",
     Confidence::Fact},
    {"70/92", "buyables", FieldType::Records,
     "The 45 rooms, banners and upgrades the tower is rebuilt with, each keeping two Lua chunks.", Confidence::Fact},
    {"70/98", "debugCommands", FieldType::Records, "The 62 debug commands, each keeping one Lua chunk.",
     Confidence::Fact},
    {"70/99", "quests", FieldType::List,
     "A copy of System_Quests.spf byte for byte: its size and the list of the 82 quest records, 28 of which keep a "
     "Lua chunk.",
     Confidence::Fact},
    {"71", "targetPriorities", FieldType::List,
     "The target priority sets: {40 f32 10, 43 byte, 45 -> {10 next id 11, 1 -> seven records (59,0,70,0)}, 46 f32 "
     "10}; the chase and guard behaviours of the characters name a set by id.",
     Confidence::Fact},
    {"71/45/10", "nextSetId", FieldType::Int32, "Above every set id, 11 in the game.", Confidence::Fact},
    {"71/45/1", "sets", FieldType::Records, "The seven target priority sets, ids 4 to 10.", Confidence::Fact},
    {"74", "playerColors", FieldType::Ints, "Eight packed colours.", Confidence::Hypothesis},
    {"78", "actionSlots", FieldType::List,
     "{40 i32 5121}, 57 bound slots among the field ids 41 to 115, each list {20 -> {19 global id, 20 name}}: an "
     "event of the engine bound to a record of the system pack, a sound action on 54 slots (Recall Minion, Set "
     "Rally Flag, the spell selections) and a particle effect on three (Cursor twice, Fire_Small_Outside); twelve "
     "more fields are numbers (82 i32 128, 83 f32 0.7, 101 and 104-108 i32 5121 again).",
     Confidence::Fact},
    {"78/40", "version", FieldType::Int32, "5121 in the game.", Confidence::Hypothesis},
    {"82", "questsTable", FieldType::List, "System_Quests.xml: the string table of the quests.", Confidence::Fact},
    {"83", "generalMessages", FieldType::List, "Tower_GeneralMessages.xml.", Confidence::Fact},
    {"84", "tutorialMouse", FieldType::List, "TutorialMessages_Mouse.xml.", Confidence::Fact},
    {"85", "tutorialGamepad", FieldType::List, "TutorialMessages_Gamepad.xml.", Confidence::Fact},
    {"86", "particleMap", FieldType::List,
     "{10 size, 11 table}: the magic CPT_, one byte, then the 95 cells of the particle atlas as sixteen bytes "
     "each.",
     Confidence::Fact},
    {"87", "particleMapConsole", FieldType::List, "The same table behind the magic CPTX with 88 cells.",
     Confidence::Fact},
    {"88", "multiplayerMaps", FieldType::List, "The six paths of the multiplayer maps.", Confidence::Fact},
    {"90", "credits", FieldType::List, "FE_Credits.xml.", Confidence::Fact},
};

// The campaign records that hold Lua byte code outside the namespaces. Both
// classes live in item 70 of System.psp and nowhere else.
constexpr FieldEntry kTowerBuyable[] = {
    {"1", "id", FieldType::Int32, "Id of the entry, 1 to 57, unique over the 45.", Confidence::Fact, true},
    {"2", "name", FieldType::String, "Name of the entry, Banner 02 R 01 or Block 010 - V1.", Confidence::Fact, true},
    {"40", "nameKey", FieldType::Ref, "String key of the menu entry, SYSTEM_RPK@BUYABLE_MENU_NAME@...",
     Confidence::Fact, true},
    {"41", "descriptionKey", FieldType::Ref, "String key of its description, SYSTEM_RPK@BUYABLE_MENU_DESC@...",
     Confidence::Fact, true},
    {"42", "scriptOnBought", FieldType::List,
     "Lua chunk run once the entry is bought: every one of the 45 raises the cutscene event of the entry with the "
     "suffix _BOUGHT.",
     Confidence::Fact, true},
    {"43", "scriptOnShown", FieldType::List,
     "Lua chunk raising the same cutscene event without the suffix; what the game shows on it is not settled.",
     Confidence::Hypothesis, true},
    {"44", "price", FieldType::Int32, "10 to 5000, on 44 of the 45; the one without it is the broken starting banner.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kDebugCommand[] = {
    {"20", "script", FieldType::List, "Lua chunk the command runs.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Name of the command, Unlock Tower Heart or Set Corruption Lvl3.",
     Confidence::Fact, true},
};

constexpr ClassSchema kClasses[] = {
    {"pack", ClassFlag(), false, Scope::Pack, "The top level list of a resource pack, after its 176 byte header.",
     kPack},
    {"packNamespace", ClassFlag(), false, Scope::Pack,
     "One namespace item of a pack: its templates and the editor folders they sit in.", kNamespace, "pack", "*"},
    {"editorGroup", ClassFlag(87, 0, 0, 4), true, Scope::Pack, "One editor folder of a namespace.", kEditorGroup,
     "packNamespace", "30/1/*"},
    {"systemTables", ClassFlag(), false, Scope::Pack,
     "The top level items 60 and above of System.psp: tables of game data rather than namespaces.", kSystemTables},
    {"towerBuyable", ClassFlag(191, 0, 70, 0), true, Scope::Pack,
     "One entry of the buy menu of the tower: its two scripts, its price and its string keys.", kTowerBuyable},
    {"debugCommand", ClassFlag(199, 0, 70, 0), true, Scope::Pack, "One debug command of the campaign and its script.",
     kDebugCommand},
};

} // namespace

std::span<const ClassSchema> packs()
{
    return kClasses;
}

} // namespace th::lab::tables
