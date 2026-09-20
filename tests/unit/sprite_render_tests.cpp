// The sprite sheets on screen: a mesh whose declaration carries an anchor per
// vertex is drawn as quads around the anchors, facing the camera, instead of
// the flat sheet the record stores. The synthetic case draws two quads and
// looks where they land; the [game] case draws the oak of the halfling set
// with and without the expansion, and the hidden [.shots] case writes the
// frames of the oak and the pine for the eyes of the owner.
#include "gl_fixture.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/geometry/model.hpp>
#include <th/render/camera.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>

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

/// Two sprite quads of the game's shape: four vertices per anchor, the
/// positions the corner offsets in the plane y = 0, x to the right and z up.
geometry::Mesh twoSprites()
{
    geometry::Mesh mesh;
    mesh.name = "sprites";
    mesh.layout.stride = 48;
    mesh.layout.attributes = {
        {0, 0, geometry::AttributeUsage::SpriteAnchor, 2, 0, 12}, {0, 0, geometry::AttributeUsage::Position, 2, 12, 12},
        {0, 0, geometry::AttributeUsage::Normal, 2, 24, 12},      {0, 0, geometry::AttributeUsage::TexCoord, 1, 36, 8},
        {0, 0, geometry::AttributeUsage::Color, 15, 44, 4},
    };
    const Vec3 anchors[2] = {{-2.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}};
    const f32 corners[4][2] = {{-0.5f, 0.4f}, {-0.5f, -0.4f}, {0.5f, 0.4f}, {0.5f, -0.4f}};
    const f32 uvs[4][2] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
    for (const Vec3& anchor : anchors) {
        const u32 base = static_cast<u32>(mesh.vertices.size());
        for (int i = 0; i < 4; ++i) {
            geometry::Vertex v;
            v.position = {corners[i][0], 0.0f, corners[i][1]};
            v.normal = {0.0f, 1.0f, 0.0f};
            v.uv = {uvs[i][0], uvs[i][1]};
            mesh.vertices.push_back(v);
            mesh.spriteAnchors.push_back(anchor);
        }
        for (const u32 index : {0u, 1u, 3u, 0u, 3u, 2u}) {
            mesh.indices.push_back(base + index);
        }
    }
    return mesh;
}

bool isBackground(const Bytes& rgba, size_t i, const glm::vec4& background)
{
    const int r = static_cast<int>(background.r * 255.0f + 0.5f);
    const int g = static_cast<int>(background.g * 255.0f + 0.5f);
    const int b = static_cast<int>(background.b * 255.0f + 0.5f);
    return std::abs(static_cast<int>(rgba[i]) - r) <= 2 && std::abs(static_cast<int>(rgba[i + 1]) - g) <= 2 &&
           std::abs(static_cast<int>(rgba[i + 2]) - b) <= 2;
}

/// Pixels of the frame that are not the background, and how many of them lie
/// left of the middle column.
struct Coverage
{
    size_t drawn = 0;
    size_t left = 0;
    size_t right = 0;
};

Coverage coverageOf(const Bytes& rgba, u32 size, const glm::vec4& background)
{
    Coverage out;
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const size_t i = (static_cast<size_t>(y) * size + x) * 4;
            if (isBackground(rgba, i, background)) {
                continue;
            }
            ++out.drawn;
            (x < size / 2 ? out.left : out.right) += 1;
        }
    }
    return out;
}

} // namespace

TEST_CASE("a sprite sheet draws its quads around the anchors, facing the camera", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(twoSprites()));
    auto solid = std::make_shared<render::GpuTexture>();
    REQUIRE(solid->uploadSolid(255, 40, 40));

    render::Scene scene;
    scene.showGrid = false;
    render::DrawItem item;
    item.mesh = mesh;
    item.material.diffuse = solid;
    item.material.unlit = true;
    item.pickId = 7;
    item.spriteSheet = true;
    scene.items.push_back(item);

    // the camera stands on +Z and looks at the origin: the anchors sit left
    // and right of the middle, the quads have to show as two patches there
    render::Camera camera;
    camera.setTarget(glm::vec3(0.0f));
    camera.setDistance(10.0f);
    camera.setAngles(0.0f, 0.0f);
    camera.setFov(50.0f);
    constexpr u32 kSize = 128;
    const Result<Bytes> front = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(front);
    const Coverage sprites = coverageOf(*front, kSize, scene.background);
    CHECK(sprites.drawn > 150);
    CHECK(sprites.left > 60);
    CHECK(sprites.right > 60);
    // the middle column stays empty: nothing is drawn at the origin
    for (u32 y = 0; y < kSize; ++y) {
        CHECK(isBackground(*front, (static_cast<size_t>(y) * kSize + kSize / 2) * 4, scene.background));
    }
    // the pick pass expands the quads the same way
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, kSize / 4 + 1, kSize / 2) == 7);
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, kSize / 2, kSize / 2) == 0);

    // turned a quarter around the up axis the quads still face the camera and
    // cover about as much of the frame; drawn flat they would be edge on
    camera.setAngles(1.5707963f, 0.0f);
    const Result<Bytes> side = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(side);
    const Coverage turned = coverageOf(*side, kSize, scene.background);
    CHECK(turned.drawn > sprites.drawn / 2);

    // without the switch the record is drawn as stored: a sheet in the plane
    // y = 0 seen edge on from the front, a sliver at most
    scene.items[0].spriteSheet = false;
    const Result<Bytes> flat = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(flat);
    CHECK(coverageOf(*flat, kSize, scene.background).drawn < sprites.drawn / 4);
}

TEST_CASE("the oak of the halfling set grows a crown out of its sprite sheet", "[render][gl][game]")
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

    // the oak keeps its meshes, materials and maps in its own pack
    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Env Halfling.prp");
    REQUIRE(pack);
    Result<render::ModelScene> built = render::loadModelScene(*pack, "[HALFLING_VEGETATION]OBJ\\0", nullptr);
    REQUIRE(built);
    REQUIRE(built->parts.size() == 3);
    const render::ModelPart* leaves = nullptr;
    for (const render::ModelPart& part : built->parts) {
        if (part.spriteSheet) {
            REQUIRE(leaves == nullptr);
            leaves = &part;
        }
    }
    REQUIRE(leaves != nullptr);
    CHECK(leaves->name == "D0_Oak_Trunk_PARTICLE");
    CHECK(leaves->vertexCount == 804);
    CHECK(leaves->mesh->spriteAnchors.size() == 804);
    // the crown reaches up to the anchors, not just the sheet at the foot
    CHECK(built->boundsMax.y > 11.0f);

    render::Scene scene;
    scene.showGrid = false;
    REQUIRE(render::uploadModelScene(*built, scene));
    REQUIRE(leaves->item >= 0);
    CHECK(scene.items[static_cast<size_t>(leaves->item)].spriteSheet);
    render::Camera camera;
    camera.frame(built->boundsMin, built->boundsMax);

    constexpr u32 kSize = 256;
    const Result<Bytes> crown = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(crown);
    scene.items[static_cast<size_t>(leaves->item)].spriteSheet = false;
    const Result<Bytes> sheet = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(sheet);
    const Coverage withCrown = coverageOf(*crown, kSize, scene.background);
    const Coverage withSheet = coverageOf(*sheet, kSize, scene.background);
    // the leaves cover far more of the frame than the trunk and the branches
    CHECK(withCrown.drawn > withSheet.drawn * 3 / 2);
}

TEST_CASE("frames of two trees with and without their sprite crowns", "[.shots][render][gl][game]")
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

    struct Wanted
    {
        const char* pack;
        const char* chunk;
        const char* file;
    };
    const Wanted wanted[] = {
        {"Env Halfling.prp", "[HALFLING_VEGETATION]OBJ\\0", "oak"},
        {"Env Dwarf - Quarry.prp", "[DWARF_VEGETATION]OBJ\\1", "pine"},
    };
    constexpr u32 kSize = 512;
    const std::filesystem::path dir = shotsDir();
    std::ofstream notes(dir / "crowns.txt");
    for (const Wanted& want : wanted) {
        INFO("model " << want.chunk << " of " << want.pack);
        Result<container::Pack> pack = container::Pack::open(root / "Resources" / want.pack);
        REQUIRE(pack);
        Result<render::ModelScene> built = render::loadModelScene(*pack, want.chunk, nullptr);
        REQUIRE(built);
        render::Scene scene;
        scene.showGrid = false;
        REQUIRE(render::uploadModelScene(*built, scene));
        render::Camera camera;
        camera.frame(built->boundsMin, built->boundsMax);

        notes << want.chunk << "  " << built->model.name << "\n";
        for (const render::ModelPart& part : built->parts) {
            notes << "  " << part.name << ": " << part.vertexCount << " vertices"
                  << (part.spriteSheet ? ", sprite sheet of " + std::to_string(part.triangleCount / 2) + " quads"
                                       : std::string())
                  << "\n";
        }
        const Result<Bytes> after = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(after);
        CHECK(writeTga(dir / (std::string(want.file) + "_after.tga"), kSize, kSize, *after));
        for (render::DrawItem& item : scene.items) {
            item.spriteSheet = false;
        }
        const Result<Bytes> before = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(before);
        CHECK(writeTga(dir / (std::string(want.file) + "_before.tga"), kSize, kSize, *before));
        notes << "  pixels drawn: " << coverageOf(*before, kSize, scene.background).drawn << " as stored, "
              << coverageOf(*after, kSize, scene.background).drawn << " with the crown\n";
    }
    CHECK(notes.good());
}
