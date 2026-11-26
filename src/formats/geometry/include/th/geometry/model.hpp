#pragma once

#include <th/core/types.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

// In-memory representation of models, meshes, skeletons, materials and
// animations exactly as the files store them (game units, game coordinate
// conventions). Conversions for renderers and exporters live elsewhere.
namespace th::geometry {

/// Coordinate space of stored vertex data, a summary of Mesh::placement.
///  * Game: Y up, +Z forward, right handed (skeletons, animations, static props)
///  * Skin: the storage space of skinned meshes and of most meshes tied to a
///          single bone: Y forward, Z down; bring it into game space with
///          (x, y, z) -> (x, -z, y)
///  * Local: the space of the local node the record hangs the mesh on, with
///           a transform of its own (a helmet in the frame of a head bone)
enum class Space
{
    Game,
    Skin,
    Local
};

[[nodiscard]] const char* spaceName(Space space);

/// Usage byte of a declaration element. Other values may occur as well, so
/// the byte is kept as read instead of being folded into an "unknown" value.
/// SpriteAnchor is the twelve byte element in front of the position on the
/// 151 sprite sheets of the game (the *_PARTICLE slots of the trees): the Tree
/// vertex shader declares it as position1 and places every vertex at
/// world(anchor) + RotationMatrix * position, so the anchor is the point a
/// sprite quad expands around and the position its corner offset.
enum class AttributeUsage : u8
{
    Position = 1,
    Normal = 4,
    TexCoord = 5,
    Color = 6,
    Tangent = 9,
    BoneWeights = 10,
    BoneIndices = 11,
    SpriteAnchor = 13
};

/// One element of the vertex declaration, the four bytes as stored plus the
/// place they take in a vertex.
struct VertexAttribute
{
    u8 usageIndex = 0;
    u8 stream = 0; // does not split the data: one buffer holds every stream
    AttributeUsage usage = static_cast<AttributeUsage>(0);
    u8 type = 0;    // 1 -> 8 bytes, 2 -> 12, 3 -> 16, 4 -> 1, 7 -> 1, 15 -> 4
    u32 offset = 0; // byte offset inside the vertex
    u32 size = 0;   // byte size of the element
};

/// Elements follow one another inside every vertex in declaration order and
/// the stride is the sum of their sizes.
struct VertexLayout
{
    std::vector<VertexAttribute> attributes;
    u32 stride = 0;
    /// Declaration byte: 1 on 26 547 meshes, 2 on 119. The 119 are rigid
    /// props declaring position, normal and uv alone (chest lids, doors,
    /// levers, grass), 113 of them hanging on a local node; 28 meshes of the
    /// same plain declaration carry a 1. What the byte means is not established.
    u8 kind = 1;

    [[nodiscard]] bool hasColor() const;
};

struct Vertex
{
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    Vec4 tangent;
    u8 boneIndex[4] = {0, 0, 0, 0}; // indices into Mesh::skinIds
    f32 boneWeight[4] = {0, 0, 0, 0};
    /// The colour element (AttributeUsage::Color) as stored: four bytes in
    /// the order blue, green, red, alpha, which the vertex programs of the
    /// game read as a multiplier of the lit colour (its red alone on the wind
    /// and tree classes, whose green and blue are deform weights). White on a
    /// mesh whose declaration carries none. 22 887 meshes carry the element,
    /// 11 902 of them all white; the alpha is 255 on 96.85% of the vertices.
    u32 color = 0xFFFFFFFFu;

    [[nodiscard]] f32 red() const { return static_cast<f32>((color >> 16) & 0xFFu) / 255.0f; }
    [[nodiscard]] f32 green() const { return static_cast<f32>((color >> 8) & 0xFFu) / 255.0f; }
    [[nodiscard]] f32 blue() const { return static_cast<f32>(color & 0xFFu) / 255.0f; }
    [[nodiscard]] f32 alpha() const { return static_cast<f32>((color >> 24) & 0xFFu) / 255.0f; }
};

/// Oriented box, 15 floats in the files: three orthonormal axes, half sizes
/// and the centre. The same block bounds meshes, models and bones.
struct Obb
{
    Vec3 axes[3];
    Vec3 halfSize;
    Vec3 center;
};

/// Centre and radius, 16 bytes in the files; zeros on a record that carries
/// none.
struct Sphere
{
    Vec3 center;
    f32 radius = 0.0f;

    [[nodiscard]] bool empty() const { return radius <= 0.0f; }
};

/// One node of the triangle hierarchy of a mesh (element 15): an oriented box
/// and a pair of u16. A node whose second word has its high bit set is a leaf
/// and the pair is a range of the triangle order; otherwise the pair names
/// its two children, which always follow it in the list.
struct BvhNode
{
    Obb box;
    u16 first = 0;
    u16 second = 0;

    [[nodiscard]] bool leaf() const { return (second & 0x8000u) != 0; }
    /// Leaf: start of its range in TriangleBvh::order.
    [[nodiscard]] u32 start() const { return first; }
    /// Leaf: number of triangles in the range.
    [[nodiscard]] u32 count() const { return second & 0x7FFFu; }
    /// Inner node: the two children.
    [[nodiscard]] u32 left() const { return first; }
    [[nodiscard]] u32 right() const { return second; }
};

/// The bounding volume hierarchy over the triangles of a mesh: a full binary
/// tree of oriented boxes rooted at node 0, its leaves addressing disjoint
/// ranges of a permutation of the triangle indices. Every mesh of the game
/// but one carries it; its box axes are oriented, not those of the vertex
/// space, and the root box is the box of element 14.
struct TriangleBvh
{
    std::vector<BvhNode> nodes;
    std::vector<u16> order; // permutation of the triangle indices the leaves address

    [[nodiscard]] bool empty() const { return nodes.empty(); }
    [[nodiscard]] size_t leafCount() const;
    /// Number of edges on the longest path from the root; zero for a lone leaf.
    [[nodiscard]] u32 depth() const;
};

/// One of the local nodes of element 13 (160 bytes): the transform hierarchy
/// the mesh was authored in, named after the nodes of the modelling tool.
struct LocalNode
{
    std::string name; // char[32]
    Mat4 matrix;      // row-major, translation in the last row
    Vec3 scale;
    Vec3 translation;
    Quat rotation;
    /// Six numbers, -1 for none: the index of the bind matrix of the node in
    /// element 13.24 (the values of a mesh are exactly 0 .. M-1), the index of
    /// its box in 13.25 (0 .. K-1), then parent, next sibling and first child
    /// as indices into the node list, and a flag of 0 or 1 whose meaning the
    /// data leaves open. Proven over all 2 124 meshes that carry nodes.
    i32 links[6] = {-1, -1, -1, -1, -1, -1};

    [[nodiscard]] i32 bindMatrix() const { return links[0]; }
    [[nodiscard]] i32 boneBox() const { return links[1]; }
    [[nodiscard]] i32 parent() const { return links[2]; }
    [[nodiscard]] i32 nextSibling() const { return links[3]; }
    [[nodiscard]] i32 firstChild() const { return links[4]; }
    [[nodiscard]] i32 flag() const { return links[5]; }
};

/// Triangle mesh of one material. Triangles are stored clockwise when seen
/// from the outside; flip the winding for counter clockwise renderers.
struct Mesh
{
    std::string chunk; // "[PROPS_SEWERS]MESH\75"
    std::string name;
    /// MAT chunk used by this mesh: the one the record stores, or the record of
    /// the same display name in the own pack when the stored chunk is in no
    /// pack of the installation (`storedMaterialChunk` then keeps the original).
    std::string materialChunk;
    std::string materialName;        // display name the material reference carries
    std::string storedMaterialChunk; // empty unless the loader substituted the chunk by name
    /// Summary of `placement`: Game when it is the identity, Skin when it is
    /// the quarter turn (x, y, z) -> (x, -z, y), Local otherwise.
    Space space = Space::Game;
    /// Brings the stored vertices into game space when the mesh is drawn on
    /// its own, row vectors: the world matrix of the local node of element
    /// 13.23 (the product of the node matrices up to the root), which drops
    /// the vertices into the game space box of element 16 on every one of the
    /// 2 124 meshes that carry nodes; the identity on a mesh without nodes,
    /// the quarter turn on a skinned mesh without them. A model drawing the
    /// mesh through a bone palette does not need it: the palette lands in
    /// game space by itself.
    Mat4 placement;
    bool skinned = false;
    VertexLayout layout;
    std::vector<Vertex> vertices;
    /// The vertex block as the record stores it: vertices.size() records of
    /// layout.stride bytes, elements at their declared offsets. Kept beside the
    /// decoded vertices because a renderer uploads it as it is, while tools and
    /// skinning read the decoded ones. Empty on a mesh built in memory.
    Bytes rawVertices;
    std::vector<u32> indices; // triangle list, three indices per face
    /// Bone palette: a vertex bone index selects an entry here, the entry is a
    /// skeleton skin id. The values live in the model record, so they are
    /// filled in when a model is loaded, not by loadMesh.
    std::vector<i32> skinIds;
    std::vector<Mat4> inverseBind; // one matrix per palette entry, empty for rigid meshes
    Obb bounds;                    // in the space the vertices are stored in
    Obb gameBounds;                // the same box in game space
    /// Element 15: the hierarchy of boxes over the triangles, in the space
    /// the vertices are stored in. Empty on one mesh of the game.
    TriangleBvh bvh;
    /// Field 50: oriented boxes a mesh carries beside its geometry; 3 832
    /// meshes do, one mesh of a model as a rule. They bound neither the mesh
    /// nor its model (see the format note), so they are kept as read.
    std::vector<Obb> boxes;
    /// Field 51: a sphere, zeros on most records; the sphere of the first box
    /// of field 50 on about half of the records that carry both.
    Sphere boundingSphere;
    /// Element 13.22: the local node hierarchy of the modelling tool, on 2 124
    /// meshes. 13.20 and 13.23 are indices into it, -1 when the record carries
    /// none.
    std::vector<LocalNode> localNodes;
    i32 localNodeOfMesh = -1; // 13.20
    i32 localAttachNode = -1; // 13.23
    /// Element 13.25: one box per palette entry on a skinned mesh, in the
    /// space of the vertices; fewer than the palette on 382 meshes.
    std::vector<Obb> boneBoxes;
    /// The anchor of every vertex when the declaration carries one
    /// (AttributeUsage::SpriteAnchor), empty otherwise. Four vertices share an
    /// anchor and their positions are the corner offsets of one sprite quad
    /// around it; the box of element 14 bounds the anchors.
    std::vector<Vec3> spriteAnchors;

    /// The mesh is a sheet of sprite quads rather than a surface.
    [[nodiscard]] bool isSpriteSheet() const { return !spriteAnchors.empty(); }
    /// The declaration carries the colour element, so Vertex::color is read.
    [[nodiscard]] bool hasVertexColors() const { return layout.hasColor(); }
};

/// 144 byte bone record. The matrix is the local rest transform: its upper
/// 3x3 equals the rotation of the quaternion (row-vector form) and its last
/// row is the translation, except on 14 bones of the game whose quaternion is
/// not unit (|q|^2 of 1.04 to 2.26 in three models and their copies); there
/// scale is baked into the matrix and the matrix is the authoritative value:
/// poseSkeleton() composes a posed bone from its track and takes the matrix
/// whole for a bone without one, so the quaternion only names the rest
/// rotation. The world transform of a bone is localRest * world(parent),
/// row vectors.
struct Bone
{
    std::string name; // char[32]
    Mat4 localRest;   // local rest matrix, row-major, translation in the last row
    Quat rotation;    // same rest transform split into rotation ...
    Vec3 translation; // ... and translation
    i32 skinId = -1;  // index used by mesh bone maps, -1 for helper bones
    i32 parent = -1;  // always smaller than the own index; a skeleton may hold several roots
    i32 nextSibling = -1;
    i32 firstChild = -1;
};

/// The bones of one model. A skeleton is embedded in its model record and has
/// no chunk of its own.
struct Skeleton
{
    std::vector<Bone> bones; // parents always precede their children

    [[nodiscard]] int findBone(const std::string& boneName) const;
    [[nodiscard]] int findSkinId(i32 skinId) const;
};

/// One texture slot of a material, kept under the field id that held it. Only
/// field 30 means the same thing in every shader class; the rest changes with
/// the class, which is why the slots are not folded into named members: on
/// class 36 field 42 is a normal map, on class 42 it is a number and the
/// normal map sits in field 50.
struct TextureSlot
{
    u32 field = 0;
    std::string chunk;       // "[FIRE_BEETLE]TX\9", a leading "[]" already substituted
    std::string name;        // "Green_Beetle_Color copy.DDS"; one slot of the game carries only this
    std::string storedChunk; // the chunk as stored when the loader took a record of the same name instead
    bool resolved = false;   // a record of that chunk was found (own pack, or another one)
};

/// Numeric material parameter under its field id. The numbers reach the
/// shader; what each of them does is not established.
struct MaterialScalar
{
    u32 field = 0;
    f32 value = 0;
};

/// Field ids of the texture slots. Field 30 carries the same meaning in every
/// shader class; the other names describe the layout of class 36 and do not
/// hold for every class.
namespace materialSlot {
inline constexpr u32 kDiffuse = 30;
inline constexpr u32 kNormalMap = 42;
inline constexpr u32 kReflectionMap = 43; // the slot that holds the cube maps
inline constexpr u32 kSpecularMask = 44;
inline constexpr u32 kSpecularColor = 49;
inline constexpr u32 kSecondMap = 50; // the normal map of classes 10, 18 and 42
} // namespace materialSlot

/// Material record: the shader class out of the record flag, the texture slots
/// and the numbers, each under the field id it was stored in.
struct Material
{
    std::string chunk;
    std::string name;
    /// First flag byte: 8, 10, 15, 18, 22, 27, 32, 36, 38, 40, 42, 48, 50, 54, 55.
    /// Which shading model each one selects is not established.
    u8 shaderClass = 0;
    /// Field 40 as read; 852 records of the game carry no such field. Only the
    /// values 0x00, 0x01, 0x06 and 0x7f occur, so the bits are left unnamed.
    std::optional<u8> flags;
    std::vector<TextureSlot> textures;
    std::vector<MaterialScalar> scalars;

    /// The slot of that field id, or null when the material leaves it empty.
    [[nodiscard]] const TextureSlot* slot(u32 field) const;
    [[nodiscard]] const TextureSlot* diffuse() const { return slot(materialSlot::kDiffuse); }
};

struct PositionKey
{
    u32 timeUs = 0;
    Vec3 value;
};

/// One animated bone: sparse position keys, one rotation per frame. Keys are
/// absolute local transforms (not deltas from the rest pose). Rotations are
/// stored packed (i16 x, y, z over 32767 plus a sign bit restoring w) and are
/// decoded on load; consecutive frames may be antipodal (q and -q), so an
/// interpolator has to take the short arc.
struct BoneTrack
{
    std::string bone;
    u64 durationUs = 0; // microseconds; may be shorter than the animation
    /// Frame scale. Where it disagrees with the record fps, the scale wins;
    /// zero on the degenerate single frame tracks that store no scale at all.
    f32 framesPerUs = 0;
    std::vector<PositionKey> positions; // sparse, times never decrease; interpolate linearly
    std::vector<Quat> rotations;        // one per frame, frame i sits at i / framesPerUs
};

struct Animation
{
    std::string chunk;
    std::string name;
    u64 durationUs = 0;     // microseconds
    std::optional<f32> fps; // 96 records of the game carry no fps field
    std::vector<BoneTrack> tracks;
};

/// Bone index of every track of the animation, matched by name. -1 when the
/// skeleton holds no bone of that name; such a track is simply ignored, since
/// a shared animation may drive a larger skeleton than this model owns.
[[nodiscard]] std::vector<int> bind(const Animation& animation, const Skeleton& skeleton);

/// World matrix of every bone at the given time, in game space, row vectors:
/// world = local * world(parent). Rotations are sampled by frame index,
/// round(timeUs * fps / 1e6) with the fps of the animation record; the track
/// scale substitutes only when the record stores no fps. Sparse position keys
/// interpolate linearly and a single key holds for the whole clip. A bone
/// without a track keeps its whole local rest matrix, a track without
/// position keys keeps the rest translation. `boneIndices` comes from bind();
/// an empty animation poses the plain rest skeleton.
[[nodiscard]] std::vector<Mat4> poseSkeleton(const Skeleton& skeleton, const Animation& animation,
                                             const std::vector<int>& boneIndices, u64 timeUs);

/// Deformed vertex positions in game space: the sum over the influences of a
/// vertex of weight * position * inverseBind(entry) * world(bone of entry),
/// where a vertex bone index selects a palette entry and the entry names a
/// skeleton bone by skin id. A vertex may name the same bone twice; the
/// weights then add. A rigid mesh (palette of one, no inverse bind matrices)
/// rides the world matrix of its bone whole, and a mesh without a palette
/// comes back unchanged. `worlds` is the poseSkeleton() result.
[[nodiscard]] std::vector<Vec3> skinVertices(const Mesh& mesh, const Skeleton& skeleton,
                                             const std::vector<Mat4>& worlds);

/// One mesh slot of a model. The model names the mesh, picks the material for
/// it and carries its bone palette; the mesh record itself holds no palette.
struct ModelMesh
{
    std::string chunk; // "[]MESH\1" already carries the namespace of the model
    std::string name;
    /// The chunk as stored when the loader took the mesh of the same display
    /// name in the own pack instead: the game ships references whose record
    /// no pack holds. Empty when `chunk` is the stored one.
    std::string storedChunk;
    std::string materialChunk; // overrides the material named by the mesh itself
    /// Bone palette: a vertex bone index selects an entry here, the entry is a
    /// skeleton skin id. Empty on models without a skeleton, a single entry on
    /// a mesh rigidly tied to one bone. Held here as well as in `mesh` so that
    /// a slot naming a mesh of another pack keeps its palette.
    std::vector<i32> skinIds;
    /// Null when the chunk names a mesh no reachable pack holds: without a pack
    /// source the loader sees its own pack only, and the mesh of a shared pack
    /// then stays out of reach. Meshes are shared because one record may be
    /// named by several models.
    std::shared_ptr<const Mesh> mesh;
};

/// Model record: the object that groups meshes and, for characters, a skeleton.
struct Model
{
    std::string chunk;
    std::string name;
    bool skinned = false; // a slot blends its vertices across several bones
    Vec3 scale{1.0f, 1.0f, 1.0f};
    std::vector<ModelMesh> meshes;
    std::optional<Skeleton> skeleton;
    /// ANIM chunks the model names, "[]" references already resolved. The
    /// records may live in another pack; most models name none.
    std::vector<std::string> animations;
    Obb bounds;
    /// Field 37: the sphere of field 51 of the mesh that carries the volumes
    /// of field 50, copied byte for byte on 3 859 of the 3 916 models with
    /// such a mesh. Every other record holds what the exporter left in the
    /// bytes (a filler, zeros, fragments of strings, stale numbers), so the
    /// loader keeps the sphere only when a resolved mesh of the model stores
    /// that very sphere and leaves it empty otherwise.
    Sphere volumeSphere;

    [[nodiscard]] bool hasSkeleton() const { return skeleton.has_value(); }
};

/// The helper box some models carry: a mesh of 24 vertices and 12 triangles
/// whose corners lie at -0.5 and 0.5 on every axis of the space its placement
/// puts it in, the origin of its model or of the bone it rides. 458 mesh
/// records of the game have that shape; their names say collision, physics,
/// hit box, pivot block, dummy or the default shader of the modelling tool, 457
/// name no material of their own and 328 carry the volumes of their model.
[[nodiscard]] bool isHelperBox(const Mesh& mesh);

/// A model of helper boxes alone: it has a mesh slot, and the mesh of every
/// slot is in reach and a helper box. 136 model records of the game are (92
/// chunks); the maps place four of them, each the model of its template (two
/// walk planes, a hit volume of the armory, the floor of an arena). A slot out
/// of reach leaves the answer unknown: false.
[[nodiscard]] bool helperBoxesAlone(const Model& model);

} // namespace th::geometry
