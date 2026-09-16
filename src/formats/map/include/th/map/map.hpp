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
inline constexpr u32 kResourceTable = 32;
inline constexpr u32 kMapId = 34;
inline constexpr u32 kSpawnGroups = 100;
inline constexpr u32 kCameras = 102;
inline constexpr u32 kCutscenes = 103;
/// Item 120 holds the bodies of the cutscenes (dialogue, actor tracks); its
/// records are read as far as their names and left there.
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
    Span span; // record bytes inside the file

    [[nodiscard]] EntityFamily family() const { return static_cast<EntityFamily>(flag[1]); }
    [[nodiscard]] u8 entityClass() const { return flag[0]; }
};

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

/// A spawn group of main list item 100: a named list of units plus the points
/// the map spawns them at.
struct SpawnGroup
{
    u32 id = 0;       // field 10, an id of its own, not an entity id
    std::string name; // field 12, "HALFLING_THROWER", "A_SPWN_BACKUP"
    /// Field 21: the units of the group, one name per record ("Halfling
    /// Sword"). A group repeats a unit once per copy it spawns.
    std::vector<std::string> units;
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
/// camera references; the bodies of the scenes (dialogue, actor tracks) live
/// in item 120 and are not read.
struct Cutscene
{
    u32 id = 0;
    std::string name;    // field 12, "C_TROLL_INTRO", "C_RAILCAM1"
    bool rail = false;   // record class 59 rather than 49
    f32 duration = 0.0f; // rails only: field 50
    std::vector<CutsceneShot> shots;
};

struct ResourceRef
{
    u32 packId = 0;
    std::string name;
    std::string file; // "Character Peasant.rpk"
};

struct ScriptEntry
{
    std::string name;
    /// The Lua source the editor kept beside the byte code: field 21 stores it
    /// as a line count and one length prefixed line each, joined here with
    /// newlines. Empty when the record carries none.
    std::string source;
    Bytes bytecode; // Lua 5.0 byte code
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
    std::vector<ScriptEntry> scripts;
    std::vector<std::string> warnings;

    [[nodiscard]] size_t entityCount() const;
    [[nodiscard]] u32 environmentPackId() const { return environmentId >> 22; }
};

/// Loads a map file (everything: terrain, objects, camera, references, scripts).
[[nodiscard]] Result<Map> loadMap(const std::filesystem::path& path);
[[nodiscard]] Result<Map> parseMap(ByteSpan data, std::filesystem::path path = {});

/// Offset of the main list (the one with terrain, groups, ...) for tools that
/// walk the raw structure.
[[nodiscard]] Result<u64> mainListOffset(ByteSpan data);

} // namespace th::map
