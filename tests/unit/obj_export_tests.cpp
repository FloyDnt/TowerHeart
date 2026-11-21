// The Wavefront OBJ writer and the model exporter over it. Written documents
// are read back by obj_reader, which knows nothing of the writer and checks
// every face index against the vertex arrays it points into. The [game] cases
// run over the installation and are skipped unless TH_GAME_ROOT is set; the
// [.sweep] one holds the wider sample against glTF and is left out of a plain
// run.

#include "gltf_reader.hpp"
#include "obj_reader.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/export/export_job.hpp>
#include <th/export/model_exporter.hpp>
#include <th/export/obj_writer.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/png.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/pack_cache.hpp>

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using namespace th::exporter;

namespace {

constexpr const char* kStatue = "[PROPS_ANCIENT_RUINS]OBJ\\25";
constexpr const char* kBeetle = "[FIRE_BEETLE]OBJ\\10";

ExporterRegistry modelOnly()
{
    ExporterRegistry registry;
    registry.add(std::make_unique<ModelExporter>());
    return registry;
}

ExportRequest makeRequest(std::vector<AssetRef> assets, const std::filesystem::path& out, const std::string& format)
{
    ExportRequest request;
    request.assets = std::move(assets);
    request.options.outputDir = out;
    request.options.modelFormat = format;
    // the documents are held against the whole record: the helper boxes kept
    request.options.helperBoxes = true;
    return request;
}

/// A square standing in the XY plane, wound the way the records wind them:
/// clockwise seen from outside, which here is from +Z. UV (0, 0) sits at the
/// corner (0, 0, 0), the top left of a texture the way the record and glTF
/// read it.
geometry::Mesh makeSquare()
{
    geometry::Mesh mesh;
    mesh.name = "square";
    const Vec3 corners[4] = {{0, 0, 0}, {2, 0, 0}, {2, 2, 0}, {0, 2, 0}};
    const Vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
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

GltfScene makeScene(geometry::Mesh mesh, std::string name = "square model")
{
    GltfScene scene;
    scene.name = std::move(name);
    GltfPart part;
    part.name = mesh.name;
    part.mesh = std::move(mesh);
    scene.parts.push_back(std::move(part));
    return scene;
}

/// Does the triangle, read counter clockwise, point the way its vertex
/// normals say it does?
bool facesOutward(const thtest::ObjDocument& doc, const thtest::ObjFace& face)
{
    const Vec3& a = doc.positions[static_cast<size_t>(face.corners[0].position)];
    const Vec3& b = doc.positions[static_cast<size_t>(face.corners[1].position)];
    const Vec3& c = doc.positions[static_cast<size_t>(face.corners[2].position)];
    const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z};
    const Vec3 v{c.x - a.x, c.y - a.y, c.z - a.z};
    const Vec3 cross{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    Vec3 mean;
    for (const thtest::ObjCorner& corner : face.corners) {
        if (corner.normal < 0) {
            continue;
        }
        const Vec3& n = doc.normals[static_cast<size_t>(corner.normal)];
        mean.x += n.x / 3;
        mean.y += n.y / 3;
        mean.z += n.z / 3;
    }
    return cross.x * mean.x + cross.y * mean.y + cross.z * mean.z > 0;
}

/// A PNG read by the library that did not write it.
Bytes readablePng(const std::filesystem::path& path, int& width, int& height)
{
    const Result<Bytes> file = file::readAll(path);
    if (!file) {
        return {};
    }
    int channels = 0;
    stbi_uc* pixels =
        stbi_load_from_memory(file->data(), static_cast<int>(file->size()), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        return {};
    }
    Bytes rgba(pixels, pixels + static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    stbi_image_free(pixels);
    return rgba;
}

size_t pngCount(const std::filesystem::path& dir)
{
    size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        count += file::extension(entry.path()) == "png" ? 1 : 0;
    }
    return count;
}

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

size_t totalVertices(const thtest::GltfDocument& doc)
{
    size_t count = 0;
    for (const thtest::GltfMesh& mesh : doc.meshes) {
        for (const thtest::GltfPrimitive& primitive : mesh.primitives) {
            count += primitive.positions.size();
        }
    }
    return count;
}

} // namespace

TEST_CASE("a written OBJ document comes back through a reader that never saw the writer", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_obj_square");
    const geometry::Mesh source = makeSquare();
    const Result<ObjOutput> written = writeObj(makeScene(source), dir / "square.obj");
    REQUIRE(written);
    CHECK(written->files.size() == 1); // no material, so no .mtl
    CHECK(std::filesystem::exists(dir / "square.obj"));

    const thtest::ObjDocument doc = thtest::readObj(dir / "square.obj");
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.objects.size() == 1);
    CHECK(doc.objects[0].name == "square");
    REQUIRE(doc.positions.size() == 4);
    REQUIRE(doc.uvs.size() == 4);
    REQUIRE(doc.normals.size() == 4);
    REQUIRE(doc.triangleCount() == 2);

    // positions go out as they lie, and every face index is a valid,
    // 1-based reference the reader already turned back into range
    for (size_t i = 0; i < doc.positions.size(); ++i) {
        INFO(i);
        CHECK(std::fabs(doc.positions[i].x - source.vertices[i].position.x) < 1e-6f);
        CHECK(std::fabs(doc.positions[i].y - source.vertices[i].position.y) < 1e-6f);
        CHECK(std::fabs(doc.positions[i].z - source.vertices[i].position.z) < 1e-6f);
        CHECK(std::fabs(doc.normals[i].z - 1.0f) < 1e-6f);
        // OBJ reads a texture bottom row first, the record and glTF the top
        // row first, so v is written as 1 - v
        CHECK(std::fabs(doc.uvs[i].x - source.vertices[i].uv.x) < 1e-6f);
        CHECK(std::fabs(doc.uvs[i].y - (1.0f - source.vertices[i].uv.y)) < 1e-6f);
    }

    for (const thtest::ObjFace& face : doc.objects[0].faces) {
        CHECK(facesOutward(doc, face));
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("an OBJ whose parts all carry a material names each one and nothing else", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_obj_all_materials");
    GltfScene scene = makeScene(makeSquare());
    GltfPart second;
    second.name = "second";
    second.mesh = makeSquare();
    scene.parts.push_back(std::move(second));
    for (const char* name : {"stone", "moss"}) {
        GltfMaterial material;
        material.name = name;
        scene.materials.push_back(material);
    }
    scene.parts[0].material = 0;
    scene.parts[1].material = 1;
    REQUIRE(writeObj(scene, dir / "pair.obj"));

    // the bytes the writer wrote before a part without a material named one
    // of its own: no neutral material where no part needs it
    const std::string square = "v 0 0 0\nv 2 0 0\nv 2 2 0\nv 0 2 0\nvt 0 1\nvt 1 1\nvt 1 0\nvt 0 0\n"
                               "vn 0 0 1\nvn 0 0 1\nvn 0 0 1\nvn 0 0 1\n";
    const std::string expected = "mtllib pair.mtl\n\no square\n" + square +
                                 "usemtl stone\nf 1/1/1 3/3/3 4/4/4\nf 1/1/1 2/2/2 3/3/3\n\no second\n" + square +
                                 "usemtl moss\nf 5/5/5 7/7/7 8/8/8\nf 5/5/5 6/6/6 7/7/7\n\n";
    const Result<Bytes> obj = file::readAll(dir / "pair.obj");
    const Result<Bytes> mtl = file::readAll(dir / "pair.mtl");
    REQUIRE(obj);
    REQUIRE(mtl);
    CHECK(std::string(asText(*obj)) == expected);
    CHECK(std::string(asText(*mtl)) == "newmtl stone\nKd 1 1 1\n\nnewmtl moss\nKd 1 1 1\n\n");
    std::filesystem::remove_all(dir);
}

TEST_CASE("the v flip lands the same corner of a texture on the same texel as glTF", "[model][export]")
{
    if (!image::pngWriterAvailable()) {
        SKIP("this build carries no PNG writer");
    }
    const std::filesystem::path dir = scratchFolder("th_obj_texel");

    // four texels, each its own colour, row 0 stored first (the top row, the
    // convention the record and this module share)
    auto picture = std::make_shared<image::Image>();
    picture->name = "colour";
    picture->format = image::PixelFormat::Rgba8;
    picture->width = 2;
    picture->height = 2;
    Bytes pixels(16, 0);
    const auto setTexel = [&](u32 row, u32 col, u8 r, u8 g, u8 b) {
        const size_t at = (row * 2 + col) * 4;
        pixels[at + 0] = r;
        pixels[at + 1] = g;
        pixels[at + 2] = b;
        pixels[at + 3] = 255;
    };
    setTexel(0, 0, 255, 0, 0);   // top left: red
    setTexel(0, 1, 0, 255, 0);   // top right: green
    setTexel(1, 0, 0, 0, 255);   // bottom left: blue
    setTexel(1, 1, 255, 255, 0); // bottom right: yellow
    picture->levels.push_back(image::MipLevel{2, 2, pixels});

    geometry::Mesh mesh = makeSquare();
    // uv sits at the centre of the texel its corner is meant to sample: v
    // near 0 is the top row, the way the record and glTF read v
    mesh.vertices[0].uv = Vec2{0.25f, 0.25f}; // top left: red
    mesh.vertices[1].uv = Vec2{0.75f, 0.25f}; // top right: green
    mesh.vertices[2].uv = Vec2{0.75f, 0.75f}; // bottom right: yellow
    mesh.vertices[3].uv = Vec2{0.25f, 0.75f}; // bottom left: blue

    GltfScene scene = makeScene(mesh, "textured");
    scene.textures.push_back(GltfTexture{.chunk = "[NS]TX\\1", .name = "colour", .image = picture});
    GltfMaterial material;
    material.name = "paint";
    material.baseColorTexture = 0;
    scene.materials.push_back(material);
    scene.parts[0].material = 0;

    const Result<GltfOutput> gltfWritten = writeGltf(scene, dir / "tex.gltf");
    REQUIRE(gltfWritten);
    const Result<ObjOutput> objWritten = writeObj(scene, dir / "tex.obj");
    REQUIRE(objWritten);

    // the same chunk names the same file for both formats, so one PNG serves
    // both documents instead of two copies of the same picture
    CHECK(pngCount(dir) == 1);

    const thtest::ObjDocument doc = thtest::readObj(dir / "tex.obj");
    REQUIRE(doc.valid());
    REQUIRE(doc.objects.size() == 1);
    const thtest::ObjMaterial* mat = doc.findMaterial(doc.objects[0].material);
    REQUIRE(mat != nullptr);
    REQUIRE_FALSE(mat->diffuseMap.empty());

    int width = 0;
    int height = 0;
    const Bytes rgba = readablePng(dir / file::fromUtf8(mat->diffuseMap), width, height);
    REQUIRE_FALSE(rgba.empty());
    REQUIRE(width == 2);
    REQUIRE(height == 2);
    const auto pixelAt = [&](int row, int col) {
        const size_t at = (static_cast<size_t>(row) * 2 + static_cast<size_t>(col)) * 4;
        return std::array<int, 3>{rgba[at], rgba[at + 1], rgba[at + 2]};
    };
    // the row glTF reads (top first) and the row OBJ reads (bottom first, so
    // its v is read back as 1 - vt) have to name the same texel
    const auto colourFromGltfV = [&](float u, float v) {
        const int col = std::clamp(static_cast<int>(u * width), 0, width - 1);
        const int row = std::clamp(static_cast<int>(v * height), 0, height - 1);
        return pixelAt(row, col);
    };
    const auto colourFromObjVt = [&](float u, float vt) {
        const int col = std::clamp(static_cast<int>(u * width), 0, width - 1);
        const int row = std::clamp(static_cast<int>((1.0f - vt) * height), 0, height - 1);
        return pixelAt(row, col);
    };

    REQUIRE(doc.uvs.size() == 4);
    for (size_t i = 0; i < 4; ++i) {
        INFO(i);
        const std::array<int, 3> viaGltf = colourFromGltfV(mesh.vertices[i].uv.x, mesh.vertices[i].uv.y);
        const std::array<int, 3> viaObj = colourFromObjVt(doc.uvs[i].x, doc.uvs[i].y);
        CHECK(viaGltf == viaObj);
    }
    // and they are the corners this test meant to hit
    CHECK(colourFromGltfV(mesh.vertices[0].uv.x, mesh.vertices[0].uv.y) == std::array<int, 3>{255, 0, 0});
    CHECK(colourFromGltfV(mesh.vertices[1].uv.x, mesh.vertices[1].uv.y) == std::array<int, 3>{0, 255, 0});
    CHECK(colourFromGltfV(mesh.vertices[2].uv.x, mesh.vertices[2].uv.y) == std::array<int, 3>{255, 255, 0});
    CHECK(colourFromGltfV(mesh.vertices[3].uv.x, mesh.vertices[3].uv.y) == std::array<int, 3>{0, 0, 255});
    std::filesystem::remove_all(dir);
}

TEST_CASE("the model exporter writes OBJ and MTL beside the pack pictures", "[model][export]")
{
    if (!image::pngWriterAvailable()) {
        SKIP("this build carries no PNG writer");
    }
    const std::filesystem::path dir = scratchFolder("th_obj_materials");

    auto picture = std::make_shared<image::Image>();
    picture->name = "colour";
    picture->format = image::PixelFormat::Rgba8;
    picture->width = 2;
    picture->height = 2;
    picture->levels.push_back(image::MipLevel{2, 2, Bytes(16, 200)});
    auto bumps = std::make_shared<image::Image>();
    bumps->name = "bumps";
    bumps->format = image::PixelFormat::Rgba8;
    bumps->width = 2;
    bumps->height = 2;
    bumps->levels.push_back(image::MipLevel{2, 2, Bytes(16, 128)});

    GltfScene scene = makeScene(makeSquare(), "painted");
    scene.textures.push_back(GltfTexture{.chunk = "[NS]TX\\1", .name = "colour", .image = picture});
    scene.textures.push_back(GltfTexture{.chunk = "[NS]TX\\2", .name = "bumps", .image = bumps});
    GltfMaterial material;
    material.name = "paint job"; // a space, which an OBJ token cannot carry
    material.baseColorTexture = 0;
    material.normalTexture = 1;
    scene.materials.push_back(material);
    scene.parts[0].material = 0;

    const Result<ObjOutput> written = writeObj(scene, dir / "painted.obj");
    REQUIRE(written);
    CHECK(written->files.size() == 4); // .obj, .mtl and two pictures
    CHECK(std::filesystem::exists(dir / "painted.mtl"));

    const thtest::ObjDocument doc = thtest::readObj(dir / "painted.obj");
    REQUIRE(doc.valid());
    REQUIRE(doc.objects.size() == 1);
    CHECK(doc.objects[0].material == "paint_job"); // the space turned into '_'
    REQUIRE(doc.materials.size() == 1);
    const thtest::ObjMaterial& mat = doc.materials[0];
    CHECK(mat.diffuseColor.x == 1.0f);
    CHECK(mat.diffuseColor.y == 1.0f);
    CHECK(mat.diffuseColor.z == 1.0f);
    REQUIRE_FALSE(mat.diffuseMap.empty());
    REQUIRE_FALSE(mat.bumpMap.empty());
    REQUIRE_FALSE(mat.normalMap.empty());
    CHECK(mat.bumpMap == mat.normalMap); // both spellings name the same file
    CHECK(std::filesystem::exists(dir / file::fromUtf8(mat.diffuseMap)));
    CHECK(std::filesystem::exists(dir / file::fromUtf8(mat.bumpMap)));

    // a second model of the same folder finds the pictures already there
    const Result<ObjOutput> again = writeObj(scene, dir / "painted_again.obj");
    REQUIRE(again);
    CHECK(again->files.size() == 2); // .obj and .mtl only, the pictures stay
    std::filesystem::remove_all(dir);
}

TEST_CASE("a slot with nothing in it is skipped and says so", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_obj_empty");
    GltfScene scene = makeScene(makeSquare(), "half empty");
    GltfPart missing;
    missing.name = "no mesh here";
    scene.parts.push_back(std::move(missing));
    const Result<ObjOutput> written = writeObj(scene, dir / "half.obj");
    REQUIRE(written);
    CHECK(written->warnings.size() == 1);
    const thtest::ObjDocument doc = thtest::readObj(dir / "half.obj");
    REQUIRE(doc.valid());
    REQUIRE(doc.objects.size() == 2);
    CHECK(doc.objects[0].name == "square");
    CHECK(doc.objects[1].name == "no_mesh_here");
    CHECK(doc.objects[1].faces.empty());
    std::filesystem::remove_all(dir);
}

TEST_CASE("the obj format is accepted regardless of how it is spelled", "[model][export]")
{
    const std::filesystem::path dir = scratchFolder("th_obj_exporter_format");
    ModelExporter exporter;
    ExportTarget target;
    target.directory = dir;
    target.baseName = "thing";
    ExportOptions options;
    options.modelFormat = "OBJ"; // spelling is not case sensitive
    const ExportContext context; // no game root: opening the pack fails, but only after the format is accepted
    const CancelToken idle;
    AssetRef asset;
    asset.kind = AssetKind::Model;
    asset.chunk = "[NS]OBJ\\1";
    asset.file = "no_such_pack.prp";
    const Result<ExportOutput> output = exporter.run(asset, target, options, context, [](const JobProgress&) {}, idle);
    REQUIRE_FALSE(output);
    CHECK(output.error().message.find("unknown model format") == std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("the statue and the beetle come out as OBJ documents a reader takes", "[model][export][game]")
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

    const std::filesystem::path out = scratchFolder("th_obj_export_named");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "obj"), registry, context);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 2);

    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        REQUIRE(entry.status == ExportStatus::Ok);
        std::filesystem::path document;
        for (const std::string& name : entry.files) {
            if (file::extension(file::fromUtf8(name)) == "obj") {
                document = out / file::fromUtf8(name);
            }
        }
        REQUIRE_FALSE(document.empty());
        const thtest::ObjDocument doc = thtest::readObj(document);
        REQUIRE(doc.valid());
        REQUIRE(doc.objects.size() >= 1);

        if (entry.asset.chunk == kStatue) {
            CHECK(doc.triangleCount() == 2906 + 12);
            CHECK(entry.warnings.empty()); // the statue carries no skeleton
        } else {
            CHECK(doc.triangleCount() == 2500 + 144);
            // the beetle carries a skeleton OBJ cannot skin, so the document
            // is written in its rest pose and says so
            CHECK(std::any_of(entry.warnings.begin(), entry.warnings.end(), [](const std::string& warning) {
                return warning.find("rest pose") != std::string::npos;
            }));
        }
    }
    std::filesystem::remove_all(out);
}

TEST_CASE("every part of the statue names its material and the collision slot a neutral one", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.kind == AssetKind::Model && asset.chunk == kStatue) {
            assets.push_back(catalog->refOf(asset));
        }
    }
    REQUIRE(assets.size() == 1);
    const std::filesystem::path out = scratchFolder("th_obj_export_neutral");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "obj"), registry, context);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 1);
    std::filesystem::path document;
    for (const std::string& name : report->entries[0].files) {
        if (file::extension(file::fromUtf8(name)) == "obj") {
            document = out / file::fromUtf8(name);
        }
    }
    const thtest::ObjDocument doc = thtest::readObj(document);
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.objects.size() == 2);

    // a part that names no material keeps the one of the part before it in a
    // reader, so the collision slot, which the record leaves without one,
    // names a neutral material: no maps, the grey of a part without a picture
    for (const thtest::ObjObject& object : doc.objects) {
        INFO(object.name);
        CHECK(object.namesMaterial);
        const bool collision = object.name == "LargeStatue_01_collision_lambert1";
        CHECK(object.material == (collision ? "neutral" : "AR_MAT_Statue_01"));
    }
    const thtest::ObjMaterial* neutral = doc.findMaterial("neutral");
    REQUIRE(neutral != nullptr);
    CHECK(neutral->diffuseMap.empty());
    CHECK(neutral->bumpMap.empty());
    CHECK(neutral->normalMap.empty());
    CHECK(neutral->diffuseColor.x == 0.5f);
    CHECK(std::count_if(doc.materials.begin(), doc.materials.end(),
                        [](const thtest::ObjMaterial& material) { return material.name == "neutral"; }) == 1);
    std::filesystem::remove_all(out);
}

namespace {

/// Writes `sampleSize` models spread over the packs both as OBJ and as glTF
/// and holds the two documents of each against one another. The statue (a
/// name with a space in it) and the beetle (a skeleton OBJ cannot skin) are in
/// every sample.
void checkObjAgainstGltf(const std::filesystem::path& root, size_t sampleSize, const std::string& outName)
{
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> all = modelsOf(*catalog);
    REQUIRE(all.size() == 7741);

    std::map<std::string, std::vector<AssetRef>> byPack;
    for (const AssetRef& asset : all) {
        byPack[file::toUtf8(asset.file)].push_back(asset);
    }
    std::vector<AssetRef> assets;
    for (const AssetRef& asset : all) {
        if (asset.chunk == kStatue || asset.chunk == kBeetle) {
            assets.push_back(asset);
        }
    }
    REQUIRE(assets.size() == 2);
    for (size_t round = 0; assets.size() < sampleSize; ++round) {
        bool any = false;
        for (const auto& [pack, entries] : byPack) {
            if (round >= entries.size() || assets.size() >= sampleSize) {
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
    REQUIRE(assets.size() == sampleSize);

    const std::filesystem::path outObj = scratchFolder(outName);
    const std::filesystem::path outGltf = scratchFolder(outName + "_gltf");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = modelOnly();
    const Result<ExportReport> objReport = exportAssets(makeRequest(assets, outObj, "obj"), registry, context);
    REQUIRE(objReport);
    CHECK(objReport->totals.ok == sampleSize);
    const Result<ExportReport> gltfReport = exportAssets(makeRequest(assets, outGltf, "gltf"), registry, context);
    REQUIRE(gltfReport);
    CHECK(gltfReport->totals.ok == sampleSize);

    std::map<std::string, const ExportEntry*> gltfByAsset;
    for (const ExportEntry& entry : gltfReport->entries) {
        gltfByAsset[entry.asset.toString()] = &entry;
    }

    size_t checked = 0;
    for (const ExportEntry& objEntry : objReport->entries) {
        INFO(objEntry.asset.toString());
        REQUIRE(objEntry.status == ExportStatus::Ok);
        const auto matched = gltfByAsset.find(objEntry.asset.toString());
        REQUIRE(matched != gltfByAsset.end());
        const ExportEntry& gltfEntry = *matched->second;
        REQUIRE(gltfEntry.status == ExportStatus::Ok);

        std::filesystem::path objDocument;
        for (const std::string& name : objEntry.files) {
            if (file::extension(file::fromUtf8(name)) == "obj") {
                objDocument = outObj / file::fromUtf8(name);
            }
        }
        std::filesystem::path gltfDocument;
        for (const std::string& name : gltfEntry.files) {
            if (file::extension(file::fromUtf8(name)) == "gltf") {
                gltfDocument = outGltf / file::fromUtf8(name);
            }
        }
        REQUIRE_FALSE(objDocument.empty());
        REQUIRE_FALSE(gltfDocument.empty());

        const thtest::ObjDocument objDoc = thtest::readObj(objDocument);
        INFO(objDoc.report());
        REQUIRE(objDoc.valid());
        const thtest::GltfDocument gltfDoc = thtest::readGltf(gltfDocument);
        INFO(gltfDoc.report());
        REQUIRE(gltfDoc.valid());

        CHECK(objDoc.positions.size() == totalVertices(gltfDoc));
        CHECK(objDoc.triangleCount() == gltfDoc.triangleCount());
        ++checked;
    }
    CHECK(checked == sampleSize);
    std::filesystem::remove_all(outObj);
    std::filesystem::remove_all(outGltf);
}

} // namespace

TEST_CASE("ten models out of the installation match their glTF export", "[model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    // ten rather than the thirty of the sweep: writing both OBJ and glTF for
    // each model costs the plain run more than half a second a model
    checkObjAgainstGltf(root, 10, "th_obj_export_sample");
}

TEST_CASE("thirty models out of the installation match their glTF export", "[.sweep][model][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    checkObjAgainstGltf(root, 30, "th_obj_export_sample_30");
}
