// The sprite sheets among the meshes: a declaration whose first element is
// the anchor (usage 13) in front of the position. The Tree vertex shader of
// the game reads that element as position1 and adds the rotated position to
// it, so the anchor is the point a quad expands around and the position its
// corner offset. The synthetic case decodes one sheet by hand; the [game]
// case measures the reading on every mesh of the installation that carries
// the element.

#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// A pack of one main list record, the shape the mesh tests use.
Bytes packWith(const Bytes& record)
{
    return packOf({record}, "Sprites");
}

/// A sheet of two quads laid out the way the records of the game lay them:
/// anchor, position, normal, uv and colour per vertex, four vertices per
/// anchor with the positions the corners of the quad in the plane y = 0.
Bytes spriteSheetRecord()
{
    ByteWriter elements;
    element(elements, 0, 0, 13, 2);
    element(elements, 0, 0, 1, 2);
    element(elements, 0, 0, 4, 2);
    element(elements, 0, 0, 5, 1);
    element(elements, 0, 0, 6, 15);
    ListBuilder declaration;
    declaration.add(20, u8Bytes(1));
    declaration.add(21, i32Bytes(48));
    declaration.add(22, i32Bytes(5));
    declaration.add(23, elements.buffer());

    const f32 anchors[2][3] = {{1.4f, 9.3f, -0.2f}, {-1.7f, 4.5f, -0.2f}};
    const f32 corners[4][2] = {{-0.928f, 0.714f}, {-0.928f, -0.714f}, {0.928f, 0.714f}, {0.928f, -0.714f}};
    ByteWriter data;
    for (const auto& anchor : anchors) {
        for (const auto& corner : corners) {
            data.f32v(anchor[0]);
            data.f32v(anchor[1]);
            data.f32v(anchor[2]);
            data.f32v(corner[0]);
            data.f32v(0.0f);
            data.f32v(corner[1]);
            data.f32v(0.0f);
            data.f32v(1.0f);
            data.f32v(0.0f);
            data.f32v(corner[0] < 0 ? 0.0f : 1.0f);
            data.f32v(corner[1] > 0 ? 0.0f : 1.0f);
            data.u8v(204);
            data.u8v(204);
            data.u8v(204);
            data.u8v(127);
        }
    }
    ListBuilder vertices;
    vertices.addList(20, declaration);
    vertices.add(21, i32Bytes(8));
    vertices.add(22, data.buffer());

    ListBuilder geometry;
    geometry.addList(10, indexBlock(1, {0, 1, 3, 0, 3, 2, 4, 5, 7, 4, 7, 6}));
    geometry.addList(11, vertices);
    geometry.add(14, obbBytes(0.0f, 7.0f, 0.0f));
    geometry.add(16, obbBytes(0.0f, 7.0f, 0.0f));

    ListBuilder record;
    record.add(20, std::string_view("[TEST]MESH\\7"));
    record.add(21, std::string_view("Oak_PARTICLE"));
    record.add(19, i32Bytes(-1));
    record.addList(1, geometry);
    return recordBytes({53, 0, 65, 0}, record);
}

/// Whether every point sits inside the oriented box, with a small tolerance.
bool holds(const geometry::Obb& box, const std::vector<Vec3>& points)
{
    for (const Vec3& p : points) {
        const f32 d[3] = {p.x - box.center.x, p.y - box.center.y, p.z - box.center.z};
        for (int axis = 0; axis < 3; ++axis) {
            const f32 local = d[0] * box.axes[axis].x + d[1] * box.axes[axis].y + d[2] * box.axes[axis].z;
            const f32 half = (&box.halfSize.x)[axis];
            if (std::fabs(local) > half * 1.001f + 1e-3f) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

TEST_CASE("GeometryLoader reads the anchors of a sprite sheet beside its corner offsets", "[geometry][sprite]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(spriteSheetRecord()));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    Result<geometry::Mesh> result = loader.loadMesh("[TEST]MESH\\7");
    REQUIRE(result);
    const geometry::Mesh& mesh = *result;

    REQUIRE(mesh.layout.attributes.size() == 5);
    CHECK(mesh.layout.attributes[0].usage == geometry::AttributeUsage::SpriteAnchor);
    CHECK(mesh.layout.attributes[0].offset == 0);
    CHECK(mesh.layout.attributes[1].usage == geometry::AttributeUsage::Position);
    CHECK(mesh.layout.attributes[1].offset == 12);
    CHECK(mesh.layout.stride == 48);
    CHECK(mesh.isSpriteSheet());
    REQUIRE(mesh.vertices.size() == 8);
    REQUIRE(mesh.spriteAnchors.size() == 8);
    CHECK(mesh.rawVertices.size() == 8 * 48);

    // the first quad hangs at the first anchor, the second at the second
    for (size_t i = 0; i < 4; ++i) {
        CHECK(mesh.spriteAnchors[i].x == Approx(1.4f));
        CHECK(mesh.spriteAnchors[i].y == Approx(9.3f));
        CHECK(mesh.spriteAnchors[4 + i].y == Approx(4.5f));
    }
    // the positions are the offsets of the corners, in the plane y = 0
    CHECK(mesh.vertices[0].position.x == Approx(-0.928f));
    CHECK(mesh.vertices[0].position.y == Approx(0.0f));
    CHECK(mesh.vertices[0].position.z == Approx(0.714f));
    CHECK(mesh.vertices[3].position.x == Approx(0.928f));
    CHECK(mesh.vertices[3].position.z == Approx(-0.714f));
    CHECK(mesh.vertices[0].uv.x == Approx(0.0f));
    CHECK(mesh.vertices[3].uv.y == Approx(1.0f));
    CHECK(mesh.indices.size() == 12);

    // a mesh without the element is no sheet
    Result<container::Pack> plain = container::Pack::fromMemory(packWith(meshRecord(MeshOptions{})));
    REQUIRE(plain);
    Result<geometry::Mesh> other = geometry::GeometryLoader(*plain).loadMesh("[TEST]MESH\\1");
    REQUIRE(other);
    CHECK_FALSE(other->isSpriteSheet());
    CHECK(other->spriteAnchors.empty());
}

TEST_CASE("every sprite sheet of the installation is quads around anchors inside its box", "[geometry][sprite][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const ContentRoot content(root);
    REQUIRE(content.valid());

    size_t sheets = 0;
    size_t anchors = 0;
    size_t fourPerAnchor = 0;
    size_t trianglesInsideGroup = 0;
    size_t anchorsInBox = 0;
    size_t offsetsInBox = 0;
    size_t particleNames = 0;
    size_t planar = 0;
    size_t withTangent = 0;
    size_t withColour = 0;
    std::map<std::string, size_t> perPack;
    bool oakSeen = false;

    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);
        const geometry::GeometryLoader loader(*pack);
        for (const container::AssetRecord* record : loader.meshes()) {
            // the declaration is read before the vertices: a mesh without the
            // element is left where it lies
            const container::Entry* geometry = record->record.list.find(1);
            if (geometry == nullptr) {
                continue;
            }
            const std::optional<container::List> fields = container::parseList(pack->bytes(), *geometry);
            if (!fields || !fields->find(11)) {
                continue;
            }
            const std::optional<container::List> vertices = container::parseList(pack->bytes(), *fields->find(11));
            if (!vertices || !vertices->find(20)) {
                continue;
            }
            const std::optional<container::List> declaration = container::parseList(pack->bytes(), *vertices->find(20));
            if (!declaration || !declaration->find(23)) {
                continue;
            }
            const container::Entry& elements = *declaration->find(23);
            bool anchored = false;
            for (u64 at = elements.offset(); at + 4 <= elements.offset() + elements.size(); at += 4) {
                anchored = anchored || pack->bytes()[static_cast<size_t>(at) + 2] == 13;
            }
            if (!anchored) {
                continue;
            }

            INFO(record->chunk);
            Result<geometry::Mesh> result = loader.loadMesh(record->chunk);
            REQUIRE(result);
            const geometry::Mesh& mesh = *result;
            REQUIRE(mesh.isSpriteSheet());
            REQUIRE(mesh.spriteAnchors.size() == mesh.vertices.size());
            ++sheets;
            ++perPack[f.relative.filename().generic_string()];
            particleNames += mesh.name.ends_with("_PARTICLE") ? 1 : 0;
            CHECK(mesh.layout.attributes.front().usage == geometry::AttributeUsage::SpriteAnchor);
            for (const geometry::VertexAttribute& a : mesh.layout.attributes) {
                withTangent += a.usage == geometry::AttributeUsage::Tangent ? 1 : 0;
                withColour += a.usage == geometry::AttributeUsage::Color ? 1 : 0;
            }

            // vertices grouped by their anchor: four per group, and both
            // triangles of a quad inside one group
            std::map<std::tuple<f32, f32, f32>, std::vector<u32>> groups;
            for (u32 i = 0; i < mesh.vertices.size(); ++i) {
                const Vec3& a = mesh.spriteAnchors[i];
                groups[{a.x, a.y, a.z}].push_back(i);
            }
            anchors += groups.size();
            bool four = true;
            for (const auto& [anchor, members] : groups) {
                four = four && members.size() == 4;
            }
            fourPerAnchor += four ? 1 : 0;
            std::vector<size_t> groupOf(mesh.vertices.size(), 0);
            size_t index = 0;
            for (const auto& [anchor, members] : groups) {
                for (const u32 member : members) {
                    groupOf[member] = index;
                }
                ++index;
            }
            bool inside = true;
            for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
                inside = inside && groupOf[mesh.indices[t]] == groupOf[mesh.indices[t + 1]] &&
                         groupOf[mesh.indices[t]] == groupOf[mesh.indices[t + 2]];
            }
            trianglesInsideGroup += inside ? 1 : 0;
            bool flat = true;
            std::vector<Vec3> positions;
            for (const geometry::Vertex& v : mesh.vertices) {
                flat = flat && std::fabs(v.position.y) < 1e-6f;
                positions.push_back(v.position);
            }
            planar += flat ? 1 : 0;
            anchorsInBox += holds(mesh.bounds, mesh.spriteAnchors) ? 1 : 0;
            offsetsInBox += holds(mesh.bounds, positions) ? 1 : 0;

            if (record->chunk == "[HALFLING_VEGETATION]MESH\\2" && f.relative.filename() == "Env Halfling.prp") {
                oakSeen = true;
                CHECK(mesh.name == "D0_Oak_Trunk_PARTICLE");
                CHECK(groups.size() == 201);
                CHECK(mesh.indices.size() == 1218);
                // the leaf cards are centred on their anchors and the largest spans 2.5 by 1.9 units
                f32 maxX = 0.0f;
                f32 maxZ = 0.0f;
                for (const geometry::Vertex& v : mesh.vertices) {
                    maxX = std::max(maxX, std::fabs(v.position.x));
                    maxZ = std::max(maxZ, std::fabs(v.position.z));
                }
                CHECK(maxX == Approx(1.2558f).margin(0.002f));
                CHECK(maxZ == Approx(0.9666f).margin(0.002f));
                f32 lowest = 1e9f;
                f32 highest = -1e9f;
                for (const Vec3& a : mesh.spriteAnchors) {
                    lowest = std::min(lowest, a.y);
                    highest = std::max(highest, a.y);
                }
                CHECK(lowest > 2.0f);
                CHECK(highest > 11.0f);
                CHECK(highest < 12.0f);
            }
        }
    }

    CHECK(sheets == 151);
    CHECK(anchors == 9893);
    CHECK(fourPerAnchor == 151);
    CHECK(trianglesInsideGroup == 151);
    // the box of element 14 bounds the anchors, which is the crown of the tree
    CHECK(anchorsInBox == 151);
    CHECK(offsetsInBox == 151);
    CHECK(particleNames == 149);
    CHECK(planar == 83);
    CHECK(withTangent == 85);
    CHECK(withColour == 150);
    CHECK(perPack["Env Halfling - Work Camp.prp"] == 21);
    CHECK(perPack.size() == 17);
    CHECK(oakSeen);
}
