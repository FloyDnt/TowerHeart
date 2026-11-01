#include "tables.hpp"

// Resource packs: the top level list of a pack, the namespace items that hold
// the templates, and the data tables that only System.psp carries. The fixed
// 176 byte header in front of the list is not a list, so it has no entry here.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kPack[] = {
    {"19", "nextGlobalIndex", FieldType::Int32,
     "The next index of the global ids the pack hands out, (pack id << 22) | index: one above the highest index "
     "of its own templates in 141 packs, higher still in 12 where templates were deleted, lower in two; absent "
     "in 34 packs.",
     Confidence::Fact},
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
    {"27", "libraries", FieldType::Strings,
     "34 paths of .CLB libraries, the source files of the editor: the stem of each is the namespace in the chunks "
     "of the records built from it, [FIREOBJ]OBJ\\0 or [PARTICLES]TX\\0. 33 of them name records of other "
     "packs, the System Content ones mostly; 18 packs carry such a list of the libraries they reach into.",
     Confidence::Fact},
    {"60", "minionSettings", FieldType::List,
     "The minion settings: nine morale levels, the morale numbers, the target priority sets of the objects the "
     "minions are sent at, the drown settings and fifteen stealth levels, in the order of the property table of "
     "the executable.",
     Confidence::Fact},
    {"60/35", "moraleLevel1", FieldType::List,
     "Morale Level 1 of nine, items 35 to 43: {20 required points, 21 move speed bonus %, 22 attack speed bonus %, "
     "23 damage bonus}.",
     Confidence::Fact},
    {"60/35/20", "requiredPoints", FieldType::Int32, "10, 20, 40, 70, 110, 150, 200, 250 and 300 over the nine levels.",
     Confidence::Fact},
    {"60/35/21", "moveSpeedBonus", FieldType::Byte, "Per cent, 10 to 50 over the levels.", Confidence::Fact},
    {"60/35/22", "attackSpeedBonus", FieldType::Byte, "Per cent, 20 to 100 over the levels.", Confidence::Fact},
    {"60/36/23", "damageBonus", FieldType::Int32, "2 to 9 over levels 2 to 9; the first level writes an empty block.",
     Confidence::Fact},
    {"60/44", "maxMoralePoints", FieldType::Int32, "400, above the 300 of the last level.", Confidence::Fact},
    {"60/45", "sustainMoraleTime", FieldType::Float32, "3 seconds.", Confidence::Fact},
    {"60/46", "moraleReductionAtMinionDeath", FieldType::Int32, "50.", Confidence::Fact},
    {"60/47", "moraleReductionAtAvatarDown", FieldType::Int32, "50.", Confidence::Fact},
    {"60/48", "moraleMultiplierAtDismemberment", FieldType::Float32, "2.", Confidence::Fact},
    {"60/49", "moraleMultiplierAtCollapse", FieldType::Float32, "3.", Confidence::Fact},
    {"60/50", "moraleIncreaseAtBeverage", FieldType::Int32, "500.", Confidence::Fact},
    {"60/51", "objectTargetPriorities", FieldType::List,
     "{10 next id 141, 1 -> 34 target priority sets (59,0,70,0)}: the sets of the objects and gates the minions "
     "are sent at, Rally Flag, Wheel, Pushable or Minion Gate, Brown, ids 105 to 140; their fields 24, 27 and 31 "
     "carry no name yet.",
     Confidence::Fact},
    {"60/54", "minionSearchRadiusMax", FieldType::Float32,
     "15; the property after Minion Search Radius Min, inside its range of 0 to 40 m.", Confidence::Hypothesis},
    {"60/55", "value55", FieldType::Float32, "0.3.", Confidence::Hypothesis},
    {"60/59", "value59", FieldType::Float32, "10.", Confidence::Hypothesis},
    {"60/65", "drownSettings", FieldType::List,
     "{20 f32 0.25, 23 f32 0.25}: Percentage of Max HitPoints and Move Speed of the drown settings by the order "
     "of their properties.",
     Confidence::Hypothesis},
    {"60/70", "stealthLevel1", FieldType::List,
     "Minion Stealth Level #01 of fifteen, items 70 to 79 and 81 to 85, every one an empty block in the game.",
     Confidence::Hypothesis},
    {"60/80", "followFailGuardTime", FieldType::Float32,
     "3 seconds: how long a minion that cannot follow the Overlord waits before it guards.", Confidence::Hypothesis},
    {"61", "detailPreset1", FieldType::List,
     "The lowest of four graphics detail presets, items 61 to 64: every effect flag off (34 to 39 zero bytes), "
     "debris and particle detail 0.3 (41, 42), no shadow flag. The properties are those the configuration tool "
     "offers per preset.",
     Confidence::Fact},
    {"61/41", "debrisDetail", FieldType::Float32, "0.3 in the first preset, 0.6 in the second, 1 by default.",
     Confidence::Hypothesis},
    {"61/42", "maxParticleDetail", FieldType::Float32, "0.3 in the first preset, 0.6 in the second, 1 by default.",
     Confidence::Hypothesis},
    {"62", "detailPreset2", FieldType::List,
     "The second detail preset: shadows on (25), two effect flags off (34, 37), detail 0.6.", Confidence::Fact},
    {"62/25", "shadowsEnabled", FieldType::Bool8, "1 in presets 2 to 4, absent in the first.", Confidence::Hypothesis},
    {"63", "detailPreset3", FieldType::List, "The third detail preset: every effect on, 28 = 40, 40 = 2.",
     Confidence::Fact},
    {"64", "detailPreset4", FieldType::List, "The fourth detail preset: the defaults with shadows on.",
     Confidence::Fact},
    {"65", "camera", FieldType::List,
     "The camera: 46 f32 60, the field of view by its range, and 47 to 49 three camera shakes of the same "
     "numbers.",
     Confidence::Fact},
    {"65/46", "fieldOfView", FieldType::Float32, "60 degrees.", Confidence::Hypothesis},
    {"65/47", "shakeTumble", FieldType::List,
     "{20 iterations 2, 21 min frequency 40, 22 max frequency 60, 23 min amplitude 0.15, 24 max amplitude 0.3, "
     "25 relaxation 0.5, 26 direction x y z}; 48 and 49 are the same, Collide and Explosion by the order of the "
     "properties.",
     Confidence::Fact},
    {"69", "forge", FieldType::List,
     "The forge and the armoury of the tower: the price of every upgrade step and the string keys of its "
     "description.",
     Confidence::Fact},
    {"70", "campaign", FieldType::List,
     "The campaign: domains and their sub maps, gates, story variables, morality forks, minion names, the buyables "
     "of the tower and the debug commands.",
     Confidence::Fact},
    {"70/52", "domain1", FieldType::List,
     "The first domain, Mellow Hills; items 52 to 56 are the five domains of the story, 57 the dungeon, 58 a test "
     "domain and 88 the spawning pit, all in the same shape.",
     Confidence::Fact},
    {"70/52/2", "domainName", FieldType::String, "Name of the domain in the editor, Mellow Hills.", Confidence::Fact},
    {"70/52/41", "mainMap", FieldType::String, "Path of the main map, domain_01\\Main Domain\\HalflingMain.omp.",
     Confidence::Fact},
    {"70/52/42", "subdomains", FieldType::List,
     "{10 next id, 1 -> the sub maps (94,0,70,0)}; a quest names one by its place in this list.", Confidence::Fact},
    {"70/52/44", "mainGateName", FieldType::String,
     "Main Gate Name (Gate 0), Lake Side; 45 to 48 name the gates 1 to 4 where the domain has them.", Confidence::Fact},
    {"70/52/49", "domainNameKey", FieldType::Ref, "{20 SYSTEM_RPK@DOMAIN_NAMES@D1}: the name the game shows.",
     Confidence::Fact},
    {"70/52/52", "mainGateNameKey", FieldType::Ref,
     "Main Gate Name (Localized), {20 SYSTEM_RPK@GATE_NAMES@D1_G0}; 53 to 56 are the keys of the gates 1 to 4.",
     Confidence::Fact},
    {"70/84", "corruptionTitles", FieldType::List,
     "{10 next id 127, 1 -> 35 corruption titles (133,0,70,0)}: the titles the quest scripts activate, "
     "D1_FOOD_GOOD or PEASANT_KILLS_20, with their corruption points.",
     Confidence::Fact},
    {"70/85", "defaultHitPoints", FieldType::Float32,
     "150; Default Hit Points, the property between Corruption Titles and Default Mana.", Confidence::Fact},
    {"70/86", "defaultMana", FieldType::Float32, "150; Default Mana.", Confidence::Fact},
    {"70/87", "dungeonEnemyTypes", FieldType::List,
     "{10 next id 98, 1 -> 34 dungeon enemy types (167,0,70,0)}: Battler Beetle, Bloody Unicorn, the creatures "
     "the dungeon of the tower can spawn.",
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
    {"82/10", "questsSourcePath", FieldType::String, "Path the XML was written from on the machine of the editor.",
     Confidence::Fact},
    {"82/11", "questsSize", FieldType::Int32, "Size of the text that follows, its NUL counted.", Confidence::Fact},
    {"82/12", "questsText", FieldType::String, "The XML text of the table.", Confidence::Fact},
    {"83", "generalMessages", FieldType::List, "Tower_GeneralMessages.xml.", Confidence::Fact},
    {"83/10", "generalMessagesSourcePath", FieldType::String, "Path the XML was written from.", Confidence::Fact},
    {"83/11", "generalMessagesSize", FieldType::Int32, "Size of the text that follows, its NUL counted.",
     Confidence::Fact},
    {"83/12", "generalMessagesText", FieldType::String,
     "The XML text of the table; Language/Tower_GeneralMessages.8ld holds the same text without its NUL.",
     Confidence::Fact},
    {"84", "tutorialMouse", FieldType::List, "TutorialMessages_Mouse.xml.", Confidence::Fact},
    {"84/10", "tutorialMouseSourcePath", FieldType::String, "Path the XML was written from.", Confidence::Fact},
    {"84/11", "tutorialMouseSize", FieldType::Int32, "Size of the text that follows, its NUL counted.",
     Confidence::Fact},
    {"84/12", "tutorialMouseText", FieldType::String, "The XML text of the table.", Confidence::Fact},
    {"85", "tutorialGamepad", FieldType::List, "TutorialMessages_Gamepad.xml.", Confidence::Fact},
    {"85/10", "tutorialGamepadSourcePath", FieldType::String, "Path the XML was written from.", Confidence::Fact},
    {"85/11", "tutorialGamepadSize", FieldType::Int32, "Size of the text that follows, its NUL counted.",
     Confidence::Fact},
    {"85/12", "tutorialGamepadText", FieldType::String, "The XML text of the table.", Confidence::Fact},
    {"86", "particleMap", FieldType::List,
     "{10 size, 11 table}: the magic CPT_, one byte, then the 95 cells of the particle atlas as sixteen bytes "
     "each.",
     Confidence::Fact},
    {"87", "particleMapConsole", FieldType::List, "The same table behind the magic CPTX with 88 cells.",
     Confidence::Fact},
    {"88", "multiplayerMaps", FieldType::List, "The six paths of the multiplayer maps.", Confidence::Fact},
    {"90", "credits", FieldType::List, "FE_Credits.xml.", Confidence::Fact},
    {"90/10", "creditsSourcePath", FieldType::String, "Path the XML was written from.", Confidence::Fact},
    {"90/11", "creditsSize", FieldType::Int32, "Size of the text that follows, its NUL counted.", Confidence::Fact},
    {"90/12", "creditsText", FieldType::String, "The XML text of the table: the credits, rows without a TEXT ID.",
     Confidence::Fact},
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
    {"43", "scriptOnSelected", FieldType::List,
     "Lua chunk run when the entry is selected in the menu, the property after Script OnBought: it raises the "
     "same cutscene event without the suffix.",
     Confidence::Fact, true},
    {"44", "cost", FieldType::Int32,
     "Cost in gold, 10 to 5000, on 44 of the 45; the one without it is the broken starting banner.", Confidence::Fact},
};

// The campaign records of item 70 that hold no byte code: the sub maps of a
// domain, the corruption titles the quest scripts activate and the creatures
// of the dungeon of the tower.
constexpr FieldEntry kSubMap[] = {
    {"2", "name", FieldType::String, "Name of the sub map in the editor, SlaveCamp - Halfling.", Confidence::Fact,
     true},
    {"40", "map", FieldType::String, "Path of the map, domain_01\\Sub 01 - Slave Camp\\SlaveCamp.omp.",
     Confidence::Fact, true},
    {"43", "nameKey", FieldType::Ref, "{20 SYSTEM_RPK@SUB_DOMAIN_NAMES@D1_S1}: the name the game shows.",
     Confidence::Fact, true},
};

constexpr FieldEntry kCorruptionTitle[] = {
    {"1", "id", FieldType::Int32, "Id of the title, unique over the 35.", Confidence::Fact, true},
    {"2", "name", FieldType::String,
     "Name the scripts activate it by, ActivateCorruptionTitle(\"PLAYER1\", \"D1_FOOD_GOOD\").", Confidence::Fact,
     true},
    {"42", "corruptionPoints", FieldType::Int32,
     "-2 on the six _GOOD titles, 1 to 15 on the other 29: what the title adds to the corruption of the Overlord.",
     Confidence::Fact, true},
};

constexpr FieldEntry kDungeonEnemyType[] = {
    {"1", "id", FieldType::Int32, "Id of the type, unique over the 34.", Confidence::Fact, true},
    {"2", "name", FieldType::String, "Name of the type, Battler Beetle.", Confidence::Fact, true},
    {"20", "screenName", FieldType::String, "Screen Name, BROWNBEETLE: the last part of the key in 26.",
     Confidence::Fact, true},
    {"23", "minSpawns", FieldType::Int32, "Min Spawns (>=1): 2 to 50.", Confidence::Fact, true},
    {"24", "maxSpawns", FieldType::Int32, "Max Spawns (>=1).", Confidence::Fact, true},
    {"25", "entryPointAlias", FieldType::String, "Entry Point Alias, DUNGEON_OEP_02 on all 34.", Confidence::Fact,
     true},
    {"26", "screenNameKey", FieldType::Ref, "Screen Name (Localized): {20 SYSTEM_RPK@DUNGEON@BROWNBEETLE}.",
     Confidence::Fact, true},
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
    {"subMap", ClassFlag(94, 0, 70, 0), true, Scope::Pack,
     "One sub map of a domain of the campaign: the map, its name and its key; a quest names it by its place.", kSubMap,
     "systemTables", "70/52/42/1/*"},
    {"corruptionTitle", ClassFlag(133, 0, 70, 0), true, Scope::Pack,
     "One corruption title of the campaign: its name and the corruption points it adds.", kCorruptionTitle,
     "systemTables", "70/84/1/*"},
    {"dungeonEnemyType", ClassFlag(167, 0, 70, 0), true, Scope::Pack,
     "One creature the dungeon of the tower can spawn: its screen name, how many and where.", kDungeonEnemyType,
     "systemTables", "70/87/1/*"},
};

} // namespace

std::span<const ClassSchema> packs()
{
    return kClasses;
}

} // namespace th::lab::tables
