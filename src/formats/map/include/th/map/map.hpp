#pragma once

#include <th/container/list.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace th::map {

/// Ids of the main list of a map file.
namespace mapItem {
inline constexpr u32 kTerrain = 20;
inline constexpr u32 kObjectGroups = 21;
inline constexpr u32 kCameraPosition = 22;
inline constexpr u32 kCameraForward = 23;
inline constexpr u32 kCameraUp = 24;
inline constexpr u32 kScripts = 25;
inline constexpr u32 kTextureSetRef = 26;
inline constexpr u32 kEnvironmentRef = 27;
/// Second environment reference. This one names the preset of the map itself
/// ("Paladin Surface Main", "Quarry Dark") on every map of the game, while
/// item 27 holds editor leftovers on a few ("MapEditorFriendly" on Quarry, a
/// dwarf mine preset on the elf GreenCave), so the viewer lights by this one.
inline constexpr u32 kActiveEnvironmentRef = 28;
/// Item 31 wraps one record (84,0,70,0): the state the map starts in, named
/// DEFAULT on every map, with two empty script slots and on eleven maps the
/// file name of a music track; see MapStartState.
inline constexpr u32 kStartState = 31;
inline constexpr u32 kResourceTable = 32;
inline constexpr u32 kMapId = 34;
/// Item 35 holds the map states: records (186,0,0,4) naming a state and the
/// layers it switches, see MapState.
inline constexpr u32 kStates = 35;
/// Items 33, 36 and 127 each hold one Lua chunk of the map itself, the same
/// {21 source, 22 size, 23 byte code} block a script record keeps in its
/// field 30: 33 and 36 on all 37 maps, 127 on 36, with 8, 1 and 16 of them
/// empty. Which event runs each is not known; the chunk of item 36 of the
/// tower destroys the stair rubble once a mistress is in.
inline constexpr u32 kMapChunk33 = 33;
inline constexpr u32 kMapChunk36 = 36;
inline constexpr u32 kMapChunk127 = 127;
inline constexpr u32 kSpawnGroups = 100;
inline constexpr u32 kCameras = 102;
inline constexpr u32 kCutscenes = 103;
/// Item 120 holds the bodies of the cutscenes: the timeline of camera cuts,
/// dialogue lines, animations, scripts and fades, see CutsceneBody.
inline constexpr u32 kCutsceneBodies = 120;
} // namespace mapItem

/// One cell of the 512 x 512 terrain grid (4 bytes in the file).
struct TerrainCell
{
    u16 rawHeight = 0;   // 12 bit, bytes 0 and 1
    u8 flags = 0;        // high nibble of byte 1; bit 1 = ground, clear on cliff faces
    u8 paletteIndex = 0; // low nibble of byte 2: tile of the texture set atlas (0..15)
    u8 coverVariant = 0; // high nibble of byte 2: 0..2, vegetation cover selector
    u8 sideWeights = 0;  // byte 3: four 2 bit weights of the side textures B1..B4

    /// Height in world units. The twelve raw bits are a fixed point value of
    /// a thirty-second of a unit: ((16 * (b1 & 0xF) + (b0 >> 4) + (b0 & 0xF) / 16) / 2)
    /// is the same number as rawHeight / 32, and the grid spans 0 .. 127.97.
    /// One cell is one unit on both horizontal axes, so an entity standing on
    /// the ground has this height, sampled between the four cells around it.
    [[nodiscard]] f32 height() const;

    /// The cell is painted with its atlas tile. Cells with the bit clear are
    /// cliff faces and take a side texture instead: over the whole game their
    /// slope median is above one unit per cell while ground cells sit near
    /// zero, which is how the bit was told apart.
    [[nodiscard]] bool ground() const { return (flags & 0x2) != 0; }

    /// Side texture the weights pick: the slot whose 2 bit weight is largest,
    /// a tie going to the earlier slot. The maps only ever store one non zero
    /// weight (0x03, 0x0C, 0x30 or 0xC0), so this is the selector in practice.
    [[nodiscard]] u8 sideIndex() const;
};

struct Terrain
{
    u32 width = 0;
    u32 height = 0;
    std::string indoorSet;
    std::string outdoorSet;
    f32 waterLevel = 0;
    /// Field 36 is present. Seventeen of the thirty seven maps of the game
    /// do not carry it at all, and a level of zero is a stored value on two
    /// more, so "no water" and "water at zero" are two different things.
    bool hasWaterLevel = false;
    std::vector<TerrainCell> cells; // width * height, row major (z, x)
    /// Item 37: a one bit mask of 2*width x 2*height samples (four per cell),
    /// row major, eight samples per byte starting at the low bit. Semantics
    /// are a hypothesis (vegetation cover); the layout is proven.
    Bytes coverMask;
    /// Item 39: one byte per 32 x 32 cells, a 16 x 16 grid row major, on 36
    /// of the 37 maps. The value is 1 over the played area and 0 over the
    /// unused border sectors of the maps that have one; 2 and 3 occur on 66
    /// sectors of six maps. What the game does with it is not known.
    Bytes sectors;

    [[nodiscard]] const TerrainCell& at(u32 x, u32 z) const { return cells[static_cast<size_t>(z) * width + x]; }

    /// One sample of the cover mask; sx and sz run over 2*width and 2*height.
    /// False when the map carries no mask or the sample lies outside it.
    [[nodiscard]] bool coverBit(u32 sx, u32 sz) const;
};

/// A water body read out of the shape of the grid. This is a **heuristic, not
/// a fact of the format**: the height of the water of a map without field 36
/// is not stored in the file at all (proven over the whole of HalflingMain.omp
/// by a search for any float in a plausible range), so the flat bed a pond was
/// carved as is taken for its surface.
struct WaterBasin
{
    f32 level = 0.0f; // world height of the bed, taken as the surface
    u32 minX = 0;     // bounding box of the bed, in cells
    u32 minZ = 0;
    u32 maxX = 0;
    u32 maxZ = 0;
    u32 cells = 0;        // cells of the bed
    f32 bankShare = 0.0f; // of them, the share painted with a bank tile
    u32 drainedCells = 0; // cells the water covers once it settles in the bed
};

/// Rows of the palette table of a terrain texture set that paint a river bank
/// ("River bank" and "river bank to dirt", or "bank" and "bank_to_dirt" in the
/// elf set). They are rows 8 and 9 in every set of the game that names a bank;
/// the lava set names none, so a lava map scores zero here and grows no water.
inline constexpr u8 kBankTiles[] = {8, 9};

/// Thresholds of waterBasins(), picked over all thirty seven maps of the game:
/// the twenty that do carry a water level are the control, and no basin above
/// that level survives them. The bed has to be large (the biggest bed
/// that has to be turned down is 340 cells of a gold mine floor, the smallest
/// pond that has to be kept is 411 cells of a Heaven's Peak canal) and mostly
/// painted as a bank (the same gold mine floor reaches 0.465, every kept pond
/// 0.625 and up).
inline constexpr u32 kWaterBasinMinCells = 384;
inline constexpr f32 kWaterBasinBankShare = 0.5f;

/// Water bodies of a map that stores no water level, largest bed first. A bed
/// is a connected run of cells of one height; it is taken for water when it is
/// large enough, painted with bank tiles over kWaterBasinBankShare of itself,
/// and does not drain: water poured on it must not reach the border of the
/// grid, which is what tells a pond from the floor of a cave or a quarry.
[[nodiscard]] std::vector<WaterBasin> waterBasins(const Terrain& terrain);

/// Family of a placed object, taken from the second flag byte of its record.
enum class EntityFamily : u8
{
    Logic = 0,
    Item = 32,
    LightOrZone = 33,
    DestructibleProp = 48,
    Spawner = 64,
    Object = 70,
    Structure = 80
};

/// How a point light changes over time: field 3020 of its block. The three
/// test templates of the game named "No Effect", "Flicker" and "Fade" store
/// 0, 1 and 2, which is what settles the numbers.
enum class LightEffect : u8
{
    None = 0,
    Flicker = 1,
    Fade = 2
};

/// A point light of a map: the block in field 3080 of an entity of class
/// (4,33,70,0), the same block a template of class (7,33,70,0) keeps in its
/// field 70 as the default. All 3 704 lights of the game carry the block; one
/// of them leaves out field 3021 and nineteen leave out 3025, which then keep
/// the defaults below. The light sits `offset` above the entity, two units up
/// on most; the game lights the terrain with the five of them nearest the
/// view through its TerrainLightMap pass and adds them to the materials of
/// the PL4 shader variants.
struct PointLight
{
    LightEffect effect = LightEffect::None; // 3020
    f32 effectSpeed = 1.0f;                 // 3021; 1 on 2 965 of 3 704 lights
    f32 effectValue = 0.5f;                 // 3022; 0.5 or 1 on most
    /// Field 3023: whether the falloff is quadratic (1) or linear (0). The
    /// templates "White (LIN)" and "Red (LIN)" store 0, "FireLight (Q)" 1;
    /// 3 202 lights of the game fall off quadratically.
    bool quadratic = true;
    u32 color = 0xFFFFFF; // 3024, packed 0x00BBGGRR like every colour of the game
    Vec3 offset;          // 3025, added to the position of the entity
    f32 radius = 10.0f;   // 3027, 1 to 31 world units

    [[nodiscard]] f32 red() const { return static_cast<f32>(color & 0xFF) / 255.0f; }
    [[nodiscard]] f32 green() const { return static_cast<f32>((color >> 8) & 0xFF) / 255.0f; }
    [[nodiscard]] f32 blue() const { return static_cast<f32>((color >> 16) & 0xFF) / 255.0f; }
};

/// Record class of the entities that carry a point light.
inline constexpr u8 kPointLightClass = 4;

/// Record class of the environment zones: an entity of (0,33,70,0) placed
/// with an Environment Influencer template (see map::EnvironmentZone). Its
/// fields 63 and 64, when stored, are the two radii of the zone.
inline constexpr std::array<u8, 4> kEnvironmentZoneClass = {0, 33, 70, 0};

/// A script of the map (item 25) hooked to a numbered slot of a cutscene, a
/// cutscene body, a spawn unit or an entity. A slot list is `list { slot ->
/// list { 10 -> list { 1 -> records (156,0,0,4) { 10 -> script id } } } }`;
/// the id is the one the script record carries in its field 10, and every
/// hook of every map of the game resolves.
struct ScriptHook
{
    u32 slot = 0;     // field id of the slot inside the slot list, 30 upwards
    u32 scriptId = 0; // field 10 of a script record of item 25
    /// Field of the record the slot list sits in, for the records that keep
    /// hooks in more than one: the spawn unit (26, 27) and the entity, whose
    /// class picks the field (71 on triggers, 75 on spawners, 48, 61...). Zero
    /// on a cutscene, a body or a track, which keep theirs in one field.
    u32 field = 0;
};

/// One line a spawner can say, an entry of field 49 of its record: `49 -> {1
/// -> records (8,17,70,0)}`, each `{20 -> {33 -> {20 key}, 25 the condition,
/// 24 three hook slots, ...}, 21 -> i32}`. The condition is a script block
/// that keeps its Lua as source alone, {21 lines} with neither a size nor
/// byte code beside it (nothing else of a map but four blocks of two cutscene
/// bodies does): a text that returns true or false. 994 lines on 17 maps of
/// the game, 987 with a key, 390 with a condition.
struct EntityLine
{
    i32 number = 0;  // field 21 of the entry, 0 to 459
    std::string key; // 20/33/20: the key of the line in the string tables
    /// 20/25/21: the Lua the line waits for, its lines joined by line feeds;
    /// empty when the entry leaves field 25 at a zero byte.
    std::string condition;
};

struct Entity
{
    u32 id = 0;
    u32 templateId = 0xFFFFFFFFu; // global template id, 0xFFFFFFFF = none
    std::array<u8, 4> flag{};
    std::string scriptName;
    std::string displayName;
    bool hasTransform = false;
    Vec3 position;
    Quat rotation;
    /// Whether the record carries field 21: an entity without one stands
    /// unturned, and an edit has no rotation in it to change.
    bool rotationPresent = false;
    /// Field 61 of a structure piece (kind 80): the quarter turns about y the
    /// game turns it by, 0 to 3; -1 on every other entity. A piece without
    /// field 21 takes its rotation from it (rotationFromTurns), 0 on all
    /// 15 603 such pieces of the game.
    i32 quarterTurns = -1;
    bool rotationFromTurns = false;
    i32 navX = 0, navZ = 0;
    u8 priority = 0;
    u8 seed = 0;
    bool seedPresent = false;
    /// Field 42 where it is four bytes wide: the id of another entity of the
    /// same map, which every one of them resolves to. Spawners carry it and
    /// nothing else does; zero means the entity carries no such link. The one
    /// byte form of the same field is 1 on every entity of every map, so it
    /// says nothing and is not read.
    u32 targetId = 0;
    /// Field 70: `list { 10 -> id }`. On a spawn point (record class 60) the
    /// id names a spawn group of item 100; other classes point it at another
    /// entity. Zero when the entity carries no field 70.
    u32 linkId = 0;
    /// Field 3080, present on every entity of class (4,33,70,0) and on no
    /// other; hasLight says whether the block was there.
    PointLight light;
    bool hasLight = false;
    /// Fields 63 and 64 of an entity of kEnvironmentZoneClass: the inner and
    /// outer radius of its zone in world units, stored by 93 of the 128 zone
    /// entities of the game (5..10 on the troll temple, 50..80 on the
    /// WARRIOR_PRESENT zones of the Mellow Hills, 1000 on the tower); hasZoneRange says
    /// whether the pair was there. A zone without one takes the Range Start /
    /// Range End of its preset.
    f32 zoneStart = 0.0f;
    f32 zoneEnd = 0.0f;
    bool hasZoneRange = false;
    /// Script hooks of the record, wherever its class keeps them: a slot list
    /// of the shape of ScriptHook directly in a field (71 on the triggers of
    /// class 38, 75 on the character spawners of class 60) or one list down
    /// (48/60 on the spawners of family 64, 61/60 on the destructible props
    /// of class 21). 4 563 hooks on 3 358 entities of the game, every one of
    /// them a script of item 25 of the same map. The slot is kept as read;
    /// which event a slot stands for is not known.
    std::vector<ScriptHook> hooks;
    /// Field 61/1 of a logic entity of class 21: records (119,0,70,0) of
    /// {10 -> the id of another entity of the map, 11 -> i32}, the members the
    /// entity gathers. 3 360 on the 37 maps of the game, 101 of them naming
    /// an id no record of the map carries. Empty on every other class.
    std::vector<u32> members;
    /// Field 49: the lines a spawner can say, in file order. 3 478 spawners of
    /// the game carry the field, 298 of them with a line.
    std::vector<EntityLine> lines;
    Span span; // record bytes inside the file

    /// Where the light of the entity shines from: its position plus the
    /// offset of the block.
    [[nodiscard]] Vec3 lightPosition() const
    {
        return Vec3{position.x + light.offset.x, position.y + light.offset.y, position.z + light.offset.z};
    }

    [[nodiscard]] EntityFamily family() const { return static_cast<EntityFamily>(flag[1]); }
    [[nodiscard]] u8 entityClass() const { return flag[0]; }
};

/// The rotation of `turns` quarter turns about y as field 21 stores it, x, y,
/// z, w: what field 61 of a structure piece turns it by. Any whole number,
/// taken modulo 4.
[[nodiscard]] Quat quarterTurnRotation(i32 turns);

/// The group holding the static part of the level. Every map of the game has
/// exactly one group of this name and it is the first of the file, so it is
/// the one layer that is never switched off.
inline constexpr const char* kBaseGroupName = "BASE";

struct EntityGroup
{
    std::string name; // "BASE", "A1_DEFAULT", "CS1_ON", ...
    std::vector<Entity> entities;

    [[nodiscard]] bool isBase() const { return name == kBaseGroupName; }
};

/// One place a spawn group puts its units: the entity of record class 60 that
/// named the group through its field 70. The group record itself carries no
/// position, so this is where a spawn group stands on the map.
struct SpawnPoint
{
    u32 entityId = 0;
    u32 group = 0;  // index into Map::groups
    u32 entity = 0; // index into the entities of that group
    Vec3 position;
};

/// One unit of a spawn group, record (98,0,70,0) of field 21.
struct SpawnUnit
{
    std::string name; // field 20, "Halfling Sword"
    /// Field 22: the global id of the character template the unit is a copy
    /// of; 0xFFFFFFFF when the record leaves it out (three units of the game).
    u32 templateId = 0xFFFFFFFFu;
    /// Fields 26 and 27: slots of script hooks, the scripts run when the unit
    /// spawns or dies.
    std::vector<ScriptHook> hooks;
};

/// A spawn group of main list item 100: a named list of units plus the points
/// the map spawns them at.
struct SpawnGroup
{
    u32 id = 0;       // field 10, an id of its own, not an entity id
    std::string name; // field 12, "HALFLING_THROWER", "A_SPWN_BACKUP"
    /// Field 21: the units of the group, one record per unit. A group repeats
    /// a unit once per copy it spawns.
    std::vector<SpawnUnit> units;
    std::vector<SpawnPoint> points;
};

/// A camera of main list item 102, the ones the cutscenes cut between. The
/// three vectors are the same triple the map itself carries in items 22 to 24.
struct MapCamera
{
    u32 id = 0;       // field 10, referenced by the cutscenes of item 103
    std::string name; // field 12, "C_CAM_TROLL2", "A_CAM_START1"
    Vec3 position;
    Vec3 forward;
    Vec3 up;
    bool hasTransform = false; // a few cameras of the game carry no vectors
};

/// One step of a cutscene: a cut from one camera to another over `duration`
/// seconds. A rail lists its cameras one per step, with `toCamera` left at
/// zero.
struct CutsceneShot
{
    u32 fromCamera = 0;
    u32 toCamera = 0;
    f32 duration = 0.0f;
};

/// A cutscene or a camera rail of main list item 103. Both are lists of
/// camera references; the bodies of the scenes (the timeline of camera cuts,
/// dialogue, animations and scripts) live in item 120, see CutsceneBody.
struct Cutscene
{
    u32 id = 0;
    std::string name;    // field 12, "C_TROLL_INTRO", "C_RAILCAM1"
    bool rail = false;   // record class 59 rather than 49
    f32 duration = 0.0f; // rails only: field 50
    std::vector<CutsceneShot> shots;
    /// Field 21, a block {10 -> camera id}, on nine of the 146 cutscenes of
    /// the game; on five of them it is the camera the last step ends on. Zero
    /// when the record carries a byte instead.
    u32 cameraId = 0;
    /// Field 31: two slots (30 and 31) of script hooks.
    std::vector<ScriptHook> hooks;
};

struct ResourceRef
{
    u32 packId = 0;
    std::string name;
    std::string file; // "Character Peasant.rpk"
};

struct ScriptEntry
{
    /// Field 10 of the script record: the id the hooks of the cutscenes and
    /// spawn units name it by. Zero on a script that is not a record of item
    /// 25 (the chunk of a cutscene event carries none).
    u32 id = 0;
    std::string name;
    /// The Lua source the editor kept beside the byte code: field 21 stores it
    /// as a line count and one length prefixed line each, joined here with
    /// newlines. Empty when the record carries none.
    std::string source;
    Bytes bytecode; // Lua 5.0 byte code
};

/// Record classes of the events on the timeline of a cutscene body, the first
/// flag byte of an event record (the other three are 6, 70, 0).
namespace cutsceneEvent {
inline constexpr u8 kAnimation = 92;    // an actor plays an animation record
inline constexpr u8 kFace = 93;         // a face expression, a FaceFX clip named by a text key
inline constexpr u8 kShake = 94;        // camera shake
inline constexpr u8 kFadeIn = 95;       // fade from a colour
inline constexpr u8 kCamera = 96;       // cut or move to a camera of item 102
inline constexpr u8 kScript = 97;       // a Lua chunk of its own, source and byte code
inline constexpr u8 kDialogue = 99;     // a spoken line, a key of the string tables
inline constexpr u8 kSound = 100;       // a sound record plays
inline constexpr u8 kFadeOut = 104;     // fade to a colour
inline constexpr u8 kEnd = 106;         // the end point: its time is the length of the scene
inline constexpr u8 kSpawnMinion = 110; // minions spawn at a named entity
inline constexpr u8 kCenter = 113;      // the scene centres on a named entity
inline constexpr u8 kVideo = 116;       // a video file plays
} // namespace cutsceneEvent

/// One event on the timeline of a cutscene body. Every event carries the
/// common head (class, time, name, order); the rest is filled by the class
/// and left empty by the others.
struct CutsceneEvent
{
    u8 recordClass = 0;   // first flag byte, one of cutsceneEvent::k*
    bool hasTime = false; // field 20 is present; the first event of a scene usually carries none
    f32 time = 0.0f;      // field 20: seconds from the start of the scene
    std::string name;     // field 21: the label the editor shows, "Cam_1", "Script - Preview"
    /// Field 22: twice the place of the event among its siblings in the order
    /// the editor listed them; 0xFFFFFF on the end point. -1 when absent.
    i32 order = -1;
    /// Camera event: field 30 {10 -> id} of a camera of item 102; zero on the
    /// 33 camera events of the game that name none.
    u32 cameraId = 0;
    /// Who the event happens to, by the script name of an entity: the actor
    /// of an animation (field 33) or a face (32), the speaker of a line (43),
    /// the entity a sound plays at (32), the entity minions spawn at (36).
    std::string actor;
    /// What the event plays or names: the animation record (field 30/20/21),
    /// the text key of a face clip (30/31) or a line (40/20), the sound
    /// record (30/21), the spawn point (30), the centre entity (50), the video
    /// file (31).
    std::string subject;
    /// Chunk of the record `subject` names: an animation (30/20/20) or a
    /// sound (30/20). Empty for the other classes.
    std::string chunk;
    /// Fades: field 31, seconds. Shakes: field 50/27, seconds. Zero elsewhere.
    f32 duration = 0.0f;
    /// Fades: field 30, the colour faded from or to, 0xFFFFFF or 0xFFFFFFFF
    /// for white, zero when the record leaves it out.
    u32 color = 0;
    /// Spawn minion: field 33, one byte between 1 and 128 on 109 events of the
    /// game, read as how many minions appear - a guess off its range, nothing
    /// in the file says so. Zero when the record leaves it out.
    u32 count = 0;
    /// Script event: the chunk of field 30, the same {21 source, 22 size, 23
    /// byte code} block the scripts of item 25 store. The name is the event's.
    ScriptEntry script;
};

/// One track of a cutscene body: a record (84,6,70,0) of the body's field 20
/// with its own events, ending on an end point. Most bodies hold one track;
/// the ones that hold more title them "EVENT0", "EVENT1", and one body of the
/// tower holds 91.
struct CutsceneTrack
{
    /// Fields 20 and 21: a title ("EVENT0", "START") and a sentence of
    /// description; most tracks carry neither.
    std::string title;
    std::string description;
    /// Field 31: eighteen slots 30..47 of script hooks, the same shape as the
    /// hooks of the body; filled on a few tracks of the game.
    std::vector<ScriptHook> hooks;
    /// Field 34, in file order, which is the order of the editor and of field
    /// 22 of the events.
    std::vector<CutsceneEvent> events;
};

/// A cutscene body of main list item 120: record (83,6,70,0) wrapping the
/// tracks of the scene. 248 bodies on 29 maps of the game, 386 tracks and
/// 5 919 events between them.
struct CutsceneBody
{
    u32 id = 0;       // field 10, an id space of its own
    std::string name; // field 12, "CS1_START", "FATTY"
    /// Field 40: eighteen slots 30..47 of script hooks, of which the game
    /// fills only 30 to 33 (skip or button A, stop, end).
    std::vector<ScriptHook> hooks;
    /// Field 47, a block {10 -> id} of a camera of item 102 on 47 bodies of
    /// the game (46 resolve); zero when the record carries a byte instead.
    u32 cameraId = 0;
    /// Field 48: the script name of the entity the scene is centred on, on 33
    /// bodies of the game ("SPAWNING_CENTER", "THRONE").
    std::string centerEntity;
    /// Field 20: the tracks, in file order. Two bodies of the game wrap none.
    std::vector<CutsceneTrack> tracks;

    [[nodiscard]] size_t eventCount() const;
};

/// One layer of a map state: a group of item 21 by its qualified name
/// (MAPID@GROUP) and the state number the map state puts it in. -1 on 10 006
/// of the 11 219 rows of the game leaves the layer as it is; 1 (734) and 0
/// (400) switch it on and off - the story state of the Mellow Hills puts the
/// layer of its own name at 1 and its CS_AFTERWARRIOR layer at 0; 2, 3 and 4
/// occur on 79 rows. No script of the game names a map state: SetState
/// takes an entity (901 of 1 135 calls name one) and a number.
struct MapStateLayer
{
    std::string group; // "D1_SUB1_MAP1@A1_CHALLANGE"
    i32 value = -1;
    i32 order = 0; // 0..N-1, the order the state lists its layers in

    /// The group name without the map id in front of it.
    [[nodiscard]] std::string groupName() const;
};

/// One record (186,0,0,4) of item 35: a named state of the map and the state
/// number of every layer it touches. Three on the slave camp (Default,
/// SubConquered, cs), 143 on the 36 maps that carry the item.
struct MapState
{
    std::string name;
    std::vector<MapStateLayer> layers;
    u8 flag = 0; // field 21/24, one byte, 0 on every record of the game
};

/// The record of item 31, class (84,0,70,0): the state the map starts in,
/// "DEFAULT" on all 37 maps (one keeps a second record named "gfg"), two
/// script slots 30 and 31 in field 35 (empty on every map; the executable
/// lists OnEnable and OnDisable beside the map state class) and, on eleven
/// maps, field 50 with the file name of a music track.
struct MapStartState
{
    bool present = false;
    std::string name;
    std::string music; // "Halfling_Tunnel_Dimly_lit.mp3"
    std::vector<ScriptHook> hooks;
};

struct Map
{
    std::filesystem::path path;
    std::string displayName; // "The Mellow Hills" (missing on sub maps)
    std::string mapId;       // "D1_SUB1_MAP1"
    u32 width = 0;
    u32 height = 0;
    Terrain terrain;
    Vec3 cameraPosition;
    Vec3 cameraForward;
    Vec3 cameraUp;
    u32 textureSetId = 0;
    std::string textureSetName;
    u32 environmentId = 0;
    std::string environmentName;
    /// Item 28: the environment preset the map starts with. The name is the
    /// one cached in the map and may lag behind a rename in the pack; the id
    /// is authoritative and resolves on all 37 maps of the game.
    u32 activeEnvironmentId = 0;
    std::string activeEnvironmentName;
    std::vector<ResourceRef> resources;
    std::vector<EntityGroup> groups;
    std::vector<SpawnGroup> spawnGroups;
    std::vector<MapCamera> cameras;
    std::vector<Cutscene> cutscenes;
    std::vector<CutsceneBody> cutsceneBodies;
    std::vector<ScriptEntry> scripts;
    /// The chunks of items 33, 36 and 127 that hold byte code, in that order,
    /// named "item 33" and so on with the id left at zero: the scripts of the
    /// map itself rather than of its records.
    std::vector<ScriptEntry> mapChunks;
    std::vector<MapState> states;
    MapStartState startState;
    std::vector<std::string> warnings;

    [[nodiscard]] size_t entityCount() const;
    /// Entities carrying a point light block, every group.
    [[nodiscard]] size_t lightCount() const;
    /// Entities of kEnvironmentZoneClass, every group; a zone whose template
    /// no pack carries counts too.
    [[nodiscard]] size_t zoneEntityCount() const;
    /// The script of item 25 with that id, or null.
    [[nodiscard]] const ScriptEntry* scriptById(u32 id) const;
    [[nodiscard]] u32 environmentPackId() const { return environmentId >> 22; }
};

/// Loads a map file (everything: terrain, objects, camera, references, scripts).
[[nodiscard]] Result<Map> loadMap(const std::filesystem::path& path);
[[nodiscard]] Result<Map> parseMap(ByteSpan data, std::filesystem::path path = {});

/// Offset of the main list (the one with terrain, groups, ...) for tools that
/// walk the raw structure.
[[nodiscard]] Result<u64> mainListOffset(ByteSpan data);

} // namespace th::map
