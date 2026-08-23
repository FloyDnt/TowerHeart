#pragma once

#include <th/core/types.hpp>

#include <string>
#include <vector>

// In-memory representation of models, meshes, skeletons, materials and
// animations exactly as the files store them (game units, game coordinate
// conventions). Conversions for renderers and exporters live elsewhere.
namespace th::geometry {

/// Coordinate space of stored vertex data.
///  * Game: Y up, +Z forward, right handed (skeletons, animations, static props)
///  * Skin: the storage space of skinned meshes: Y forward, Z down; bring it
///          into game space with (x, y, z) -> (x, -z, y)
enum class Space
{
    Game,
    Skin
};

enum class AttributeUsage : u8
{
    Position = 1,
    Normal = 4,
    TexCoord = 5,
    Tangent = 9,
    BoneWeights = 10,
    BoneIndices = 11,
    Unknown = 255
};

/// One element of the vertex declaration: (usage index, stream, usage, type).
struct VertexAttribute
{
    u8 usageIndex = 0;
    u8 stream = 0;
    AttributeUsage usage = AttributeUsage::Unknown;
    u8 type = 0;    // 2 -> 12 bytes (3 floats), 1 -> 8, 3 -> 16, 4 -> 1, 7 -> 1, 15 -> 4
    u32 offset = 0; // byte offset inside the vertex
    u32 size = 0;   // byte size of the element
};

struct VertexLayout
{
    std::vector<VertexAttribute> attributes;
    u32 stride = 0;
};

struct Vertex
{
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    Vec4 tangent;
    u8 boneIndex[4] = {0, 0, 0, 0}; // indices into Mesh::boneMap
    f32 boneWeight[4] = {0, 0, 0, 0};
};

struct Bounds
{
    Vec3 min;
    Vec3 max;
};

/// Triangle mesh of one material. Triangles are stored clockwise when seen
/// from the outside; flip the winding for counter clockwise renderers.
struct Mesh
{
    std::string chunk; // "[PROPS_SEWERS]MESH\75"
    std::string name;
    std::string materialChunk; // MAT chunk used by this mesh
    Space space = Space::Game;
    bool skinned = false;
    VertexLayout layout;
    std::vector<Vertex> vertices;
    std::vector<u32> indices; // triangle list, already unrolled from strips
    std::vector<i32> boneMap; // vertex bone index -> skeleton skin id
    Bounds bounds;
};

/// 144 byte bone record.
struct Bone
{
    std::string name; // char[32]
    Mat4 localRest;   // local rest matrix, row-major, translation in the last row
    Quat rotation;    // same rest transform split into rotation ...
    Vec3 translation; // ... and translation
    i32 skinId = -1;  // index used by mesh bone maps, -1 for helper bones
    i32 parent = -1;
    i32 nextSibling = -1;
    i32 firstChild = -1;
    i32 flags = 0;
};

struct Skeleton
{
    std::string chunk;
    std::string name;
    std::vector<Bone> bones; // parents always precede their children

    [[nodiscard]] int findBone(const std::string& boneName) const;
    [[nodiscard]] int findSkinId(i32 skinId) const;
};

/// Material: texture slots by field id plus the shader class from the record flag.
struct Material
{
    std::string chunk;
    std::string name;
    u8 shaderClass = 0;        // first flag byte: 8, 10, 15, 18, 22, 27, 32, 36, 38, 40, 42, 48, 50, 54, 55
    std::string diffuse;       // field 30 -> texture chunk
    std::string normalMap;     // field 42
    std::string reflectionMap; // field 43
    std::string specularMask;  // field 44
    Vec4 specularColor;        // field 49
    std::vector<u32> flags;    // the 17 material flags
};

struct PositionKey
{
    u32 timeUs = 0;
    Vec3 value;
};

/// One animated bone: sparse positions, one rotation per frame. Keys are
/// absolute local transforms (not deltas from the rest pose).
struct BoneTrack
{
    std::string bone;
    std::vector<PositionKey> positions;
    std::vector<Quat> rotations; // frameCount entries
};

struct Animation
{
    std::string chunk;
    std::string name;
    f32 fps = 15.0f;
    u32 durationUs = 0;
    std::vector<BoneTrack> tracks;

    [[nodiscard]] u32 frameCount() const;
};

/// Model record: the object that groups meshes, an optional skeleton and LODs.
struct Model
{
    std::string chunk;
    std::string name;
    bool skinned = false;
    std::vector<std::string> meshChunks;
    std::string skeletonChunk; // empty for static props
    Bounds bounds;
};

} // namespace th::geometry
