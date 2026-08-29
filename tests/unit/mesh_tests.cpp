#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

using test::MeshOptions;

/// Trailing record so the mesh is not the last one in the pack, the way a real
/// pack lays its records out.
Bytes tailRecord()
{
    ListBuilder record;
    record.add(20, "[TEST]OBJ\\0");
    record.add(21, "Holder");
    return test::recordBytes({75, 0, 65, 0}, record);
}

Bytes packWith(const Bytes& record)
{
    return test::packOf({record, tailRecord()}, "Mesh Test");
}

} // namespace

TEST_CASE("GeometryLoader reads every field of a synthetic mesh", "[geometry]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(test::meshRecord(MeshOptions{})));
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
    CHECK(mesh.layout.stride == test::kSkinnedStride);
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
        Result<container::Pack> pack = container::Pack::fromMemory(packWith(test::meshRecord(options)));
        REQUIRE(pack);
        return geometry::GeometryLoader(*pack).loadMesh("[TEST]MESH\\1");
    };

    SECTION("the vertex buffer is shorter than the counter claims")
    {
        MeshOptions options;
        options.storedVertices = test::kVertexCount - 1;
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
        options.stride = static_cast<i32>(test::kSkinnedStride) + 1;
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

TEST_CASE("GeometryLoader reads a mesh without a material", "[geometry]")
{
    MeshOptions options;
    options.hasMaterial = false;
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(test::meshRecord(options)));
    REQUIRE(pack);
    Result<geometry::Mesh> result = geometry::GeometryLoader(*pack).loadMesh("[TEST]MESH\\1");
    REQUIRE(result);
    CHECK(result->materialChunk.empty());
}

TEST_CASE("GeometryLoader substitutes the mesh namespace into its own material reference", "[geometry]")
{
    MeshOptions options;
    options.materialChunk = "[]MAT\\0"; // borrows the namespace of the mesh itself, not of a model
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(test::meshRecord(options)));
    REQUIRE(pack);
    Result<geometry::Mesh> result = geometry::GeometryLoader(*pack).loadMesh("[TEST]MESH\\1");
    REQUIRE(result);
    CHECK(result->materialChunk == "[TEST]MAT\\0");
}

TEST_CASE("GeometryLoader reports a chunk that is not a mesh", "[geometry]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(test::meshRecord(MeshOptions{})));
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
    size_t boundVertices = 0; // meshes whose vertices all sit inside the box of element 14
    std::map<std::pair<u32, u32>, size_t> boneColumns;

    const ContentRoot content(root);
    REQUIRE(content.valid());
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);

        const geometry::GeometryLoader loader(*pack);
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
            u32 idx = 0;
            u32 wgt = 0;
            for (const geometry::VertexAttribute& a : mesh.layout.attributes) {
                idx += a.usage == geometry::AttributeUsage::BoneIndices ? 1 : 0;
                wgt += a.usage == geometry::AttributeUsage::BoneWeights ? 1 : 0;
            }
            if (idx != 0 || wgt != 0) {
                ++boneColumns[{idx, wgt}];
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
    // the declaration writes one weight column fewer than it has bones, and the
    // installation uses exactly two shapes; the renderer binds both
    CHECK(boneColumns.size() == 2);
    CHECK(boneColumns[{3, 2}] == 1332);
    CHECK(boneColumns[{2, 1}] == 62);
}
