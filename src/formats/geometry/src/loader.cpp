#include <th/geometry/loader.hpp>

#include <optional>
#include <string>

namespace th::geometry {

using container::Entry;
using container::List;

namespace {

const Error kNotImplemented("geometry parsing is not implemented yet (see the plan: Phase 3)");

bool flagIs(const container::AssetRecord& record, const std::array<u8, 4>& flag)
{
    return record.record.flag == flag;
}

/// Field 1 of a mesh record holds the geometry; these are its elements.
namespace meshItem {
inline constexpr u32 kGeometry = 1;
inline constexpr u32 kIndices = 10;
inline constexpr u32 kVertices = 11;
inline constexpr u32 kSkin = 13;
inline constexpr u32 kBounds = 14;
inline constexpr u32 kGameBounds = 16;
inline constexpr u32 kMaterial = 18;
} // namespace meshItem

constexpr u8 kTriangleList = 1; // the only primitive type the files use
constexpr u64 kObbSize = 60;
constexpr u64 kMatrixSize = 64;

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
    case AttributeUsage::Normal: return 2;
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

void readObb(ByteSpan file, const Entry& entry, Obb& out)
{
    if (entry.size() < kObbSize) {
        return;
    }
    ByteReader r = container::readerFor(file, entry);
    for (Vec3& axis : out.axes) {
        axis = r.vec3();
    }
    out.halfSize = r.vec3();
    out.center = r.vec3();
}

/// Reference block: 20 is the chunk, 21 the display name. Chunks that start
/// with "[]" borrow the namespace of the referring record (resolved elsewhere).
std::string chunkIn(ByteSpan file, const Entry& entry)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return {};
    }
    const Entry* chunk = list->find(20);
    return chunk ? container::readLengthString(file, *chunk) : std::string();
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
    mesh.vertices.assign(static_cast<size_t>(vertexCount), Vertex{});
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
            default: break; // colour and the twelve byte usage 13 stay in the layout only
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

/// Element 13, one inverse bind matrix per bone palette entry. The same
/// element also carries local nodes (22), the node the mesh hangs from (23)
/// and one box per palette entry (25); none of them is read yet.
Status parseInverseBind(ByteSpan file, const Entry& entry, Mesh& mesh)
{
    const std::optional<List> list = container::parseList(file, entry);
    if (!list) {
        return Error("skin block is not a list");
    }
    const Entry* matrices = list->find(24);
    if (!matrices) {
        return Status::success();
    }
    const std::optional<List> block = container::parseList(file, *matrices);
    if (!block) {
        return Error("inverse bind block is not a list");
    }
    const Entry* count = block->find(21);
    const Entry* data = block->find(22);
    if (!count || !data) {
        return Status::success(); // empty block on meshes without a skin
    }

    const i32 matrixCount = container::readI32(file, *count);
    if (matrixCount < 0 || static_cast<u64>(matrixCount) * kMatrixSize != data->size()) {
        return Error("inverse bind buffer holds " + std::to_string(data->size()) + " bytes for " +
                     std::to_string(matrixCount) + " matrices");
    }
    ByteReader r = container::readerFor(file, *data);
    mesh.inverseBind.reserve(static_cast<size_t>(matrixCount));
    for (i32 i = 0; i < matrixCount; ++i) {
        mesh.inverseBind.push_back(r.mat4());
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
        if (Status s = parseInverseBind(file, *skin, mesh); !s) {
            return s;
        }
    }

    if (const Entry* bounds = parts->find(meshItem::kBounds)) {
        readObb(file, *bounds, mesh.bounds);
    }
    if (const Entry* bounds = parts->find(meshItem::kGameBounds)) {
        readObb(file, *bounds, mesh.gameBounds);
    }
    if (const Entry* material = parts->find(meshItem::kMaterial)) {
        mesh.materialChunk = chunkIn(file, *material);
    }
    // element 15 is a triangle BVH and record field 50 an array of boxes; both are left unread

    // a skinned mesh keeps its vertices in skin space; a mesh tied to a single
    // bone does the same, which only the bone map of the model reveals
    mesh.space = mesh.skinned ? Space::Skin : Space::Game;
    return Status::success();
}

} // namespace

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

u32 Animation::frameCount() const
{
    // durations are in microseconds; frames are rounded to the nearest tick
    const double frames = static_cast<double>(durationUs) * fps / 1'000'000.0;
    return static_cast<u32>(frames + 0.5) + 1;
}

GeometryLoader::GeometryLoader(const container::Pack& pack) : m_pack(pack), m_records(pack.assetRecords()) {}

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

const container::AssetRecord* GeometryLoader::find(const std::string& chunk) const
{
    return m_pack.findRecord(chunk);
}

Result<Model> GeometryLoader::loadModel(const std::string& chunk) const
{
    if (!find(chunk)) {
        return Error("model chunk not found: " + chunk);
    }
    return kNotImplemented;
}

Result<Mesh> GeometryLoader::loadMesh(const std::string& chunk) const
{
    const container::AssetRecord* record = find(chunk);
    if (!record) {
        return Error("mesh chunk not found: " + chunk);
    }
    if (!flagIs(*record, recordClass::kMesh)) {
        return Error("not a mesh record: " + chunk + " " + record->record.flagText());
    }

    Mesh mesh;
    try {
        if (Status s = parseMesh(m_pack.bytes(), *record, mesh); !s) {
            return Error("malformed mesh " + chunk + ": " + s.error().message);
        }
    } catch (const ReadError& e) {
        return Error("malformed mesh " + chunk + ": " + e.what());
    }
    return mesh;
}

Result<Skeleton> GeometryLoader::loadSkeleton(const std::string& modelChunk) const
{
    if (!find(modelChunk)) {
        return Error("model chunk not found: " + modelChunk);
    }
    return kNotImplemented;
}

Result<Animation> GeometryLoader::loadAnimation(const std::string& chunk) const
{
    if (!find(chunk)) {
        return Error("animation chunk not found: " + chunk);
    }
    return kNotImplemented;
}

Result<Material> GeometryLoader::loadMaterial(const std::string& chunk) const
{
    if (!find(chunk)) {
        return Error("material chunk not found: " + chunk);
    }
    return kNotImplemented;
}

} // namespace th::geometry
