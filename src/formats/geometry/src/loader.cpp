#include <th/geometry/loader.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace th::geometry {

using container::Entry;
using container::List;

namespace {

bool flagIs(const container::AssetRecord& record, const std::array<u8, 4>& flag)
{
    return record.record.flag == flag;
}

bool isMesh(const std::array<u8, 4>& flag)
{
    return flag == recordClass::kMesh;
}

/// Whether a mesh can take the bone palette of a slot: applyPalette() accepts
/// the same shapes, this only asks the question before the mesh is adopted.
bool paletteFits(const Mesh& mesh, const std::vector<i32>& skinIds)
{
    return mesh.inverseBind.empty() ? skinIds.size() <= 1 : mesh.inverseBind.size() == skinIds.size();
}

/// Field 1 of a mesh record holds the geometry; these are its elements.
namespace meshItem {
inline constexpr u32 kGeometry = 1;
inline constexpr u32 kIndices = 10;
inline constexpr u32 kVertices = 11;
inline constexpr u32 kSkin = 13;
inline constexpr u32 kBounds = 14;
inline constexpr u32 kBvh = 15;
inline constexpr u32 kGameBounds = 16;
inline constexpr u32 kMaterial = 18;
} // namespace meshItem

/// Fields of a mesh record beside the geometry.
namespace meshField {
inline constexpr u32 kBoxes = 50;  // { 21: i32 count, 22: count x 60 bytes }
inline constexpr u32 kSphere = 51; // 16 bytes: centre and radius
} // namespace meshField

/// Fields of a model record.
namespace modelField {
inline constexpr u32 kMeshes = 30; // wrapped (103,0,65,0) references
inline constexpr u32 kScale = 32;
inline constexpr u32 kSkeleton = 33; // { 20: i32 0, 21: bone count, 22: bones }
inline constexpr u32 kBounds = 34;
inline constexpr u32 kBoneMaps = 35;   // wrapped (160,0,65,0) records, one per reference
inline constexpr u32 kAnimations = 36; // repeating pairs of 20 (chunk) and 21 (name)
inline constexpr u32 kSphere = 37;     // 16 bytes: the field 51 sphere of the volume carrier, or leftovers
} // namespace modelField

/// Fields of an animation record.
namespace animField {
inline constexpr u32 kTracks = 1; // { 10: wrapped (7,0,65,0) track records }
inline constexpr u32 kFps = 30;   // 96 records of the game go without it
inline constexpr u32 kDuration = 31;
inline constexpr u32 kTrackBlock = 10;
} // namespace animField

/// Fields of one track record. The frame scale (frames per microsecond)
/// repeats in 22, 23 and the heads of 24 and 25.
namespace trackField {
inline constexpr u32 kBone = 20;
inline constexpr u32 kDuration = 21;
inline constexpr u32 kScale = 22;
inline constexpr u32 kScaleCopy = 23;
inline constexpr u32 kPositions = 24; // { 20: scale, 21: key count, 22: keys of 16 bytes }
inline constexpr u32 kRotations = 25; // { 20: scale, 21: { 22: frame count, 23: i16 x/y/z, 24: sign bits } }
} // namespace trackField

/// Fields of a material record. Everything else is a texture slot or a number
/// under its own field id; which id means what depends on the shader class.
namespace materialField {
inline constexpr u32 kFlags = 40;
} // namespace materialField

/// Fields carried by every asset record, which a material must not mistake for
/// a slot: 20 chunk, 21 name, 19 (always -1) and 1 (always the empty list).
bool isCommonField(u32 id)
{
    return id == 20 || id == 21 || id == 19 || id == 1;
}

/// Sub fields of the skeleton block of field 33.
namespace skeletonField {
inline constexpr u32 kCount = 21;
inline constexpr u32 kBones = 22;
} // namespace skeletonField

/// Fields of one mesh reference of field 30.
namespace meshRefField {
inline constexpr u32 kMesh = 31;
inline constexpr u32 kMaterial = 33;
} // namespace meshRefField

/// Fields of one bone map of field 35; a record without fields means the mesh
/// has no palette at all.
namespace boneMapField {
inline constexpr u32 kCount = 22;
inline constexpr u32 kIds = 23;
} // namespace boneMapField

constexpr u8 kTriangleList = 1; // the only primitive type the files use
constexpr u64 kObbSize = 60;
constexpr u64 kMatrixSize = 64;
constexpr u64 kBoneSize = 144;
constexpr u64 kBoneNameSize = 32;
constexpr u64 kLocalNodeSize = 160; // element 13.22
constexpr u64 kBvhNodeSize = 64;    // element 15.21: a box and two u16
constexpr std::array<u8, 4> kTrackFlag{7, 0, 65, 0};
constexpr u64 kPositionKeySize = 16;  // u32 time in microseconds + 3 floats
constexpr u64 kRotationFrameSize = 6; // i16 x, y, z
constexpr i32 kRotationScale = 32767; // stored components are value * 32767

/// Byte size of a declaration element type; 0 for a type the files never use.
u32 elementSize(u8 type)
{
    switch (type) {
    case 1: return 8;  // 2 floats
    case 2: return 12; // 3 floats
    case 3: return 16; // 4 floats
    case 4: return 1;  // bone index
    case 7: return 1;  // bone weight
    case 15: return 4; // packed colour
    default: return 0;
    }
}

/// Each usage comes with one element type; another type would decode into
/// silently wrong values. 0 means the usage is not one of the described ones.
u8 expectedType(AttributeUsage usage)
{
    switch (usage) {
    case AttributeUsage::Position:
    case AttributeUsage::Normal:
    case AttributeUsage::SpriteAnchor: return 2;
    case AttributeUsage::TexCoord: return 1;
    case AttributeUsage::Color: return 15;
    case AttributeUsage::Tangent: return 3;
    case AttributeUsage::BoneWeights: return 7;
    case AttributeUsage::BoneIndices: return 4;
    default: return 0;
    }
}

u8 readU8(ByteSpan file, const Entry& entry)
{
    return container::readerFor(file, entry).u8v();
}

/// The 15 floats of a box in file order: three axes, half sizes, centre.
Obb readObbFrom(ByteReader& r)
{
    Obb out;
    for (Vec3& axis : out.axes) {
        axis = r.vec3();
    }
    out.halfSize = r.vec3();
    out.center = r.vec3();
    return out;
}

void readObb(ByteSpan file, const Entry& entry, Obb& out)
{
    if (entry.size() < kObbSize) {
        return;
    }
    ByteReader r = container::readerFor(file, entry);
    out = readObbFrom(r);
}

/// Field 51: centre and radius, or zeros.
void readSphere(ByteSpan file, const Entry& entry, Sphere& out)
{
    if (entry.size() < 16) {
        return;
    }
    ByteReader r = container::readerFor(file, entry);
    out.center = r.vec3();
    out.radius = r.f32v();
}

/// Reference block: 20 is the chunk, 21 the display name. Either may be absent.
struct Reference
{
    std::string chunk;
    std::string name;
};

Reference referenceIn(ByteSpan file, const Entry& entry)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return {};
    }
    Reference out;
    if (const Entry* chunk = list->find(20)) {
        out.chunk = container::readLengthString(file, *chunk);
    }
    if (const Entry* name = list->find(21)) {
        out.name = container::readLengthString(file, *name);
    }
    return out;
}

/// A chunk that starts with "[]" borrows the namespace of the record naming it:
/// "[]MESH\1" inside "[FIRE_BEETLE]OBJ\10" means "[FIRE_BEETLE]MESH\1".
std::string resolveChunk(const std::string& reference, const std::string& owner)
{
    if (reference.rfind("[]", 0) != 0) {
        return reference;
    }
    const size_t close = owner.find(']');
    if (close == std::string::npos) {
        return reference;
    }
    return owner.substr(0, close + 1) + reference.substr(2);
}

/// Fields 30 and 35 wrap their records the way namespace branches do: a list
/// whose elements are lists of records.
template <typename Fn>
Status forEachWrappedRecord(ByteSpan file, const Entry& entry, Fn&& fn)
{
    const std::optional<List> outer = container::parseList(file, entry);
    if (!outer) {
        return Error("record block is not a list");
    }
    for (const Entry& wrapper : outer->entries) {
        const std::optional<List> records = container::parseList(file, wrapper);
        if (!records) {
            return Error("record block holds an element that is not a list");
        }
        for (const Entry& e : records->entries) {
            const std::optional<container::Record> record = container::parseRecord(file, e);
            if (!record) {
                return Error("record block holds an element that is not a record");
            }
            if (Status s = fn(*record); !s) {
                return s;
            }
        }
    }
    return Status::success();
}

Mat4 multiply(const Mat4& a, const Mat4& b)
{
    Mat4 out;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            f32 sum = 0;
            for (int k = 0; k < 4; ++k) {
                sum += a.at(row, k) * b.at(k, col);
            }
            out.at(row, col) = sum;
        }
    }
    return out;
}

bool nearly(const Mat4& a, const Mat4& b, f32 tolerance)
{
    for (int i = 0; i < 16; ++i) {
        if (std::abs(a.m[i] - b.m[i]) > tolerance) {
            return false;
        }
    }
    return true;
}

/// Skin space onto game space, (x, y, z) -> (x, -z, y), row vectors.
Mat4 skinToGame()
{
    Mat4 out;
    out.at(1, 1) = 0;
    out.at(1, 2) = 1;
    out.at(2, 1) = -1;
    out.at(2, 2) = 0;
    return out;
}

/// The world matrix of the local node of element 13.23, the product of the
/// node matrices up to the root: local * world(parent), row vectors. The
/// identity when the record hangs the mesh on no node, or on one outside the
/// list; a parent chain that loops ends after as many steps as there are nodes.
Mat4 nodePlacement(const Mesh& mesh)
{
    Mat4 out;
    i32 index = mesh.localAttachNode;
    for (size_t steps = 0;
         index >= 0 && static_cast<size_t>(index) < mesh.localNodes.size() && steps < mesh.localNodes.size(); ++steps) {
        out = multiply(out, mesh.localNodes[static_cast<size_t>(index)].matrix);
        index = mesh.localNodes[static_cast<size_t>(index)].parent();
    }
    return out;
}

/// Which of the three spaces the placement names.
Space spaceOf(const Mat4& placement)
{
    const Mat4 identity;
    if (nearly(placement, identity, 1e-4f)) {
        return Space::Game;
    }
    if (nearly(placement, skinToGame(), 1e-4f)) {
        return Space::Skin;
    }
    return Space::Local;
}

Status parseLayout(ByteSpan file, const Entry& entry, VertexLayout& layout)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("vertex declaration is not a list");
    }
    const Entry* kind = list->find(20);
    const Entry* stride = list->find(21);
    const Entry* count = list->find(22);
    const Entry* elements = list->find(23);
    if (!kind || !stride || !count || !elements) {
        return Error("vertex declaration is incomplete");
    }

    layout.kind = readU8(file, *kind);
    const i32 declaredStride = container::readI32(file, *stride);
    const i32 elementCount = container::readI32(file, *count);
    if (elementCount < 0 || static_cast<u64>(elementCount) * 4 != elements->size()) {
        return Error("vertex declaration holds " + std::to_string(elements->size()) + " bytes for " +
                     std::to_string(elementCount) + " elements");
    }

    ByteReader r = container::readerFor(file, *elements);
    layout.attributes.reserve(static_cast<size_t>(elementCount));
    u32 offset = 0;
    for (i32 i = 0; i < elementCount; ++i) {
        VertexAttribute a;
        a.usageIndex = r.u8v();
        a.stream = r.u8v();
        a.usage = static_cast<AttributeUsage>(r.u8v());
        a.type = r.u8v();
        a.size = elementSize(a.type);
        if (a.size == 0) {
            return Error("unknown vertex element type " + std::to_string(a.type));
        }
        if (const u8 want = expectedType(a.usage); want != 0 && want != a.type) {
            return Error("vertex usage " + std::to_string(static_cast<u32>(a.usage)) + " has type " +
                         std::to_string(a.type) + " instead of " + std::to_string(want));
        }
        a.offset = offset;
        offset += a.size;
        layout.attributes.push_back(a);
    }

    layout.stride = offset;
    if (layout.stride == 0) {
        return Error("vertex declaration is empty");
    }
    if (declaredStride != static_cast<i32>(layout.stride)) {
        return Error("vertex stride is " + std::to_string(declaredStride) + ", the elements take " +
                     std::to_string(layout.stride) + " bytes");
    }
    return Status::success();
}

Status parseVertices(ByteSpan file, const Entry& entry, Mesh& mesh)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("vertex block is not a list");
    }
    const Entry* declaration = list->find(20);
    const Entry* count = list->find(21);
    const Entry* data = list->find(22);
    if (!declaration || !count || !data) {
        return Error("vertex block is incomplete");
    }
    if (Status s = parseLayout(file, *declaration, mesh.layout); !s) {
        return s;
    }

    const i32 vertexCount = container::readI32(file, *count);
    if (vertexCount < 0 || static_cast<u64>(vertexCount) * mesh.layout.stride != data->size()) {
        return Error("vertex buffer holds " + std::to_string(data->size()) + " bytes, " + std::to_string(vertexCount) +
                     " vertices of " + std::to_string(mesh.layout.stride) + " bytes do not fit");
    }

    u32 boneIndexCount = 0;
    u32 weightCount = 0;
    for (const VertexAttribute& a : mesh.layout.attributes) {
        boneIndexCount += a.usage == AttributeUsage::BoneIndices ? 1 : 0;
        weightCount += a.usage == AttributeUsage::BoneWeights ? 1 : 0;
    }
    mesh.skinned = boneIndexCount > 0;

    ByteReader r = container::readerFor(file, *data);
    // the block as stored, for the renderer, which uploads it at its own stride
    const u64 end = std::min<u64>(data->data.end, file.size());
    if (end > data->offset()) {
        mesh.rawVertices.assign(file.begin() + static_cast<std::ptrdiff_t>(data->offset()),
                                file.begin() + static_cast<std::ptrdiff_t>(end));
    }
    const bool spriteSheet =
        std::any_of(mesh.layout.attributes.begin(), mesh.layout.attributes.end(),
                    [](const VertexAttribute& a) { return a.usage == AttributeUsage::SpriteAnchor; });
    mesh.vertices.assign(static_cast<size_t>(vertexCount), Vertex{});
    mesh.spriteAnchors.assign(spriteSheet ? static_cast<size_t>(vertexCount) : 0, Vec3{});
    for (i32 i = 0; i < vertexCount; ++i) {
        Vertex& v = mesh.vertices[static_cast<size_t>(i)];
        const u64 base = static_cast<u64>(i) * mesh.layout.stride;
        for (const VertexAttribute& a : mesh.layout.attributes) {
            r.seek(base + a.offset);
            switch (a.usage) {
            case AttributeUsage::Position:
                if (a.usageIndex == 0) {
                    v.position = r.vec3();
                }
                break;
            case AttributeUsage::SpriteAnchor:
                if (a.usageIndex == 0) {
                    mesh.spriteAnchors[static_cast<size_t>(i)] = r.vec3();
                }
                break;
            case AttributeUsage::Normal:
                if (a.usageIndex == 0) {
                    v.normal = r.vec3();
                }
                break;
            case AttributeUsage::TexCoord:
                if (a.usageIndex == 0) {
                    v.uv = r.vec2();
                }
                break;
            case AttributeUsage::Tangent:
                if (a.usageIndex == 0) {
                    v.tangent = r.vec4();
                }
                break;
            case AttributeUsage::BoneIndices:
                if (a.usageIndex < 4) {
                    v.boneIndex[a.usageIndex] = r.u8v();
                }
                break;
            case AttributeUsage::BoneWeights:
                if (a.usageIndex < 4) {
                    v.boneWeight[a.usageIndex] = static_cast<f32>(r.u8v()) / 255.0f;
                }
                break;
            case AttributeUsage::Color:
                if (a.usageIndex == 0) {
                    v.color = r.u32v(); // the four bytes as stored: blue, green, red, alpha
                }
                break;
            default: break;
            }
        }
        // the weight of the last bone is not stored: the stored ones never add up to more than one
        if (weightCount < boneIndexCount && weightCount < 4) {
            f32 sum = 0;
            for (u32 k = 0; k < weightCount; ++k) {
                sum += v.boneWeight[k];
            }
            v.boneWeight[weightCount] = sum < 1.0f ? 1.0f - sum : 0.0f;
        }
    }
    return Status::success();
}

Status parseIndices(ByteSpan file, const Entry& entry, Mesh& mesh)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("index block is not a list");
    }
    const Entry* primitive = list->find(20);
    const Entry* count = list->find(21);
    const Entry* data = list->find(22);
    if (!primitive || !count || !data) {
        return Error("index block is incomplete");
    }
    if (const u8 type = readU8(file, *primitive); type != kTriangleList) {
        return Error("unsupported primitive type " + std::to_string(type));
    }

    const i32 indexCount = container::readI32(file, *count);
    if (indexCount < 0 || indexCount % 3 != 0) {
        return Error("index count " + std::to_string(indexCount) + " is not a whole number of triangles");
    }
    if (static_cast<u64>(indexCount) * 2 != data->size()) {
        return Error("index buffer holds " + std::to_string(data->size()) + " bytes for " + std::to_string(indexCount) +
                     " indices");
    }

    ByteReader r = container::readerFor(file, *data);
    const u32 vertexCount = static_cast<u32>(mesh.vertices.size());
    mesh.indices.reserve(static_cast<size_t>(indexCount));
    for (i32 i = 0; i < indexCount; ++i) {
        const u16 index = r.u16v();
        if (index >= vertexCount) {
            return Error("index " + std::to_string(index) + " addresses " + std::to_string(vertexCount) + " vertices");
        }
        mesh.indices.push_back(index);
    }
    return Status::success();
}

/// A counted block { 21: i32 count, 22: count * itemSize bytes }; an empty
/// block (one zero byte) or a missing pair reads as zero items.
/// A {21 count, 22 items} block. The data field is handed out by value: the
/// list it was found in ends with the call.
struct CountedBlock
{
    i32 items = 0;
    std::optional<Entry> data; // empty when the block stores no items
};

Result<CountedBlock> countedBlock(ByteSpan file, const Entry& entry, u64 itemSize, const char* what)
{
    const std::optional<List> block = container::parseList(file, entry);
    if (!block) {
        return Error(std::string(what) + " block is not a list");
    }
    const Entry* count = block->find(21);
    const Entry* data = block->find(22);
    if (!count || !data) {
        return CountedBlock{};
    }
    const i32 items = container::readI32(file, *count);
    if (items < 0 || static_cast<u64>(items) * itemSize != data->size()) {
        return Error(std::string(what) + " buffer holds " + std::to_string(data->size()) + " bytes for " +
                     std::to_string(items) + " items");
    }
    return CountedBlock{items, *data};
}

/// Element 13: the local node hierarchy the mesh was authored in (20 the root
/// node, 21 and 22 the nodes, 23 the node of the mesh), one inverse bind
/// matrix per bone palette entry (24) and one box per palette entry (25).
Status parseSkinBlock(ByteSpan file, const Entry& entry, Mesh& mesh)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("skin block is not a list");
    }
    if (const Entry* root = list->find(20); root && root->size() == 4) {
        mesh.localNodeOfMesh = container::readI32(file, *root);
    }
    if (const Entry* attach = list->find(23); attach && attach->size() == 4) {
        mesh.localAttachNode = container::readI32(file, *attach);
    }
    if (const Entry* count = list->find(21)) {
        const Entry* data = list->find(22);
        const i32 nodeCount = container::readI32(file, *count);
        if (nodeCount < 0 || !data || static_cast<u64>(nodeCount) * kLocalNodeSize != data->size()) {
            return Error("local node buffer holds " + std::to_string(data ? data->size() : 0) + " bytes for " +
                         std::to_string(nodeCount) + " nodes");
        }
        ByteReader r = container::readerFor(file, *data);
        mesh.localNodes.reserve(static_cast<size_t>(nodeCount));
        for (i32 i = 0; i < nodeCount; ++i) {
            // char[32] name, f32[16] matrix, f32[3] scale, f32[3] translation,
            // f32[4] quaternion, i32[6] links: the order differs from a bone
            LocalNode node;
            node.name = r.fixedString(32);
            node.matrix = r.mat4();
            node.scale = r.vec3();
            node.translation = r.vec3();
            node.rotation = r.quat();
            for (i32& link : node.links) {
                link = r.i32v();
            }
            mesh.localNodes.push_back(std::move(node));
        }
    }
    if (const Entry* matrices = list->find(24)) {
        Result<CountedBlock> block = countedBlock(file, *matrices, kMatrixSize, "inverse bind");
        if (!block) {
            return block.error();
        }
        if (block->data) {
            ByteReader r = container::readerFor(file, *block->data);
            mesh.inverseBind.reserve(static_cast<size_t>(block->items));
            for (i32 i = 0; i < block->items; ++i) {
                mesh.inverseBind.push_back(r.mat4());
            }
        }
    }
    if (const Entry* boxes = list->find(25)) {
        Result<CountedBlock> block = countedBlock(file, *boxes, kObbSize, "bone box");
        if (!block) {
            return block.error();
        }
        if (block->data) {
            ByteReader r = container::readerFor(file, *block->data);
            mesh.boneBoxes.reserve(static_cast<size_t>(block->items));
            for (i32 i = 0; i < block->items; ++i) {
                mesh.boneBoxes.push_back(readObbFrom(r));
            }
        }
    }
    return Status::success();
}

/// Element 15: { 20: i32 node count, 21: nodes of 64 bytes, 22: { 22: i32
/// triangle count, 23: u16 order } }. The one mesh whose element holds only
/// an empty 22 has no hierarchy.
Status parseBvh(ByteSpan file, const Entry& entry, Mesh& mesh)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("triangle hierarchy is not a list");
    }
    const Entry* count = list->find(20);
    const Entry* nodes = list->find(21);
    const Entry* order = list->find(22);
    if (!count || !nodes) {
        return Status::success();
    }
    const i32 nodeCount = container::readI32(file, *count);
    if (nodeCount < 0 || static_cast<u64>(nodeCount) * kBvhNodeSize != nodes->size()) {
        return Error("hierarchy holds " + std::to_string(nodes->size()) + " bytes for " + std::to_string(nodeCount) +
                     " nodes");
    }
    ByteReader r = container::readerFor(file, *nodes);
    mesh.bvh.nodes.reserve(static_cast<size_t>(nodeCount));
    for (i32 i = 0; i < nodeCount; ++i) {
        BvhNode node;
        node.box = readObbFrom(r);
        node.first = r.u16v();
        node.second = r.u16v();
        mesh.bvh.nodes.push_back(node);
    }
    if (order) {
        const std::optional<List> block = container::parseList(file, *order);
        if (!block) {
            return Error("triangle order is not a list");
        }
        const Entry* triangles = block->find(22);
        const Entry* data = block->find(23);
        if (triangles && data) {
            const i32 triangleCount = container::readI32(file, *triangles);
            if (triangleCount < 0 || static_cast<u64>(triangleCount) * 2 != data->size()) {
                return Error("triangle order holds " + std::to_string(data->size()) + " bytes for " +
                             std::to_string(triangleCount) + " triangles");
            }
            ByteReader o = container::readerFor(file, *data);
            mesh.bvh.order.reserve(static_cast<size_t>(triangleCount));
            for (i32 i = 0; i < triangleCount; ++i) {
                mesh.bvh.order.push_back(o.u16v());
            }
        }
    }
    // every child index and every leaf range must land inside what was read
    const size_t triangles = mesh.indices.size() / 3;
    for (const BvhNode& node : mesh.bvh.nodes) {
        if (node.leaf()) {
            if (static_cast<size_t>(node.start()) + node.count() > mesh.bvh.order.size()) {
                return Error("a leaf of the hierarchy addresses triangles beyond the order");
            }
        } else if (node.left() >= mesh.bvh.nodes.size() || node.right() >= mesh.bvh.nodes.size()) {
            return Error("a node of the hierarchy names a child beyond the node list");
        }
    }
    for (const u16 index : mesh.bvh.order) {
        if (index >= triangles) {
            return Error("the triangle order names triangle " + std::to_string(index) + " of " +
                         std::to_string(triangles));
        }
    }
    return Status::success();
}

/// Field 50 of the record: an array of oriented boxes.
Status parseBoxes(ByteSpan file, const Entry& entry, Mesh& mesh)
{
    Result<CountedBlock> block = countedBlock(file, entry, kObbSize, "box array");
    if (!block) {
        return block.error();
    }
    if (block->data) {
        ByteReader r = container::readerFor(file, *block->data);
        mesh.boxes.reserve(static_cast<size_t>(block->items));
        for (i32 i = 0; i < block->items; ++i) {
            mesh.boxes.push_back(readObbFrom(r));
        }
    }
    return Status::success();
}

Status parseMesh(ByteSpan file, const container::AssetRecord& record, Mesh& mesh)
{
    mesh.chunk = record.chunk;
    mesh.name = record.name;

    const Entry* geometry = record.record.list.find(meshItem::kGeometry);
    if (!geometry) {
        return Error("mesh record carries no geometry");
    }
    const std::optional<List> parts = container::parseList(file, *geometry);
    if (!parts) {
        return Error("mesh geometry is not a list");
    }

    const Entry* vertices = parts->find(meshItem::kVertices);
    if (!vertices) {
        return Error("mesh has no vertex buffer");
    }
    if (Status s = parseVertices(file, *vertices, mesh); !s) {
        return s;
    }
    const Entry* indices = parts->find(meshItem::kIndices);
    if (!indices) {
        return Error("mesh has no index buffer");
    }
    if (Status s = parseIndices(file, *indices, mesh); !s) {
        return s;
    }
    if (const Entry* skin = parts->find(meshItem::kSkin)) {
        if (Status s = parseSkinBlock(file, *skin, mesh); !s) {
            return s;
        }
    }

    if (const Entry* bounds = parts->find(meshItem::kBounds)) {
        readObb(file, *bounds, mesh.bounds);
    }
    if (const Entry* bounds = parts->find(meshItem::kGameBounds)) {
        readObb(file, *bounds, mesh.gameBounds);
    }
    if (const Entry* hierarchy = parts->find(meshItem::kBvh)) {
        if (Status s = parseBvh(file, *hierarchy, mesh); !s) {
            return s;
        }
    }
    if (const Entry* boxes = record.record.list.find(meshField::kBoxes)) {
        if (Status s = parseBoxes(file, *boxes, mesh); !s) {
            return s;
        }
    }
    if (const Entry* sphere = record.record.list.find(meshField::kSphere)) {
        readSphere(file, *sphere, mesh.boundingSphere);
    }
    if (const Entry* material = parts->find(meshItem::kMaterial)) {
        // 5 574 of the 13 700 meshes that name a material write "[]MAT\n", so
        // the chunk needs the namespace of the mesh itself substituted in
        const Reference named = referenceIn(file, *material);
        mesh.materialChunk = resolveChunk(named.chunk, mesh.chunk);
        mesh.materialName = named.name;
    }
    // the local node the record hangs the mesh on says where the vertices
    // are: its world matrix drops them into the game space box of element 16
    // on every mesh of the game that carries nodes, skinned or not; the six
    // skinned meshes with nodes but no node to hang on sit in that box as
    // stored. Without nodes a skinned mesh keeps the skin space of its kind
    // and a rigid one is stored in game space.
    if (mesh.localNodes.empty()) {
        mesh.placement = mesh.skinned ? skinToGame() : Mat4{};
    } else {
        mesh.placement = nodePlacement(mesh);
    }
    mesh.space = spaceOf(mesh.placement);
    return Status::success();
}

/// One bone map of field 35: a counter and that many skin ids.
Status parseBoneMap(ByteSpan file, const container::Record& record, std::vector<i32>& out)
{
    const Entry* ids = record.list.find(boneMapField::kIds);
    if (!ids) {
        return Status::success();
    }
    if (ids->size() % 4 != 0) {
        return Error("bone map holds " + std::to_string(ids->size()) + " bytes of skin ids");
    }
    const u64 count = ids->size() / 4;
    if (const Entry* declared = record.list.find(boneMapField::kCount)) {
        const i32 n = container::readI32(file, *declared);
        if (n < 0 || static_cast<u64>(n) != count) {
            return Error("bone map declares " + std::to_string(n) + " skin ids and stores " + std::to_string(count));
        }
    }

    ByteReader r = container::readerFor(file, *ids);
    out.reserve(static_cast<size_t>(count));
    for (u64 i = 0; i < count; ++i) {
        out.push_back(r.i32v());
    }
    return Status::success();
}

/// Field 33 of a model: a counter and the bones, 144 bytes each. A model
/// without a skeleton stores an empty list there.
Status parseSkeleton(ByteSpan file, const Entry& entry, Skeleton& skeleton)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("skeleton block is not a list");
    }
    const Entry* count = list->find(skeletonField::kCount);
    const Entry* bones = list->find(skeletonField::kBones);
    if (!count || !bones) {
        return Error("skeleton block is incomplete");
    }
    if (bones->size() % kBoneSize != 0) {
        return Error("bone blob holds " + std::to_string(bones->size()) + " bytes, not a whole number of bones");
    }
    const i32 declared = container::readI32(file, *count);
    const i32 boneCount = static_cast<i32>(bones->size() / kBoneSize);
    if (declared != boneCount) {
        return Error("skeleton declares " + std::to_string(declared) + " bones and stores " +
                     std::to_string(boneCount));
    }

    ByteReader r = container::readerFor(file, *bones);
    skeleton.bones.reserve(static_cast<size_t>(boneCount));
    for (i32 i = 0; i < boneCount; ++i) {
        Bone bone;
        bone.name = r.fixedString(kBoneNameSize);
        bone.localRest = r.mat4();
        bone.rotation = r.quat();
        bone.translation = r.vec3();
        bone.skinId = r.i32v();
        bone.parent = r.i32v();
        bone.nextSibling = r.i32v();
        bone.firstChild = r.i32v();
        const i32 tail = r.i32v();

        // parents precede their children, so one pass builds world transforms
        if (bone.parent < -1 || bone.parent >= i) {
            return Error("bone " + std::to_string(i) + " names bone " + std::to_string(bone.parent) + " as its parent");
        }
        if (bone.nextSibling < -1 || bone.nextSibling >= boneCount || bone.firstChild < -1 ||
            bone.firstChild >= boneCount) {
            return Error("bone " + std::to_string(i) + " links outside of the skeleton");
        }
        if (tail != 0) {
            return Error("bone " + std::to_string(i) + " ends in " + std::to_string(tail) + " instead of 0");
        }
        skeleton.bones.push_back(std::move(bone));
    }
    return Status::success();
}

/// Keys of field 24: u32 time in microseconds and the position, sparse and
/// sorted by time. A block of only the scale float means no keys at all.
Status parsePositions(ByteSpan file, const Entry& entry, BoneTrack& track)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("position block is not a list");
    }
    const Entry* count = list->find(21);
    const Entry* data = list->find(22);
    if (!count && !data) {
        return Status::success();
    }
    if (!count || !data) {
        return Error("position block is incomplete");
    }
    const i32 keyCount = container::readI32(file, *count);
    if (keyCount < 0 || static_cast<u64>(keyCount) * kPositionKeySize != data->size()) {
        return Error("position buffer holds " + std::to_string(data->size()) + " bytes for " +
                     std::to_string(keyCount) + " keys");
    }

    ByteReader r = container::readerFor(file, *data);
    track.positions.reserve(static_cast<size_t>(keyCount));
    for (i32 i = 0; i < keyCount; ++i) {
        PositionKey key;
        key.timeUs = r.u32v();
        key.value = r.vec3();
        if (!track.positions.empty() && key.timeUs < track.positions.back().timeUs) {
            return Error("position key " + std::to_string(i) + " goes back in time");
        }
        track.positions.push_back(key);
    }
    return Status::success();
}

/// Frames of field 25: i16 x, y, z per frame, each over 32767, then one bit
/// per frame, LSB first inside every byte. A set bit makes the restored
/// w = sqrt(1 - x^2 - y^2 - z^2) negative.
Status parseRotations(ByteSpan file, const Entry& entry, BoneTrack& track)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("rotation block is not a list");
    }
    const Entry* frames = list->find(21);
    if (!frames) {
        return Status::success(); // a track may carry no rotations
    }
    const std::optional<List> block = container::parseList(file, *frames);
    if (!block) {
        return Error("rotation frame block is not a list");
    }
    const Entry* count = block->find(22);
    const Entry* data = block->find(23);
    const Entry* signs = block->find(24);
    if (!count || !data || !signs) {
        return Error("rotation frame block is incomplete");
    }
    const i32 frameCount = container::readI32(file, *count);
    if (frameCount < 0 || static_cast<u64>(frameCount) * kRotationFrameSize != data->size()) {
        return Error("rotation buffer holds " + std::to_string(data->size()) + " bytes for " +
                     std::to_string(frameCount) + " frames");
    }
    const u64 signBytes = (static_cast<u64>(frameCount) + 7) / 8;
    if (signs->size() != signBytes) {
        return Error("sign bit array holds " + std::to_string(signs->size()) + " bytes for " +
                     std::to_string(frameCount) + " frames");
    }

    ByteReader values = container::readerFor(file, *data);
    const ByteSpan bits = container::readerFor(file, *signs).bytes(signBytes);
    track.rotations.reserve(static_cast<size_t>(frameCount));
    for (i32 i = 0; i < frameCount; ++i) {
        const i32 x = values.i16v();
        const i32 y = values.i16v();
        const i32 z = values.i16v();
        // x^2 + y^2 + z^2 never exceeds one in the files; the clamp only
        // covers quantisation of a component that sits right at the limit
        const i64 rest = static_cast<i64>(kRotationScale) * kRotationScale - static_cast<i64>(x) * x -
                         static_cast<i64>(y) * y - static_cast<i64>(z) * z;
        const f32 w = rest > 0 ? static_cast<f32>(std::sqrt(static_cast<f64>(rest)) / kRotationScale) : 0.0f;

        const bool negative = ((bits[static_cast<size_t>(i >> 3)] >> (i & 7)) & 1) != 0;
        Quat q;
        q.x = static_cast<f32>(x) / static_cast<f32>(kRotationScale);
        q.y = static_cast<f32>(y) / static_cast<f32>(kRotationScale);
        q.z = static_cast<f32>(z) / static_cast<f32>(kRotationScale);
        q.w = negative ? -w : w;
        track.rotations.push_back(q);
    }
    return Status::success();
}

Status parseTrack(ByteSpan file, const container::Record& record, BoneTrack& track)
{
    const Entry* bone = record.list.find(trackField::kBone);
    if (!bone) {
        return Error("track names no bone");
    }
    track.bone = container::readLengthString(file, *bone);

    const Entry* duration = record.list.find(trackField::kDuration);
    if (!duration) {
        return Error("track " + track.bone + " has no duration");
    }
    track.durationUs = container::readerFor(file, *duration).u64v();

    // the scale repeats in four places; take the first copy present. The
    // degenerate single frame tracks of duration zero store none at all and
    // leave the scale at zero.
    for (const u32 id : {trackField::kScale, trackField::kScaleCopy, trackField::kPositions, trackField::kRotations}) {
        const Entry* holder = record.list.find(id);
        if (!holder) {
            continue;
        }
        const std::optional<List> list = container::parseList(file, *holder);
        if (!list) {
            continue;
        }
        if (const Entry* value = list->find(20); value && value->size() >= 4) {
            track.framesPerUs = container::readF32(file, *value);
            break;
        }
    }

    if (const Entry* positions = record.list.find(trackField::kPositions)) {
        if (Status s = parsePositions(file, *positions, track); !s) {
            return s;
        }
    }
    if (const Entry* rotations = record.list.find(trackField::kRotations)) {
        if (Status s = parseRotations(file, *rotations, track); !s) {
            return s;
        }
    }
    return Status::success();
}

Status parseAnimation(ByteSpan file, const container::AssetRecord& record, Animation& animation)
{
    animation.chunk = record.chunk;
    animation.name = record.name;

    const List& fields = record.record.list;
    if (const Entry* fps = fields.find(animField::kFps); fps && fps->size() >= 4) {
        animation.fps = container::readF32(file, *fps);
    }
    const Entry* duration = fields.find(animField::kDuration);
    if (!duration) {
        return Error("animation has no duration");
    }
    animation.durationUs = container::readerFor(file, *duration).u64v();

    const Entry* tracks = fields.find(animField::kTracks);
    if (!tracks) {
        return Error("animation carries no track block");
    }
    const std::optional<List> outer = container::parseList(file, *tracks);
    if (!outer) {
        return Error("track block is not a list");
    }
    const Entry* wrapped = outer->find(animField::kTrackBlock);
    if (!wrapped) {
        return Error("track block is incomplete");
    }
    return forEachWrappedRecord(file, *wrapped, [&](const container::Record& r) -> Status {
        if (r.flag != kTrackFlag) {
            return Error("track block holds a foreign record");
        }
        BoneTrack track;
        if (Status s = parseTrack(file, r, track); !s) {
            return s;
        }
        animation.tracks.push_back(std::move(track));
        return Status::success();
    });
}

/// A material stores its slots and numbers straight in the record list: a
/// slot is the usual {20 chunk, 21 name} block, a number four bytes, and an
/// unused slot the one byte empty list.
Status parseMaterial(ByteSpan file, const container::AssetRecord& record, Material& material)
{
    material.chunk = record.chunk;
    material.name = record.name;
    material.shaderClass = record.record.flag[0];

    for (const Entry& field : record.record.list.entries) {
        if (isCommonField(field.id)) {
            continue;
        }
        if (field.id == materialField::kFlags && field.size() == 1) {
            material.flags = readU8(file, field);
            continue;
        }
        if (field.size() == 1) {
            if (const u8 entries = readU8(file, field); entries != 0) {
                return Error("field " + std::to_string(field.id) + " holds a one byte list of " +
                             std::to_string(entries) + " entries");
            }
            continue; // the empty list an unused slot carries
        }
        if (field.size() == 4) {
            material.scalars.push_back({field.id, container::readF32(file, field)});
            continue;
        }

        const Reference named = referenceIn(file, field);
        if (named.chunk.empty() && named.name.empty()) {
            return Error("field " + std::to_string(field.id) + " is neither a number nor a texture slot");
        }
        TextureSlot slot;
        slot.field = field.id;
        slot.chunk = resolveChunk(named.chunk, material.chunk);
        slot.name = named.name;
        material.textures.push_back(std::move(slot)); // the loader resolves the chunk
    }
    return Status::success();
}

/// Everything the model record itself carries. The meshes its slots name are
/// records of their own and are attached by the loader, which can reach packs
/// this function knows nothing about.
Status parseModel(ByteSpan file, const container::AssetRecord& record, Model& model)
{
    model.chunk = record.chunk;
    model.name = record.name;

    const List& fields = record.record.list;
    if (const Entry* scale = fields.find(modelField::kScale); scale && scale->size() >= 12) {
        model.scale = container::readerFor(file, *scale).vec3();
    }
    if (const Entry* bounds = fields.find(modelField::kBounds)) {
        readObb(file, *bounds, model.bounds);
    }
    if (const Entry* sphere = fields.find(modelField::kSphere)) {
        // checked against the meshes once they are attached: on a model
        // without volumes the bytes are whatever the exporter left there
        readSphere(file, *sphere, model.volumeSphere);
    }
    // a model without bones stores the one byte empty list in field 33
    if (const Entry* skeleton = fields.find(modelField::kSkeleton); skeleton && skeleton->size() > 1) {
        Skeleton bones;
        if (Status s = parseSkeleton(file, *skeleton, bones); !s) {
            return s;
        }
        model.skeleton = std::move(bones);
    }
    if (const Entry* animations = fields.find(modelField::kAnimations); animations && animations->size() > 1) {
        const std::optional<List> list = container::parseList(file, *animations);
        if (!list) {
            return Error("animation reference block is not a list");
        }
        for (const Entry& e : list->entries) {
            if (e.id == 20) {
                model.animations.push_back(resolveChunk(container::readLengthString(file, e), model.chunk));
            }
        }
    }

    std::vector<std::vector<i32>> palettes;
    if (const Entry* maps = fields.find(modelField::kBoneMaps)) {
        const Status s = forEachWrappedRecord(file, *maps, [&](const container::Record& map) {
            palettes.emplace_back();
            return parseBoneMap(file, map, palettes.back());
        });
        if (!s) {
            return s;
        }
    }

    if (const Entry* references = fields.find(modelField::kMeshes)) {
        const Status s = forEachWrappedRecord(file, *references, [&](const container::Record& reference) {
            ModelMesh slot;
            if (const Entry* mesh = reference.list.find(meshRefField::kMesh)) {
                const Reference named = referenceIn(file, *mesh);
                slot.chunk = resolveChunk(named.chunk, model.chunk);
                slot.name = named.name;
            }
            if (const Entry* material = reference.list.find(meshRefField::kMaterial)) {
                slot.materialChunk = resolveChunk(referenceIn(file, *material).chunk, model.chunk);
            }
            model.meshes.push_back(std::move(slot));
            return Status::success();
        });
        if (!s) {
            return s;
        }
    }

    if (model.meshes.size() != palettes.size()) {
        return Error("model names " + std::to_string(model.meshes.size()) + " meshes and carries " +
                     std::to_string(palettes.size()) + " bone maps");
    }

    for (size_t i = 0; i < model.meshes.size(); ++i) {
        model.meshes[i].skinIds = std::move(palettes[i]);
        model.skinned = model.skinned || model.meshes[i].skinIds.size() > 1;
    }
    return Status::success();
}

/// Puts the bone palette of one model slot on a parsed mesh record.
Status applyPalette(const std::vector<i32>& skinIds, Mesh& mesh)
{
    // a palette either has one entry per inverse bind matrix, or one single
    // entry and no matrices, which is a mesh rigidly tied to one bone
    const bool rigid = mesh.inverseBind.empty() && skinIds.size() == 1;
    if (!rigid && skinIds.size() != mesh.inverseBind.size()) {
        return Error("bone map of " + mesh.chunk + " holds " + std::to_string(skinIds.size()) + " skin ids for " +
                     std::to_string(mesh.inverseBind.size()) + " inverse bind matrices");
    }
    mesh.skinIds = skinIds;
    return Status::success();
}

/// Does the record of a mesh store this very sphere in its field 51?
bool storesSphere(const Mesh& mesh, const Sphere& sphere)
{
    const Sphere& own = mesh.boundingSphere;
    return own.radius == sphere.radius && own.center.x == sphere.center.x && own.center.y == sphere.center.y &&
           own.center.z == sphere.center.z;
}

} // namespace

const char* spaceName(Space space)
{
    switch (space) {
    case Space::Game: return "game";
    case Space::Skin: return "skin";
    case Space::Local: return "local";
    }
    return "?";
}

bool VertexLayout::hasColor() const
{
    for (const VertexAttribute& a : attributes) {
        if (a.usage == AttributeUsage::Color && a.usageIndex == 0) {
            return true;
        }
    }
    return false;
}

const TextureSlot* Material::slot(u32 field) const
{
    for (const TextureSlot& texture : textures) {
        if (texture.field == field) {
            return &texture;
        }
    }
    return nullptr;
}

size_t TriangleBvh::leafCount() const
{
    size_t count = 0;
    for (const BvhNode& node : nodes) {
        count += node.leaf() ? 1 : 0;
    }
    return count;
}

u32 TriangleBvh::depth() const
{
    if (nodes.empty()) {
        return 0;
    }
    // children always follow their parent, so one forward pass settles the
    // depth of every node before it is read as a parent
    std::vector<u32> depthOf(nodes.size(), 0);
    u32 deepest = 0;
    for (size_t i = 0; i < nodes.size(); ++i) {
        deepest = std::max(deepest, depthOf[i]);
        const BvhNode& node = nodes[i];
        if (node.leaf()) {
            continue;
        }
        for (const u32 child : {node.left(), node.right()}) {
            if (child > i && child < nodes.size()) {
                depthOf[child] = depthOf[i] + 1;
            }
        }
    }
    return deepest;
}

int Skeleton::findBone(const std::string& boneName) const
{
    for (size_t i = 0; i < bones.size(); ++i) {
        if (bones[i].name == boneName) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int Skeleton::findSkinId(i32 skinId) const
{
    for (size_t i = 0; i < bones.size(); ++i) {
        if (bones[i].skinId == skinId) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::vector<int> bind(const Animation& animation, const Skeleton& skeleton)
{
    std::vector<int> out;
    out.reserve(animation.tracks.size());
    for (const BoneTrack& track : animation.tracks) {
        out.push_back(skeleton.findBone(track.bone));
    }
    return out;
}

GeometryLoader::GeometryLoader(const container::Pack& pack, const PackSource* source, DanglingReference dangling)
    : m_pack(pack), m_source(source), m_dangling(dangling), m_records(pack.assetRecords())
{
    for (const container::AssetRecord& record : m_records) {
        if (!record.name.empty()) {
            m_byName[record.name].push_back(&record);
        }
    }
}

GeometryLoader::~GeometryLoader() = default;

std::vector<const container::AssetRecord*> GeometryLoader::models() const
{
    std::vector<const container::AssetRecord*> out;
    for (const auto& r : m_records) {
        if (flagIs(r, recordClass::kModel)) {
            out.push_back(&r);
        }
    }
    return out;
}

std::vector<const container::AssetRecord*> GeometryLoader::meshes() const
{
    std::vector<const container::AssetRecord*> out;
    for (const auto& r : m_records) {
        if (flagIs(r, recordClass::kMesh)) {
            out.push_back(&r);
        }
    }
    return out;
}

std::vector<const container::AssetRecord*> GeometryLoader::animations() const
{
    std::vector<const container::AssetRecord*> out;
    for (const auto& r : m_records) {
        if (flagIs(r, recordClass::kAnimation)) {
            out.push_back(&r);
        }
    }
    return out;
}

std::vector<const container::AssetRecord*> GeometryLoader::materials() const
{
    std::vector<const container::AssetRecord*> out;
    for (const auto& r : m_records) {
        if (recordClass::isMaterial(r.record.flag)) {
            out.push_back(&r);
        }
    }
    return out;
}

GeometryLoader::Located GeometryLoader::locate(const std::string& chunk) const
{
    if (const container::AssetRecord* record = m_pack.findRecord(chunk)) {
        return {&m_pack, record};
    }
    // shared packs hold the vegetation, the editor markers and the clips that
    // several models use; the own pack always wins over them
    if (m_source) {
        if (const container::Pack* pack = m_source->packFor(chunk)) {
            if (const container::AssetRecord* record = pack->findRecord(chunk)) {
                return {pack, record};
            }
        }
    }
    return {};
}

GeometryLoader::Located GeometryLoader::matchByName(const Located& owner, const std::string& chunk,
                                                    const std::string& name, ClassCheck wanted) const
{
    if (m_dangling != DanglingReference::MatchByName || m_source == nullptr || owner.pack != &m_pack || chunk.empty() ||
        name.empty()) {
        return {};
    }
    const auto candidates = m_byName.find(name);
    if (candidates == m_byName.end()) {
        return {};
    }
    const container::AssetRecord* found = nullptr;
    for (const container::AssetRecord* record : candidates->second) {
        if (!wanted(record->record.flag)) {
            continue;
        }
        if (found != nullptr) {
            return {}; // two records of that name: nothing decides between them
        }
        found = record;
    }
    // the chunk is asked last: the name is only a way out when the chunk is
    // dead, and the source is what tells a dead chunk from one of another pack
    if (found == nullptr || m_pack.findRecord(chunk) != nullptr || m_source->packFor(chunk) != nullptr) {
        return {};
    }
    return {&m_pack, found};
}

Result<std::shared_ptr<const Mesh>> GeometryLoader::mesh(const std::string& chunk,
                                                         const std::vector<i32>& skinIds) const
{
    const Located located = locate(chunk);
    if (!located) {
        return Error("mesh chunk not found: " + chunk);
    }
    return meshOf(located, chunk, skinIds);
}

Result<std::shared_ptr<const Mesh>> GeometryLoader::meshOf(const Located& located, const std::string& chunk,
                                                           const std::vector<i32>& skinIds) const
{
    if (!flagIs(*located.record, recordClass::kMesh)) {
        return Error("mesh reference " + chunk + " points at a " + located.record->record.flagText() + " record");
    }

    std::shared_ptr<const Mesh> parsed = cachedMesh(chunk);
    if (!parsed) {
        Mesh value;
        try {
            if (Status s = parseMesh(located.pack->bytes(), *located.record, value); !s) {
                return Error("malformed mesh " + chunk + ": " + s.error().message);
            }
        } catch (const ReadError& e) {
            return Error("malformed mesh " + chunk + ": " + e.what());
        }
        // 1 357 meshes of the game name a material no pack holds; 820 of them
        // find the material of the same name in their own pack
        if (const Located named =
                matchByName(located, value.materialChunk, value.materialName, recordClass::isMaterial)) {
            value.storedMaterialChunk = value.materialChunk;
            value.materialChunk = named.record->chunk;
        }
        parsed = publishMesh(chunk, std::make_shared<const Mesh>(std::move(value)));
    }
    if (skinIds.empty()) {
        return parsed;
    }
    if (std::shared_ptr<const Mesh> variant = cachedPalette(chunk, skinIds)) {
        return variant;
    }

    Mesh copy = *parsed;
    if (Status s = applyPalette(skinIds, copy); !s) {
        return Error(s.error().message);
    }
    return publishPalette(chunk, std::make_shared<const Mesh>(std::move(copy)));
}

Result<std::shared_ptr<const Material>> GeometryLoader::material(const std::string& chunk) const
{
    const Located located = locate(chunk);
    if (!located) {
        return Error("material chunk not found: " + chunk);
    }
    return materialOf(located, chunk);
}

Result<std::shared_ptr<const Material>> GeometryLoader::materialOf(const Located& located,
                                                                   const std::string& chunk) const
{
    if (!recordClass::isMaterial(located.record->record.flag)) {
        return Error("not a material record: " + chunk + " " + located.record->record.flagText());
    }
    if (std::shared_ptr<const Material> cached = cachedMaterial(chunk)) {
        return cached;
    }

    Material value;
    try {
        if (Status s = parseMaterial(located.pack->bytes(), *located.record, value); !s) {
            return Error("malformed material " + chunk + ": " + s.error().message);
        }
    } catch (const ReadError& e) {
        return Error("malformed material " + chunk + ": " + e.what());
    }

    for (TextureSlot& slot : value.textures) {
        if (slot.chunk.empty()) {
            continue; // one slot of the game carries a name and no chunk
        }
        Located target = locate(slot.chunk);
        if (!target) {
            // either the record is in a pack out of reach, or in none at all:
            // the game ships texture slots whose chunk it no longer holds
            target = matchByName(located, slot.chunk, slot.name, recordClass::isTexture);
            if (!target) {
                continue;
            }
            slot.storedChunk = slot.chunk;
            slot.chunk = target.record->chunk;
        }
        if (!recordClass::isTexture(target.record->record.flag)) {
            return Error("malformed material " + chunk + ": texture slot " + slot.chunk + " points at a " +
                         target.record->record.flagText() + " record");
        }
        slot.resolved = true;
    }
    return publishMaterial(chunk, std::make_shared<const Material>(std::move(value)));
}

std::shared_ptr<const Mesh> GeometryLoader::cachedMesh(const std::string& chunk) const
{
    const std::lock_guard lock(m_cache->mutex);
    const auto it = m_cache->meshes.find(chunk);
    return it == m_cache->meshes.end() ? nullptr : it->second.parsed;
}

std::shared_ptr<const Mesh> GeometryLoader::publishMesh(const std::string& chunk,
                                                        std::shared_ptr<const Mesh> parsed) const
{
    const std::lock_guard lock(m_cache->mutex);
    std::shared_ptr<const Mesh>& slot = m_cache->meshes[chunk].parsed;
    if (!slot) {
        slot = std::move(parsed);
    }
    return slot;
}

std::shared_ptr<const Mesh> GeometryLoader::cachedPalette(const std::string& chunk,
                                                          const std::vector<i32>& skinIds) const
{
    const std::lock_guard lock(m_cache->mutex);
    const auto it = m_cache->meshes.find(chunk);
    if (it == m_cache->meshes.end()) {
        return nullptr;
    }
    for (const std::shared_ptr<const Mesh>& variant : it->second.palettes) {
        if (variant->skinIds == skinIds) {
            return variant;
        }
    }
    return nullptr;
}

std::shared_ptr<const Mesh> GeometryLoader::publishPalette(const std::string& chunk,
                                                           std::shared_ptr<const Mesh> variant) const
{
    const std::lock_guard lock(m_cache->mutex);
    std::vector<std::shared_ptr<const Mesh>>& palettes = m_cache->meshes[chunk].palettes;
    for (const std::shared_ptr<const Mesh>& known : palettes) {
        if (known->skinIds == variant->skinIds) {
            return known;
        }
    }
    palettes.push_back(std::move(variant));
    return palettes.back();
}

std::shared_ptr<const Material> GeometryLoader::cachedMaterial(const std::string& chunk) const
{
    const std::lock_guard lock(m_cache->mutex);
    const auto it = m_cache->materials.find(chunk);
    return it == m_cache->materials.end() ? nullptr : it->second;
}

std::shared_ptr<const Material> GeometryLoader::publishMaterial(const std::string& chunk,
                                                                std::shared_ptr<const Material> parsed) const
{
    const std::lock_guard lock(m_cache->mutex);
    std::shared_ptr<const Material>& slot = m_cache->materials[chunk];
    if (!slot) {
        slot = std::move(parsed);
    }
    return slot;
}

Result<Model> GeometryLoader::loadModel(const std::string& chunk) const
{
    const Located located = locate(chunk);
    if (!located) {
        return Error("model chunk not found: " + chunk);
    }
    if (!flagIs(*located.record, recordClass::kModel)) {
        return Error("not a model record: " + chunk + " " + located.record->record.flagText());
    }

    Model model;
    try {
        if (Status s = parseModel(located.pack->bytes(), *located.record, model); !s) {
            return Error("malformed model " + chunk + ": " + s.error().message);
        }
    } catch (const ReadError& e) {
        return Error("malformed model " + chunk + ": " + e.what());
    }

    for (ModelMesh& slot : model.meshes) {
        if (slot.chunk.empty()) {
            continue; // six references of the game name no mesh at all
        }
        Located target = locate(slot.chunk);
        if (!target) {
            // the mesh sits in a pack out of reach, or in none at all: the game
            // ships mesh references whose record it no longer holds
            target = matchByName(located, slot.chunk, slot.name, isMesh);
            if (!target) {
                continue;
            }
            // the mesh of that name has to fit the palette of the slot: one
            // bind matrix per entry, or no matrices for a slot of one bone at
            // most - the palette is the one thing the record can be held to
            const Result<std::shared_ptr<const Mesh>> plain = meshOf(target, target.record->chunk, {});
            if (!plain || !paletteFits(**plain, slot.skinIds)) {
                continue;
            }
            slot.storedChunk = slot.chunk;
            slot.chunk = target.record->chunk;
        }
        Result<std::shared_ptr<const Mesh>> resolved = meshOf(target, slot.chunk, slot.skinIds);
        if (!resolved) {
            return Error("malformed model " + chunk + ": " + resolved.error().message);
        }
        slot.mesh = *resolved;
    }
    // field 37 is the sphere of the mesh that carries the volumes; a record
    // whose meshes store no such sphere holds leftovers there, not a sphere
    const bool copied = std::any_of(model.meshes.begin(), model.meshes.end(), [&](const ModelMesh& slot) {
        return slot.mesh && !slot.mesh->boundingSphere.empty() && storesSphere(*slot.mesh, model.volumeSphere);
    });
    if (!copied) {
        model.volumeSphere = Sphere{};
    }
    return model;
}

Result<Mesh> GeometryLoader::loadMesh(const std::string& chunk) const
{
    const Located located = locate(chunk);
    if (!located) {
        return Error("mesh chunk not found: " + chunk);
    }
    if (!flagIs(*located.record, recordClass::kMesh)) {
        return Error("not a mesh record: " + chunk + " " + located.record->record.flagText());
    }
    Result<std::shared_ptr<const Mesh>> parsed = meshOf(located, chunk, {});
    if (!parsed) {
        return parsed.error();
    }
    return **parsed;
}

Result<Skeleton> GeometryLoader::loadSkeleton(const std::string& modelChunk) const
{
    const Located located = locate(modelChunk);
    if (!located) {
        return Error("model chunk not found: " + modelChunk);
    }
    if (!flagIs(*located.record, recordClass::kModel)) {
        return Error("not a model record: " + modelChunk + " " + located.record->record.flagText());
    }

    const Entry* entry = located.record->record.list.find(modelField::kSkeleton);
    if (!entry || entry->size() <= 1) {
        return Error("model has no skeleton: " + modelChunk);
    }
    Skeleton skeleton;
    try {
        if (Status s = parseSkeleton(located.pack->bytes(), *entry, skeleton); !s) {
            return Error("malformed skeleton of " + modelChunk + ": " + s.error().message);
        }
    } catch (const ReadError& e) {
        return Error("malformed skeleton of " + modelChunk + ": " + e.what());
    }
    return skeleton;
}

Result<Animation> GeometryLoader::loadAnimation(const std::string& chunk) const
{
    const Located located = locate(chunk);
    if (!located) {
        return Error("animation chunk not found: " + chunk);
    }
    if (!flagIs(*located.record, recordClass::kAnimation)) {
        return Error("not an animation record: " + chunk + " " + located.record->record.flagText());
    }

    Animation animation;
    try {
        if (Status s = parseAnimation(located.pack->bytes(), *located.record, animation); !s) {
            return Error("malformed animation " + chunk + ": " + s.error().message);
        }
    } catch (const ReadError& e) {
        return Error("malformed animation " + chunk + ": " + e.what());
    }
    return animation;
}

Result<Material> GeometryLoader::loadMaterial(const std::string& chunk) const
{
    Result<std::shared_ptr<const Material>> parsed = material(chunk);
    if (!parsed) {
        return parsed.error();
    }
    return **parsed;
}

} // namespace th::geometry
