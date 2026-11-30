// The glTF writer and the model exporter over it. Written documents are read
// back by gltf_reader, which knows nothing of the writer and checks every
// accessor against its buffer view and every index against the array it points
// into; its pose functions evaluate a document the way a viewer does, which is
// how a written skin is held against the skinning of the game. The [game]
// cases run over the installation and are skipped unless TH_GAME_ROOT is set;
// the [.sweep] ones write the wider family sample, three hundred models and
// every model there is, and are left out of a plain run.

#include "geometry_builders.hpp"
#include "gltf_reader.hpp"
#include "obj_reader.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/core/version.hpp>
#include <th/export/export_job.hpp>
#include <th/export/model_exporter.hpp>
#include <th/export/raw_exporter.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/png.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using namespace th::exporter;

namespace {

constexpr const char* kStatue = "[PROPS_ANCIENT_RUINS]OBJ\\25";
constexpr const char* kBeetle = "[FIRE_BEETLE]OBJ\\10";
constexpr const char* kPedestal = "[SPAWNINGPIT_ROCKS]OBJ\\22";
constexpr const char* kOak = "[HALFLING_VEGETATION]OBJ\\0";
constexpr const char* kWaterfall = "[WATERFALL]OBJ\\0";
constexpr const char* kPine = "[DWARF_VEGETATION]OBJ\\5";
constexpr const char* kLightRay = "[OVERLORDTOWER_STATIC_OPTIMIZED]OBJ\\316";
constexpr const char* kEndBlock = "[HALFLING_DUNGEON_NEW]OBJ\\122";

const ProgressCallback kQuiet = [](const JobProgress&) {};

/// The registry of this task alone: the raw exporter takes no model any more,
/// but a test that builds its own registry says out loud what it runs.
ExporterRegistry modelOnly()
{
    ExporterRegistry registry;
    registry.add(std::make_unique<ModelExporter>());
    return registry;
}

ExportRequest makeRequest(std::vector<AssetRef> assets, const std::filesystem::path& out, const std::string& format,
                          bool embed = false)
{
    ExportRequest request;
    request.assets = std::move(assets);
    request.options.outputDir = out;
    request.options.modelFormat = format;
    request.options.embedTextures = embed;
    // the documents are held against the whole record: the helper boxes kept
    request.options.helperBoxes = true;
    return request;
}

/// A square of two triangles standing in the XY plane, wound the way the
/// records wind them: clockwise seen from outside, which here is from +Z.
geometry::Mesh makeSquare()
{
    geometry::Mesh mesh;
    mesh.name = "square";
    const Vec3 corners[4] = {{0, 0, 0}, {2, 0, 0}, {2, 3, 0}, {0, 3, 0}};
    const Vec2 uvs[4] = {{0, 1}, {0.5f, 1}, {0.5f, 0.25f}, {0, 0.25f}};
    for (int i = 0; i < 4; ++i) {
        geometry::Vertex vertex;
        vertex.position = corners[i];
        vertex.normal = Vec3{0, 0, 1};
        vertex.uv = uvs[i];
        mesh.vertices.push_back(vertex);
    }
    mesh.indices = {0, 3, 2, 0, 2, 1};
    return mesh;
}

/// A mesh of more vertices than a u16 index can name, so that the writer has to
/// reach for the wide form. The strip is degenerate on purpose: only the count
/// matters here.
geometry::Mesh makeWideMesh(u32 vertices)
{
    geometry::Mesh mesh;
    mesh.name = "wide";
    mesh.vertices.reserve(vertices);
    for (u32 i = 0; i < vertices; ++i) {
        geometry::Vertex vertex;
        vertex.position = Vec3{static_cast<f32>(i % 91), static_cast<f32>(i % 37), static_cast<f32>(i % 13)};
        vertex.normal = Vec3{0, 1, 0};
        mesh.vertices.push_back(vertex);
    }
    for (u32 i = 0; i + 2 < vertices; i += 3) {
        mesh.indices.push_back(i);
        mesh.indices.push_back(i + 1);
        mesh.indices.push_back(i + 2);
    }
    return mesh;
}

/// One rigid mesh record of three vertices read back by the loader, with or
/// without the colour element in its declaration.
geometry::Mesh loadSyntheticMesh(bool color)
{
    test::MeshOptions options;
    options.skinned = false;
    options.matrices = 0;
    options.color = color;
    options.stride = static_cast<i32>(color ? test::kColoredRigidStride : test::kRigidStride);
    ListBuilder holder;
    holder.add(20, "[TEST]OBJ\\0");
    holder.add(21, "Holder");
    Result<container::Pack> pack = container::Pack::fromMemory(
        test::packOf({test::meshRecord(options), test::recordBytes({75, 0, 65, 0}, holder)}, "Colour Test"));
    REQUIRE(pack);
    Result<geometry::Mesh> mesh = geometry::GeometryLoader(*pack).loadMesh("[TEST]MESH\\1");
    REQUIRE(mesh);
    return std::move(*mesh);
}

/// The first primitive of the mesh named `name`, or null.
const thtest::GltfPrimitive* primitiveNamed(const thtest::GltfDocument& doc, const std::string& name)
{
    for (const thtest::GltfMesh& mesh : doc.meshes) {
        if (mesh.name == name && !mesh.primitives.empty()) {
            return &mesh.primitives[0];
        }
    }
    return nullptr;
}

/// The accessor behind an attribute of the first primitive of mesh `mesh`.
const json::Value& attributeAccessor(const thtest::GltfDocument& doc, size_t mesh, const char* attribute)
{
    const json::Value& primitive = doc.json.get("meshes").asArray()[mesh].get("primitives").asArray()[0];
    const long long index = primitive.get("attributes").get(attribute).asInt(-1);
    return doc.json.get("accessors").asArray()[static_cast<size_t>(index)];
}

GltfScene makeScene(geometry::Mesh mesh, std::string name = "one square")
{
    GltfScene scene;
    scene.name = std::move(name);
    GltfPart part;
    part.name = mesh.name;
    part.mesh = std::move(mesh);
    scene.parts.push_back(std::move(part));
    return scene;
}

/// Does the triangle, read counter clockwise, point the way its vertices say
/// it does? That is the one thing the winding of a glTF primitive has to get
/// right.
bool facesOutward(const thtest::GltfPrimitive& primitive, size_t triangle)
{
    const Vec3& a = primitive.positions[primitive.indices[triangle * 3]];
    const Vec3& b = primitive.positions[primitive.indices[triangle * 3 + 1]];
    const Vec3& c = primitive.positions[primitive.indices[triangle * 3 + 2]];
    const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z};
    const Vec3 v{c.x - a.x, c.y - a.y, c.z - a.z};
    const Vec3 cross{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    Vec3 mean;
    for (size_t k = 0; k < 3; ++k) {
        const Vec3& n = primitive.normals[primitive.indices[triangle * 3 + k]];
        mean.x += n.x / 3;
        mean.y += n.y / 3;
        mean.z += n.z / 3;
    }
    return cross.x * mean.x + cross.y * mean.y + cross.z * mean.z > 0;
}

/// A PNG read by the library that did not write it.
bool readablePng(const Bytes& file, int& width, int& height)
{
    int channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &width, &height, &channels, 4);
    const bool ok = pixels != nullptr;
    stbi_image_free(pixels);
    return ok;
}

/// Every model the catalog holds, in catalog order.
std::vector<AssetRef> modelsOf(const project::Catalog& catalog)
{
    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog.assets()) {
        if (asset.kind == AssetKind::Model) {
            assets.push_back(catalog.refOf(asset));
        }
    }
    return assets;
}

/// Triangles of a model record, counted straight off the mesh slots, so that
/// the document can be held against something the writer never touched.
size_t trianglesOf(const AssetRef& asset, const std::filesystem::path& root, project::PackCache& packs,
                   const project::ChunkIndex& index)
{
    const Result<std::shared_ptr<const container::Pack>> pack = packs.open(root / asset.file);
    if (!pack) {
        return 0;
    }
    const project::InstallationPacks source(index, packs);
    const geometry::GeometryLoader loader(**pack, &source);
    const Result<geometry::Model> model = loader.loadModel(asset.chunk);
    if (!model) {
        return 0;
    }
    size_t triangles = 0;
    for (const geometry::ModelMesh& slot : model->meshes) {
        triangles += slot.mesh ? slot.mesh->indices.size() / 3 : 0;
    }
    return triangles;
}

} // namespace

TEST_CASE("a written document comes back through a reader that never saw the writer", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_square");
    const geometry::Mesh source = makeSquare();
    const Result<GltfOutput> written = writeGltf(makeScene(source), dir / "square.gltf");
    REQUIRE(written);
    // the document and its buffer, nothing else: the scene names no picture
    CHECK(written->files.size() == 2);
    CHECK(std::filesystem::exists(dir / "square.gltf"));
    CHECK(std::filesystem::exists(dir / "square.bin"));

    const thtest::GltfDocument doc = thtest::readGltf(dir / "square.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.meshes.size() == 1);
    REQUIRE(doc.meshes[0].primitives.size() == 1);
    const thtest::GltfPrimitive& primitive = doc.meshes[0].primitives[0];
    CHECK(primitive.positions.size() == 4);
    CHECK(primitive.normals.size() == 4);
    CHECK(primitive.uvs.size() == 4);
    CHECK(primitive.indices.size() == 6);
    CHECK(primitive.shortIndices);

    // one node per slot under a root named after the model
    REQUIRE(doc.sceneNodes.size() == 1);
    const thtest::GltfNode& root = doc.nodes[static_cast<size_t>(doc.sceneNodes[0])];
    CHECK(root.name == "one square");
    CHECK(root.mesh == -1);
    REQUIRE(root.children.size() == 1);
    CHECK(doc.nodes[static_cast<size_t>(root.children[0])].name == "square");
    CHECK(doc.nodes[static_cast<size_t>(root.children[0])].mesh == 0);

    // game space is what glTF asks for, so a position goes out as it lies
    for (size_t i = 0; i < primitive.positions.size(); ++i) {
        INFO(i);
        CHECK(std::fabs(primitive.positions[i].x - source.vertices[i].position.x) < 1e-6f);
        CHECK(std::fabs(primitive.positions[i].y - source.vertices[i].position.y) < 1e-6f);
        CHECK(std::fabs(primitive.positions[i].z - source.vertices[i].position.z) < 1e-6f);
        CHECK(std::fabs(primitive.uvs[i].x - source.vertices[i].uv.x) < 1e-6f);
        CHECK(std::fabs(primitive.uvs[i].y - source.vertices[i].uv.y) < 1e-6f);
        CHECK(std::fabs(primitive.normals[i].z - 1.0f) < 1e-6f);
    }

    // the bounds the accessor declares are the bounds of what it holds
    REQUIRE(primitive.hasBounds);
    CHECK(primitive.min.x == 0.0f);
    CHECK(primitive.min.y == 0.0f);
    CHECK(primitive.min.z == 0.0f);
    CHECK(primitive.max.x == 2.0f);
    CHECK(primitive.max.y == 3.0f);
    CHECK(primitive.max.z == 0.0f);

    // and the triangles come out counter clockwise, which the records are not
    CHECK(facesOutward(primitive, 0));
    CHECK(facesOutward(primitive, 1));
    std::filesystem::remove_all(dir);
}

TEST_CASE("the records wind the other way round", "[model][export]")
{
    // the same square read straight out of the record: clockwise seen from the
    // side its normals point at, which is why the writer turns every triangle
    const geometry::Mesh mesh = makeSquare();
    const Vec3& a = mesh.vertices[mesh.indices[0]].position;
    const Vec3& b = mesh.vertices[mesh.indices[1]].position;
    const Vec3& c = mesh.vertices[mesh.indices[2]].position;
    const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z};
    const Vec3 v{c.x - a.x, c.y - a.y, c.z - a.z};
    CHECK(u.x * v.y - u.y * v.x < 0); // z of the cross product, against the +Z normal
}

TEST_CASE("a GLB carries the same document in one file", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_glb");
    GltfOptions options;
    options.binary = true;
    const Result<GltfOutput> written = writeGltf(makeScene(makeSquare()), dir / "square.glb", options);
    REQUIRE(written);
    REQUIRE(written->files.size() == 1);
    CHECK_FALSE(std::filesystem::exists(dir / "square.bin"));

    const Result<Bytes> raw = file::readAll(dir / "square.glb");
    REQUIRE(raw);
    REQUIRE(raw->size() > 20);
    const auto word = [&raw](size_t at) {
        return u32((*raw)[at]) | (u32((*raw)[at + 1]) << 8) | (u32((*raw)[at + 2]) << 16) | (u32((*raw)[at + 3]) << 24);
    };
    CHECK(word(0) == 0x46546C67u); // "glTF"
    CHECK(word(4) == 2u);
    CHECK(word(8) == raw->size());
    const u32 jsonLength = word(12);
    CHECK(word(16) == 0x4E4F534Au); // "JSON"
    CHECK(jsonLength % 4 == 0);
    const u32 binLength = word(20 + jsonLength);
    CHECK(word(24 + jsonLength) == 0x004E4942u); // "BIN\0"
    CHECK(binLength % 4 == 0);
    CHECK(12 + 8 + jsonLength + 8 + binLength == raw->size());

    const thtest::GltfDocument doc = thtest::readGltf(dir / "square.glb");
    INFO(doc.report());
    REQUIRE(doc.valid());
    CHECK(doc.binary);
    REQUIRE(doc.meshes.size() == 1);
    CHECK(doc.meshes[0].primitives[0].indices.size() == 6);
    CHECK(doc.triangleCount() == 2);
    std::filesystem::remove_all(dir);
}

TEST_CASE("a mesh too big for a short index gets the wide form", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_wide");
    const Result<GltfOutput> written = writeGltf(makeScene(makeWideMesh(70000), "wide"), dir / "wide.gltf");
    REQUIRE(written);
    const thtest::GltfDocument doc = thtest::readGltf(dir / "wide.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.meshes.size() == 1);
    CHECK_FALSE(doc.meshes[0].primitives[0].shortIndices);
    CHECK(doc.meshes[0].primitives[0].positions.size() == 70000);

    // and one vertex below the limit still fits the narrow one
    const Result<GltfOutput> narrow = writeGltf(makeScene(makeWideMesh(65536), "narrow"), dir / "narrow.gltf");
    REQUIRE(narrow);
    const thtest::GltfDocument small = thtest::readGltf(dir / "narrow.gltf");
    INFO(small.report());
    REQUIRE(small.valid());
    CHECK(small.meshes[0].primitives[0].shortIndices);
    std::filesystem::remove_all(dir);
}

TEST_CASE("a declared colour element goes out as COLOR_0 in red, green, blue order", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_colours");
    const geometry::Mesh coloured = loadSyntheticMesh(true);
    REQUIRE(coloured.hasVertexColors());
    REQUIRE(coloured.vertices.size() == 3);
    REQUIRE(writeGltf(makeScene(coloured, "coloured"), dir / "coloured.gltf"));

    const thtest::GltfDocument doc = thtest::readGltf(dir / "coloured.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.meshes.size() == 1);
    const thtest::GltfPrimitive& primitive = doc.meshes[0].primitives[0];
    REQUIRE(primitive.hasColors);
    REQUIRE(primitive.colors.size() == 3);
    // the file lays blue, green, red, alpha; glTF wants red first
    for (size_t i = 0; i < 3; ++i) {
        INFO(i);
        const auto vertex = static_cast<i32>(i);
        CHECK(primitive.colors[i][0] == test::vertexColorByte(vertex, 2));
        CHECK(primitive.colors[i][1] == test::vertexColorByte(vertex, 1));
        CHECK(primitive.colors[i][2] == test::vertexColorByte(vertex, 0));
        CHECK(primitive.colors[i][3] == 255);
    }
    CHECK(primitive.colors[1] == std::array<u8, 4>{32, 22, 12, 255});
    // a slot without a material keeps the alpha out, and an alpha of 255
    // throughout needs no attribute of its own
    const json::Value& accessor = attributeAccessor(doc, 0, "COLOR_0");
    CHECK(accessor.get("componentType").asInt(0) == 5121);
    CHECK(accessor.get("type").asString() == "VEC3");
    CHECK(accessor.get("normalized").asBool(false));
    const json::Value& view =
        doc.json.get("bufferViews").asArray()[static_cast<size_t>(accessor.get("bufferView").asInt(-1))];
    CHECK(view.get("byteStride").asInt(0) == 4);
    CHECK(primitive.colorComponents == 3);
    CHECK_FALSE(primitive.hasVertexAlpha);

    // a declaration without the element, and a mesh built in memory with no
    // declaration at all: both read white and write no attribute
    const geometry::Mesh plain = loadSyntheticMesh(false);
    REQUIRE_FALSE(plain.hasVertexColors());
    REQUIRE(writeGltf(makeScene(plain, "plain"), dir / "plain.gltf"));
    REQUIRE(writeGltf(makeScene(makeSquare()), dir / "square.gltf"));
    for (const char* name : {"plain.gltf", "square.gltf"}) {
        INFO(name);
        const thtest::GltfDocument other = thtest::readGltf(dir / name);
        INFO(other.report());
        REQUIRE(other.valid());
        REQUIRE(other.meshes.size() == 1);
        CHECK_FALSE(other.meshes[0].primitives[0].hasColors);
        CHECK_FALSE(
            other.json.get("meshes").asArray()[0].get("primitives").asArray()[0].get("attributes").has("COLOR_0"));
    }
    std::filesystem::remove_all(dir);
}

namespace {

/// The stored alpha of a slot whose class draws with the material alpha: out
/// of COLOR_0, which goes out as VEC3, and beside it as _VERTEX_ALPHA, an
/// attribute of the tool's own and so floats, the stored byte over 255, which
/// a reader takes whatever it makes of the name.
void checkAlphaApart(const thtest::GltfDocument& doc, const std::array<u8, 3>& alphas)
{
    const thtest::GltfPrimitive& primitive = doc.meshes[0].primitives[0];
    CHECK(attributeAccessor(doc, 0, "COLOR_0").get("type").asString() == "VEC3");
    CHECK(primitive.colorComponents == 3);
    for (size_t i = 0; i < 3; ++i) {
        CHECK(primitive.colors[i][3] == 255);
    }
    REQUIRE(primitive.hasVertexAlpha);
    CHECK(primitive.vertexAlpha == std::vector<u8>(alphas.begin(), alphas.end()));
    const json::Value& accessor = attributeAccessor(doc, 0, "_VERTEX_ALPHA");
    CHECK(accessor.get("componentType").asInt(0) == 5126);
    CHECK(accessor.get("type").asString() == "SCALAR");
    CHECK_FALSE(accessor.has("normalized"));
    const std::vector<f32>& written = primitive.toolAttributes.at("_VERTEX_ALPHA");
    REQUIRE(written.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        CHECK(written[i] == static_cast<f32>(alphas[i]) / 255.0f);
    }
}

} // namespace

TEST_CASE("the alpha of the vertex colour rides COLOR_0 only where the class draws with it", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_vertex_alpha");
    geometry::Mesh coloured = loadSyntheticMesh(true);
    REQUIRE(coloured.vertices.size() == 3);
    const std::array<u8, 3> alphas{255, 100, 0};
    for (size_t i = 0; i < 3; ++i) {
        coloured.vertices[i].color = (coloured.vertices[i].color & 0x00FFFFFFu) | (u32(alphas[i]) << 24);
    }

    for (const bool vertexAlpha : {false, true}) {
        INFO(vertexAlpha);
        GltfScene scene = makeScene(coloured, "alpha");
        GltfMaterial material;
        material.name = "cut";
        material.alphaMode = GltfAlphaMode::Mask;
        material.vertexAlpha = vertexAlpha;
        scene.materials.push_back(material);
        scene.parts[0].material = 0;
        const std::filesystem::path path = dir / (vertexAlpha ? "vertex.gltf" : "material.gltf");
        REQUIRE(writeGltf(scene, path));

        const thtest::GltfDocument doc = thtest::readGltf(path);
        INFO(doc.report());
        REQUIRE(doc.valid());
        const thtest::GltfPrimitive& primitive = doc.meshes[0].primitives[0];
        REQUIRE(primitive.colors.size() == 3);
        const json::Value& attributes =
            doc.json.get("meshes").asArray()[0].get("primitives").asArray()[0].get("attributes");
        for (size_t i = 0; i < 3; ++i) {
            INFO(i);
            const auto vertex = static_cast<i32>(i);
            CHECK(primitive.colors[i][0] == test::vertexColorByte(vertex, 2));
            CHECK(primitive.colors[i][1] == test::vertexColorByte(vertex, 1));
            CHECK(primitive.colors[i][2] == test::vertexColorByte(vertex, 0));
        }
        if (vertexAlpha) {
            // the class lets the alpha through: COLOR_0 holds it, nothing else does
            CHECK(attributeAccessor(doc, 0, "COLOR_0").get("type").asString() == "VEC4");
            CHECK(primitive.colorComponents == 4);
            for (size_t i = 0; i < 3; ++i) {
                CHECK(primitive.colors[i][3] == alphas[i]);
            }
            CHECK_FALSE(attributes.has("_VERTEX_ALPHA"));
        } else {
            // the material alpha is what the game draws with, so a viewer
            // multiplies none of the stored alpha in, which travels apart
            checkAlphaApart(doc, alphas);
        }
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("materials carry the maps and say how their alpha reads", "[model][export]")
{
    if (!image::pngWriterAvailable()) {
        SKIP("this build carries no PNG writer");
    }
    const std::filesystem::path dir = scratchFolder("th_gltf_materials");

    auto picture = std::make_shared<image::Image>();
    picture->name = "colour";
    picture->format = image::PixelFormat::Rgba8;
    picture->width = 2;
    picture->height = 2;
    picture->levels.push_back(image::MipLevel{2, 2, Bytes(16, 200)});

    GltfScene scene = makeScene(makeSquare(), "painted");
    scene.textures.push_back(GltfTexture{.chunk = "[NS]TX\\1", .name = "colour", .image = picture});
    scene.textures.push_back(GltfTexture{.chunk = "[NS]TX\\2", .name = "bumps", .image = picture});
    GltfMaterial material;
    material.name = "paint";
    material.baseColorTexture = 0;
    material.normalTexture = 1;
    material.alphaMode = GltfAlphaMode::Mask;
    material.alphaCutoff = 0.5f;
    scene.materials.push_back(material);
    GltfMaterial second;
    second.name = "glass";
    second.baseColorTexture = 0;
    second.alphaMode = GltfAlphaMode::Blend;
    scene.materials.push_back(second);
    scene.parts[0].material = 0;

    SECTION("as files beside the document")
    {
        const Result<GltfOutput> written = writeGltf(scene, dir / "painted.gltf");
        REQUIRE(written);
        // the document, its buffer and one file per picture record
        CHECK(written->files.size() == 4);
        const thtest::GltfDocument doc = thtest::readGltf(dir / "painted.gltf");
        INFO(doc.report());
        REQUIRE(doc.valid());
        REQUIRE(doc.images.size() == 2);
        CHECK_FALSE(doc.images[0].embedded);
        CHECK(doc.images[0].name == "colour");
        int width = 0;
        int height = 0;
        CHECK(readablePng(doc.images[0].bytes, width, height));
        CHECK(width == 2);
        CHECK(height == 2);

        REQUIRE(doc.materials.size() == 2);
        CHECK(doc.materials[0].name == "paint");
        CHECK(doc.materials[0].baseColorTexture == 0);
        CHECK(doc.materials[0].normalTexture == 1);
        CHECK(doc.materials[0].alphaMode == "MASK");
        CHECK(doc.materials[0].alphaCutoff == 0.5);
        CHECK(doc.materials[0].metallic == 0);
        CHECK(doc.materials[0].roughness == 1);
        CHECK(doc.materials[0].doubleSided);
        CHECK(doc.materials[1].alphaMode == "BLEND");
        CHECK(doc.materials[1].normalTexture == -1);
        CHECK(doc.meshes[0].primitives[0].material == 0);

        // and a second model written into the same folder finds the pictures
        // there and leaves them alone
        const Result<GltfOutput> again = writeGltf(scene, dir / "painted_again.gltf");
        REQUIRE(again);
        CHECK(again->files.size() == 2);
        const thtest::GltfDocument twin = thtest::readGltf(dir / "painted_again.gltf");
        INFO(twin.report());
        CHECK(twin.valid());
        CHECK(twin.images.size() == 2);
    }

    SECTION("or inside a .glb")
    {
        GltfOptions options;
        options.binary = true;
        options.embedTextures = true;
        const Result<GltfOutput> written = writeGltf(scene, dir / "painted.glb", options);
        REQUIRE(written);
        CHECK(written->files.size() == 1);
        const thtest::GltfDocument doc = thtest::readGltf(dir / "painted.glb");
        INFO(doc.report());
        REQUIRE(doc.valid());
        REQUIRE(doc.images.size() == 2);
        CHECK(doc.images[0].embedded);
        int width = 0;
        int height = 0;
        CHECK(readablePng(doc.images[0].bytes, width, height));
        CHECK(width == 2);
    }

    SECTION("or inside a .gltf as a data uri")
    {
        GltfOptions options;
        options.embedTextures = true;
        const Result<GltfOutput> written = writeGltf(scene, dir / "painted_uri.gltf", options);
        REQUIRE(written);
        CHECK(written->files.size() == 2); // the document and its buffer
        const thtest::GltfDocument doc = thtest::readGltf(dir / "painted_uri.gltf");
        INFO(doc.report());
        REQUIRE(doc.valid());
        REQUIRE(doc.images.size() == 2);
        CHECK(doc.images[0].embedded);
        int width = 0;
        int height = 0;
        CHECK(readablePng(doc.images[0].bytes, width, height));
        CHECK(width == 2);
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("a slot with nothing in it keeps its node and says so", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_empty");
    GltfScene scene = makeScene(makeSquare(), "half empty");
    GltfPart missing;
    missing.name = "no mesh here";
    scene.parts.push_back(std::move(missing));
    const Result<GltfOutput> written = writeGltf(scene, dir / "half.gltf");
    REQUIRE(written);
    CHECK(written->warnings.size() == 1);
    const thtest::GltfDocument doc = thtest::readGltf(dir / "half.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    CHECK(doc.meshes.size() == 1);
    CHECK(doc.nodes.size() == 3); // two slots and the root
    const int bare = doc.findNode("no mesh here");
    REQUIRE(bare >= 0);
    CHECK(doc.nodes[static_cast<size_t>(bare)].mesh == -1);
    std::filesystem::remove_all(dir);
}

TEST_CASE("the model exporter takes the models and the raw one lets them go", "[model][export]")
{
    const ModelExporter exporter;
    CHECK(exporter.accepts(AssetKind::Model));
    CHECK_FALSE(exporter.accepts(AssetKind::Mesh));
    CHECK_FALSE(exporter.accepts(AssetKind::Material));
    CHECK_FALSE(exporter.accepts(AssetKind::Texture));

    const RawExporter raw;
    CHECK_FALSE(raw.accepts(AssetKind::Model));
    // a mesh has neither the palette nor the material that only a model names,
    // and a material is nothing a scene format holds on its own, so both keep
    // the record dump
    CHECK(raw.accepts(AssetKind::Mesh));
    CHECK(raw.accepts(AssetKind::Material));

    const ExporterRegistry shipped = defaultExporters();
    const std::vector<IExporter*> forModel = shipped.exportersFor(AssetKind::Model);
    REQUIRE(forModel.size() == 1);
    CHECK(forModel[0]->name() == "model");
    CHECK(shipped.exportersFor(AssetKind::Mesh).size() == 1);
    CHECK(shipped.exportersFor(AssetKind::Mesh)[0]->name() == "raw");
}

TEST_CASE("a format nobody writes is refused", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_format");
    ModelExporter exporter;
    ExportTarget target;
    target.directory = dir;
    target.baseName = "thing";
    ExportOptions options;
    options.modelFormat = "fbx";
    const ExportContext context;
    const CancelToken idle;
    AssetRef asset;
    asset.kind = AssetKind::Model;
    asset.chunk = "[NS]OBJ\\1";
    const Result<ExportOutput> output = exporter.run(asset, target, options, context, kQuiet, idle);
    REQUIRE_FALSE(output);
    CHECK(output.error().message.find("unknown model format") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("the statue and the beetle come out as documents a reader takes", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.kind == AssetKind::Model && (asset.chunk == kStatue || asset.chunk == kBeetle)) {
            assets.push_back(catalog->refOf(asset));
        }
    }
    REQUIRE(assets.size() == 2);

    const std::filesystem::path out = scratchFolder("th_model_export_named");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "gltf"), registry, context);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 2);

    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        REQUIRE(entry.status == ExportStatus::Ok);
        std::filesystem::path document;
        for (const std::string& name : entry.files) {
            if (file::extension(file::fromUtf8(name)) == "gltf") {
                document = out / file::fromUtf8(name);
            }
        }
        REQUIRE_FALSE(document.empty());
        const thtest::GltfDocument doc = thtest::readGltf(document);
        INFO(doc.report());
        REQUIRE(doc.valid());
        REQUIRE(doc.sceneNodes.size() == 1);
        const thtest::GltfNode& rootNode = doc.nodes[static_cast<size_t>(doc.sceneNodes[0])];

        if (entry.asset.chunk == kStatue) {
            CHECK(rootNode.name == "LargeStatue_01");
            // two slots and nothing else under the root: the record carries no skeleton
            CHECK(rootNode.children.size() == 2);
            CHECK(doc.skins.empty());
            CHECK(doc.animations.empty());
            CHECK(doc.triangleCount() == 2906 + 12);
            REQUIRE(doc.materials.size() == 1);
            CHECK(doc.materials[0].baseColorTexture >= 0);
            CHECK(doc.materials[0].normalTexture >= 0);
            // it stands upright: eight units of Y against two of X
            const thtest::GltfPrimitive& body = doc.meshes[0].primitives[0];
            CHECK(body.max.y > 8.0f);
            CHECK(body.max.y - body.min.y > 3 * (body.max.x - body.min.x));
        } else {
            CHECK(rootNode.name == "Green_Beetle");
            CHECK(doc.triangleCount() == 2500 + 144);
            // the one root of the skeleton and the two slots hang under the
            // model root; both slots ride a palette with bind matrices, so
            // both carry a skin, and the one clip the record names comes along
            CHECK(rootNode.children.size() == 3);
            CHECK(doc.nodes.size() == 2 + 43 + 1);
            CHECK(doc.skins.size() == 2);
            REQUIRE(doc.animations.size() == 1);
            CHECK(doc.animations[0].name == "Run");
            CHECK(doc.animations[0].channels.size() == 39 * 2);
            CHECK(entry.warnings.empty());
            // the rest pose stands the beetle on the ground and turns it at
            // the viewer: the eyes sit toward +Z, the front of a glTF asset.
            // The stored vertices lie in skin space and only the skin brings
            // them into game space, so the check goes through the pose
            const int eye = doc.findNode("EYE");
            REQUIRE(eye >= 0);
            const std::vector<Vec3> eyes = thtest::worldPositions(doc, eye, thtest::globalTransforms(doc, -1, 0));
            REQUIRE(eyes.size() == 82);
            f32 lowestY = eyes[0].y;
            f32 lowestZ = eyes[0].z;
            for (const Vec3& p : eyes) {
                lowestY = std::min(lowestY, p.y);
                lowestZ = std::min(lowestZ, p.z);
            }
            CHECK(lowestZ > 0.0f);
            CHECK(lowestY > 0.0f);
        }

        // every picture beside the document opens in a reader of its own
        size_t pictures = 0;
        for (const thtest::GltfImage& picture : doc.images) {
            int width = 0;
            int height = 0;
            INFO(picture.uri);
            CHECK(readablePng(picture.bytes, width, height));
            CHECK(width > 0);
            CHECK(height > 0);
            ++pictures;
        }
        CHECK(pictures >= 1);

        // and the triangles are the ones the record holds, counted by hand
        for (const thtest::GltfMesh& mesh : doc.meshes) {
            for (const thtest::GltfPrimitive& primitive : mesh.primitives) {
                REQUIRE(primitive.hasNormals);
                size_t outward = 0;
                for (size_t t = 0; t < primitive.indices.size() / 3; ++t) {
                    outward += facesOutward(primitive, t) ? 1 : 0;
                }
                // a handful of triangles of the game are degenerate and their
                // cross product says nothing, so this is a share, not a count
                CHECK(outward * 100 >= primitive.indices.size() / 3 * 95);
            }
        }
    }
    std::filesystem::remove_all(out);
}

/// The family of a pack: the first word of its file name in lower case
/// (Character, Env, Props, Structures, CS, Exp, System and the rest). The
/// families are the corners of the installation a sample has to reach.
std::string packFamily(const std::filesystem::path& file)
{
    std::string family;
    for (const char c : file::toUtf8(file.stem())) {
        if (c == ' ' || c == '_' || c == '-' || c == '[') {
            break;
        }
        family += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return family;
}

/// A sample spread over the families of packs rather than taken off the front
/// of the list: round by round one model out of every family, the packs of a
/// family taking turns, until `wanted` are picked. The two named records are
/// in whatever the spread picks. `families` reports how many the list holds.
std::vector<AssetRef> familySample(const std::vector<AssetRef>& all, size_t wanted, size_t& families)
{
    std::vector<AssetRef> assets;
    std::map<std::string, std::vector<AssetRef>> byPack;
    for (const AssetRef& asset : all) {
        if (asset.chunk == kStatue || asset.chunk == kBeetle) {
            assets.push_back(asset);
        } else {
            byPack[file::toUtf8(asset.file)].push_back(asset);
        }
    }
    std::map<std::string, std::vector<const std::vector<AssetRef>*>> packsOf;
    for (const auto& [pack, entries] : byPack) {
        packsOf[packFamily(file::fromUtf8(pack))].push_back(&entries);
    }
    // the models of a family in the order the sample takes them: the first
    // of every pack, then the second of every pack, and so on
    std::map<std::string, std::vector<AssetRef>> byFamily;
    for (const auto& [family, packs] : packsOf) {
        std::vector<AssetRef>& order = byFamily[family];
        for (size_t round = 0;; ++round) {
            bool any = false;
            for (const std::vector<AssetRef>* entries : packs) {
                if (round < entries->size()) {
                    order.push_back((*entries)[round]);
                    any = true;
                }
            }
            if (!any) {
                break;
            }
        }
    }
    families = byFamily.size();
    for (size_t round = 0; assets.size() < wanted; ++round) {
        bool any = false;
        for (const auto& [family, order] : byFamily) {
            if (round < order.size() && assets.size() < wanted) {
                assets.push_back(order[round]);
                any = true;
            }
        }
        if (!any) {
            break;
        }
    }
    return assets;
}

namespace {

/// FNV-1a over bytes: enough to tell a written document from the one an
/// earlier build wrote for the same record.
u64 fnvHash(std::string_view bytes)
{
    u64 hash = 0xcbf29ce484222325ull;
    for (const char byte : bytes) {
        hash = (hash ^ static_cast<u8>(byte)) * 0x100000001b3ull;
    }
    return hash;
}

u64 fileHash(const std::filesystem::path& path)
{
    const Result<Bytes> bytes = file::readAll(path);
    REQUIRE(bytes);
    return fnvHash(asText(*bytes));
}

/// The hash of a .gltf with the version its generator names spelled as the
/// build that wrote the reference documents spelled it, so that a new version
/// alone does not change it.
u64 gltfHash(const std::filesystem::path& path)
{
    const Result<Bytes> bytes = file::readAll(path);
    REQUIRE(bytes);
    std::string text(asText(*bytes));
    const std::string generator = std::string(kProductName) + " " + kVersionString;
    const std::size_t at = text.find(generator);
    REQUIRE(at != std::string::npos);
    text.replace(at, generator.size(), "TowerHeart 0.1.0");
    return fnvHash(text);
}

/// The .gltf an entry of the report wrote, empty when it wrote none.
std::filesystem::path gltfOf(const ExportEntry& entry, const std::filesystem::path& out)
{
    for (const std::string& name : entry.files) {
        if (file::extension(file::fromUtf8(name)) == "gltf") {
            return out / file::fromUtf8(name);
        }
    }
    return {};
}

/// Red, green, blue and alpha of a stored colour word, which holds the file
/// bytes blue, green, red, alpha.
std::array<u8, 4> rgbaOf(u32 word)
{
    return {static_cast<u8>(word >> 16), static_cast<u8>(word >> 8), static_cast<u8>(word),
            static_cast<u8>(word >> 24)};
}

/// A slot of a class whose colour is a tint, against the record: COLOR_0 the
/// stored red, green and blue, and an alpha other than 255 beside it.
void checkTintColours(const thtest::GltfPrimitive& primitive, const geometry::Mesh& mesh)
{
    REQUIRE(primitive.colors.size() == mesh.vertices.size());
    CHECK(primitive.colorComponents == 3);
    const bool translucent = std::any_of(mesh.vertices.begin(), mesh.vertices.end(),
                                         [](const geometry::Vertex& v) { return (v.color >> 24) != 255; });
    REQUIRE(primitive.hasVertexAlpha == translucent);
    size_t mismatched = 0;
    for (size_t i = 0; i < primitive.colors.size(); ++i) {
        std::array<u8, 4> stored = rgbaOf(mesh.vertices[i].color);
        const u8 alpha = translucent ? primitive.vertexAlpha[i] : u8{255};
        mismatched += alpha == stored[3] ? 0 : 1;
        stored[3] = 255;
        mismatched += primitive.colors[i] == stored ? 0 : 1;
    }
    CHECK(mismatched == 0);
    CHECK(primitive.toolAttributes.count("_WIND_FLUTTER") == 0);
}

/// A slot of a wind or tree class, against the record: COLOR_0 the red alone
/// as a grey, the light the program multiplies in; the green and the blue the
/// weights of the flutter and the bend, the byte over 255; the alpha the pulse
/// weight on the vertex lit wind class and apart where it is not opaque on the
/// other two.
void checkWindColours(const thtest::GltfPrimitive& primitive, const geometry::Mesh& mesh, bool pulse)
{
    REQUIRE(primitive.colors.size() == mesh.vertices.size());
    CHECK(primitive.colorComponents == 3);
    const auto weight = [&](const char* name) -> const std::vector<f32>& {
        REQUIRE(primitive.toolAttributes.count(name) == 1);
        return primitive.toolAttributes.at(name);
    };
    const std::vector<f32>& flutter = weight("_WIND_FLUTTER");
    const std::vector<f32>& bend = weight("_WIND_BEND");
    const std::vector<f32>* pushed = pulse ? &weight("_WIND_PULSE") : nullptr;
    CHECK(primitive.toolAttributes.count("_WIND_PULSE") == (pulse ? 1u : 0u));
    CHECK_FALSE((pulse && primitive.hasVertexAlpha));
    size_t mismatched = 0;
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const std::array<u8, 4> stored = rgbaOf(mesh.vertices[i].color);
        mismatched += primitive.colors[i] == std::array<u8, 4>{stored[0], stored[0], stored[0], 255} ? 0 : 1;
        mismatched += flutter[i] == static_cast<f32>(stored[1]) / 255.0f ? 0 : 1;
        mismatched += bend[i] == static_cast<f32>(stored[2]) / 255.0f ? 0 : 1;
        if (pushed != nullptr) {
            mismatched += (*pushed)[i] == static_cast<f32>(stored[3]) / 255.0f ? 0 : 1;
        } else if (primitive.hasVertexAlpha) {
            mismatched += primitive.vertexAlpha[i] == stored[3] ? 0 : 1;
        }
    }
    CHECK(mismatched == 0);
}

/// The extras of the material a primitive names.
json::Value materialExtrasOf(const thtest::GltfDocument& doc, const thtest::GltfPrimitive& primitive)
{
    REQUIRE(primitive.material >= 0);
    return doc.json.get("materials").asArray()[static_cast<size_t>(primitive.material)].get("extras");
}

/// The pedestal: the rocks ride the palette and declare no colour; the stone
/// is shaded by its colours, a quarter of them black, and the collision slot
/// is black throughout.
void checkPedestal(const thtest::GltfDocument& doc, const geometry::Model& model)
{
    for (const geometry::ModelMesh& slot : model.meshes) {
        REQUIRE(slot.mesh);
        INFO(slot.mesh->name);
        const thtest::GltfPrimitive* primitive = primitiveNamed(doc, slot.mesh->name);
        REQUIRE(primitive != nullptr);
        REQUIRE(primitive->hasColors == slot.mesh->hasVertexColors());
        if (primitive->hasColors) {
            checkTintColours(*primitive, *slot.mesh);
        }
    }
    const thtest::GltfPrimitive* stone = primitiveNamed(doc, "Pedestal03_lambert6");
    REQUIRE(stone->colors.size() == 6760);
    CHECK(std::count(stone->colors.begin(), stone->colors.end(), std::array<u8, 4>{0, 0, 0, 255}) == 1705);
    CHECK(stone->colors[0] == std::array<u8, 4>{198, 198, 198, 255});
    CHECK_FALSE(primitiveNamed(doc, "TopRocks_Mesh1")->hasColors);
    const json::Value extras = materialExtrasOf(doc, *stone);
    CHECK(extras.get("materialType").asString() == "Default Per Pixel Lighting");
    CHECK(extras.get("vertexColorUse").asString() == "tint");
    CHECK(extras.get("vertexAlpha").asString() == "material");
    CHECK_FALSE(extras.has("vertexAttributes"));
}

/// The oak: every part coloured, none of them by colour. The branches are
/// Wind Vertex Lighting, the trunk Wind Per Pixel Lighting, the crown Tree; on
/// the two wind parts the green is the weight and the alpha repeats it.
void checkOak(const thtest::GltfDocument& doc, const geometry::Model& model)
{
    for (const geometry::ModelMesh& slot : model.meshes) {
        REQUIRE(slot.mesh);
        INFO(slot.mesh->name);
        const thtest::GltfPrimitive* primitive = primitiveNamed(doc, slot.mesh->name);
        REQUIRE(primitive != nullptr);
        REQUIRE(primitive->hasColors);
        const json::Value extras = materialExtrasOf(doc, *primitive);
        const bool branch = slot.mesh->name == "D0_Oak_Branch";
        CHECK(extras.get("vertexColorUse").asString() == "lightOnly");
        CHECK(extras.get("vertexAttributes").get("COLOR_0").get("use").asString() == "light");
        CHECK(extras.get("vertexAttributes").get("_WIND_FLUTTER").get("byte").asString() == "green");
        CHECK(extras.get("vertexAttributes").get("_WIND_BEND").get("byte").asString() == "blue");
        CHECK(extras.get("vertexAttributes").has("_WIND_PULSE") == branch);
        checkWindColours(*primitive, *slot.mesh, branch);
    }
    const auto meanOf = [&](const char* mesh, const char* attribute) {
        const std::vector<f32>& values = primitiveNamed(doc, mesh)->toolAttributes.at(attribute);
        return std::accumulate(values.begin(), values.end(), 0.0) * 255.0 / static_cast<double>(values.size());
    };
    // the weight averages 83.7 on the branches and 29.5 on the trunk, and
    // the branches are lit in full
    CHECK(meanOf("D0_Oak_Branch", "_WIND_FLUTTER") == Catch::Approx(83.73).margin(0.01));
    CHECK(meanOf("D0_Oak_Trunk", "_WIND_FLUTTER") == Catch::Approx(29.45).margin(0.01));
    CHECK(primitiveNamed(doc, "D0_Oak_Branch")->colors[0] == std::array<u8, 4>{255, 255, 255, 255});
    CHECK(primitiveNamed(doc, "D0_Oak_Branch")->toolAttributes.at("_WIND_PULSE")[0] == 51.0f / 255.0f);
    const json::Value leaves = materialExtrasOf(doc, *primitiveNamed(doc, "D0_Oak_Trunk_PARTICLE"));
    CHECK(leaves.get("vertexAttributes").get("_VERTEX_ALPHA").get("use").asString() == "unread");
}

} // namespace

TEST_CASE("the vertex colour goes out by what the program of the class makes of each byte", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    // the pedestal stands in three packs and the waterfall in two
    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog->assets()) {
        const AssetRef ref = catalog->refOf(asset);
        const std::string pack = file::toUtf8(ref.file.filename());
        if (asset.kind == AssetKind::Model &&
            ((asset.chunk == kPedestal && pack == "Env Elf - Green Minion Cave.prp") ||
             (asset.chunk == kOak && pack == "Env Halfling.prp") ||
             (asset.chunk == kWaterfall && pack == "Waterfall.prp"))) {
            assets.push_back(ref);
        }
    }
    REQUIRE(assets.size() == 3);
    const std::filesystem::path out = scratchFolder("th_model_export_colours");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "gltf"), registry, context);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 3);
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        const std::filesystem::path document = gltfOf(entry, out);
        REQUIRE_FALSE(document.empty());
        const thtest::GltfDocument doc = thtest::readGltf(document);
        INFO(doc.report());
        REQUIRE(doc.valid());
        Result<container::Pack> pack = container::Pack::open(root / entry.asset.file);
        REQUIRE(pack);
        const Result<geometry::Model> model = geometry::GeometryLoader(*pack).loadModel(entry.asset.chunk);
        REQUIRE(model);
        // a class whose colour is a tint writes the documents of the build
        // before the wind classes were told apart, byte for byte
        std::filesystem::path binary = document;
        binary.replace_extension(".bin");
        if (entry.asset.chunk == kPedestal) {
            checkPedestal(doc, *model);
            CHECK(gltfHash(document) == 0x75496a83d4599b88ull);
            CHECK(fileHash(binary) == 0x8663a3ad8d32792full);
        } else if (entry.asset.chunk == kWaterfall) {
            CHECK(gltfHash(document) == 0x35975cc90c772a14ull);
            CHECK(fileHash(binary) == 0x1f38c63912e64ff3ull);
        } else {
            checkOak(doc, *model);
        }
    }
    std::filesystem::remove_all(out);
}

namespace {

/// The mean of the stored red of a mesh, the byte of the record.
double meanRed(const geometry::Mesh& mesh)
{
    double sum = 0.0;
    for (const geometry::Vertex& vertex : mesh.vertices) {
        sum += static_cast<double>((vertex.color >> 16) & 0xFFu);
    }
    return mesh.vertices.empty() ? 0.0 : sum / static_cast<double>(mesh.vertices.size());
}

/// The coloured parts of a written model: a Fill part without COLOR_0, its
/// alpha opaque as on every Fill record, every other part as the records
/// colour it. The stored red of each Fill part by its name.
std::map<std::string, double> checkFillParts(const thtest::GltfDocument& doc, const geometry::Model& model)
{
    std::map<std::string, double> fills;
    for (const geometry::ModelMesh& slot : model.meshes) {
        REQUIRE(slot.mesh);
        INFO(slot.mesh->name);
        const thtest::GltfPrimitive* primitive = primitiveNamed(doc, slot.mesh->name);
        REQUIRE(primitive != nullptr);
        REQUIRE(slot.mesh->hasVertexColors());
        if (materialExtrasOf(doc, *primitive).get("materialType").asString() == "Fill") {
            CHECK_FALSE(primitive->hasColors);
            CHECK_FALSE(primitive->hasVertexAlpha);
            fills[slot.mesh->name] = meanRed(*slot.mesh);
        } else {
            CHECK(primitive->hasColors);
            checkTintColours(*primitive, *slot.mesh);
        }
    }
    return fills;
}

} // namespace

TEST_CASE("a Fill part writes no COLOR_0 and the other parts of its model keep theirs", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    // the light ray of the tower: two Fill parts, a white fill over a grey
    // stored colour; the end block of the halfling dungeon: one Fill part of
    // nine, stored grey
    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog->assets()) {
        const AssetRef ref = catalog->refOf(asset);
        const std::filesystem::path pack = ref.file.filename();
        if (asset.kind == AssetKind::Model && ((asset.chunk == kLightRay && pack == "Structures Tower.prp") ||
                                               (asset.chunk == kEndBlock && pack == "Structures Halfling Set.prp"))) {
            assets.push_back(ref);
        }
    }
    REQUIRE(assets.size() == 2);
    const std::filesystem::path out = scratchFolder("th_model_export_fill");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "gltf"), registry, context);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 2);
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        const thtest::GltfDocument doc = thtest::readGltf(gltfOf(entry, out));
        INFO(doc.report());
        REQUIRE(doc.valid());
        Result<container::Pack> pack = container::Pack::open(root / entry.asset.file);
        REQUIRE(pack);
        const Result<geometry::Model> model = geometry::GeometryLoader(*pack).loadModel(entry.asset.chunk);
        REQUIRE(model);
        const std::map<std::string, double> fills = checkFillParts(doc, *model);
        if (entry.asset.chunk == kLightRay) {
            REQUIRE(fills.size() == 2);
            CHECK(fills.at("_102_NEW_Teleportation_LightRay_102_TWR_MAT_White") == Catch::Approx(214.8).margin(0.05));
            CHECK(fills.at("_102_NEW_Teleportation_LightRay_102_TWR_MAT_Rays") == Catch::Approx(233.2).margin(0.05));
        } else {
            REQUIRE(fills.size() == 1);
            CHECK(fills.at("Halfling_EndBlock_L1_Mat_black") == Catch::Approx(100.2).margin(0.05));
            CHECK(model->meshes.size() == 9);
        }
    }
    std::filesystem::remove_all(out);
}

namespace {

/// Where the cards of a sheet have to lie, worked out from the record apart
/// from the exporter: per vertex its corner and the way its card faces. A
/// card looks away from the upright line through the middle of the box of the
/// anchors, level towards its anchor (towards +Z on the line), tipped back by
/// 30 degrees; up is the sky in its plane, right = up x back, and a corner is
/// the anchor plus the stored offset, x along right, z along up, y along back.
struct CardLayout
{
    std::vector<Vec3> corners;
    std::vector<Vec3> backs;
};

using Vec3d = std::array<double, 3>;

Vec3d crossOf(const Vec3d& a, const Vec3d& b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

CardLayout layoutOf(const geometry::Mesh& sheet)
{
    REQUIRE(sheet.spriteAnchors.size() == sheet.vertices.size());
    Vec3d lo{1e30, 1e30, 1e30};
    Vec3d hi{-1e30, -1e30, -1e30};
    for (const Vec3& a : sheet.spriteAnchors) {
        lo = {std::min(lo[0], double(a.x)), std::min(lo[1], double(a.y)), std::min(lo[2], double(a.z))};
        hi = {std::max(hi[0], double(a.x)), std::max(hi[1], double(a.y)), std::max(hi[2], double(a.z))};
    }
    const double tip = 30.0 * 3.14159265358979 / 180.0;
    CardLayout out;
    for (size_t i = 0; i < sheet.vertices.size(); ++i) {
        const Vec3& a = sheet.spriteAnchors[i];
        const Vec3& o = sheet.vertices[i].position;
        Vec3d level{a.x - (lo[0] + hi[0]) / 2.0, 0.0, a.z - (lo[2] + hi[2]) / 2.0};
        const double reach = std::hypot(level[0], level[2]);
        level = reach > 1e-6 ? Vec3d{level[0] / reach, 0.0, level[2] / reach} : Vec3d{0.0, 0.0, 1.0};
        const Vec3d back{level[0] * std::cos(tip), std::sin(tip), level[2] * std::cos(tip)};
        Vec3d up{-back[0] * back[1], 1.0 - back[1] * back[1], -back[2] * back[1]}; // the sky less its share on back
        const double length = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
        up = {up[0] / length, up[1] / length, up[2] / length};
        const Vec3d right = crossOf(up, back);
        Vec3d corner{};
        for (int k = 0; k < 3; ++k) {
            corner[k] = (k == 0 ? a.x : k == 1 ? a.y : a.z) + right[k] * o.x + up[k] * o.z + back[k] * o.y;
        }
        out.corners.push_back(Vec3{float(corner[0]), float(corner[1]), float(corner[2])});
        out.backs.push_back(Vec3{float(back[0]), float(back[1]), float(back[2])});
    }
    return out;
}

float distanceOf(const Vec3& a, const Vec3& b)
{
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

/// The written corners (and normals, where the format has them) of a sheet
/// against its layout: every corner where the layout puts it, every normal the
/// way its card faces, and the six distances between the corners of a card
/// those of the record.
void checkCardPlaces(const std::vector<Vec3>& corners, const std::vector<Vec3>& normals, const CardLayout& layout,
                     const geometry::Mesh& sheet)
{
    REQUIRE(corners.size() == layout.corners.size());
    size_t misplaced = 0;
    size_t turned = 0;
    size_t stretched = 0;
    for (size_t i = 0; i < corners.size(); ++i) {
        misplaced += distanceOf(corners[i], layout.corners[i]) < 1e-4f ? 0 : 1;
        turned += normals.empty() || distanceOf(normals[i], layout.backs[i]) < 1e-5f ? 0 : 1;
    }
    for (size_t card = 0; card + 3 < corners.size(); card += 4) {
        for (size_t j = card; j < card + 4; ++j) {
            for (size_t k = j + 1; k < card + 4; ++k) {
                const float stored = distanceOf(sheet.vertices[j].position, sheet.vertices[k].position);
                stretched += std::abs(distanceOf(corners[j], corners[k]) - stored) < 1e-4f ? 0 : 1;
            }
        }
    }
    CHECK(misplaced == 0);
    CHECK(turned == 0);
    CHECK(stretched == 0);
}

/// The triangles of a written sheet that do not face the way their card
/// faces by the winding of the document (counter clockwise in front); a
/// triangle of no area has no side and is left out.
size_t facingAway(const std::vector<Vec3>& corners, const std::vector<u32>& triangles, const CardLayout& layout)
{
    size_t away = 0;
    for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
        const Vec3& a = corners[triangles[t]];
        const Vec3& b = corners[triangles[t + 1]];
        const Vec3& c = corners[triangles[t + 2]];
        const Vec3d n = crossOf({b.x - a.x, b.y - a.y, b.z - a.z}, {c.x - a.x, c.y - a.y, c.z - a.z});
        const Vec3& back = layout.backs[triangles[t]];
        const double along = n[0] * back.x + n[1] * back.y + n[2] * back.z;
        const double area = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        away += area > 1e-9 && along <= 0.0 ? 1 : 0;
    }
    return away;
}

/// The sheet of an exported model in the glTF document: its place, its
/// triangles and the extras of its mesh.
void checkSheetInGltf(const thtest::GltfDocument& doc, const geometry::Mesh& sheet, const CardLayout& layout)
{
    const thtest::GltfPrimitive* written = primitiveNamed(doc, sheet.name);
    REQUIRE(written != nullptr);
    checkCardPlaces(written->positions, written->normals, layout, sheet);
    CHECK(facingAway(written->positions, written->indices, layout) == 0);
    for (const json::Value& mesh : doc.json.get("meshes").asArray()) {
        const json::Value& cards = mesh.get("extras").get("cards");
        CHECK(cards.isObject() == (mesh.get("name").asString() == sheet.name));
        if (cards.isObject()) {
            CHECK(cards.get("count").asInt() == static_cast<long long>(sheet.vertices.size() / 4));
            CHECK(cards.get("turnedToCamera").asBool());
            CHECK(cards.get("layout").asString() == "awayFromCrownAxis");
            CHECK(cards.get("tipDegrees").asNumber() == 30.0);
            CHECK_FALSE(cards.has("viewDirection"));
        }
    }
}

/// The same sheet in the OBJ document of the model: the block named after it,
/// its vertices numbered from the first one its faces name.
void checkSheetInObj(const thtest::ObjDocument& doc, const geometry::Mesh& sheet, const CardLayout& layout)
{
    const auto block = std::find_if(doc.objects.begin(), doc.objects.end(),
                                    [&](const thtest::ObjObject& object) { return object.name == sheet.name; });
    REQUIRE(block != doc.objects.end());
    int first = std::numeric_limits<int>::max();
    for (const thtest::ObjFace& face : block->faces) {
        for (const thtest::ObjCorner& corner : face.corners) {
            first = std::min(first, corner.position);
        }
    }
    REQUIRE(static_cast<size_t>(first) + sheet.vertices.size() <= doc.positions.size());
    const std::vector<Vec3> corners(doc.positions.begin() + first,
                                    doc.positions.begin() + first + static_cast<long long>(sheet.vertices.size()));
    std::vector<u32> triangles;
    for (const thtest::ObjFace& face : block->faces) {
        REQUIRE(face.corners.size() == 3);
        for (const thtest::ObjCorner& corner : face.corners) {
            triangles.push_back(static_cast<u32>(corner.position - first));
        }
    }
    checkCardPlaces(corners, {}, layout, sheet);
    CHECK(facingAway(corners, triangles, layout) == 0);
}

/// The oak of the Halfling pack and the pine of the Dwarf pack, whose corners
/// all carry a depth, exported in one format.
std::vector<ExportEntry> exportTrees(const project::Catalog& catalog, const std::filesystem::path& out,
                                     const std::string& format)
{
    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog.assets()) {
        const AssetRef ref = catalog.refOf(asset);
        const std::filesystem::path pack = ref.file.filename();
        if (asset.kind == AssetKind::Model && ((asset.chunk == kOak && pack == "Env Halfling.prp") ||
                                               (asset.chunk == kPine && pack == "Env Dwarf.prp"))) {
            assets.push_back(ref);
        }
    }
    REQUIRE(assets.size() == 2);
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = gameRoot();
    context.packs = &packs;
    context.catalog = &catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, format), registry, context);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 2);
    return report->entries;
}

/// The file of one format an entry of the report wrote.
std::filesystem::path writtenFile(const ExportEntry& entry, const std::filesystem::path& out, const char* extension)
{
    for (const std::string& name : entry.files) {
        if (file::extension(file::fromUtf8(name)) == extension) {
            return out / file::fromUtf8(name);
        }
    }
    return {};
}

} // namespace

TEST_CASE("the leaf cards look away from the middle line of their crown and face that way", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::filesystem::path out = scratchFolder("th_model_export_cards");
    const std::vector<ExportEntry> gltf = exportTrees(*catalog, out / "gltf", "gltf");
    const std::vector<ExportEntry> obj = exportTrees(*catalog, out / "obj", "obj");
    for (size_t e = 0; e < gltf.size(); ++e) {
        INFO(gltf[e].asset.toString());
        Result<container::Pack> pack = container::Pack::open(root / gltf[e].asset.file);
        REQUIRE(pack);
        const Result<geometry::Model> model = geometry::GeometryLoader(*pack).loadModel(gltf[e].asset.chunk);
        REQUIRE(model);
        const auto slot = std::find_if(model->meshes.begin(), model->meshes.end(),
                                       [](const geometry::ModelMesh& m) { return m.mesh && m.mesh->isSpriteSheet(); });
        REQUIRE(slot != model->meshes.end());
        const geometry::Mesh& sheet = *slot->mesh;
        const CardLayout layout = layoutOf(sheet);
        const thtest::GltfDocument doc = thtest::readGltf(writtenFile(gltf[e], out / "gltf", "gltf"));
        INFO(doc.report());
        REQUIRE(doc.valid());
        checkSheetInGltf(doc, sheet, layout);
        const thtest::ObjDocument objDoc = thtest::readObj(writtenFile(obj[e], out / "obj", "obj"));
        INFO(objDoc.report());
        REQUIRE(objDoc.valid());
        checkSheetInObj(objDoc, sheet, layout);
        const size_t deep = std::count_if(sheet.vertices.begin(), sheet.vertices.end(),
                                          [](const geometry::Vertex& v) { return v.position.y != 0.0f; });
        if (gltf[e].asset.chunk == kOak) {
            // no corner of the oak carries a depth; its crown stands over the trunk
            CHECK(sheet.vertices.size() == 804);
            CHECK(deep == 0);
            const thtest::GltfPrimitive* crown = primitiveNamed(doc, sheet.name);
            CHECK(crown->min.y > 1.0f);
            CHECK(crown->max.y > primitiveNamed(doc, "D0_Oak_Trunk")->max.y);
        } else {
            // every corner of the pine does: the term of the line of sight
            CHECK(sheet.vertices.size() == 592);
            CHECK(deep == 592);
        }
    }
    std::filesystem::remove_all(out);
}

namespace {

/// Writes `sample` models taken in turns from every family of packs as glTF
/// and reads each document back: its triangles are those of the records, its
/// pictures open, its clips keep their rotations on one hemisphere and no
/// vertex names more than three bones.
void checkFamilySample(const std::filesystem::path& root, size_t sample, size_t leastPacks, const std::string& outName)
{
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> all = modelsOf(*catalog);
    REQUIRE(all.size() == 7741);

    size_t families = 0;
    const std::vector<AssetRef> assets = familySample(all, sample, families);
    REQUIRE(assets.size() == sample);
    // characters, cutscenes, environments, props, structures, the expansion,
    // the system pack and the smaller families beside them
    CHECK(families >= 12);
    std::set<std::string> packs;
    for (const AssetRef& asset : assets) {
        packs.insert(file::toUtf8(asset.file));
    }
    CHECK(packs.size() >= leastPacks);

    const std::filesystem::path out = scratchFolder(outName);
    project::PackCache packCache;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packCache;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "gltf"), registry, context);
    REQUIRE(report);
    CHECK(report->totals.assets == sample);
    CHECK(report->totals.ok == sample);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.skipped == 0);

    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);
    size_t skinned = 0;
    size_t clips = 0;
    size_t withPictures = 0;
    size_t checked = 0;
    size_t mostInfluences = 0;
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        REQUIRE(entry.status == ExportStatus::Ok);
        std::filesystem::path document;
        for (const std::string& name : entry.files) {
            if (file::extension(file::fromUtf8(name)) == "gltf") {
                document = out / file::fromUtf8(name);
            }
        }
        REQUIRE_FALSE(document.empty());
        const thtest::GltfDocument doc = thtest::readGltf(document);
        INFO(doc.report());
        REQUIRE(doc.valid());
        CHECK(doc.triangleCount() == trianglesOf(entry.asset, root, packCache, index));
        for (const thtest::GltfImage& picture : doc.images) {
            int width = 0;
            int height = 0;
            INFO(picture.uri);
            REQUIRE(readablePng(picture.bytes, width, height));
            CHECK(width > 0);
        }
        withPictures += doc.images.empty() ? 0 : 1;
        skinned += doc.skins.empty() ? 0 : 1;
        clips += doc.animations.size();
        // neighbouring rotation keys on one hemisphere, in every clip
        for (const thtest::GltfAnimation& animation : doc.animations) {
            for (const thtest::GltfSampler& sampler : animation.samplers) {
                CHECK(thtest::shortArcs(sampler));
            }
        }
        for (const thtest::GltfMesh& mesh : doc.meshes) {
            for (const thtest::GltfPrimitive& primitive : mesh.primitives) {
                for (const std::array<f32, 4>& weights : primitive.weights) {
                    size_t influences = 0;
                    for (const f32 weight : weights) {
                        influences += weight > 0 ? 1 : 0;
                    }
                    mostInfluences = std::max(mostInfluences, influences);
                }
            }
        }
        ++checked;
    }
    CHECK(checked == sample);
    // the spread reaches both kinds of record, and most records carry a map
    CHECK(skinned > 0);
    CHECK(skinned < sample);
    CHECK(clips > 0);
    CHECK(withPictures * 3 > sample * 2);
    // a vertex of the records names three bones at most (three index columns,
    // two stored weights and the third made up to one), so one JOINTS_0 holds
    // every influence and a second set is never needed
    CHECK(mostInfluences == 3);
    std::filesystem::remove_all(out);
}

} // namespace

TEST_CASE("twenty four models out of every family of packs of the installation", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    checkFamilySample(root, 24, 20, "th_model_export_families");
}

TEST_CASE("sixty models out of every family of packs of the installation", "[.sweep][model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    checkFamilySample(root, 60, 30, "th_model_export_families_60");
}

TEST_CASE("three hundred models out of every corner of the installation", "[.sweep][model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> all = modelsOf(*catalog);
    REQUIRE(all.size() == 7741);

    // spread over the packs rather than taken off the front of the list, and
    // the two named records are in whatever the spread picks
    std::map<std::string, std::vector<AssetRef>> byPack;
    for (const AssetRef& asset : all) {
        byPack[file::toUtf8(asset.file)].push_back(asset);
    }
    CHECK(byPack.size() > 50);
    std::vector<AssetRef> assets;
    for (const AssetRef& asset : all) {
        if (asset.chunk == kStatue || asset.chunk == kBeetle) {
            assets.push_back(asset);
        }
    }
    REQUIRE(assets.size() == 2);
    for (size_t round = 0; assets.size() < 300; ++round) {
        bool any = false;
        for (const auto& [pack, entries] : byPack) {
            if (round >= entries.size() || assets.size() >= 300) {
                continue;
            }
            any = true;
            if (entries[round].chunk != kStatue && entries[round].chunk != kBeetle) {
                assets.push_back(entries[round]);
            }
        }
        if (!any) {
            break;
        }
    }
    REQUIRE(assets.size() == 300);

    const std::filesystem::path out = scratchFolder("th_model_export_sample");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "gltf"), registry, context);
    REQUIRE(report);
    CHECK(report->totals.assets == 300);
    CHECK(report->totals.ok == 300);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.skipped == 0);

    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);
    size_t skinned = 0;
    size_t clips = 0;
    size_t withPictures = 0;
    size_t checked = 0;
    size_t mostInfluences = 0;
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        REQUIRE(entry.status == ExportStatus::Ok);
        std::filesystem::path document;
        for (const std::string& name : entry.files) {
            if (file::extension(file::fromUtf8(name)) == "gltf") {
                document = out / file::fromUtf8(name);
            }
        }
        REQUIRE_FALSE(document.empty());
        const thtest::GltfDocument doc = thtest::readGltf(document);
        INFO(doc.report());
        REQUIRE(doc.valid());
        CHECK(doc.triangleCount() == trianglesOf(entry.asset, root, packs, index));
        for (const thtest::GltfImage& picture : doc.images) {
            int width = 0;
            int height = 0;
            INFO(picture.uri);
            REQUIRE(readablePng(picture.bytes, width, height));
            CHECK(width > 0);
        }
        withPictures += doc.images.empty() ? 0 : 1;
        skinned += doc.skins.empty() ? 0 : 1;
        clips += doc.animations.size();
        // neighbouring rotation keys on one hemisphere, in every clip
        for (const thtest::GltfAnimation& animation : doc.animations) {
            for (const thtest::GltfSampler& sampler : animation.samplers) {
                CHECK(thtest::shortArcs(sampler));
            }
        }
        for (const thtest::GltfMesh& mesh : doc.meshes) {
            for (const thtest::GltfPrimitive& primitive : mesh.primitives) {
                for (const std::array<f32, 4>& weights : primitive.weights) {
                    size_t influences = 0;
                    for (const f32 weight : weights) {
                        influences += weight > 0 ? 1 : 0;
                    }
                    mostInfluences = std::max(mostInfluences, influences);
                }
            }
        }
        ++checked;
    }
    CHECK(checked == 300);
    // the spread reaches both kinds of record
    CHECK(skinned > 0);
    CHECK(skinned < 300);
    CHECK(clips > 0);
    CHECK(withPictures > 200);
    // a vertex of the records names three bones at most (three index columns,
    // two stored weights and the third made up to one), so one JOINTS_0 holds
    // every influence and a second set is never needed
    CHECK(mostInfluences == 3);
    std::filesystem::remove_all(out);
}

TEST_CASE("every model of the installation goes out as glTF with its clips", "[.sweep][model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> assets = modelsOf(*catalog);
    REQUIRE(assets.size() == 7741);

    const std::filesystem::path out = scratchFolder("th_model_export_all");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "gltf"), registry, context);
    REQUIRE(report);
    CHECK(report->totals.ok == 7741);
    CHECK(report->totals.failed == 0);
    // every model leaves a document and a buffer, and the pictures of a pack
    // are written once for all the models naming them
    CHECK(report->totals.files > 2 * 7741);

    // every document back through the reader: skins, clips and the spread of
    // influences per vertex over the whole installation
    size_t skinned = 0;
    size_t skins = 0;
    size_t clips = 0;
    size_t channels = 0;
    size_t longArcs = 0;
    size_t withWarnings = 0;
    std::array<size_t, 5> influences{}; // vertices by the number of bones they ride
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        std::filesystem::path document;
        for (const std::string& name : entry.files) {
            if (file::extension(file::fromUtf8(name)) == "gltf") {
                document = out / file::fromUtf8(name);
            }
        }
        REQUIRE_FALSE(document.empty());
        const thtest::GltfDocument doc = thtest::readGltf(document);
        INFO(doc.report());
        CHECK(doc.valid());
        skinned += doc.skins.empty() ? 0 : 1;
        skins += doc.skins.size();
        clips += doc.animations.size();
        withWarnings += entry.warnings.empty() ? 0 : 1;
        for (const thtest::GltfAnimation& animation : doc.animations) {
            channels += animation.channels.size();
            for (const thtest::GltfSampler& sampler : animation.samplers) {
                longArcs += thtest::shortArcs(sampler) ? 0 : 1;
            }
        }
        for (const thtest::GltfMesh& mesh : doc.meshes) {
            for (const thtest::GltfPrimitive& primitive : mesh.primitives) {
                for (const std::array<f32, 4>& weights : primitive.weights) {
                    size_t count = 0;
                    for (const f32 weight : weights) {
                        count += weight > 0 ? 1 : 0;
                    }
                    ++influences[count];
                }
            }
        }
    }
    CHECK(longArcs == 0);
    // the numbers of the installation: 818 of the 1 043 models with a skeleton
    // carry a skin (the rest hang rigid slots under bones or name meshes no
    // pack holds), 442 of the 542 clip references resolve; a vertex rides one,
    // two or three bones, never a fourth, let alone a fifth, so one JOINTS_0
    // holds every influence
    CHECK(skinned == 818);
    CHECK(skins == 2547);
    CHECK(clips == 442);
    CHECK(channels == 35758);
    CHECK(withWarnings > 0);
    CHECK(influences[0] == 0);
    CHECK(influences[1] == 1151354);
    CHECK(influences[2] == 336415);
    CHECK(influences[3] == 827287);
    CHECK(influences[4] == 0);
    std::filesystem::remove_all(out);
}

// ------------------------------------------------------ skins and animations

namespace {

/// The row-vector composition the bone records use for their rest matrix:
/// the rotation of the quaternion in row form, the translation in the last
/// row.
Mat4 rowCompose(const Quat& q, const Vec3& t)
{
    Mat4 m;
    m.at(0, 0) = 1 - 2 * (q.y * q.y + q.z * q.z);
    m.at(0, 1) = 2 * (q.x * q.y + q.z * q.w);
    m.at(0, 2) = 2 * (q.x * q.z - q.y * q.w);
    m.at(1, 0) = 2 * (q.x * q.y - q.z * q.w);
    m.at(1, 1) = 1 - 2 * (q.x * q.x + q.z * q.z);
    m.at(1, 2) = 2 * (q.y * q.z + q.x * q.w);
    m.at(2, 0) = 2 * (q.x * q.z + q.y * q.w);
    m.at(2, 1) = 2 * (q.y * q.z - q.x * q.w);
    m.at(2, 2) = 1 - 2 * (q.x * q.x + q.y * q.y);
    m.at(3, 0) = t.x;
    m.at(3, 1) = t.y;
    m.at(3, 2) = t.z;
    return m;
}

Vec3 rowTransform(const Vec3& v, const Mat4& m)
{
    return Vec3{v.x * m.at(0, 0) + v.y * m.at(1, 0) + v.z * m.at(2, 0) + m.at(3, 0),
                v.x * m.at(0, 1) + v.y * m.at(1, 1) + v.z * m.at(2, 1) + m.at(3, 1),
                v.x * m.at(0, 2) + v.y * m.at(1, 2) + v.z * m.at(2, 2) + m.at(3, 2)};
}

// 120 degrees around (1, 1, 1): every component 0.5, the row-vector matrix is
// the exact permutation (x, y, z) -> (z, x, y). The same numbers the skinning
// tests of the geometry module pin their answers with.
constexpr Quat kTurn{0.5f, 0.5f, 0.5f, 0.5f};
constexpr Quat kHalfZ{0, 0, 1, 0}; // 180 degrees around Z
constexpr Quat kIdentity{0, 0, 0, 1};

geometry::Bone makeBone(std::string name, i32 skinId, i32 parent, const Vec3& t, const Quat& q = kIdentity)
{
    geometry::Bone bone;
    bone.name = std::move(name);
    bone.skinId = skinId;
    bone.parent = parent;
    bone.translation = t;
    bone.rotation = q;
    bone.localRest = rowCompose(q, t);
    return bone;
}

/// Bone A at (1, 2, 3), bone B ten units along X under it.
geometry::Skeleton chainSkeleton()
{
    geometry::Skeleton skeleton;
    skeleton.bones.push_back(makeBone("A", 0, -1, Vec3{1, 2, 3}));
    skeleton.bones.push_back(makeBone("B", 1, 0, Vec3{10, 0, 0}));
    skeleton.bones[0].firstChild = 1;
    return skeleton;
}

/// One track bending bone A over three frames at 10 fps with two position
/// keys, one keeping B still, one naming a bone the skeleton does not hold.
geometry::Animation bendClip()
{
    geometry::BoneTrack a;
    a.bone = "A";
    a.durationUs = 1000000;
    a.framesPerUs = 1e-5f;
    a.positions = {{0, {0, 0, 4}}, {200000, {2, 0, 4}}};
    a.rotations = {kIdentity, kTurn, kHalfZ};

    geometry::BoneTrack b;
    b.bone = "B";
    b.durationUs = 1000000;
    b.framesPerUs = 1e-5f;
    b.rotations = {kIdentity, kIdentity, kIdentity};

    geometry::BoneTrack loose;
    loose.bone = "C";
    loose.durationUs = 1000000;
    loose.framesPerUs = 1e-5f;
    loose.rotations = {kHalfZ, kHalfZ, kHalfZ};

    geometry::Animation clip;
    clip.name = "Bend";
    clip.durationUs = 1000000;
    clip.fps = 10.0f;
    clip.tracks = {a, b, loose};
    return clip;
}

geometry::Vertex skinnedVertex(f32 x, f32 y, f32 z, u8 bone0, u8 bone1, f32 weight0, f32 weight1)
{
    geometry::Vertex v;
    v.position = {x, y, z};
    v.normal = {0, 1, 0};
    v.boneIndex[0] = bone0;
    v.boneIndex[1] = bone1;
    v.boneWeight[0] = weight0;
    v.boneWeight[1] = weight1;
    return v;
}

/// The chain, a skinned slot over both bones, a rigid slot on bone B and the
/// bend clip; the answers below are the ones the skinning tests of the
/// geometry module computed by hand for the same data.
GltfScene chainScene()
{
    GltfScene scene;
    scene.name = "chain";
    scene.skeleton = chainSkeleton();

    GltfPart blend;
    blend.name = "blend";
    blend.mesh.name = "blend";
    blend.mesh.skinned = true;
    blend.mesh.skinIds = {0, 1};
    Mat4 shifted; // inverse bind of entry 0 moves by (-1, 0, -4)
    shifted.at(3, 0) = -1;
    shifted.at(3, 2) = -4;
    blend.mesh.inverseBind = {shifted, Mat4{}};
    blend.mesh.vertices = {
        skinnedVertex(1, 0, 0, 0, 1, 1.0f, 0),    // the full weight on one bone
        skinnedVertex(0, 0, 1, 1, 1, 0.5f, 0.5f), // the same bone twice: weights add
        skinnedVertex(0, 0, 0, 0, 1, 0.5f, 0.5f), // an even blend of both bones
    };
    blend.mesh.indices = {0, 1, 2};
    blend.joints = {0, 1};
    blend.inverseBind = blend.mesh.inverseBind;
    scene.parts.push_back(std::move(blend));

    GltfPart prop;
    prop.name = "prop";
    prop.mesh.name = "prop";
    prop.mesh.skinIds = {1};
    prop.mesh.vertices = {skinnedVertex(0, 0, 1, 0, 0, 0, 0), skinnedVertex(1, 0, 0, 0, 0, 0, 0),
                          skinnedVertex(0, 1, 0, 0, 0, 0, 0)};
    prop.mesh.indices = {0, 1, 2};
    prop.bone = 1;
    scene.parts.push_back(std::move(prop));

    scene.animations.push_back(bendClip());
    return scene;
}

void checkClose(const Vec3& got, f32 x, f32 y, f32 z, f32 tolerance = 1e-5f)
{
    CHECK(std::fabs(got.x - x) <= tolerance);
    CHECK(std::fabs(got.y - y) <= tolerance);
    CHECK(std::fabs(got.z - z) <= tolerance);
}

/// Largest difference between a golden row matrix and the transpose of a
/// column matrix the document evaluates to.
f64 matrixDifference(const json::Value::Array& want, const thtest::GltfMatrix& got)
{
    const Mat4 rows = got.transposed();
    f64 out = 0;
    for (size_t k = 0; k < 16; ++k) {
        out = std::max(out, std::abs(static_cast<f64>(rows.m[k]) - want[k].asNumber()));
    }
    return out;
}

} // namespace

TEST_CASE("a two bone chain comes back posed the way the game poses it", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_chain");
    const GltfScene scene = chainScene();
    const Result<GltfOutput> written = writeGltf(scene, dir / "chain.gltf");
    REQUIRE(written);
    CHECK(written->warnings.size() == 1); // the track naming bone C
    CHECK(written->warnings[0].find("name no bone") != std::string::npos);

    const thtest::GltfDocument doc = thtest::readGltf(dir / "chain.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());

    // two slots, two bones and the root; B hangs under A, the rigid slot
    // under B, the skinned slot and A under the root
    REQUIRE(doc.nodes.size() == 5);
    const int a = doc.findNode("A");
    const int b = doc.findNode("B");
    const int blend = doc.findNode("blend");
    const int prop = doc.findNode("prop");
    REQUIRE(a >= 0);
    REQUIRE(b >= 0);
    REQUIRE(blend >= 0);
    REQUIRE(prop >= 0);
    REQUIRE(doc.sceneNodes.size() == 1);
    const int root = doc.sceneNodes[0];
    CHECK(doc.parentOf(a) == root);
    CHECK(doc.parentOf(b) == a);
    CHECK(doc.parentOf(prop) == b);
    CHECK(doc.parentOf(blend) == root);
    checkClose(doc.nodes[static_cast<size_t>(a)].translation, 1, 2, 3);
    checkClose(doc.nodes[static_cast<size_t>(b)].translation, 10, 0, 0);

    // the skin over the palette in palette order, its root the model root
    REQUIRE(doc.skins.size() == 1);
    CHECK(doc.nodes[static_cast<size_t>(blend)].skin == 0);
    CHECK(doc.nodes[static_cast<size_t>(prop)].skin == -1);
    CHECK(doc.skins[0].joints == std::vector<int>{a, b});
    CHECK(doc.skins[0].skeleton == root);
    REQUIRE(doc.skins[0].inverseBind.size() == 2);

    // the same bone named twice merges into one weight of one; every vertex
    // adds up to one
    const thtest::GltfPrimitive& skinned =
        doc.meshes[static_cast<size_t>(doc.nodes[static_cast<size_t>(blend)].mesh)].primitives[0];
    REQUIRE(skinned.hasSkin);
    REQUIRE(skinned.weights.size() == 3);
    CHECK(skinned.joints[1][0] == 1);
    CHECK(skinned.weights[1][0] == 1.0f);
    CHECK(skinned.weights[1][1] == 0.0f);
    for (const std::array<f32, 4>& weights : skinned.weights) {
        f64 sum = 0;
        for (const f32 w : weights) {
            sum += w;
        }
        CHECK(std::abs(sum - 1.0) <= 1e-6);
    }

    // one animation: rotation and translation for A, rotation for B, nothing
    // for the bone the skeleton does not hold
    REQUIRE(doc.animations.size() == 1);
    CHECK(doc.animations[0].name == "Bend");
    CHECK(doc.animations[0].channels.size() == 3);
    for (const thtest::GltfSampler& sampler : doc.animations[0].samplers) {
        CHECK(sampler.interpolation == "LINEAR");
        CHECK(thtest::shortArcs(sampler));
    }

    // the rest pose: A at (1, 2, 3), B ten further along X
    {
        const std::vector<thtest::GltfMatrix> rest = thtest::globalTransforms(doc, -1, 0);
        const std::vector<Vec3> body = thtest::worldPositions(doc, blend, rest);
        REQUIRE(body.size() == 3);
        checkClose(body[0], 1, 2, -1); // (1,0,0) shifted by (-1,0,-4), then moved to A
        const std::vector<Vec3> rigid = thtest::worldPositions(doc, prop, rest);
        REQUIRE(rigid.size() == 3);
        checkClose(rigid[0], 11, 2, 4);
    }

    // 100 000 us at 10 fps is frame 1: A turned by kTurn and halfway between
    // its position keys, the answers of the skinning tests of the geometry
    // module
    {
        const std::vector<thtest::GltfMatrix> bent = thtest::globalTransforms(doc, 0, 0.1);
        const std::vector<Vec3> body = thtest::worldPositions(doc, blend, bent);
        REQUIRE(body.size() == 3);
        checkClose(body[0], -3, 0, 4);
        checkClose(body[1], 2, 10, 4);
        checkClose(body[2], -1, 4.5f, 4);
        const std::vector<Vec3> rigid = thtest::worldPositions(doc, prop, bent);
        REQUIRE(rigid.size() == 3);
        checkClose(rigid[0], 2, 10, 4);
        checkClose(rigid[1], 1, 11, 4);
        checkClose(rigid[2], 1, 10, 5);
    }

    // past the last key both the frame and the position clamp: A turned half
    // way round Z at (2, 0, 4)
    {
        const std::vector<thtest::GltfMatrix> late = thtest::globalTransforms(doc, 0, 0.9);
        const std::vector<Vec3> body = thtest::worldPositions(doc, blend, late);
        checkClose(body[0], 2, 0, 0);
        const std::vector<Vec3> rigid = thtest::worldPositions(doc, prop, late);
        checkClose(rigid[0], -8, 0, 5);
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("a bone matrix goes out transposed, as a rotation and a translation", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_transpose");
    GltfScene scene;
    scene.name = "one bone";
    scene.skeleton.bones.push_back(makeBone("turned", 0, -1, Vec3{1, 2, 3}, kTurn));
    const Mat4& rest = scene.skeleton.bones[0].localRest;
    // the row form of kTurn is the permutation (x, y, z) -> (z, x, y)
    CHECK(rest.at(0, 1) == 1.0f);
    CHECK(rest.at(1, 2) == 1.0f);
    CHECK(rest.at(2, 0) == 1.0f);

    // a skinned slot whose one bind matrix is that same matrix, so both the
    // node and the skin carry it
    GltfPart part;
    part.name = "skin";
    part.mesh.skinIds = {0};
    part.mesh.inverseBind = {rest};
    part.mesh.vertices = {skinnedVertex(1, 0, 0, 0, 0, 1, 0), skinnedVertex(0, 1, 0, 0, 0, 1, 0),
                          skinnedVertex(0, 0, 1, 0, 0, 1, 0)};
    part.mesh.indices = {0, 1, 2};
    part.joints = {0};
    part.inverseBind = {rest};
    scene.parts.push_back(std::move(part));

    const Result<GltfOutput> written = writeGltf(scene, dir / "turned.gltf");
    REQUIRE(written);
    CHECK(written->warnings.empty()); // a pure rotation: no scale, nothing skewed
    const thtest::GltfDocument doc = thtest::readGltf(dir / "turned.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());

    const int bone = doc.findNode("turned");
    REQUIRE(bone >= 0);
    const thtest::GltfNode& node = doc.nodes[static_cast<size_t>(bone)];
    checkClose(node.translation, 1, 2, 3);
    // the quaternion comes back as itself, up to the sign both spellings share
    const f32 sign = node.rotation.w < 0 ? -1.0f : 1.0f;
    CHECK(std::fabs(sign * node.rotation.x - 0.5f) <= 1e-6f);
    CHECK(std::fabs(sign * node.rotation.y - 0.5f) <= 1e-6f);
    CHECK(std::fabs(sign * node.rotation.z - 0.5f) <= 1e-6f);
    CHECK(std::fabs(sign * node.rotation.w - 0.5f) <= 1e-6f);

    // composed the glTF way (column vectors) the node is the transpose of the
    // record matrix: the same points come out of both
    const std::vector<thtest::GltfMatrix> globals = thtest::globalTransforms(doc, -1, 0);
    const Mat4 back = globals[static_cast<size_t>(bone)].transposed();
    for (size_t k = 0; k < 16; ++k) {
        CAPTURE(k);
        CHECK(std::fabs(back.m[k] - rest.m[k]) <= 1e-6f);
    }
    const Vec3 probe{0.25f, -2.0f, 7.5f};
    const Vec3 viaRows = rowTransform(probe, rest);
    const Vec3 viaColumns = globals[static_cast<size_t>(bone)].apply(probe);
    checkClose(viaColumns, viaRows.x, viaRows.y, viaRows.z, 1e-6f);

    // the bind matrix went out as the sixteen floats of the record: the
    // row-major array of the row form is the column-major array glTF reads
    REQUIRE(doc.skins.size() == 1);
    REQUIRE(doc.skins[0].inverseBind.size() == 1);
    for (size_t k = 0; k < 16; ++k) {
        CAPTURE(k);
        CHECK(doc.skins[0].inverseBind[0][k] == rest.m[k]);
    }
    thtest::GltfMatrix bind;
    for (size_t k = 0; k < 16; ++k) {
        bind.m[k] = doc.skins[0].inverseBind[0][k];
    }
    const Vec3 bound = bind.apply(probe);
    checkClose(bound, viaRows.x, viaRows.y, viaRows.z, 1e-6f);
    std::filesystem::remove_all(dir);
}

TEST_CASE("antipodal keys are turned onto one hemisphere", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_hemisphere");
    GltfScene scene = chainScene();
    // q and -q spell the same rotation; written as they are, a viewer would
    // swing the long way round between them
    const Quat flipped{-kTurn.x, -kTurn.y, -kTurn.z, -kTurn.w};
    scene.animations[0].tracks[0].rotations = {kTurn, flipped, kTurn};
    scene.animations[0].tracks[0].positions.clear();
    const Result<GltfOutput> written = writeGltf(scene, dir / "flip.gltf");
    REQUIRE(written);
    const thtest::GltfDocument doc = thtest::readGltf(dir / "flip.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.animations.size() == 1);
    for (const thtest::GltfSampler& sampler : doc.animations[0].samplers) {
        CHECK(thtest::shortArcs(sampler));
    }
    // and half way between two keys the pose is still the one rotation
    const int prop = doc.findNode("prop");
    REQUIRE(prop >= 0);
    const std::vector<Vec3> atKey = thtest::worldPositions(doc, prop, thtest::globalTransforms(doc, 0, 0.0));
    const std::vector<Vec3> between = thtest::worldPositions(doc, prop, thtest::globalTransforms(doc, 0, 0.05));
    REQUIRE(atKey.size() == 3);
    REQUIRE(between.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        checkClose(between[i], atKey[i].x, atKey[i].y, atKey[i].z);
    }
    // the turned bone A keeps its rest translation: (1, 2, 3), B along the
    // turned X axis of A, which is world Y
    checkClose(atKey[0], 2, 12, 3);
    std::filesystem::remove_all(dir);
}

TEST_CASE("a rest matrix with a scale keeps it on the node and says so", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_gltf_scaled");
    GltfScene scene;
    scene.name = "scaled";
    geometry::Bone bone = makeBone("big", 0, -1, Vec3{0, 5, 0});
    for (int i = 0; i < 3; ++i) {
        bone.localRest.at(i, i) = 2.0f;
    }
    scene.skeleton.bones.push_back(bone);
    GltfPart part;
    part.name = "prop";
    part.mesh.skinIds = {0};
    part.mesh.vertices = {skinnedVertex(1, 0, 0, 0, 0, 0, 0), skinnedVertex(0, 1, 0, 0, 0, 0, 0),
                          skinnedVertex(0, 0, 1, 0, 0, 0, 0)};
    part.mesh.indices = {0, 1, 2};
    part.bone = 0;
    scene.parts.push_back(std::move(part));

    const Result<GltfOutput> written = writeGltf(scene, dir / "scaled.gltf");
    REQUIRE(written);
    REQUIRE(written->warnings.size() == 1);
    CHECK(written->warnings[0].find("carry a scale") != std::string::npos);
    const thtest::GltfDocument doc = thtest::readGltf(dir / "scaled.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    const int big = doc.findNode("big");
    REQUIRE(big >= 0);
    checkClose(doc.nodes[static_cast<size_t>(big)].scale, 2, 2, 2);
    const std::vector<Vec3> moved =
        thtest::worldPositions(doc, doc.findNode("prop"), thtest::globalTransforms(doc, -1, 0));
    REQUIRE(moved.size() == 3);
    checkClose(moved[0], 2, 5, 0);
    std::filesystem::remove_all(dir);
}

TEST_CASE("a clip selection nobody knows is refused", "[model][export]")
{
    CHECK(clipSelectionName(ClipSelection::Own) == std::string("own"));
    ClipSelection selection = ClipSelection::Own;
    CHECK(clipSelectionFromName("none", selection));
    CHECK(selection == ClipSelection::None);
    CHECK(clipSelectionFromName("all", selection));
    CHECK(selection == ClipSelection::All);
    CHECK_FALSE(clipSelectionFromName("some", selection));
    CHECK(selection == ClipSelection::All);

    const std::filesystem::path dir = scratchFolder("th_gltf_clips");
    ModelExporter exporter;
    ExportTarget target;
    target.directory = dir;
    target.baseName = "thing";
    ExportOptions options;
    options.animations = "some";
    const ExportContext context;
    const CancelToken idle;
    AssetRef asset;
    asset.kind = AssetKind::Model;
    asset.chunk = "[NS]OBJ\\1";
    const Result<ExportOutput> output = exporter.run(asset, target, options, context, kQuiet, idle);
    REQUIRE_FALSE(output);
    CHECK(output.error().message.find("unknown animation selection") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("frame 5 of the Run out of the written document matches the golden pose", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<Bytes> text = file::readAll(std::filesystem::path(TH_TEST_DATA_DIR) / "beetle_run_frame5.json");
    REQUIRE(text);
    const Result<json::Value> golden = json::parse(asText(*text));
    REQUIRE(golden);

    // the beetle written the way the exporter writes it, then read back
    const std::filesystem::path out = scratchFolder("th_model_export_golden");
    ModelExporter exporter;
    ExportTarget target;
    target.directory = out;
    target.baseName = "beetle";
    ExportOptions options;
    ExportContext context;
    context.gameRoot = root;
    AssetRef asset;
    asset.kind = AssetKind::Model;
    asset.file = std::filesystem::path("Resources") / "Character Beetle.prp";
    asset.chunk = golden->get("model").asString();
    const CancelToken idle;
    const Result<ExportOutput> written = exporter.run(asset, target, options, context, kQuiet, idle);
    REQUIRE(written);
    const thtest::GltfDocument doc = thtest::readGltf(out / "beetle.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());

    // the rest pose out of the node hierarchy alone
    const std::vector<thtest::GltfMatrix> rest = thtest::globalTransforms(doc, -1, 0);
    f64 restDifference = 0;
    for (const json::Value& entry : golden->get("restBones").asArray()) {
        const int node = doc.findNode(entry.get("name").asString());
        REQUIRE(node >= 0);
        restDifference =
            std::max(restDifference, matrixDifference(entry.get("world").asArray(), rest[static_cast<size_t>(node)]));
    }
    CAPTURE(restDifference);
    CHECK(restDifference <= 1e-4);

    // frame 5 of the Run: the samplers evaluated at the time the game plays
    // that frame at, the world matrices through the hierarchy
    const int run = doc.findAnimation(golden->get("animation").asString());
    REQUIRE(run >= 0);
    const f64 fps = golden->get("fps").asNumber();
    const f64 seconds = static_cast<f64>(std::llround(golden->get("gameFrame").asNumber() * 1e6 / fps)) / 1e6;
    const std::vector<thtest::GltfMatrix> frame = thtest::globalTransforms(doc, run, seconds);
    f64 frameDifference = 0;
    for (const json::Value& entry : golden->get("frameBones").asArray()) {
        const int node = doc.findNode(entry.get("name").asString());
        REQUIRE(node >= 0);
        frameDifference =
            std::max(frameDifference, matrixDifference(entry.get("world").asArray(), frame[static_cast<size_t>(node)]));
    }
    CAPTURE(frameDifference);
    CHECK(frameDifference <= 1e-4);

    // and the skinned vertices of both slots, the body through its skin and
    // the eyes through theirs; slots are told apart by their vertex count
    REQUIRE(golden->get("meshes").size() == 2);
    for (const json::Value& slot : golden->get("meshes").asArray()) {
        const auto vertexCount = static_cast<size_t>(slot.get("vertexCount").asInt());
        CAPTURE(slot.get("chunk").asString());
        int node = -1;
        for (size_t i = 0; i < doc.nodes.size(); ++i) {
            if (doc.nodes[i].mesh >= 0 &&
                doc.meshes[static_cast<size_t>(doc.nodes[i].mesh)].primitives[0].positions.size() == vertexCount) {
                node = static_cast<int>(i);
            }
        }
        REQUIRE(node >= 0);
        const std::vector<Vec3> positions = thtest::worldPositions(doc, node, frame);
        REQUIRE(positions.size() == vertexCount);
        const json::Value::Array& want = slot.get("positions").asArray();
        REQUIRE(want.size() == vertexCount * 3);
        f64 vertexDifference = 0;
        for (size_t i = 0; i < vertexCount; ++i) {
            vertexDifference = std::max(vertexDifference, std::abs(positions[i].x - want[i * 3].asNumber()));
            vertexDifference = std::max(vertexDifference, std::abs(positions[i].y - want[i * 3 + 1].asNumber()));
            vertexDifference = std::max(vertexDifference, std::abs(positions[i].z - want[i * 3 + 2].asNumber()));
        }
        CAPTURE(vertexDifference);
        CHECK(vertexDifference <= 1e-4);
    }
    std::filesystem::remove_all(out);
}

TEST_CASE("the beetle with every clip its skeleton plays", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.kind == AssetKind::Model && asset.chunk == kBeetle) {
            assets.push_back(catalog->refOf(asset));
        }
    }
    REQUIRE(assets.size() == 1);

    const std::filesystem::path out = scratchFolder("th_model_export_shared");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    ExportRequest request = makeRequest(assets, out, "glb", true);
    request.options.animations = "all";
    const Result<ExportReport> report = exportAssets(request, registry, context);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 1);
    REQUIRE(report->entries[0].files.size() == 1);
    const thtest::GltfDocument doc = thtest::readGltf(out / file::fromUtf8(report->entries[0].files[0]));
    INFO(doc.report());
    REQUIRE(doc.valid());
    // the Run the record names and the thirteen other clips of its own pack
    // that score on its bones, none of the human clips
    CHECK(doc.animations.size() == 14);
    CHECK(doc.findAnimation("Run") >= 0);
    for (const thtest::GltfAnimation& animation : doc.animations) {
        CHECK_FALSE(animation.channels.empty());
        for (const thtest::GltfSampler& sampler : animation.samplers) {
            CHECK(thtest::shortArcs(sampler));
        }
    }

    // and none at all when asked for none: the skin stays
    request.options.animations = "none";
    const std::filesystem::path bare = scratchFolder("th_model_export_bare");
    request.options.outputDir = bare;
    const Result<ExportReport> still = exportAssets(request, registry, context);
    REQUIRE(still);
    REQUIRE(still->totals.ok == 1);
    const thtest::GltfDocument quiet = thtest::readGltf(bare / file::fromUtf8(still->entries[0].files[0]));
    INFO(quiet.report());
    REQUIRE(quiet.valid());
    CHECK(quiet.animations.empty());
    CHECK(quiet.skins.size() == 2);
    std::filesystem::remove_all(out);
    std::filesystem::remove_all(bare);
}
