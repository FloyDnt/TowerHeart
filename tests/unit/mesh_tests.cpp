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
    // and the record carries no hierarchy, boxes, sphere or local nodes
    CHECK(mesh.bvh.empty());
    CHECK(mesh.boxes.empty());
    CHECK(mesh.boundingSphere.empty());
    CHECK(mesh.localNodes.empty());
    CHECK(mesh.localNodeOfMesh == -1);
    CHECK(mesh.localAttachNode == -1);
}

TEST_CASE("GeometryLoader reads the triangle hierarchy, the boxes, the sphere and the local nodes", "[geometry][bvh]")
{
    MeshOptions options;
    options.indices = {0, 1, 2, 2, 1, 0, 0, 2, 1, 1, 0, 2};
    options.bvhNodes = 3;
    options.bvhShuffled = true;
    options.boxCenters = {5.0f, -5.0f};
    options.sphere[0] = 1.0f;
    options.sphere[1] = 2.0f;
    options.sphere[2] = 3.0f;
    options.sphere[3] = 4.0f;
    options.matrices = 2;
    options.localNodes = 3;
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(test::meshRecord(options)));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    Result<geometry::Mesh> result = loader.loadMesh("[TEST]MESH\\1");
    REQUIRE(result);
    const geometry::Mesh& mesh = *result;

    // a root with two leaves over four triangles, the order reversed
    REQUIRE(mesh.bvh.nodes.size() == 3);
    CHECK(mesh.bvh.leafCount() == 2);
    CHECK(mesh.bvh.depth() == 1);
    CHECK_FALSE(mesh.bvh.nodes[0].leaf());
    CHECK(mesh.bvh.nodes[0].left() == 1);
    CHECK(mesh.bvh.nodes[0].right() == 2);
    CHECK(mesh.bvh.nodes[1].leaf());
    CHECK(mesh.bvh.nodes[1].start() == 0);
    CHECK(mesh.bvh.nodes[1].count() == 2);
    CHECK(mesh.bvh.nodes[2].start() == 2);
    CHECK(mesh.bvh.nodes[2].count() == 2);
    CHECK(mesh.bvh.nodes[1].box.center.x == Approx(-1.0f));
    CHECK(mesh.bvh.order == std::vector<u16>{3, 2, 1, 0});

    REQUIRE(mesh.boxes.size() == 2);
    CHECK(mesh.boxes[0].center.x == Approx(5.0f));
    CHECK(mesh.boxes[1].center.x == Approx(-5.0f));
    CHECK(mesh.boxes[1].halfSize.z == Approx(4.0f));
    CHECK(mesh.boundingSphere.center.y == Approx(2.0f));
    CHECK(mesh.boundingSphere.radius == Approx(4.0f));

    // three nodes in one chain, the first two carrying a matrix and a box each
    REQUIRE(mesh.localNodes.size() == 3);
    CHECK(mesh.localNodes[0].name == "node0");
    CHECK(mesh.localNodes[2].name == "node2");
    CHECK(mesh.localNodes[1].translation.x == Approx(1.0f));
    CHECK(mesh.localNodes[1].rotation.w == Approx(1.0f));
    CHECK(mesh.localNodes[0].parent() == -1);
    CHECK(mesh.localNodes[1].parent() == 0);
    CHECK(mesh.localNodes[0].firstChild() == 1);
    CHECK(mesh.localNodes[2].firstChild() == -1);
    CHECK(mesh.localNodes[0].nextSibling() == -1);
    CHECK(mesh.localNodes[1].bindMatrix() == 1);
    CHECK(mesh.localNodes[2].bindMatrix() == -1);
    CHECK(mesh.localNodes[1].boneBox() == 1);
    CHECK(mesh.localNodes[2].flag() == 1);
    CHECK(mesh.localNodeOfMesh == 0);
    CHECK(mesh.localAttachNode == 2);
    REQUIRE(mesh.boneBoxes.size() == 2);
    CHECK(mesh.boneBoxes[1].center.x == Approx(1.0f));
    CHECK(mesh.inverseBind.size() == 2);
}

TEST_CASE("GeometryLoader refuses a triangle hierarchy that points outside the mesh", "[geometry][bvh]")
{
    // a lone leaf over four triangles on a mesh of one: the order names
    // triangles the mesh does not have. The builder writes the order for the
    // indices it is given, so the mismatch is made by hand here.
    ListBuilder geometry;
    geometry.addList(10, test::indexBlock(1, {0, 1, 2}));
    geometry.addList(
        11, test::vertexBlock(test::kVertexCount, test::kVertexCount, static_cast<i32>(test::kSkinnedStride), true));
    geometry.add(14, test::obbBytes(0, 0, 0));
    geometry.addList(15, test::bvhBlock(1, 4, false));
    geometry.add(16, test::obbBytes(0, 0, 0));
    ListBuilder broken;
    broken.add(20, std::string("[TEST]MESH\\1"));
    broken.add(21, std::string("Broken"));
    broken.add(19, test::i32Bytes(-1));
    broken.addList(1, geometry);
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(test::recordBytes({53, 0, 65, 0}, broken)));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    const Result<geometry::Mesh> result = loader.loadMesh("[TEST]MESH\\1");
    CHECK_FALSE(result);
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
