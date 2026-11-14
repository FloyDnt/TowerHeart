// The material side of the model exporter: what the shader class of a record
// turns into in a glTF document. Synthetic packs carry one model with one
// material each, so every channel of every written picture is known.
#include "geometry_builders.hpp"
#include "gltf_reader.hpp"
#include "image_builders.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/export/gltf_writer.hpp>
#include <th/export/model_exporter.hpp>
#include <th/geometry/material_class.hpp>
#include <th/image/png.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using namespace th::exporter;
using Catch::Approx;

namespace {

/// A 4 x 4 BGRA32 level, one texel at a time.
Bytes bgraLevel(const std::function<std::array<u8, 4>(u32 x, u32 y)>& texel)
{
    Bytes out;
    for (u32 y = 0; y < 4; ++y) {
        for (u32 x = 0; x < 4; ++x) {
            const std::array<u8, 4> bgra = texel(x, y);
            out.insert(out.end(), bgra.begin(), bgra.end());
        }
    }
    return out;
}

Bytes pictureRecordOf(const std::string& chunk, const std::string& name, Bytes pixels)
{
    test::TextureOptions options;
    options.chunk = chunk;
    options.name = name;
    options.levels = {test::LevelSpec{4, 4, test::kCodeBgra32, std::move(pixels)}};
    return test::pixelTextureRecord(options);
}

/// A rigid mesh under a model of one slot, both naming the material of the test.
std::vector<Bytes> modelRecords()
{
    test::MeshOptions mesh;
    mesh.skinned = false;
    mesh.matrices = 0;
    mesh.stride = static_cast<i32>(test::kRigidStride);
    test::ModelOptions model;
    test::MeshSlot slot;
    model.slots = {slot};
    return {test::meshRecord(mesh), test::modelRecord(model)};
}

Result<GltfScene> sceneOf(const Bytes& pack, std::vector<std::string>& warnings)
{
    Result<container::Pack> opened = container::Pack::fromMemory(pack);
    REQUIRE(opened);
    const ExportContext context;
    return buildGltfScene(*opened, "[TEST]OBJ\\0", context, warnings);
}

/// The warnings about the material alone: the synthetic model record carries
/// a scale the document leaves out, which is a warning of its own.
std::vector<std::string> materialWarnings(const std::vector<std::string>& warnings)
{
    std::vector<std::string> out;
    for (const std::string& warning : warnings) {
        if (warning.find("scale") == std::string::npos) {
            out.push_back(warning);
        }
    }
    return out;
}

} // namespace

TEST_CASE("a metal material goes out cut by its mask, its normal map as RGB and its numbers as extras",
          "[model][export][material]")
{
    // the colour map is opaque: on Metal the alpha lives in the red of the mask,
    // clear on the left half and solid on the right
    const Bytes colour = bgraLevel([](u32, u32) { return std::array<u8, 4>{10, 20, 200, 255}; });
    const Bytes normal = bgraLevel([](u32, u32) { return std::array<u8, 4>{0, 128, 0, 128}; }); // flat: y and x mid
    const Bytes mask = bgraLevel([](u32 x, u32) { return std::array<u8, 4>{0, 255, x < 2 ? u8(0) : u8(255), 255}; });
    const Bytes specular = bgraLevel([](u32, u32) { return std::array<u8, 4>{255, 255, 255, 255}; });

    test::MaterialOptions material;
    material.shaderClass = 36;
    material.flags = 0x7f;
    material.slots = {
        {30, "[]TX\\0", "Colour.dds", false},
        {42, "[]TX\\1", "Normal.dds", false},
        {44, "[]TX\\2", "Mask.dds", false},
        {49, "[]TX\\3", "Spec.dds", false},
    };
    material.emptySlots = {43};
    material.scalars = {{45, 0.5f}, {46, 2.0f}, {47, 16.0f}, {52, 3.0f}};

    std::vector<Bytes> records = modelRecords();
    records.push_back(pictureRecordOf("[TEST]TX\\0", "Colour.dds", colour));
    records.push_back(pictureRecordOf("[TEST]TX\\1", "Normal.dds", normal));
    records.push_back(pictureRecordOf("[TEST]TX\\2", "Mask.dds", mask));
    records.push_back(pictureRecordOf("[TEST]TX\\3", "Spec.dds", specular));
    records.push_back(test::materialRecord(material));

    std::vector<std::string> warnings;
    Result<GltfScene> scene = sceneOf(test::packOf(records, "Material Export"), warnings);
    REQUIRE(scene);
    const std::vector<std::string> aboutMaterial = materialWarnings(warnings);
    INFO((aboutMaterial.empty() ? std::string("no warnings") : aboutMaterial.front()));
    CHECK(aboutMaterial.empty());
    REQUIRE(scene->materials.size() == 1);
    const GltfMaterial& entry = scene->materials[0];
    CHECK(entry.alphaMode == GltfAlphaMode::Mask);
    CHECK(entry.alphaCutoff == Approx(0.5f));
    REQUIRE(entry.baseColorTexture >= 0);
    REQUIRE(entry.normalTexture >= 0);
    REQUIRE(entry.specularColorTexture >= 0);
    CHECK(entry.baseColorTexture != entry.normalTexture);

    // the colour map went out rebuilt with the red of the mask as its alpha
    const GltfTexture& base = scene->textures[static_cast<size_t>(entry.baseColorTexture)];
    CHECK(base.derived);
    REQUIRE(base.image);
    CHECK(base.image->format == image::PixelFormat::Rgba8);
    REQUIRE(base.image->levels.size() == 1);
    const Bytes& baseTexels = base.image->levels[0].data;
    REQUIRE(baseTexels.size() == 4 * 4 * 4);
    CHECK(baseTexels[0] == 200); // red of the colour map
    CHECK(baseTexels[1] == 20);
    CHECK(baseTexels[2] == 10);
    CHECK(baseTexels[3] == 0);           // left column: clear in the mask
    CHECK(baseTexels[3 * 4 + 3] == 255); // right column: solid

    // the two channel normal map became a three channel one: a flat normal
    // reads (128, 128, 255)
    const GltfTexture& bumps = scene->textures[static_cast<size_t>(entry.normalTexture)];
    CHECK(bumps.derived);
    REQUIRE(bumps.image);
    const Bytes& normalTexels = bumps.image->levels[0].data;
    REQUIRE(normalTexels.size() == 4 * 4 * 4);
    CHECK(normalTexels[0] == 128);
    CHECK(normalTexels[1] == 128);
    CHECK(normalTexels[2] == 255);
    CHECK(normalTexels[3] == 255);

    // the specular colour map goes out as it is
    CHECK_FALSE(scene->textures[static_cast<size_t>(entry.specularColorTexture)].derived);

    // and the record beyond glTF rides as extras
    REQUIRE(entry.extras.isObject());
    CHECK(entry.extras.get("shaderClass").asInt(-1) == 36);
    CHECK(entry.extras.get("materialType").asString() == "Metal");
    CHECK(entry.extras.get("blendMode").asString() == "alphaTest");
    CHECK(entry.extras.get("blendByte").asInt(-1) == 0x7f);
    CHECK(entry.extras.get("specularPower").asNumber(0) == Approx(16.0));
    CHECK(entry.extras.get("specularStrength").asNumber(0) == Approx(2.0));
    CHECK(entry.extras.get("fresnelMin").asNumber(0) == Approx(0.5));
    CHECK(entry.extras.get("fresnelMax").asNumber(0) == Approx(3.0));
    CHECK(entry.extras.get("numbers").get("47").asNumber(0) == Approx(16.0));

    if (!image::pngWriterAvailable()) {
        SKIP("this build carries no PNG writer");
    }
    const std::filesystem::path dir = scratchFolder("th_gltf_metal");
    const Result<GltfOutput> written = writeGltf(*scene, dir / "metal.gltf");
    REQUIRE(written);
    const thtest::GltfDocument doc = thtest::readGltf(dir / "metal.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.materials.size() == 1);
    CHECK(doc.materials[0].alphaMode == "MASK");
    CHECK(doc.materials[0].normalTexture >= 0);
    // the extension is declared and the material carries it and its extras
    REQUIRE(doc.json.has("extensionsUsed"));
    REQUIRE(doc.json.get("extensionsUsed").asArray().size() == 1);
    CHECK(doc.json.get("extensionsUsed").asArray()[0].asString() == "KHR_materials_specular");
    const json::Value& material0 = doc.json.get("materials").asArray()[0];
    REQUIRE(material0.has("extensions"));
    CHECK(material0.get("extensions").get("KHR_materials_specular").has("specularColorTexture"));
    CHECK(material0.get("extras").get("shaderClass").asInt(-1) == 36);
    // three pictures beside the document: the cut colour map, the RGB normal
    // map and the specular colour map, the two derived ones under names of
    // their own. A picture built here is named after the records it was built
    // out of, so two documents of one folder write one file and not two.
    REQUIRE(doc.images.size() == 3);
    std::vector<std::string> pictures;
    for (const std::filesystem::directory_entry& beside : std::filesystem::directory_iterator(dir)) {
        if (file::extension(beside.path()) == "png") {
            pictures.push_back(file::toUtf8(beside.path().filename()));
        }
    }
    std::sort(pictures.begin(), pictures.end());
    CHECK(pictures ==
          std::vector<std::string>{"[TEST]TX_0_cutout_[TEST]TX_2.png", "[TEST]TX_1_normal.png", "[TEST]TX_3.png"});
}

TEST_CASE("a fill material goes out as its flat colour, lit by nothing", "[model][export][material]")
{
    // FillColorR/G/B are fields 42, 43 and 44; a component the record leaves
    // out is one, which is how the files spell white
    test::MaterialOptions material;
    material.shaderClass = 22;
    material.flags = 0x00;
    material.scalars = {{42, 0.0f}, {44, 0.25f}};

    std::vector<Bytes> records = modelRecords();
    records.push_back(test::materialRecord(material));

    std::vector<std::string> warnings;
    Result<GltfScene> scene = sceneOf(test::packOf(records, "Fill Export"), warnings);
    REQUIRE(scene);
    REQUIRE(scene->materials.size() == 1);
    const GltfMaterial& entry = scene->materials[0];
    CHECK(entry.baseColorTexture == -1);
    CHECK(entry.unlit);
    CHECK(entry.baseColorFactor[0] == Approx(0.0f));
    CHECK(entry.baseColorFactor[1] == Approx(1.0f)); // the field the record leaves out
    CHECK(entry.baseColorFactor[2] == Approx(0.25f));
    CHECK(entry.baseColorFactor[3] == Approx(1.0f)); // not blended, so opaque
    CHECK(entry.extras.get("shadingModel").asString() == "fill");
    CHECK(materialWarnings(warnings).empty());

    if (!image::pngWriterAvailable()) {
        SKIP("this build carries no PNG writer");
    }
    const std::filesystem::path dir = scratchFolder("th_gltf_fill");
    const Result<GltfOutput> written = writeGltf(*scene, dir / "fill.gltf");
    REQUIRE(written);
    const thtest::GltfDocument doc = thtest::readGltf(dir / "fill.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.json.has("extensionsUsed"));
    REQUIRE(doc.json.get("extensionsUsed").asArray().size() == 1);
    CHECK(doc.json.get("extensionsUsed").asArray()[0].asString() == "KHR_materials_unlit");
    const json::Value& material0 = doc.json.get("materials").asArray()[0];
    REQUIRE(material0.has("extensions"));
    CHECK(material0.get("extensions").has("KHR_materials_unlit"));
    const json::Value& factor = material0.get("pbrMetallicRoughness").get("baseColorFactor");
    REQUIRE(factor.asArray().size() == 4);
    CHECK(factor.asArray()[0].asNumber(-1) == Approx(0.0));
    CHECK(factor.asArray()[2].asNumber(-1) == Approx(0.25));
    CHECK(doc.images.empty());
}

TEST_CASE("the unlit class goes out with its colour map and no light", "[model][export][material]")
{
    const Bytes colour = bgraLevel([](u32, u32) { return std::array<u8, 4>{5, 6, 7, 255}; });
    test::MaterialOptions material;
    material.shaderClass = 32;
    material.flags = 0x01;
    material.scalars = {{41, 0.5f}};
    material.slots = {{30, "[]TX\\0", "Glass.dds", false}};

    std::vector<Bytes> records = modelRecords();
    records.push_back(pictureRecordOf("[TEST]TX\\0", "Glass.dds", colour));
    records.push_back(test::materialRecord(material));

    std::vector<std::string> warnings;
    Result<GltfScene> scene = sceneOf(test::packOf(records, "Unlit Export"), warnings);
    REQUIRE(scene);
    REQUIRE(scene->materials.size() == 1);
    const GltfMaterial& entry = scene->materials[0];
    CHECK(entry.unlit);
    CHECK(entry.baseColorTexture >= 0);
    CHECK(entry.alphaMode == GltfAlphaMode::Blend);
    // the class carries no flat colour of its own, so the factor stays white
    CHECK(entry.baseColorFactor[0] == Approx(1.0f));
    CHECK(entry.baseColorFactor[3] == Approx(1.0f));
    CHECK(entry.extras.get("shadingModel").asString() == "unlit");
    CHECK(entry.extras.get("materialType").asString() == "Default");
    CHECK(materialWarnings(warnings).empty());
}

TEST_CASE("a class whose programs read no vertex colour writes no COLOR_0", "[model][export][material]")
{
    // a rigid mesh with a colour element, a dark one: the builder writes the
    // bytes 11 + i, 21 + i, 31 + i and an alpha of 255
    test::MeshOptions mesh;
    mesh.skinned = false;
    mesh.matrices = 0;
    mesh.color = true;
    mesh.stride = static_cast<i32>(test::kColoredRigidStride);
    test::ModelOptions model;
    model.slots = {test::MeshSlot{}};
    const std::filesystem::path dir = scratchFolder("th_gltf_no_colour");
    for (const u8 shaderClass : {u8{22}, u8{32}}) {
        INFO(static_cast<int>(shaderClass));
        test::MaterialOptions material;
        material.shaderClass = shaderClass;
        material.flags = 0x00;
        std::vector<std::string> warnings;
        Result<GltfScene> scene =
            sceneOf(test::packOf({test::meshRecord(mesh), test::modelRecord(model), test::materialRecord(material)},
                                 "No Colour"),
                    warnings);
        REQUIRE(scene);
        REQUIRE(scene->materials.size() == 1);
        CHECK_FALSE(scene->materials[0].vertexColor);
        // an alpha other than 255 goes apart as it does on any class
        geometry::Mesh& coloured = scene->parts[0].mesh;
        REQUIRE(coloured.hasVertexColors());
        REQUIRE(coloured.vertices.size() == 3);
        coloured.vertices[1].color = (coloured.vertices[1].color & 0x00FFFFFFu) | (100u << 24);
        const std::filesystem::path path = dir / (std::to_string(shaderClass) + ".gltf");
        REQUIRE(writeGltf(*scene, path));
        const thtest::GltfDocument doc = thtest::readGltf(path);
        INFO(doc.report());
        REQUIRE(doc.valid());
        const thtest::GltfPrimitive& primitive = doc.meshes[0].primitives[0];
        CHECK_FALSE(primitive.hasColors);
        CHECK_FALSE(
            doc.json.get("meshes").asArray()[0].get("primitives").asArray()[0].get("attributes").has("COLOR_0"));
        REQUIRE(primitive.hasVertexAlpha);
        CHECK(primitive.vertexAlpha == std::vector<u8>{255, 100, 255});
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("the blend byte of a default material says how its alpha reads", "[model][export][material]")
{
    struct Case
    {
        bool hasByte;
        u8 byte;
        std::vector<test::MaterialScalarSpec> scalars;
        GltfAlphaMode expected;
        const char* mode;
    };
    const std::vector<Case> cases{
        {true, 0x01, {{41, 0.6f}}, GltfAlphaMode::Blend, "blend"}, {true, 0x06, {}, GltfAlphaMode::Blend, "effect"},
        {true, 0x7f, {}, GltfAlphaMode::Mask, "alphaTest"},        {true, 0x00, {}, GltfAlphaMode::Opaque, "opaque"},
        {false, 0x00, {}, GltfAlphaMode::Opaque, "opaque"},
    };
    const Bytes colour = bgraLevel([](u32, u32) { return std::array<u8, 4>{30, 60, 90, 255}; });
    for (const Case& c : cases) {
        INFO("byte " << (c.hasByte ? std::to_string(c.byte) : std::string("absent")));
        test::MaterialOptions material;
        material.shaderClass = 8;
        material.hasFlags = c.hasByte;
        material.flags = c.byte;
        material.slots = {{30, "[]TX\\0", "Colour.dds", false}};
        material.scalars = c.scalars;
        std::vector<Bytes> records = modelRecords();
        records.push_back(pictureRecordOf("[TEST]TX\\0", "Colour.dds", colour));
        records.push_back(test::materialRecord(material));

        std::vector<std::string> warnings;
        Result<GltfScene> scene = sceneOf(test::packOf(records, "Blend Export"), warnings);
        REQUIRE(scene);
        REQUIRE(scene->materials.size() == 1);
        const GltfMaterial& entry = scene->materials[0];
        CHECK(entry.alphaMode == c.expected);
        CHECK(entry.normalTexture == -1);
        CHECK(entry.specularColorTexture == -1);
        REQUIRE(entry.baseColorTexture >= 0);
        CHECK_FALSE(scene->textures[static_cast<size_t>(entry.baseColorTexture)].derived); // no mask on this class
        CHECK(entry.extras.get("blendMode").asString() == c.mode);
        CHECK(entry.extras.get("materialType").asString() == "Default Vertex Lighting");
        if (!c.scalars.empty()) {
            CHECK(entry.extras.get("blendValue").asNumber(0) == Approx(0.6));
        } else {
            CHECK_FALSE(entry.extras.has("blendValue"));
        }
        CHECK(materialWarnings(warnings).empty());
    }
}

TEST_CASE("a material of a class the table does not know goes out with its colour map and a warning",
          "[model][export][material]")
{
    const Bytes colour = bgraLevel([](u32, u32) { return std::array<u8, 4>{1, 2, 3, 255}; });
    test::MaterialOptions material;
    material.shaderClass = 55;
    material.flags = 0x00;
    material.slots = {{30, "[]TX\\0", "Colour.dds", false}};
    material.scalars = {{50, 1.0f}, {51, 0.5f}};
    std::vector<Bytes> records = modelRecords();
    records.push_back(pictureRecordOf("[TEST]TX\\0", "Colour.dds", colour));
    records.push_back(test::materialRecord(material));

    std::vector<std::string> warnings;
    Result<GltfScene> scene = sceneOf(test::packOf(records, "Odd Export"), warnings);
    REQUIRE(scene);
    REQUIRE(scene->materials.size() == 1);
    CHECK(scene->materials[0].alphaMode == GltfAlphaMode::Opaque);
    CHECK(scene->materials[0].baseColorTexture >= 0);
    CHECK(scene->materials[0].normalTexture == -1);
    CHECK(scene->materials[0].extras.get("shaderClass").asInt(-1) == 55);
    CHECK_FALSE(scene->materials[0].extras.has("materialType"));
    CHECK(scene->materials[0].extras.get("numbers").get("50").asNumber(0) == Approx(1.0));
    const std::vector<std::string> aboutMaterial = materialWarnings(warnings);
    REQUIRE(aboutMaterial.size() == 1);
    CHECK(aboutMaterial[0].find("shader class 55") != std::string::npos);
}
