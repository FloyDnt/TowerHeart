// Frames of seven models of the game drawn twice: with the material look the
// shader class gives them (blend byte, mask alpha, normal map, highlight, the
// two classes without light) and with that look stripped back to the colour
// map alone. Hidden from a plain run: the frames are for the eyes of the
// owner, written where TH_SHOTS_DIR points or into the render dump folder.
#include "gl_fixture.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/geometry/material_class.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/render/camera.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/renderer.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace th;
using namespace th::test;

namespace {

std::filesystem::path shotsDir()
{
    const char* env = std::getenv("TH_SHOTS_DIR");
    if (env != nullptr && *env != '\0') {
        std::filesystem::path dir(env);
        std::filesystem::create_directories(dir);
        return dir;
    }
    return renderDumpDir();
}

/// The look of the colour map alone: what the viewer drew before the shader
/// classes were read, the cutout by the shape of the alpha included.
void stripLook(render::Scene& scene, const render::ModelScene& built)
{
    for (const render::ModelPart& part : built.parts) {
        if (part.item < 0) {
            continue;
        }
        render::DrawMaterial& material = scene.items[static_cast<size_t>(part.item)].material;
        material.normalMap.reset();
        material.specularMap.reset();
        material.mask.reset();
        material.alphaFromMask = false;
        material.specularPower = 0.0f;
        material.specularStrength = 0.0f;
        material.blend = false;
        material.unlit = false;
        material.flatColor = false;
        material.color = glm::vec4(1.0f);
        material.alphaTest = part.diffuse && part.diffuse->cutoutAlpha;
    }
}

} // namespace

TEST_CASE("frames of seven models before and after the material look", "[.shots][render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    REQUIRE(gl.context().makeCurrent());

    const ContentRoot content(root);
    REQUIRE(content.valid());
    const Result<project::Catalog> catalog = project::Catalog::build(content);
    REQUIRE(catalog);
    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);
    project::PackCache packs;
    const project::InstallationPacks source(index, packs);

    struct Wanted
    {
        const char* pack;
        const char* chunk;
        const char* file;
    };
    // a metal creature with its fur cut by the mask, a tree with its wind
    // swayed trunk, a reflective per pixel barrel, the beetle as control, a
    // village lantern and a miner helmet of the unlit class, and a plane that
    // is nothing but the flat colour of a Fill record
    const Wanted wanted[] = {
        {"Character Skull Tribe.prp", "[SKULL_TRIBE]OBJ\\0", "boar"},
        {"Env Dwarf - Quarry.prp", "[DWARF_VEGETATION]OBJ\\1", "pine"},
        {"Env Dwarf - Gold Mine.prp", "[DWARF_HH_PROPS]OBJ\\16", "barrel"},
        {"Character Beetle.prp", "[FIRE_BEETLE]OBJ\\10", "beetle"},
        {"Structures Dwarf Surface.prp", "[DWARF_VILLAGE]OBJ\\124", "lantern"},
        {"Character Dwarf.prp", "[DWARF]OBJ\\7", "helmet"},
        {"Structures_Dwarf_HH.prp", "[DWARF_HOMEYHALLS]OBJ\\85", "fill"},
    };

    constexpr u32 kSize = 512;
    const std::filesystem::path dir = shotsDir();
    std::ofstream notes(dir / "materials.txt");
    for (const Wanted& want : wanted) {
        INFO("model " << want.chunk << " of " << want.pack);
        const Result<std::shared_ptr<const container::Pack>> pack = packs.open(root / "Resources" / want.pack);
        REQUIRE(pack);
        Result<render::ModelScene> built = render::loadModelScene(**pack, want.chunk, &source);
        REQUIRE(built);

        notes << want.chunk << "  " << built->model.name << "\n";
        for (const render::ModelPart& part : built->parts) {
            notes << "  " << part.name << ": material " << part.materialChunk << ", unlit "
                  << (part.look.unlit ? "yes" : "no") << ", flat colour " << (part.look.flatColor ? "yes" : "no")
                  << " (" << part.look.color.r << " " << part.look.color.g << " " << part.look.color.b << "), blend "
                  << geometry::blendModeName(part.look.blendMode) << ", cutout " << (part.look.cutout ? "yes" : "no")
                  << ", alpha from mask " << (part.look.alphaFromMask ? "yes" : "no") << ", normal map "
                  << (part.look.normalMap ? part.look.normalMapChunk : std::string("-")) << ", specular power "
                  << part.look.specularPower << ", strength " << part.look.specularStrength << ", specular map "
                  << (part.look.specularMap ? part.look.specularMapChunk : std::string("-")) << ", mask "
                  << (part.look.mask ? part.look.maskChunk : std::string("-")) << "\n";
        }

        render::Scene scene;
        scene.showGrid = false;
        scene.background = glm::vec4(0.12f, 0.13f, 0.16f, 1.0f);
        REQUIRE(render::uploadModelScene(*built, scene));
        render::Camera camera;
        camera.frame(built->boundsMin, built->boundsMax);

        const Result<Bytes> after = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(after);
        CHECK(writeTga(dir / (std::string(want.file) + "_after.tga"), kSize, kSize, *after));

        stripLook(scene, *built);
        const Result<Bytes> before = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(before);
        CHECK(writeTga(dir / (std::string(want.file) + "_before.tga"), kSize, kSize, *before));

        size_t changed = 0;
        for (size_t i = 0; i + 3 < after->size(); i += 4) {
            const int d = std::abs(static_cast<int>((*after)[i]) - static_cast<int>((*before)[i])) +
                          std::abs(static_cast<int>((*after)[i + 1]) - static_cast<int>((*before)[i + 1])) +
                          std::abs(static_cast<int>((*after)[i + 2]) - static_cast<int>((*before)[i + 2]));
            changed += d > 6 ? 1 : 0;
        }
        notes << "  pixels changed by the look: " << changed << " of " << kSize * kSize << "\n";
    }
    CHECK(notes.good());
}
