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
inline constexpr u32 kResourceTable = 32;
inline constexpr u32 kMapId = 34;
inline constexpr u32 kSpawnGroups = 100;
inline constexpr u32 kCameras = 102;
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
    std::vector<TerrainCell> cells; // width * height, row major (z, x)
    /// Item 37: a one bit mask of 2*width x 2*height samples (four per cell),
    /// row major, eight samples per byte starting at the low bit. Semantics
    /// are a hypothesis (vegetation cover); the layout is proven.
    Bytes coverMask;

    [[nodiscard]] const TerrainCell& at(u32 x, u32 z) const { return cells[static_cast<size_t>(z) * width + x]; }

    /// One sample of the cover mask; sx and sz run over 2*width and 2*height.
    /// False when the map carries no mask or the sample lies outside it.
    [[nodiscard]] bool coverBit(u32 sx, u32 sz) const;
};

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
    bool enabled = true;
    Span span; // record bytes inside the file

    [[nodiscard]] EntityFamily family() const { return static_cast<EntityFamily>(flag[1]); }
    [[nodiscard]] u8 entityClass() const { return flag[0]; }
};

struct EntityGroup
{
    std::string name; // "BASE", "A1_DEFAULT", "CS1_ON", ...
    std::vector<Entity> entities;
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
    std::string source; // Lua source when present
    Bytes bytecode;     // Lua 5.0 byte code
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
    std::vector<ResourceRef> resources;
    std::vector<EntityGroup> groups;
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
