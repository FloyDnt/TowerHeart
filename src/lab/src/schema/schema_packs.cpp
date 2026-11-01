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
     "Morale Level 1 of nine, items 35 to 43, each a moraleLevel: 10 points, 10 % move speed, 20 % attack speed, "
     "damage 1.",
     Confidence::Fact},
    {"60/36", "moraleLevel2", FieldType::List, "Morale Level 2: 20 points, 15 %, 30 %, damage 2.", Confidence::Fact},
    {"60/37", "moraleLevel3", FieldType::List, "Morale Level 3: 40 points, 20 %, 40 %, damage 3.", Confidence::Fact},
    {"60/38", "moraleLevel4", FieldType::List, "Morale Level 4: 70 points, 25 %, 50 %, damage 4.", Confidence::Fact},
    {"60/39", "moraleLevel5", FieldType::List, "Morale Level 5: 110 points, 30 %, 60 %, damage 5.", Confidence::Fact},
    {"60/40", "moraleLevel6", FieldType::List, "Morale Level 6: 150 points, 35 %, 70 %, damage 6.", Confidence::Fact},
    {"60/41", "moraleLevel7", FieldType::List, "Morale Level 7: 200 points, 40 %, 80 %, damage 7.", Confidence::Fact},
    {"60/42", "moraleLevel8", FieldType::List, "Morale Level 8: 250 points, 45 %, 90 %, damage 8.", Confidence::Fact},
    {"60/43", "moraleLevel9", FieldType::List, "Morale Level 9: 300 points, 50 %, 100 %, damage 9.", Confidence::Fact},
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
    {"60/51/10", "nextObjectSetId", FieldType::Int32, "141, above every id of the 34 sets.", Confidence::Fact},
    {"60/51/1", "objectSets", FieldType::Records, "The 34 target priority sets of the objects, ids 105 to 140.",
     Confidence::Fact},
    {"60/54", "minionSearchRadiusMax", FieldType::Float32,
     "15; the property after Minion Search Radius Min, inside its range of 0 to 40 m.", Confidence::Hypothesis},
    {"60/55", "value55", FieldType::Float32, "0.3.", Confidence::Hypothesis},
    {"60/59", "value59", FieldType::Float32, "10.", Confidence::Hypothesis},
    {"60/65", "drownSettings", FieldType::List,
     "{20 f32 0.25, 23 f32 0.25}: Percentage of Max HitPoints and Move Speed of the drown settings by the order "
     "of their properties.",
     Confidence::Hypothesis},
    {"60/65/20", "drownHitPointsPercentage", FieldType::Float32, "0.25: Percentage of Max HitPoints.",
     Confidence::Hypothesis},
    {"60/65/23", "drownMoveSpeed", FieldType::Float32, "0.25: Move Speed.", Confidence::Hypothesis},
    {"60/70", "stealthLevel1", FieldType::List,
     "Minion Stealth Level #01 of fifteen, items 70 to 79 and 81 to 85, every one an empty block in the game.",
     Confidence::Hypothesis},
    {"60/71", "stealthLevel2", FieldType::List, "Minion Stealth Level #02, an empty block.", Confidence::Hypothesis},
    {"60/72", "stealthLevel3", FieldType::List, "Minion Stealth Level #03, an empty block.", Confidence::Hypothesis},
    {"60/73", "stealthLevel4", FieldType::List, "Minion Stealth Level #04, an empty block.", Confidence::Hypothesis},
    {"60/74", "stealthLevel5", FieldType::List, "Minion Stealth Level #05, an empty block.", Confidence::Hypothesis},
    {"60/75", "stealthLevel6", FieldType::List, "Minion Stealth Level #06, an empty block.", Confidence::Hypothesis},
    {"60/76", "stealthLevel7", FieldType::List, "Minion Stealth Level #07, an empty block.", Confidence::Hypothesis},
    {"60/77", "stealthLevel8", FieldType::List, "Minion Stealth Level #08, an empty block.", Confidence::Hypothesis},
    {"60/78", "stealthLevel9", FieldType::List, "Minion Stealth Level #09, an empty block.", Confidence::Hypothesis},
    {"60/79", "stealthLevel10", FieldType::List, "Minion Stealth Level #10, an empty block.", Confidence::Hypothesis},
    {"60/80", "followFailGuardTime", FieldType::Float32,
     "3 seconds: how long a minion that cannot follow the Overlord waits before it guards.", Confidence::Hypothesis},
    {"60/81", "stealthLevel11", FieldType::List,
     "Minion Stealth Level #11, an empty block; its id follows the property 80 that stands among the levels.",
     Confidence::Hypothesis},
    {"60/82", "stealthLevel12", FieldType::List, "Minion Stealth Level #12, an empty block.", Confidence::Hypothesis},
    {"60/83", "stealthLevel13", FieldType::List, "Minion Stealth Level #13, an empty block.", Confidence::Hypothesis},
    {"60/84", "stealthLevel14", FieldType::List, "Minion Stealth Level #14, an empty block.", Confidence::Hypothesis},
    {"60/85", "stealthLevel15", FieldType::List, "Minion Stealth Level #15, an empty block.", Confidence::Hypothesis},
    {"61", "detailPreset1", FieldType::List,
     "The lowest of four graphics detail presets, items 61 to 64, each a detailPreset: every effect flag off (34 "
     "to 39 zero bytes), debris and particle detail 0.3 (41, 42), no shadow flag. The properties are those the "
     "configuration tool offers per preset.",
     Confidence::Fact},
    {"62", "detailPreset2", FieldType::List,
     "The second detail preset: shadows on (25), two effect flags off (34, 37), detail 0.6.", Confidence::Fact},
    {"63", "detailPreset3", FieldType::List, "The third detail preset: every effect on, 28 = 40, 40 = 2.",
     Confidence::Fact},
    {"64", "detailPreset4", FieldType::List, "The fourth detail preset: the defaults with shadows on.",
     Confidence::Fact},
    {"65", "camera", FieldType::List,
     "The camera: 46 f32 60, the field of view by its range, and 47 to 49 three camera shakes of the same "
     "numbers, each a cameraShake.",
     Confidence::Fact},
    {"65/46", "fieldOfView", FieldType::Float32, "60 degrees.", Confidence::Hypothesis},
    {"65/47", "shakeTumble", FieldType::List,
     "{20 iterations 2, 21 min frequency 40, 22 max frequency 60, 23 min amplitude 0.15, 24 max amplitude 0.3, "
     "25 relaxation 0.5, 26 direction x y z}; 48 and 49 are the same, Collide and Explosion by the order of the "
     "properties.",
     Confidence::Fact},
    {"65/48", "shakeCollide", FieldType::List, "The second shake, Collide by the order of the properties.",
     Confidence::Hypothesis},
    {"65/49", "shakeExplosion", FieldType::List, "The third shake, Explosion by the order of the properties.",
     Confidence::Hypothesis},
    {"66", "parameters66", FieldType::List,
     "A block of 24 scalars, 0.3 to 50; the section of the executable it belongs to is not established.",
     Confidence::Hypothesis},
    {"66/*", "scalar", FieldType::Float32, "One of the 24 f32 scalars of the block, 0 to 50.", Confidence::Hypothesis},
    {"67", "empty67", FieldType::List, "An empty list.", Confidence::Fact},
    {"68", "parameters68", FieldType::List,
     "{40 u8 55, 41 f32 40, 42 f32 0.015, 43 f32 0.14, 44 to 46 two bytes each}: a block of parameters.",
     Confidence::Hypothesis},
    {"68/40", "item68Field40", FieldType::Byte, "55.", Confidence::Hypothesis},
    {"68/41", "item68Field41", FieldType::Float32, "40.", Confidence::Hypothesis},
    {"68/42", "item68Field42", FieldType::Float32, "0.015.", Confidence::Hypothesis},
    {"68/43", "item68Field43", FieldType::Float32, "0.14.", Confidence::Hypothesis},
    {"68/44", "item68Field44", FieldType::Bytes, "Two bytes.", Confidence::Hypothesis},
    {"68/45", "item68Field45", FieldType::Bytes, "Two bytes.", Confidence::Hypothesis},
    {"68/46", "item68Field46", FieldType::Bytes, "Two bytes.", Confidence::Hypothesis},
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
     "domain, 88 the spawning pit and 95 the tower, each a campaignDomain.",
     Confidence::Fact},
    {"70/53", "domain2", FieldType::List, "The second domain, The Evernight Forest.", Confidence::Fact},
    {"70/54", "domain3", FieldType::List, "The third domain, Heaven's Peak.", Confidence::Fact},
    {"70/55", "domain4", FieldType::List, "The fourth domain, The Golden Halls.", Confidence::Fact},
    {"70/56", "domain5", FieldType::List, "The fifth domain, Nuberia, with no sub map.", Confidence::Fact},
    {"70/57", "dungeonDomain", FieldType::List, "The Dungeon, Tower\\Tower_Dungeon.omp.", Confidence::Fact},
    {"70/58", "testDomain", FieldType::List, "Tower Object Test Domain, a map of the tower objects.", Confidence::Fact},
    {"70/59", "storyVariables", FieldType::List,
     "{10 next id 13, 1 -> 12 global variables (89,0,70,0) and (90,0,70,0)}: META_INT_01, GOLDMINE01_GATE01; the "
     "executable names the classes TMetaInt and TMetaBool (Description, Initial Value).",
     Confidence::Fact},
    {"70/84", "corruptionTitles", FieldType::List,
     "{10 next id 127, 1 -> 35 corruption titles (133,0,70,0)}: the titles the quest scripts activate, "
     "D1_FOOD_GOOD or PEASANT_KILLS_20, with their corruption points.",
     Confidence::Fact},
    {"70/84/10", "nextTitleId", FieldType::Int32, "127, above every id of the 35 titles.", Confidence::Fact},
    {"70/84/1", "titles", FieldType::Records, "The 35 corruption titles.", Confidence::Fact},
    {"70/85", "defaultHitPoints", FieldType::Float32,
     "150; Default Hit Points, the property between Corruption Titles and Default Mana.", Confidence::Fact},
    {"70/86", "defaultMana", FieldType::Float32, "150; Default Mana.", Confidence::Fact},
    {"70/87", "dungeonEnemyTypes", FieldType::List,
     "{10 next id 98, 1 -> 34 dungeon enemy types (167,0,70,0)}: Battler Beetle, Bloody Unicorn, the creatures "
     "the dungeon of the tower can spawn.",
     Confidence::Fact},
    {"70/87/10", "nextEnemyTypeId", FieldType::Int32, "98, above every id of the 34 types.", Confidence::Fact},
    {"70/87/1", "enemyTypes", FieldType::Records, "The 34 dungeon enemy types.", Confidence::Fact},
    {"70/88", "spawningPitDomain", FieldType::List, "The Spawning Pit, Tower\\Tower_Spawnpit.omp, with no gate.",
     Confidence::Fact},
    {"70/89", "domain89", FieldType::List,
     "A campaignDomain with neither a name nor a map, its sub maps and keys empty.", Confidence::Fact},
    {"70/90", "domain90", FieldType::List, "A second campaignDomain with neither a name nor a map.", Confidence::Fact},
    {"70/92", "buyables", FieldType::Records,
     "{10 next id 58, 1 -> the 45 rooms, banners and upgrades the tower is rebuilt with}, each keeping two Lua "
     "chunks.",
     Confidence::Fact},
    {"70/92/10", "nextBuyableId", FieldType::Int32, "58, above every id of the 45 buyables.", Confidence::Fact},
    {"70/95", "towerDomain", FieldType::List,
     "The tower as a campaignDomain: the main map Tower\\Tower.omp and no name of its own.", Confidence::Fact},
    {"70/98", "debugCommands", FieldType::Records, "The 62 debug commands, each keeping one Lua chunk.",
     Confidence::Fact},
    {"70/99", "quests", FieldType::List,
     "A copy of System_Quests.spf byte for byte: its size and the list of the 82 quest records, 28 of which keep a "
     "Lua chunk.",
     Confidence::Fact},
    {"70/99/10", "questFileSize", FieldType::Int32, "24 706, the size of the copy in 11.", Confidence::Fact},
    {"70/99/11", "questFile", FieldType::List,
     "The bytes of System_Quests.spf: {1 -> the 82 quest records (92,0,70,0)}.", Confidence::Fact},
    {"71", "targetPriorities", FieldType::List,
     "The target priority sets: {40 f32 10, 43 byte, 45 -> {10 next id 11, 1 -> seven records (59,0,70,0)}, 46 f32 "
     "10}; the chase and guard behaviours of the characters name a set by id.",
     Confidence::Fact},
    {"71/40", "item71Field40", FieldType::Float32, "10, a distance like 46 (Auto Focus Range?).",
     Confidence::Hypothesis},
    {"71/43", "item71Field43", FieldType::Byte, "0.", Confidence::Hypothesis},
    {"71/45", "setList", FieldType::List, "{10 next id 11, 1 -> the seven sets}.", Confidence::Fact},
    {"71/45/10", "nextSetId", FieldType::Int32, "Above every set id, 11 in the game.", Confidence::Fact},
    {"71/45/1", "sets", FieldType::Records, "The seven target priority sets, ids 4 to 10.", Confidence::Fact},
    {"71/46", "item71Field46", FieldType::Float32, "10, a distance like 40.", Confidence::Hypothesis},
    {"72", "empty72", FieldType::List, "An empty list.", Confidence::Fact},
    {"73", "parameters73", FieldType::List, "{30 f32 4, 35 f32 3}: a pair of parameters.", Confidence::Hypothesis},
    {"73/30", "item73Field30", FieldType::Float32, "4.", Confidence::Hypothesis},
    {"73/35", "item73Field35", FieldType::Float32, "3.", Confidence::Hypothesis},
    {"74", "playerColors", FieldType::List,
     "Eight packed colours, fields 41 to 47 and 54: red, green, yellow three times, grey, orange twice.",
     Confidence::Hypothesis},
    {"74/*", "color", FieldType::Color, "A colour, red in the low byte and a zero high byte.", Confidence::Hypothesis},
    {"75", "parameters75", FieldType::List, "{42 f32 20, 46 f32 0.1, 51 f32 5, 53 i32 0, 55 i32 0}.",
     Confidence::Hypothesis},
    {"75/42", "item75Field42", FieldType::Float32, "20.", Confidence::Hypothesis},
    {"75/46", "item75Field46", FieldType::Float32, "0.1.", Confidence::Hypothesis},
    {"75/51", "item75Field51", FieldType::Float32, "5.", Confidence::Hypothesis},
    {"75/53", "item75Field53", FieldType::Int32, "0.", Confidence::Hypothesis},
    {"75/55", "item75Field55", FieldType::Int32, "0.", Confidence::Hypothesis},
    {"77", "cameraViews", FieldType::List,
     "Four blocks of f32 (36, 37, 38 and 41, each a cameraBlock) and the scalars 39 and 42: the viewpoints of the "
     "follow camera by their count.",
     Confidence::Hypothesis},
    {"77/39", "item77Field39", FieldType::Float32, "5.", Confidence::Hypothesis},
    {"77/42", "item77Field42", FieldType::Float32, "30.", Confidence::Hypothesis},
    {"78", "actionSlots", FieldType::List,
     "{40 i32 5121}, 57 bound slots among the field ids 41 to 115, each list {20 -> {19 global id, 20 name}}: an "
     "event of the engine bound to a record of the system pack, a sound action on 54 slots (Recall Minion, Set "
     "Rally Flag, the spell selections) and a particle effect on three (Cursor twice, Fire_Small_Outside); twelve "
     "more fields are numbers (82 i32 128, 83 f32 0.7, 101 and 104-108 i32 5121 again).",
     Confidence::Fact},
    {"78/40", "version", FieldType::Int32, "5121 in the game.", Confidence::Hypothesis},
    {"80", "limitsAndPalette", FieldType::List,
     "{31 u8 0, 32 i32 1000, 33 i32 15000, 34 i32 1000, 36 i32 7500, 38 the palette of eleven colours and their "
     "icons}.",
     Confidence::Hypothesis},
    {"80/31", "item80Field31", FieldType::Byte, "0.", Confidence::Hypothesis},
    {"80/32", "item80Field32", FieldType::Int32, "1000.", Confidence::Hypothesis},
    {"80/33", "item80Field33", FieldType::Int32, "15000.", Confidence::Hypothesis},
    {"80/34", "item80Field34", FieldType::Int32, "1000.", Confidence::Hypothesis},
    {"80/36", "item80Field36", FieldType::Int32, "7500.", Confidence::Hypothesis},
    {"80/38", "palette", FieldType::List,
     "Eleven colours, 40 to 50, with an alpha of 255 in the high byte, and eleven references 60 to 70 to the "
     "pictures [ICON_COLOURSMP]IMG of the same colours in the same order, Icon_black.tif to Icon_silver.tif.",
     Confidence::Fact},
    {"80/38/40", "black", FieldType::Color, "Black, beside Icon_black.tif in 60.", Confidence::Fact},
    {"80/38/41", "white", FieldType::Color, "White, beside Icon_white.tif in 61.", Confidence::Fact},
    {"80/38/42", "yellow", FieldType::Color, "Yellow, beside Icon_yellow.tif in 62.", Confidence::Fact},
    {"80/38/43", "orange", FieldType::Color, "Orange, beside Icon_orange.tif in 63.", Confidence::Fact},
    {"80/38/44", "pink", FieldType::Color, "Pink, beside Icon_pink.tif in 64.", Confidence::Fact},
    {"80/38/45", "red", FieldType::Color, "Red, beside Icon_red.tif in 65.", Confidence::Fact},
    {"80/38/46", "purple", FieldType::Color, "Purple, beside Icon_purple.tif in 66.", Confidence::Fact},
    {"80/38/47", "blue", FieldType::Color, "Blue, beside Icon_blue.tif in 67.", Confidence::Fact},
    {"80/38/48", "green", FieldType::Color, "Green, beside Icon_green.tif in 68.", Confidence::Fact},
    {"80/38/49", "brown", FieldType::Color, "Brown, beside Icon_brown.tif in 69.", Confidence::Fact},
    {"80/38/50", "silver", FieldType::Color, "Silver, beside Icon_silver.tif in 70.", Confidence::Fact},
    {"80/38/60", "blackIcon", FieldType::Ref, "{20 [ICON_COLOURSMP]IMG\\0, 21 Icon_black.tif}.", Confidence::Fact},
    {"80/38/61", "whiteIcon", FieldType::Ref, "{20 [ICON_COLOURSMP]IMG\\9, 21 Icon_white.tif}.", Confidence::Fact},
    {"80/38/62", "yellowIcon", FieldType::Ref, "Icon_yellow.tif.", Confidence::Fact},
    {"80/38/63", "orangeIcon", FieldType::Ref, "Icon_orange.tif.", Confidence::Fact},
    {"80/38/64", "pinkIcon", FieldType::Ref, "Icon_pink.tif.", Confidence::Fact},
    {"80/38/65", "redIcon", FieldType::Ref, "Icon_red.tif.", Confidence::Fact},
    {"80/38/66", "purpleIcon", FieldType::Ref, "Icon_purple.tif.", Confidence::Fact},
    {"80/38/67", "blueIcon", FieldType::Ref, "Icon_blue.tif.", Confidence::Fact},
    {"80/38/68", "greenIcon", FieldType::Ref, "Icon_green.tif.", Confidence::Fact},
    {"80/38/69", "brownIcon", FieldType::Ref, "Icon_brown.tif.", Confidence::Fact},
    {"80/38/70", "silverIcon", FieldType::Ref, "Icon_silver.tif.", Confidence::Fact},
    {"81", "lighting", FieldType::List,
     "{47 f32 0.15} and twelve blocks 48 to 59, each a lightingBlock of colours and f32, nine fields in the first and "
     "three in the last nine.",
     Confidence::Hypothesis},
    {"81/47", "item81Field47", FieldType::Float32, "0.15.", Confidence::Hypothesis},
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
    {"88/10", "multiplayerMapsSize", FieldType::Int32, "Size of the text that follows, its NUL counted: 151.",
     Confidence::Fact},
    {"88/11", "multiplayerMapsText", FieldType::String,
     "Six lines, mpMaps\\2P_PartyCrashers.omp and the other maps of the multiplayer game, and a NUL.",
     Confidence::Fact},
    {"89", "parameter89", FieldType::List, "{41 {41 f32 2}}: a single parameter.", Confidence::Hypothesis},
    {"89/41", "item89Block", FieldType::List, "{41 f32 2}.", Confidence::Hypothesis},
    {"89/41/41", "item89Value", FieldType::Float32, "2.", Confidence::Hypothesis},
    {"90", "credits", FieldType::List, "FE_Credits.xml.", Confidence::Fact},
    {"90/10", "creditsSourcePath", FieldType::String, "Path the XML was written from.", Confidence::Fact},
    {"90/11", "creditsSize", FieldType::Int32, "Size of the text that follows, its NUL counted.", Confidence::Fact},
    {"90/12", "creditsText", FieldType::String, "The XML text of the table: the credits, rows without a TEXT ID.",
     Confidence::Fact},
    {"91", "parameters91", FieldType::List, "{40 {40 f32 2, 41 f32 3, 42 f32 5}}: three parameters.",
     Confidence::Hypothesis},
    {"91/40", "item91Block", FieldType::List, "{40 f32 2, 41 f32 3, 42 f32 5}.", Confidence::Hypothesis},
    {"91/40/40", "item91Value40", FieldType::Float32, "2.", Confidence::Hypothesis},
    {"91/40/41", "item91Value41", FieldType::Float32, "3.", Confidence::Hypothesis},
    {"91/40/42", "item91Value42", FieldType::Float32, "5.", Confidence::Hypothesis},
};

// Blocks of one shape that stand side by side in the system tables: each is a
// class of its own nested at every path it occurs, so a field is named once.
constexpr FieldEntry kMoraleLevel[] = {
    {"20", "requiredPoints", FieldType::Int32, "10, 20, 40, 70, 110, 150, 200, 250 and 300 over the nine levels.",
     Confidence::Fact, true},
    {"21", "moveSpeedBonus", FieldType::Byte, "Per cent, 10 to 50 over the levels.", Confidence::Fact, true},
    {"22", "attackSpeedBonus", FieldType::Byte, "Per cent, 20 to 100 over the levels.", Confidence::Fact, true},
    {"23", "damageBonus", FieldType::Int32, "1 to 9 over the nine levels.", Confidence::Fact, true},
};

constexpr FieldEntry kDetailPreset[] = {
    {"0", "value0", FieldType::Float32, "36 in all four presets.", Confidence::Hypothesis, true},
    {"25", "shadowsEnabled", FieldType::Bool8, "1 in presets 2 to 4, absent in the first.", Confidence::Hypothesis},
    {"26", "value26", FieldType::Float32, "40 in all four presets.", Confidence::Hypothesis, true},
    {"27", "value27", FieldType::Float32, "20 in all four presets.", Confidence::Hypothesis, true},
    {"28", "value28", FieldType::Float32, "20, 35 and 40 in the first three presets, absent in the fourth.",
     Confidence::Hypothesis},
    {"30", "value30", FieldType::Float32, "100 in all four presets.", Confidence::Hypothesis, true},
    {"31", "value31", FieldType::Float32, "50 in all four presets.", Confidence::Hypothesis, true},
    {"34", "effect34", FieldType::Bool8, "An effect flag, 0 in the first two presets and absent in the others.",
     Confidence::Hypothesis},
    {"35", "effect35", FieldType::Bool8, "An effect flag, 0 in the first preset.", Confidence::Hypothesis},
    {"36", "effect36", FieldType::Bool8, "An effect flag, 0 in the first preset.", Confidence::Hypothesis},
    {"37", "effect37", FieldType::Bool8, "An effect flag, 0 in the first two presets.", Confidence::Hypothesis},
    {"38", "effect38", FieldType::Bool8, "An effect flag, 0 in the first preset.", Confidence::Hypothesis},
    {"39", "effect39", FieldType::Bool8, "An effect flag, 0 in the first preset.", Confidence::Hypothesis},
    {"40", "value40", FieldType::Int32, "2 in the third preset.", Confidence::Hypothesis},
    {"41", "debrisDetail", FieldType::Float32, "0.3 in the first preset, 0.6 in the second, 1 by default.",
     Confidence::Hypothesis},
    {"42", "maxParticleDetail", FieldType::Float32, "0.3 in the first preset, 0.6 in the second, 1 by default.",
     Confidence::Hypothesis},
    {"43", "value43", FieldType::Int32, "1 in the first preset.", Confidence::Hypothesis},
    {"44", "value44", FieldType::Int32, "0 in the first preset.", Confidence::Hypothesis},
};

constexpr FieldEntry kCameraShake[] = {
    {"20", "iterations", FieldType::Byte, "Iterations (1-5), 2.", Confidence::Fact, true},
    {"21", "minFrequency", FieldType::Float32, "Min Frequency, 40.", Confidence::Fact, true},
    {"22", "maxFrequency", FieldType::Float32, "Max Frequency, 60.", Confidence::Fact, true},
    {"23", "minAmplitude", FieldType::Float32, "Min Amplitude, 0.15.", Confidence::Fact, true},
    {"24", "maxAmplitude", FieldType::Float32, "Max Amplitude, 0.3.", Confidence::Fact, true},
    {"25", "relaxation", FieldType::Float32, "Relaxation, 0.5.", Confidence::Fact, true},
    {"26", "direction", FieldType::Vec3, "Direction x y z, zero in all three shakes.", Confidence::Fact, true},
};

constexpr FieldEntry kCampaignDomain[] = {
    {"2", "domainName", FieldType::String, "Name of the domain in the editor, Mellow Hills.", Confidence::Fact},
    {"41", "mainMap", FieldType::String, "Path of the main map, domain_01\\Main Domain\\HalflingMain.omp.",
     Confidence::Fact},
    {"42", "subdomains", FieldType::List,
     "{10 next id, 1 -> the sub maps (94,0,70,0)}; a quest names one by its place in this list.", Confidence::Fact,
     true},
    {"42/10", "nextSubMapId", FieldType::Int32, "The next id the editor hands a sub map of the domain.",
     Confidence::Fact, true},
    {"42/1", "subMaps", FieldType::Records, "The sub maps, six in the first domain, none in the fifth.",
     Confidence::Fact, true},
    {"44", "mainGateName", FieldType::String, "Main Gate Name (Gate 0), Lake Side.", Confidence::Fact},
    {"45", "gate1Name", FieldType::String, "Gate 1 Name, on the domains 2 to 5.", Confidence::Fact},
    {"46", "gate2Name", FieldType::String, "Gate 2 Name, on the domains 3 and 4.", Confidence::Fact},
    {"49", "domainNameKey", FieldType::Ref, "{20 SYSTEM_RPK@DOMAIN_NAMES@D1}: the name the game shows.",
     Confidence::Fact, true},
    {"50", "value50", FieldType::Byte, "0 on every domain.", Confidence::Hypothesis, true},
    {"52", "mainGateNameKey", FieldType::Ref, "Main Gate Name (Localized), {20 SYSTEM_RPK@GATE_NAMES@D1_G0}.",
     Confidence::Fact, true},
    {"53", "gate1NameKey", FieldType::Ref, "Gate 1 Name (Localized), an empty byte where the domain has no gate 1.",
     Confidence::Fact, true},
    {"54", "gate2NameKey", FieldType::Ref, "Gate 2 Name (Localized).", Confidence::Fact, true},
    {"55", "gate3NameKey", FieldType::Ref, "Gate 3 Name (Localized), empty on every domain.", Confidence::Fact, true},
    {"56", "gate4NameKey", FieldType::Ref, "Gate 4 Name (Localized), empty on every domain.", Confidence::Fact, true},
};

constexpr FieldEntry kCameraBlock[] = {
    {"20", "value20", FieldType::Float32, "4.5 in the first two blocks, 12 in the third, 2.5 in the fourth.",
     Confidence::Hypothesis, true},
    {"21", "value21", FieldType::Float32, "0.25 in the first two blocks, 0.9 in the third, -0.1 in the fourth.",
     Confidence::Hypothesis, true},
    {"22", "value22", FieldType::Float32, "4.5 in the first two blocks, 6 in the third, 2.5 in the fourth.",
     Confidence::Hypothesis, true},
    {"23", "value23", FieldType::Float32, "0.25 in the first two blocks, 0.75 in the third, -0.1 in the fourth.",
     Confidence::Hypothesis, true},
    {"24", "value24", FieldType::Float32, "2.5 in every block.", Confidence::Hypothesis, true},
    {"25", "value25", FieldType::Float32, "2.5 in every block.", Confidence::Hypothesis, true},
    {"26", "value26", FieldType::Float32, "9 in the first two blocks.", Confidence::Hypothesis},
    {"27", "value27", FieldType::Float32, "35, 50 in the third block.", Confidence::Hypothesis},
    {"28", "value28", FieldType::Float32, "110, 50 in the third block, 0 in the fourth.", Confidence::Hypothesis},
    {"29", "value29", FieldType::Float32, "1 in the first two blocks.", Confidence::Hypothesis},
    {"30", "value30", FieldType::Float32, "11, 9 in the third block.", Confidence::Hypothesis},
};

constexpr FieldEntry kLightingBlock[] = {
    {"33", "color33", FieldType::Color, "A colour, #AAAAAA in nine of the twelve blocks.", Confidence::Hypothesis,
     true},
    {"34", "color34", FieldType::Color, "A colour, in the first three blocks.", Confidence::Hypothesis},
    {"35", "value35", FieldType::Float32, "1, in the first two blocks.", Confidence::Hypothesis},
    {"36", "value36", FieldType::Float32, "-5 or -1.", Confidence::Hypothesis, true},
    {"37", "value37", FieldType::Float32, "-1, in the first two blocks.", Confidence::Hypothesis},
    {"38", "color38", FieldType::Color, "A colour, in the first three blocks.", Confidence::Hypothesis},
    {"39", "value39", FieldType::Float32, "1, in the first two blocks.", Confidence::Hypothesis},
    {"40", "value40", FieldType::Float32, "5 or -1.", Confidence::Hypothesis, true},
    {"41", "value41", FieldType::Float32, "2, in the first block.", Confidence::Hypothesis},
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
    {"45", "value45", FieldType::Int32, "1 on all 45.", Confidence::Hypothesis, true},
};

// The campaign records of item 70 that hold no byte code: the sub maps of a
// domain, the corruption titles the quest scripts activate and the creatures
// of the dungeon of the tower.
constexpr FieldEntry kSubMap[] = {
    {"1", "id", FieldType::Int32,
     "Id of the sub map inside its domain, below 42/10 of the domain: on 13 of the 21, every one of the domains 3 and "
     "4 and the last of the first; absent, so 0, on the rest.",
     Confidence::Fact},
    {"2", "name", FieldType::String, "Name of the sub map in the editor, SlaveCamp - Halfling.", Confidence::Fact,
     true},
    {"40", "map", FieldType::String, "Path of the map, domain_01\\Sub 01 - Slave Camp\\SlaveCamp.omp.",
     Confidence::Fact, true},
    {"43", "nameKey", FieldType::Ref, "{20 SYSTEM_RPK@SUB_DOMAIN_NAMES@D1_S1}: the name the game shows.",
     Confidence::Fact, true},
    {"44", "autosaveNeeded", FieldType::Byte, "0 on every sub map; Autosave needed? by the order of the properties.",
     Confidence::Hypothesis},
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

// The global variables of the campaign in item 70/59: the one integer, then
// eleven flags the scripts of the mines set.
constexpr FieldEntry kStoryInt[] = {
    {"1", "id", FieldType::Int32, "Id of the variable, 1.", Confidence::Fact, true},
    {"2", "name", FieldType::String, "Name the scripts use, META_INT_01.", Confidence::Fact, true},
};

constexpr FieldEntry kStoryBool[] = {
    {"1", "id", FieldType::Int32, "Id of the variable, 2 to 12.", Confidence::Fact, true},
    {"2", "name", FieldType::String, "Name the scripts use, META_BOOL_01 or GOLDMINE01_GATE01.", Confidence::Fact,
     true},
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
     "campaignDomain", "42/1/*"},
    {"corruptionTitle", ClassFlag(133, 0, 70, 0), true, Scope::Pack,
     "One corruption title of the campaign: its name and the corruption points it adds.", kCorruptionTitle,
     "systemTables", "70/84/1/*"},
    {"dungeonEnemyType", ClassFlag(167, 0, 70, 0), true, Scope::Pack,
     "One creature the dungeon of the tower can spawn: its screen name, how many and where.", kDungeonEnemyType,
     "systemTables", "70/87/1/*"},
    {"storyInt", ClassFlag(90, 0, 70, 0), true, Scope::Pack,
     "One integer variable of the campaign, META_INT_01; TMetaInt of the executable by its name. Description and "
     "Initial Value are absent, so 0.",
     kStoryInt, "systemTables", "70/59/1/*"},
    {"storyBool", ClassFlag(89, 0, 70, 0), true, Scope::Pack,
     "One flag of the campaign, META_BOOL_01 and ten of the mines; TMetaBool of the executable by the name of the "
     "first. Description and Initial Value are absent, so 0.",
     kStoryBool, "systemTables", "70/59/1/*"},
    {"moraleLevel", ClassFlag(), false, Scope::Pack,
     "One of the nine morale levels of the minion settings: the points it takes and the bonuses it gives.",
     kMoraleLevel, "systemTables", "60/35 60/36 60/37 60/38 60/39 60/40 60/41 60/42 60/43"},
    {"detailPreset", ClassFlag(), false, Scope::Pack,
     "One of the four graphics detail presets; the names of most of its fields are not established.", kDetailPreset,
     "systemTables", "61 62 63 64"},
    {"cameraShake", ClassFlag(), false, Scope::Pack,
     "One camera shake of the camera settings, in the layout of the shake table of the executable.", kCameraShake,
     "systemTables", "65/47 65/48 65/49"},
    {"campaignDomain", ClassFlag(), false, Scope::Pack,
     "One domain of the campaign: its name, its main map, its sub maps and the names and keys of its gates.",
     kCampaignDomain, "systemTables", "70/52 70/53 70/54 70/55 70/56 70/57 70/58 70/88 70/89 70/90 70/95"},
    {"cameraBlock", ClassFlag(), false, Scope::Pack,
     "One block of f32 of item 77 of the system tables, a viewpoint of the follow camera by hypothesis.", kCameraBlock,
     "systemTables", "77/36 77/37 77/38 77/41"},
    {"lightingBlock", ClassFlag(), false, Scope::Pack,
     "One of the twelve blocks of item 81 of the system tables: three colours and six numbers.", kLightingBlock,
     "systemTables", "81/48 81/49 81/50 81/51 81/52 81/53 81/54 81/55 81/56 81/57 81/58 81/59"},
};

} // namespace

std::span<const ClassSchema> packs()
{
    return kClasses;
}

} // namespace th::lab::tables
