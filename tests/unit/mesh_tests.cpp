#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

// ------------------------------------------------------------- synthetic mesh

constexpr u32 kStride = 51; // position 12 + normal 12 + uv 8 + 2 bone indices + 1 weight + tangent 16
constexpr i32 kVertexCount = 3;

Bytes u8Bytes(u8 value)
{
    ByteWriter w;
    w.u8v(value);
    return w.take();
}

Bytes i32Bytes(i32 value)
{
    ByteWriter w;
    w.i32v(value);
    return w.take();
}

/// Declaration element: usage index, stream, usage, type.
void element(ByteWriter& w, u8 usageIndex, u8 stream, u8 usage, u8 type)
{
    w.u8v(usageIndex);
    w.u8v(stream);
    w.u8v(usage);
    w.u8v(type);
}

Bytes declarationBytes()
{
    ByteWriter w;
    element(w, 0, 0, 1, 2);  // position
    element(w, 0, 0, 4, 2);  // normal
    element(w, 0, 0, 5, 1);  // uv
    element(w, 0, 0, 11, 4); // bone index 0
    element(w, 1, 0, 11, 4); // bone index 1
    element(w, 0, 1, 10, 7); // bone weight 0, the second weight is implied
    element(w, 0, 0, 9, 3);  // tangent
    return w.take();
}

ListBuilder declarationBlock(i32 stride)
{
    const Bytes elements = declarationBytes();
    ListBuilder block;
    block.add(20, u8Bytes(1));
    block.add(21, i32Bytes(stride));
    block.add(22, i32Bytes(static_cast<i32>(elements.size() / 4)));
    block.add(23, elements);
    return block;
}

/// Three vertices in declaration order; values differ per vertex so a wrong
/// offset cannot pass unnoticed.
Bytes vertexBytes(i32 count)
{
    ByteWriter w;
    for (i32 i = 0; i < count; ++i) {
        const f32 f = static_cast<f32>(i);
        w.f32v(f);
        w.f32v(f + 0.5f);
        w.f32v(f + 1.0f); // position
        w.f32v(0);
        w.f32v(1);
        w.f32v(0); // normal
        w.f32v(f * 0.25f);
        w.f32v(0.5f);                  // uv
        w.u8v(static_cast<u8>(1 + i)); // bone index 0
        w.u8v(static_cast<u8>(4 + i)); // bone index 1
        w.u8v(64);                     // bone weight 0
        w.f32v(1);
        w.f32v(0);
        w.f32v(0);
        w.f32v(-1); // tangent
    }
    return w.take();
}

ListBuilder vertexBlock(i32 declaredCount, i32 storedCount, i32 stride)
{
    ListBuilder block;
    block.addList(20, declarationBlock(stride));
    block.add(21, i32Bytes(declaredCount));
    block.add(22, vertexBytes(storedCount));
    return block;
}

ListBuilder indexBlock(u8 primitive, const std::vector<u16>& indices)
{
    ByteWriter data;
    for (u16 index : indices) {
        data.u16v(index);
    }
    ListBuilder block;
    block.add(20, u8Bytes(primitive));
    block.add(21, i32Bytes(static_cast<i32>(indices.size())));
    block.add(22, data.buffer());
    return block;
}

/// Element 13 with the inverse bind matrices only, the shape a skinned mesh has.
ListBuilder skinBlock(i32 matrices)
{
    ByteWriter data;
    for (i32 i = 0; i < matrices; ++i) {
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                data.f32v(row == col ? 1.0f : static_cast<f32>(i));
            }
        }
    }
    ListBuilder inner;
    inner.add(21, i32Bytes(matrices));
    inner.add(22, data.buffer());

    ListBuilder block;
    block.addList(24, inner);
    return block;
}

Bytes obbBytes(f32 seed)
{
    ByteWriter w;
    w.f32v(1);
    w.f32v(0);
    w.f32v(0);
    w.f32v(0);
    w.f32v(1);
    w.f32v(0);
    w.f32v(0);
    w.f32v(0);
    w.f32v(1); // axes
    w.f32v(2);
    w.f32v(3);
    w.f32v(4); // half sizes
    w.f32v(seed);
    w.f32v(seed + 1);
    w.f32v(seed + 2); // centre
    return w.take();
}

ListBuilder referenceBlock(std::string_view chunk, std::string_view name)
{
    ListBuilder block;
    block.add(20, chunk);
    block.add(21, name);
    return block;
}

struct MeshOptions
{
    i32 declaredVertices = kVertexCount;
    i32 storedVertices = kVertexCount;
    i32 stride = static_cast<i32>(kStride);
    u8 primitive = 1;
    std::vector<u16> indices{0, 1, 2};
};

Bytes meshRecord(const MeshOptions& options)
{
    ListBuilder geometry;
    geometry.addList(10, indexBlock(options.primitive, options.indices));
    geometry.addList(11, vertexBlock(options.declaredVertices, options.storedVertices, options.stride));
    geometry.addList(13, skinBlock(2));
    geometry.add(14, obbBytes(10.0f));
    geometry.add(16, obbBytes(20.0f));
    geometry.addList(18, referenceBlock("[TEST]MAT\\0", "Stone"));

    ListBuilder record;
    record.add(20, "[TEST]MESH\\1");
    record.add(21, "Synthetic");
    record.add(19, i32Bytes(-1));
    record.addList(1, geometry);

    ByteWriter w;
    const std::array<u8, 4> flag{53, 0, 65, 0};
    w.bytes(flag.data(), flag.size());
    w.bytes(record.build());
    return w.take();
}

/// Trailing record so the mesh is not the last one in the pack, the way a real
/// pack lays its records out.
Bytes tailRecord()
{
    ListBuilder record;
    record.add(20, "[TEST]OBJ\\0");
    record.add(21, "Holder");

    ByteWriter w;
    const std::array<u8, 4> flag{75, 0, 65, 0};
    w.bytes(flag.data(), flag.size());
    w.bytes(record.build());
    return w.take();
}

Bytes packWith(const Bytes& record)
{
    ListBuilder records;
    records.add(0, record);
    records.add(1, tailRecord());

    ListBuilder item26;
    item26.addList(1, records);

    ListBuilder top;
    top.addList(container::packItem::kRecords, item26);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(1);
    w.u32v(0);
    w.fixedString("Mesh Test", container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

} // namespace

TEST_CASE("GeometryLoader reads every field of a synthetic mesh", "[geometry]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(meshRecord(MeshOptions{})));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    REQUIRE(loader.meshes().size() == 1);

    Result<geometry::Mesh> result = loader.loadMesh("[TEST]MESH\\1");
    REQUIRE(result);
    const geometry::Mesh& mesh = *result;

    CHECK(mesh.chunk == "[TEST]MESH\\1");
    CHECK(mesh.name == "Synthetic");
    CHECK(mesh.materialChunk == "[TEST]MAT\\0");
    CHECK(mesh.skinned);
    CHECK(mesh.space == geometry::Space::Skin);

    REQUIRE(mesh.layout.attributes.size() == 7);
    CHECK(mesh.layout.kind == 1);
    CHECK(mesh.layout.stride == kStride);
    CHECK(mesh.layout.attributes[0].usage == geometry::AttributeUsage::Position);
    CHECK(mesh.layout.attributes[0].offset == 0);
    CHECK(mesh.layout.attributes[0].size == 12);
    CHECK(mesh.layout.attributes[4].usage == geometry::AttributeUsage::BoneIndices);
    CHECK(mesh.layout.attributes[4].usageIndex == 1);
    CHECK(mesh.layout.attributes[4].offset == 33);
    CHECK(mesh.layout.attributes[5].usage == geometry::AttributeUsage::BoneWeights);
    CHECK(mesh.layout.attributes[5].stream == 1); // the stream column does not split the buffer
    CHECK(mesh.layout.attributes[5].offset == 34);
    CHECK(mesh.layout.attributes[6].usage == geometry::AttributeUsage::Tangent);
    CHECK(mesh.layout.attributes[6].offset == 35);

    REQUIRE(mesh.vertices.size() == 3);
    const geometry::Vertex& second = mesh.vertices[1];
    CHECK(second.position.x == Approx(1.0f));
    CHECK(second.position.y == Approx(1.5f));
    CHECK(second.position.z == Approx(2.0f));
    CHECK(second.normal.y == Approx(1.0f));
    CHECK(second.uv.x == Approx(0.25f));
    CHECK(second.uv.y == Approx(0.5f));
    CHECK(second.tangent.w == Approx(-1.0f));
    CHECK(second.boneIndex[0] == 2);
    CHECK(second.boneIndex[1] == 5);
    CHECK(second.boneWeight[0] == Approx(64.0f / 255.0f));
    CHECK(second.boneWeight[1] == Approx(1.0f - 64.0f / 255.0f)); // implied weight of the last bone

    CHECK(mesh.indices == std::vector<u32>{0, 1, 2});

    REQUIRE(mesh.inverseBind.size() == 2);
    CHECK(mesh.inverseBind[0].at(0, 0) == Approx(1.0f));
    CHECK(mesh.inverseBind[1].at(1, 0) == Approx(1.0f));

    CHECK(mesh.bounds.axes[1].y == Approx(1.0f));
    CHECK(mesh.bounds.halfSize.x == Approx(2.0f));
    CHECK(mesh.bounds.center.x == Approx(10.0f));
    CHECK(mesh.gameBounds.center.x == Approx(20.0f));

    // the bone palette lives in the model record, so loading a mesh leaves it empty
    CHECK(mesh.skinIds.empty());
}

TEST_CASE("GeometryLoader rejects broken meshes without crashing", "[geometry]")
{
    auto load = [](const MeshOptions& options) {
        Result<container::Pack> pack = container::Pack::fromMemory(packWith(meshRecord(options)));
        REQUIRE(pack);
        return geometry::GeometryLoader(*pack).loadMesh("[TEST]MESH\\1");
    };

    SECTION("the vertex buffer is shorter than the counter claims")
    {
        MeshOptions options;
        options.storedVertices = kVertexCount - 1;
        Result<geometry::Mesh> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("vertex buffer") != std::string::npos);
    }

    SECTION("an index addresses a vertex that does not exist")
    {
        MeshOptions options;
        options.indices = {0, 1, 3};
        Result<geometry::Mesh> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("index 3") != std::string::npos);
    }

    SECTION("the declared stride does not match the declaration")
    {
        MeshOptions options;
        options.stride = static_cast<i32>(kStride) + 1;
        CHECK_FALSE(load(options));
    }

    SECTION("the primitive type is not a triangle list")
    {
        MeshOptions options;
        options.primitive = 2;
        CHECK_FALSE(load(options));
    }

    SECTION("the index count is not a whole number of triangles")
    {
        MeshOptions options;
        options.indices = {0, 1};
        CHECK_FALSE(load(options));
    }
}

TEST_CASE("GeometryLoader reports a chunk that is not a mesh", "[geometry]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(meshRecord(MeshOptions{})));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);

    CHECK_FALSE(loader.loadMesh("[TEST]MESH\\9"));
    Result<geometry::Mesh> model = loader.loadMesh("[TEST]OBJ\\0");
    REQUIRE_FALSE(model);
    CHECK(model.error().message.find("not a mesh record") != std::string::npos);
}

// ------------------------------------------------------------ the whole game

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Blocks of records: list { [1] -> list of records }.
template <typename Fn>
void forEachWrappedRecord(ByteSpan file, const container::Entry& entry, Fn&& fn)
{
    const std::optional<container::List> outer = container::parseList(file, entry);
    if (!outer) {
        return;
    }
    for (const container::Entry& wrapper : outer->entries) {
        const std::optional<container::List> records = container::parseList(file, wrapper);
        if (!records) {
            continue;
        }
        for (const container::Entry& e : records->entries) {
            const std::optional<container::Record> record = container::parseRecord(file, e);
            if (record) {
                fn(*record);
            }
        }
    }
}

std::string chunkIn(ByteSpan file, const container::Entry& entry)
{
    const std::optional<container::List> list = container::parseList(file, entry);
    if (!list) {
        return {};
    }
    const container::Entry* chunk = list->find(20);
    return chunk ? container::readLengthString(file, *chunk) : std::string();
}

/// Do the vertices sit inside the box? The tolerance covers the rounding of
/// the stored box, not a wrong reading of it.
bool holds(const geometry::Obb& box, const std::vector<geometry::Vertex>& vertices)
{
    const f32 half[3] = {box.halfSize.x, box.halfSize.y, box.halfSize.z};
    for (const geometry::Vertex& v : vertices) {
        const f32 dx = v.position.x - box.center.x;
        const f32 dy = v.position.y - box.center.y;
        const f32 dz = v.position.z - box.center.z;
        for (int a = 0; a < 3; ++a) {
            const f32 distance = dx * box.axes[a].x + dy * box.axes[a].y + dz * box.axes[a].z;
            if (std::abs(distance) > half[a] * 1.01f + 0.01f) {
                return false;
            }
        }
    }
    return true;
}

/// A chunk that starts with "[]" borrows the namespace of the record that points at it.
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

} // namespace

TEST_CASE("every mesh of the installation parses", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    size_t meshes = 0;
    size_t skinned = 0;
    size_t withMatrices = 0;
    size_t withMaterial = 0;
    size_t vertices = 0;
    size_t triangles = 0;
    size_t boundVertices = 0;  // meshes whose vertices all sit inside the box of element 14
    size_t pairs = 0;          // mesh references of a model that resolve inside the same pack
    size_t paletteMatches = 0; // palette size == number of inverse bind matrices
    size_t rigidPairs = 0;     // one palette entry, no matrices: the mesh hangs off a single bone

    const ContentRoot content(root);
    REQUIRE(content.valid());
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);

        const ByteSpan file = pack->bytes();
        const geometry::GeometryLoader loader(*pack);
        std::unordered_map<std::string, size_t> matricesOf;

        for (const container::AssetRecord* record : loader.meshes()) {
            INFO(record->chunk);
            Result<geometry::Mesh> result = loader.loadMesh(record->chunk);
            REQUIRE(result);
            const geometry::Mesh& mesh = *result;

            // the parser already refuses a buffer that is not vertexCount * stride
            // bytes long and an index that addresses a vertex outside the buffer
            REQUIRE_FALSE(mesh.vertices.empty());
            REQUIRE_FALSE(mesh.indices.empty());
            CHECK(mesh.layout.stride > 0);
            CHECK(mesh.indices.size() % 3 == 0);
            CHECK(*std::max_element(mesh.indices.begin(), mesh.indices.end()) < mesh.vertices.size());

            ++meshes;
            vertices += mesh.vertices.size();
            triangles += mesh.indices.size() / 3;
            skinned += mesh.skinned ? 1 : 0;
            withMatrices += mesh.inverseBind.empty() ? 0 : 1;
            withMaterial += mesh.materialChunk.empty() ? 0 : 1;
            boundVertices += holds(mesh.bounds, mesh.vertices) ? 1 : 0;
            matricesOf[mesh.chunk] = mesh.inverseBind.size();
        }

        // a model lists its meshes in field 30 and one bone palette per mesh in
        // field 35; the palette is what the bone indices of a vertex address
        for (const container::AssetRecord* model : loader.models()) {
            std::vector<std::string> meshChunks;
            std::vector<size_t> paletteSizes;
            if (const container::Entry* e = model->record.list.find(30)) {
                forEachWrappedRecord(file, *e, [&](const container::Record& reference) {
                    const container::Entry* mesh = reference.list.find(31);
                    meshChunks.push_back(mesh ? chunkIn(file, *mesh) : std::string());
                });
            }
            if (const container::Entry* e = model->record.list.find(35)) {
                forEachWrappedRecord(file, *e, [&](const container::Record& map) {
                    const container::Entry* count = map.list.find(22);
                    paletteSizes.push_back(count ? static_cast<size_t>(container::readI32(file, *count)) : 0);
                });
            }
            INFO(model->chunk);
            REQUIRE(meshChunks.size() == paletteSizes.size());

            for (size_t i = 0; i < meshChunks.size(); ++i) {
                const auto it = matricesOf.find(resolveChunk(meshChunks[i], model->chunk));
                if (it == matricesOf.end()) {
                    continue; // the mesh sits in another pack, resolved in a later task
                }
                ++pairs;
                if (paletteSizes[i] == it->second) {
                    ++paletteMatches;
                } else if (it->second == 0 && paletteSizes[i] == 1) {
                    ++rigidPairs;
                }
            }
        }
    }

    CHECK(meshes == 26666);
    CHECK(vertices == 9748238);
    CHECK(triangles == 9628293);
    CHECK(skinned == 1394);
    CHECK(withMatrices == 1394); // bone indices in the declaration and matrices always come together
    CHECK(withMaterial == 13700);
    CHECK(boundVertices == 26643); // 23 meshes carry a box that does not hold their own vertices

    // every palette either has one entry per inverse bind matrix, or one single
    // entry and no matrices at all, which is a mesh rigidly tied to one bone
    CHECK(pairs == 25655);
    CHECK(paletteMatches == 24997);
    CHECK(rigidPairs == 658);
    CHECK(paletteMatches + rigidPairs == pairs);
}
