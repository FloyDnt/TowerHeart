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
    u16 rawHeight = 0;  // 12 bit
    u8 mainTexture = 0; // 4 bit palette index
    u8 foliage = 0;     // 4 bit
    u8 wallTexture = 0; // 4 bit
    u8 unknown = 0;     // 4 bit, purpose unknown

    /// Height in world units. The twelve raw bits are a fixed point value of
    /// a thirty-second of a unit: ((16 * (b1 & 0xF) + (b0 >> 4) + (b0 & 0xF) / 16) / 2)
    /// is the same number as rawHeight / 32, and the grid spans 0 .. 127.97.
    /// One cell is one unit on both horizontal axes, so an entity standing on
    /// the ground has this height, sampled between the four cells around it.
    [[nodiscard]] f32 height() const;
};

struct Terrain
{
    u32 width = 0;
    u32 height = 0;
    std::string indoorSet;
    std::string outdoorSet;
    f32 waterLevel = 0;
    std::vector<TerrainCell> cells; // width * height, row major (z, x)
    Bytes secondaryMap;             // width * height / 2 bytes, purpose unknown

    [[nodiscard]] const TerrainCell& at(u32 x, u32 z) const { return cells[static_cast<size_t>(z) * width + x]; }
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
