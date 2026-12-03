// Offscreen rendering smoke tests. They need a GPU with an OpenGL 4.5 driver,
// so every [gl] test skips itself when the context cannot be created (the CI
// runner has no GPU and stops at the legacy 1.1 software context).

#include "gl_fixture.hpp"
#include "mini_pack.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/loader.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/offscreen.hpp>
#include <th/render/playback.hpp>
#include <th/render/renderer.hpp>
#include <th/render/thumbnail.hpp>

#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

TEST_CASE("an offscreen context provides OpenGL 4.5", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    render::OffscreenContext& context = gl.context();
    REQUIRE(context.makeCurrent());
    CHECK(context.major() * 10 + context.minor() >= 45);
    CHECK_FALSE(context.glVersion().empty());
    CHECK_FALSE(context.vendor().empty());
    CHECK_FALSE(context.gpuName().empty());
    CHECK(gl.renderer().ready());
}

TEST_CASE("the grid renders offscreen and the result is deterministic", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    const render::Scene scene; // the default scene shows only the grid
    const render::Camera camera;
    constexpr u32 kSize = 256;

    Result<Bytes> first = gl.renderer().renderToImage(scene, camera, kSize, kSize);
    REQUIRE(first);
    REQUIRE(first->size() == static_cast<size_t>(kSize) * kSize * 4);

    // the clear colour quantised to bytes; grid pixels differ from it
    const u8 clear[3] = {static_cast<u8>(scene.background.r * 255.0f + 0.5f),
                         static_cast<u8>(scene.background.g * 255.0f + 0.5f),
                         static_cast<u8>(scene.background.b * 255.0f + 0.5f)};
    size_t gridPixels = 0;
    for (size_t i = 0; i < first->size(); i += 4) {
        const bool background = std::abs(static_cast<int>((*first)[i]) - clear[0]) <= 1 &&
                                std::abs(static_cast<int>((*first)[i + 1]) - clear[1]) <= 1 &&
                                std::abs(static_cast<int>((*first)[i + 2]) - clear[2]) <= 1;
        if (!background) {
            ++gridPixels;
        }
    }
    const size_t total = static_cast<size_t>(kSize) * kSize;
    INFO("grid pixels: " << gridPixels << " of " << total);
    CHECK(gridPixels > total / 200);
    CHECK(gridPixels < total / 2);

#ifndef NDEBUG
    // a debug build times the passes on the GPU; the grid is lines alone
    CHECK(gl.renderer().passTimes().linesMs > 0.0);
#endif

    Result<Bytes> second = gl.renderer().renderToImage(scene, camera, kSize, kSize);
    REQUIRE(second);
    // compared as a single answer: expanding a failed comparison of two 256 KB
    // buffers is what overflows the stack of the reporter, not the buffers
    const bool identical =
        first->size() == second->size() && std::memcmp(first->data(), second->data(), first->size()) == 0;
    CHECK(identical);

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "towerheart_render";
    std::filesystem::create_directories(dir);
    CHECK(writeTga(dir / "grid_256.tga", kSize, kSize, *first));
}

TEST_CASE("reloading shaders without touching the files is a no-op", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    const render::Scene scene;
    const render::Camera camera;
    constexpr u32 kSize = 64;

    Result<Bytes> before = gl.renderer().renderToImage(scene, camera, kSize, kSize);
    REQUIRE(before);

    // in a debug build this walks shaders/*.vert|*.frag and finds every mtime
    // unchanged since Renderer::initialize(); in release the call does nothing
    gl.renderer().reloadChangedShaders();
    gl.renderer().reloadChangedShaders();

    Result<Bytes> after = gl.renderer().renderToImage(scene, camera, kSize, kSize);
    REQUIRE(after);
    const bool identical =
        before->size() == after->size() && std::memcmp(before->data(), after->data(), before->size()) == 0;
    CHECK(identical);
}

// ------------------------------------------------------------- static meshes

namespace {

/// 5:6:5 colours whose expansion to eight bits is the same under every
/// implementation, so a decoded block can be compared exactly.
constexpr u16 kRed565 = 0xF800;
constexpr u16 kGreen565 = 0x07E0;
constexpr u16 kBlue565 = 0x001F;
constexpr u16 kWhite565 = 0xFFFF;

struct Rgb
{
    u8 r = 0, g = 0, b = 0;
};

/// One BC1 block of a single colour: both endpoints carry it and every index
/// selects the first endpoint, so no interpolated value is involved.
void appendBlock(Bytes& out, u16 color)
{
    const u8 low = static_cast<u8>(color & 0xFF);
    const u8 high = static_cast<u8>(color >> 8);
    out.insert(out.end(), {low, high, low, high, 0, 0, 0, 0});
}

/// One BC1 block that is entirely a hole: the ordered endpoints put the format
/// into its one bit alpha mode and every index selects the transparent slot.
void appendClearBlock(Bytes& out)
{
    out.insert(out.end(), {0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF});
}

/// 8x8 BC1 image built from four blocks, one per quadrant. A 2x2 image would
/// be a single block, and a block carries only two colours that decode the same
/// way on every GPU, so the known colours are spread over four blocks instead.
image::Image quadrantTexture()
{
    image::Image texture;
    texture.name = "quadrants";
    texture.format = image::PixelFormat::Bc1;
    texture.source = image::SourceFormat::Dxt1;
    texture.width = texture.height = 8;
    image::MipLevel level;
    level.width = level.height = 8;
    appendBlock(level.data, kRed565);   // top left
    appendBlock(level.data, kGreen565); // top right
    appendBlock(level.data, kBlue565);  // bottom left
    appendBlock(level.data, kWhite565); // bottom right
    texture.levels.push_back(std::move(level));
    return texture;
}

Rgb pixelAt(const Bytes& rgba, u32 size, u32 x, u32 y)
{
    const size_t i = (static_cast<size_t>(y) * size + x) * 4;
    return {rgba[i], rgba[i + 1], rgba[i + 2]};
}

} // namespace

TEST_CASE("a block compressed texture reaches the GPU with its own colours", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    auto texture = std::make_shared<render::GpuTexture>();
    REQUIRE(texture->upload(quadrantTexture(), true));
    CHECK(texture->width() == 8);
    CHECK(texture->levels() == 1);

    render::Camera camera;
    camera.setTarget(glm::vec3(0.0f));
    camera.setDistance(5.0f);
    camera.setAngles(0.0f, 0.0f);
    camera.setFov(50.0f);
    // the quad stops short of the frame edge, so every sampled pixel sits well
    // inside its quadrant and linear filtering has only equal texels to blend
    const float half = 5.0f * std::tan(glm::radians(25.0f)) * 0.9f;

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(quadMesh(half)));
    CHECK(mesh->indexCount() == 6);

    render::Scene scene;
    scene.showGrid = false;
    render::DrawItem item;
    item.mesh = mesh;
    item.material.diffuse = texture;
    item.material.unlit = true;
    item.material.doubleSided = false; // the clockwise quad has to survive culling
    scene.items.push_back(item);

    constexpr u32 kSize = 64;
    const Result<Bytes> pixels = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(pixels);
    REQUIRE(pixels->size() == static_cast<size_t>(kSize) * kSize * 4);

    const Rgb topLeft = pixelAt(*pixels, kSize, kSize / 4, kSize / 4);
    const Rgb topRight = pixelAt(*pixels, kSize, kSize * 3 / 4, kSize / 4);
    const Rgb bottomLeft = pixelAt(*pixels, kSize, kSize / 4, kSize * 3 / 4);
    const Rgb bottomRight = pixelAt(*pixels, kSize, kSize * 3 / 4, kSize * 3 / 4);
    CHECK(topLeft.r == 255);
    CHECK(topLeft.g == 0);
    CHECK(topLeft.b == 0);
    CHECK(topRight.r == 0);
    CHECK(topRight.g == 255);
    CHECK(topRight.b == 0);
    CHECK(bottomLeft.r == 0);
    CHECK(bottomLeft.g == 0);
    CHECK(bottomLeft.b == 255);
    CHECK(bottomRight.r == 255);
    CHECK(bottomRight.g == 255);
    CHECK(bottomRight.b == 255);
}

TEST_CASE("the renderer puts the pipeline state back", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    // a state no pass of the renderer would leave behind on its own
    glFrontFace(GL_CCW);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_FALSE); // the outline pass of a selected item turns this off itself
    glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
    glViewport(0, 0, 17, 19);
    GLuint uniformBuffer = 0;
    glGenBuffers(1, &uniformBuffer);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, uniformBuffer); // the bone palette slot

    render::Scene scene;
    render::DrawItem item;
    item.mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(item.mesh->upload(quadMesh(1.0f)));
    item.material.doubleSided = false;
    item.selected = true; // so that the outline pass runs as well
    item.pickId = 3;
    scene.items.push_back(item);
    const render::Camera camera;
    REQUIRE(gl.renderer().renderToImage(scene, camera, 64, 64, 0));
    // and the pick pass, which binds a framebuffer of its own on top; what it
    // answers is the subject of another test, the state it leaves is this one
    const u32 picked = gl.renderer().pick(scene, camera, 64, 64, 32, 32);
    CHECK((picked == 0 || picked == item.pickId));

    GLint value = 0;
    glGetIntegerv(GL_FRONT_FACE, &value);
    CHECK(value == GL_CCW);
    glGetIntegerv(GL_CULL_FACE_MODE, &value);
    CHECK(value == GL_FRONT);
    glGetIntegerv(GL_DEPTH_FUNC, &value);
    CHECK(value == GL_ALWAYS);
    CHECK(glIsEnabled(GL_CULL_FACE) == GL_TRUE);
    CHECK(glIsEnabled(GL_BLEND) == GL_FALSE);
    CHECK(glIsEnabled(GL_DEPTH_TEST) == GL_TRUE);
    GLboolean depthWrite = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
    CHECK(depthWrite == GL_FALSE);
    GLfloat color[4] = {0, 0, 0, 0};
    glGetFloatv(GL_COLOR_CLEAR_VALUE, color);
    CHECK(color[0] == 0.25f);
    CHECK(color[2] == 0.75f);
    GLint viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    CHECK(viewport[2] == 17);
    CHECK(viewport[3] == 19);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &value);
    CHECK(value == 0);
    glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &value);
    CHECK(static_cast<GLuint>(value) == uniformBuffer);
    glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 0, &value);
    CHECK(static_cast<GLuint>(value) == uniformBuffer);

    glBindBufferBase(GL_UNIFORM_BUFFER, 0, 0); // back to the defaults the other tests expect
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
    glDeleteBuffers(1, &uniformBuffer);
    glDisable(GL_CULL_FACE);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glCullFace(GL_BACK);
}

// -------------------------------------------------------------- GPU skinning

namespace {

/// Two bones for the synthetic skin: bone 0 keeps the identity rest, bone 1
/// turns a quarter around Z. The rest matrix is row-vector form, rows are the
/// images of the axes: (x, y) -> (-y, x), every value exact in float.
geometry::Skeleton twoBoneSkeleton()
{
    geometry::Bone still;
    still.name = "still";
    still.skinId = 0;
    geometry::Bone turned;
    turned.name = "turned";
    turned.skinId = 1;
    turned.localRest.at(0, 0) = 0.0f;
    turned.localRest.at(0, 1) = 1.0f;
    turned.localRest.at(1, 0) = -1.0f;
    turned.localRest.at(1, 1) = 0.0f;
    geometry::Skeleton skeleton;
    skeleton.bones = {still, turned};
    return skeleton;
}

/// Vertex the way the parser leaves it: weights byte / 255 with the third one
/// completing the sum to one.
geometry::Vertex skinnedCorner(f32 x, f32 y, f32 u, f32 v, u8 b0, u8 b1, u8 b2, u8 w0, u8 w1)
{
    geometry::Vertex out;
    out.position = {x, y, 0.0f};
    out.normal = {0.0f, 0.0f, 1.0f};
    out.uv = {u, v};
    out.boneIndex[0] = b0;
    out.boneIndex[1] = b1;
    out.boneIndex[2] = b2;
    out.boneWeight[0] = static_cast<f32>(w0) / 255.0f;
    out.boneWeight[1] = static_cast<f32>(w1) / 255.0f;
    const f32 sum = out.boneWeight[0] + out.boneWeight[1];
    out.boneWeight[2] = sum < 1.0f ? 1.0f - sum : 0.0f;
    return out;
}

/// The same corner for a declaration of two influences: one stored weight, the
/// second completing the sum to one and no third bone at all.
geometry::Vertex skinnedCorner2(f32 x, f32 y, f32 u, f32 v, u8 b0, u8 b1, u8 w0)
{
    geometry::Vertex out = skinnedCorner(x, y, u, v, b0, b1, 0, w0, 0);
    out.boneWeight[1] = 1.0f - out.boneWeight[0];
    out.boneWeight[2] = 0.0f;
    return out;
}

/// Unit quad with a skinned declaration of the files: position, normal, uv and
/// the bone columns, the real records appending a tangent. `influences` picks
/// the shape: three index and two weight bytes, which 1332 skinned meshes of
/// the installation carry, or the two and one of the other 62. The corners
/// cover the stored weight pairs 255/0 and 128/127, a completed last weight
/// and a bone repeated across influences.
geometry::Mesh skinnedQuad(float half, u32 influences = 3)
{
    geometry::Mesh mesh;
    mesh.name = "skinned quad";
    mesh.skinned = true;
    mesh.layout.stride = 32 + 2 * influences - 1;
    mesh.layout.attributes = {
        {0, 0, geometry::AttributeUsage::Position, 2, 0, 12},
        {0, 0, geometry::AttributeUsage::Normal, 2, 12, 12},
        {0, 0, geometry::AttributeUsage::TexCoord, 1, 24, 8},
    };
    for (u32 i = 0; i < influences; ++i) {
        mesh.layout.attributes.push_back({static_cast<u8>(i), 1, geometry::AttributeUsage::BoneIndices, 4, 32 + i, 1});
    }
    for (u32 i = 0; i + 1 < influences; ++i) {
        mesh.layout.attributes.push_back(
            {static_cast<u8>(i), 1, geometry::AttributeUsage::BoneWeights, 7, 32 + influences + i, 1});
    }
    mesh.skinIds = {0, 1};
    mesh.inverseBind = {Mat4{}, Mat4{}};
    if (influences == 3) {
        mesh.vertices = {
            skinnedCorner(-half, -half, 0, 1, 0, 0, 0, 255, 0), // whole weight on the still bone
            skinnedCorner(-half, half, 0, 0, 0, 1, 0, 128, 127),
            skinnedCorner(half, half, 1, 0, 0, 0, 1, 100, 100), // the still bone twice, 55 left to the turned one
            skinnedCorner(half, -half, 1, 1, 1, 0, 0, 255, 0),  // whole weight on the turned bone
        };
    } else {
        mesh.vertices = {
            skinnedCorner2(-half, -half, 0, 1, 0, 1, 255), // whole weight on the still bone
            skinnedCorner2(-half, half, 0, 0, 0, 1, 128),
            skinnedCorner2(half, half, 1, 0, 1, 1, 100),  // the turned bone twice, the weights fold
            skinnedCorner2(half, -half, 1, 1, 1, 0, 255), // whole weight on the turned bone
        };
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

/// Positions from the CPU reference wrapped into a plain static declaration,
/// so the same shader draws them without a palette.
geometry::Mesh staticCopy(const geometry::Mesh& source, const std::vector<Vec3>& positions)
{
    geometry::Mesh mesh;
    mesh.name = source.name;
    mesh.layout.stride = 32;
    mesh.layout.attributes = {
        {0, 0, geometry::AttributeUsage::Position, 2, 0, 12},
        {0, 0, geometry::AttributeUsage::Normal, 2, 12, 12},
        {0, 0, geometry::AttributeUsage::TexCoord, 1, 24, 8},
    };
    mesh.vertices = source.vertices;
    for (size_t i = 0; i < mesh.vertices.size() && i < positions.size(); ++i) {
        mesh.vertices[i].position = positions[i];
    }
    mesh.indices = source.indices;
    return mesh;
}

struct FrameDiff
{
    int maxChannel = 0; // largest single channel difference
    int maxSum = 0;     // largest |dR| + |dG| + |dB| of one pixel
    size_t over = 0;    // pixels whose sum exceeds the threshold
    size_t total = 0;
};

FrameDiff compareFrames(const Bytes& a, const Bytes& b, int sumThreshold)
{
    FrameDiff diff;
    diff.total = std::min(a.size(), b.size()) / 4;
    for (size_t i = 0; i + 3 < a.size() && i + 3 < b.size(); i += 4) {
        int sum = 0;
        for (size_t c = 0; c < 3; ++c) {
            const int d = std::abs(static_cast<int>(a[i + c]) - static_cast<int>(b[i + c]));
            diff.maxChannel = std::max(diff.maxChannel, d);
            sum += d;
        }
        diff.maxSum = std::max(diff.maxSum, sum);
        if (sum > sumThreshold) {
            ++diff.over;
        }
    }
    return diff;
}

size_t nonBackground(const Bytes& rgba, const glm::vec4& background)
{
    const u8 clear[3] = {static_cast<u8>(background.r * 255.0f + 0.5f), static_cast<u8>(background.g * 255.0f + 0.5f),
                         static_cast<u8>(background.b * 255.0f + 0.5f)};
    size_t covered = 0;
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        if (std::abs(static_cast<int>(rgba[i]) - clear[0]) > 2 ||
            std::abs(static_cast<int>(rgba[i + 1]) - clear[1]) > 2 ||
            std::abs(static_cast<int>(rgba[i + 2]) - clear[2]) > 2) {
            ++covered;
        }
    }
    return covered;
}

} // namespace

TEST_CASE("GPU skinning matches the CPU reference on a synthetic quad", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    // both declaration shapes of the installation, three influences and two
    const u32 influences = GENERATE(3u, 2u);
    INFO("bone influences per vertex: " << influences);
    const geometry::Skeleton skeleton = twoBoneSkeleton();
    const std::vector<Mat4> worlds = geometry::poseSkeleton(skeleton, geometry::Animation{}, {}, 0);
    const geometry::Mesh quad = skinnedQuad(1.0f, influences);

    auto texture = std::make_shared<render::GpuTexture>();
    REQUIRE(texture->upload(quadrantTexture(), true));

    render::Camera camera;
    camera.setTarget(glm::vec3(0.0f));
    camera.setDistance(5.0f);
    camera.setAngles(0.0f, 0.0f);
    camera.setFov(50.0f);

    const auto renderOne = [&](const render::DrawItem& item) {
        render::Scene scene;
        scene.showGrid = false;
        scene.items.push_back(item);
        Result<Bytes> pixels = gl.renderer().renderToImage(scene, camera, 128, 128, 0);
        REQUIRE(pixels);
        return std::move(*pixels);
    };

    render::DrawItem gpuItem;
    gpuItem.mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(gpuItem.mesh->upload(quad));
    CHECK(gpuItem.mesh->skinned());
    CHECK(gpuItem.mesh->influences() == influences);
    gpuItem.material.diffuse = texture;
    gpuItem.material.unlit = true;
    gpuItem.material.doubleSided = false;
    gpuItem.skinMatrices = render::skinPalette(quad, skeleton, worlds);
    REQUIRE(gpuItem.skinMatrices.size() == 2);

    const std::vector<Vec3> positions = geometry::skinVertices(quad, skeleton, worlds);
    REQUIRE(positions.size() == 4);
    render::DrawItem cpuItem;
    cpuItem.mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(cpuItem.mesh->upload(staticCopy(quad, positions)));
    CHECK_FALSE(cpuItem.mesh->skinned());
    cpuItem.material = gpuItem.material;

    const Bytes gpuFrame = renderOne(gpuItem);
    const Bytes cpuFrame = renderOne(cpuItem);

    // the deformed quad really covers pixels, so equal frames mean something
    const render::Scene defaults;
    const size_t covered = nonBackground(gpuFrame, defaults.background);
    INFO("covered pixels: " << covered << " of " << gpuFrame.size() / 4);
    CHECK(covered > gpuFrame.size() / 4 / 100);

    const FrameDiff diff = compareFrames(gpuFrame, cpuFrame, 6);
    INFO("max channel difference: " << diff.maxChannel << ", pixels over: " << diff.over);
    CHECK(diff.maxChannel <= 2);
}

TEST_CASE("GpuMesh refuses what the skin shader cannot hold", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    render::GpuMesh gpu;

    geometry::Mesh oversized = skinnedQuad(1.0f);
    oversized.skinIds.assign(render::kMaxPalette + 1, 0);
    oversized.inverseBind.assign(render::kMaxPalette + 1, Mat4{});
    const Status tooMany = gpu.upload(oversized);
    REQUIRE_FALSE(tooMany);
    CHECK(tooMany.error().message.find("palette") != std::string::npos);

    // weight bytes torn apart by a gap; binding them as one attribute would
    // read the wrong byte, so the upload has to refuse
    geometry::Mesh torn = skinnedQuad(1.0f);
    torn.layout.stride = 38;
    torn.layout.attributes[7].offset = 37;
    const Status apart = gpu.upload(torn);
    REQUIRE_FALSE(apart);
    CHECK(apart.error().message.find("consecutive") != std::string::npos);

    // the weight columns are one fewer than the bones, always: the last weight
    // is the one the format leaves out
    geometry::Mesh unbalanced = skinnedQuad(1.0f);
    unbalanced.layout.attributes.pop_back();
    const Status columns = gpu.upload(unbalanced);
    REQUIRE_FALSE(columns);
    CHECK(columns.error().message.find("bone columns") != std::string::npos);

    // bone columns without weights are the same mismatch seen from the other side
    geometry::Mesh weightless = skinnedQuad(1.0f);
    weightless.layout.attributes.pop_back();
    weightless.layout.attributes.pop_back();
    CHECK_FALSE(gpu.upload(weightless));
}

// ------------------------------------------------------ picking and selection

namespace {

constexpr u32 kLeftId = 7;
constexpr u32 kRightId = 0x90A0B0C0u; // an id that fills all four channels of the buffer

/// Closed box, `halfXY` across and `halfZ` deep, wound clockwise seen from
/// outside the way the files wind their triangles; the corner normals point
/// away from the centre. The selection border is made of the far side of an
/// item, so a synthetic target needs a back, not only a face.
geometry::Mesh boxMesh(float halfXY, float halfZ)
{
    geometry::Mesh mesh;
    mesh.name = "box";
    mesh.layout.stride = 32;
    mesh.layout.attributes = {
        {0, 0, geometry::AttributeUsage::Position, 2, 0, 12},
        {0, 0, geometry::AttributeUsage::Normal, 2, 12, 12},
        {0, 0, geometry::AttributeUsage::TexCoord, 1, 24, 8},
    };
    const f32 sign[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                            {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
    for (const auto& s : sign) {
        geometry::Vertex v;
        v.position = {s[0] * halfXY, s[1] * halfXY, s[2] * halfZ};
        const f32 length = std::sqrt(3.0f);
        v.normal = {s[0] / length, s[1] / length, s[2] / length};
        v.uv = {s[0] * 0.5f + 0.5f, s[1] * 0.5f + 0.5f};
        mesh.vertices.push_back(v);
    }
    // one quad per face, corners listed clockwise seen from outside
    const u32 faces[6][4] = {{4, 7, 6, 5}, {0, 1, 2, 3}, {1, 5, 6, 2}, {0, 3, 7, 4}, {3, 2, 6, 7}, {0, 4, 5, 1}};
    for (const auto& f : faces) {
        mesh.indices.insert(mesh.indices.end(), {f[0], f[1], f[2], f[0], f[2], f[3]});
    }
    return mesh;
}

/// Where a world point lands in the frame, in the window coordinates pick()
/// takes: x to the right, y down from the top row.
glm::ivec2 projectToScreen(const glm::mat4& viewProj, const glm::vec3& world, u32 width, u32 height)
{
    const glm::vec4 clip = viewProj * glm::vec4(world, 1.0f);
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    return {static_cast<int>((ndc.x * 0.5f + 0.5f) * static_cast<float>(width)),
            static_cast<int>((0.5f - ndc.y * 0.5f) * static_cast<float>(height))};
}

bool isBackground(const Bytes& rgba, u32 size, int x, int y, const glm::vec4& background)
{
    const u8 clear[3] = {static_cast<u8>(background.r * 255.0f + 0.5f), static_cast<u8>(background.g * 255.0f + 0.5f),
                         static_cast<u8>(background.b * 255.0f + 0.5f)};
    const size_t i = (static_cast<size_t>(y) * size + static_cast<size_t>(x)) * 4;
    return std::abs(static_cast<int>(rgba[i]) - clear[0]) <= 2 &&
           std::abs(static_cast<int>(rgba[i + 1]) - clear[1]) <= 2 &&
           std::abs(static_cast<int>(rgba[i + 2]) - clear[2]) <= 2;
}

/// Two boxes side by side, each with its own pick id, and a third one above
/// them that carries no id and is therefore not pickable.
render::Scene twoBoxScene(const std::shared_ptr<render::GpuMesh>& mesh)
{
    render::Scene scene;
    scene.showGrid = false;
    const glm::vec3 places[3] = {{-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.2f, 0.0f}};
    const u32 ids[3] = {kLeftId, kRightId, 0};
    for (int i = 0; i < 3; ++i) {
        render::DrawItem item;
        item.mesh = mesh;
        item.material.doubleSided = false;
        item.transform = glm::translate(glm::mat4(1.0f), places[i]);
        item.pickId = ids[i];
        scene.items.push_back(std::move(item));
    }
    return scene;
}

render::Camera boxCamera()
{
    render::Camera camera;
    camera.setTarget(glm::vec3(0.0f));
    camera.setDistance(5.0f);
    camera.setAngles(0.0f, 0.0f); // straight down -Z, so the boxes face the frame
    camera.setFov(50.0f);
    return camera;
}

constexpr float kBoxHalf = 0.5f;
constexpr float kBoxDepth = 0.05f;

} // namespace

TEST_CASE("the pick buffer answers with the id of the item under the point", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(boxMesh(kBoxHalf, kBoxDepth)));
    const render::Scene scene = twoBoxScene(mesh);
    const render::Camera camera = boxCamera();
    constexpr u32 kSize = 256;
    const glm::mat4 viewProj = camera.projection(1.0f) * camera.view();

    const glm::ivec2 left = projectToScreen(viewProj, glm::vec3(-1.0f, 0.0f, kBoxDepth), kSize, kSize);
    const glm::ivec2 right = projectToScreen(viewProj, glm::vec3(1.0f, 0.0f, kBoxDepth), kSize, kSize);
    const glm::ivec2 idless = projectToScreen(viewProj, glm::vec3(0.0f, 1.2f, kBoxDepth), kSize, kSize);
    INFO("left at " << left.x << ", " << left.y << "; right at " << right.x << ", " << right.y);
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, static_cast<u32>(left.x), static_cast<u32>(left.y)) ==
          kLeftId);
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, static_cast<u32>(right.x), static_cast<u32>(right.y)) ==
          kRightId);
    // the gap between the boxes and a corner of the frame hold nothing
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, kSize / 2, kSize / 2) == 0);
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, 2, 2) == 0);
    // an item without an id is drawn but never answers
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, static_cast<u32>(idless.x), static_cast<u32>(idless.y)) == 0);
    // outside the frame there is nothing to read
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, kSize, 0) == 0);
}

TEST_CASE("a pick leaves the counters of the frame as they were", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(boxMesh(kBoxHalf, kBoxDepth)));
    const render::Scene scene = twoBoxScene(mesh);
    const render::Camera camera = boxCamera();
    constexpr u32 kSize = 128;
    REQUIRE(gl.renderer().renderToImage(scene, camera, kSize, kSize));
    const render::RenderStats frame = gl.renderer().stats();
    CHECK(frame.drawCalls > 0);
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, kSize / 2, kSize / 2) == 0);
    const render::RenderStats after = gl.renderer().stats();
    CHECK(after.drawCalls == frame.drawCalls);
    CHECK(after.triangles == frame.triangles);
    CHECK(after.lines == frame.lines);
    CHECK(after.instances == frame.instances);
    CHECK(after.culled == frame.culled);
}

TEST_CASE("an item whose palette cannot be drawn is logged once, not every frame and pass", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(boxMesh(kBoxHalf, kBoxDepth)));
    render::Scene scene = twoBoxScene(mesh);
    // two entries on a mesh without bone columns, and one past the buffer
    scene.items[0].skinMatrices.assign(2, glm::mat4(1.0f));
    scene.items[1].skinMatrices.assign(render::kMaxPalette + 1, glm::mat4(1.0f));
    scene.items[1].selected = true; // drawn in the outline pass as well
    std::vector<std::string> skipped;
    const int sink = log::addSink([&skipped](const log::Message& message) {
        if (message.text.find("draw item skipped") != std::string::npos) {
            skipped.push_back(message.text);
        }
    });
    const render::Camera camera = boxCamera();
    for (int frame = 0; frame < 2; ++frame) {
        CHECK(gl.renderer().renderToImage(scene, camera, 64, 64));
        CHECK(gl.renderer().pick(scene, camera, 64, 64, 32, 32) == 0);
    }
    log::removeSink(sink);
    std::sort(skipped.begin(), skipped.end());
    CHECK(skipped ==
          std::vector<std::string>{"draw item skipped: a palette of 2 entries on a mesh without bone columns",
                                   str::format("draw item skipped: bone palette of {} entries exceeds the limit of {}",
                                               render::kMaxPalette + 1, render::kMaxPalette)});
}

TEST_CASE("a cut out quad is drawn and picked through its holes", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    // a leaf card in miniature: the left half of the map is clear, the right
    // half opaque red, and the quad in front carries it over a solid blue one
    image::Image leafMap;
    leafMap.name = "half clear";
    leafMap.format = image::PixelFormat::Bc1;
    leafMap.source = image::SourceFormat::Dxt1;
    leafMap.width = leafMap.height = 8;
    image::MipLevel level;
    level.width = level.height = 8;
    for (u32 row = 0; row < 2; ++row) {
        appendClearBlock(level.data);
        appendBlock(level.data, kRed565);
    }
    leafMap.levels.push_back(std::move(level));
    leafMap.cutoutAlpha = image::isCutoutAlpha(image::alphaShapeOf(leafMap));
    CHECK(leafMap.cutoutAlpha);

    image::Image solidMap;
    solidMap.format = image::PixelFormat::Bc1;
    solidMap.width = solidMap.height = 8;
    image::MipLevel solid;
    solid.width = solid.height = 8;
    for (u32 i = 0; i < 4; ++i) {
        appendBlock(solid.data, kBlue565);
    }
    solidMap.levels.push_back(std::move(solid));
    CHECK_FALSE(image::isCutoutAlpha(image::alphaShapeOf(solidMap)));

    auto leafTexture = std::make_shared<render::GpuTexture>();
    REQUIRE(leafTexture->upload(leafMap, true));
    auto solidTexture = std::make_shared<render::GpuTexture>();
    REQUIRE(solidTexture->upload(solidMap, true));

    render::Camera camera;
    camera.setTarget(glm::vec3(0.0f));
    camera.setDistance(5.0f);
    camera.setAngles(0.0f, 0.0f);
    camera.setFov(50.0f);
    const float half = 5.0f * std::tan(glm::radians(25.0f)) * 0.9f;
    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(quadMesh(half)));

    // the leaf stands in front and is drawn first, which is what makes the
    // missing cutout show: its clear texels paint nothing and still stamp the
    // depth buffer, so the quad behind them is rejected and the background is
    // left where that quad belongs
    constexpr u32 kLeafId = 41;
    constexpr u32 kBehindId = 42;
    render::Scene scene;
    scene.showGrid = false;
    render::DrawItem leaf;
    leaf.mesh = mesh;
    leaf.material.diffuse = leafTexture;
    leaf.material.unlit = true;
    leaf.material.doubleSided = false;
    leaf.material.alphaTest = true;
    leaf.transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 0.5f));
    leaf.pickId = kLeafId;
    scene.items.push_back(leaf);
    render::DrawItem behind;
    behind.mesh = mesh;
    behind.material.diffuse = solidTexture;
    behind.material.unlit = true;
    behind.material.doubleSided = false;
    behind.transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -0.5f));
    behind.pickId = kBehindId;
    scene.items.push_back(behind);

    constexpr u32 kSize = 64;
    const u32 hole = kSize / 4;        // well inside the clear half
    const u32 painted = kSize * 3 / 4; // and inside the painted one

    const Result<Bytes> frame = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(frame);
    const Rgb throughHole = pixelAt(*frame, kSize, hole, kSize / 2);
    const Rgb onLeaf = pixelAt(*frame, kSize, painted, kSize / 2);
    INFO("through the hole " << int(throughHole.r) << ", " << int(throughHole.g) << ", " << int(throughHole.b)
                             << "; on the leaf " << int(onLeaf.r) << ", " << int(onLeaf.g) << ", " << int(onLeaf.b));
    CHECK(throughHole.b > 200); // the quad behind, seen through the cutout
    CHECK(throughHole.r < 40);
    CHECK(onLeaf.r > 200);
    CHECK(onLeaf.b < 40);

    // and the pick pass cuts the same texels away, so a click in the hole
    // answers with what stands behind it rather than with the leaf
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, hole, kSize / 2) == kBehindId);
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, painted, kSize / 2) == kLeafId);

    // without the switch the hole hides the quad behind it and answers for it
    scene.items[0].material.alphaTest = false;
    const Result<Bytes> blanket = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(blanket);
    CHECK(isBackground(*blanket, kSize, static_cast<int>(hole), static_cast<int>(kSize / 2), scene.background));
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, hole, kSize / 2) == kLeafId);
}

TEST_CASE("a selected item is drawn with a border around its silhouette", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(boxMesh(kBoxHalf, kBoxDepth)));
    const render::Camera camera = boxCamera();
    constexpr u32 kSize = 256;

    render::Scene plain = twoBoxScene(mesh);
    plain.selectionWidth = 12.0f; // wide enough for the border to hold a sample
    render::Scene selected = plain;
    selected.items[1].selected = true;

    const Result<Bytes> plainFrame = gl.renderer().renderToImage(plain, camera, kSize, kSize, 0);
    REQUIRE(plainFrame);
    const Result<Bytes> selectedFrame = gl.renderer().renderToImage(selected, camera, kSize, kSize, 0);
    REQUIRE(selectedFrame);

    const FrameDiff diff = compareFrames(*plainFrame, *selectedFrame, 6);
    INFO("pixels changed by the selection: " << diff.over << " of " << diff.total);
    CHECK(diff.over > 0);

    // the tint reaches the face of the item itself
    const glm::mat4 viewProj = camera.projection(1.0f) * camera.view();
    const glm::ivec2 centre = projectToScreen(viewProj, glm::vec3(1.0f, 0.0f, kBoxDepth), kSize, kSize);
    CHECK_FALSE(isBackground(*selectedFrame, kSize, centre.x, centre.y, plain.background));
    const Rgb tinted = pixelAt(*selectedFrame, kSize, static_cast<u32>(centre.x), static_cast<u32>(centre.y));
    const Rgb untinted = pixelAt(*plainFrame, kSize, static_cast<u32>(centre.x), static_cast<u32>(centre.y));
    CHECK(tinted.r > untinted.r);
    CHECK(tinted.b < untinted.b);

    // and the border itself lands beside the silhouette, where the plain frame
    // holds nothing: the right edge of the box plus a few pixels
    const glm::ivec2 edge = projectToScreen(viewProj, glm::vec3(1.0f + kBoxHalf, 0.0f, kBoxDepth), kSize, kSize);
    INFO("silhouette edge at " << edge.x << ", sampled at " << edge.x + 3);
    CHECK(isBackground(*plainFrame, kSize, edge.x + 3, centre.y, plain.background));
    CHECK_FALSE(isBackground(*selectedFrame, kSize, edge.x + 3, centre.y, plain.background));
    // the border is a border, not a halo over the whole frame
    CHECK(isBackground(*selectedFrame, kSize, edge.x + 20, centre.y, plain.background));

    // the unselected neighbour keeps its pixels
    const glm::ivec2 other = projectToScreen(viewProj, glm::vec3(-1.0f, 0.0f, kBoxDepth), kSize, kSize);
    const Rgb before = pixelAt(*plainFrame, kSize, static_cast<u32>(other.x), static_cast<u32>(other.y));
    const Rgb after = pixelAt(*selectedFrame, kSize, static_cast<u32>(other.x), static_cast<u32>(other.y));
    CHECK(before.r == after.r);
    CHECK(before.g == after.g);
    CHECK(before.b == after.b);
}

// -------------------------------------------------------------- view settings

TEST_CASE("wireframe changes only the main pass", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());
    const render::RenderSettings saved = gl.renderer().settings();

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(boxMesh(kBoxHalf, kBoxHalf)));
    render::Scene scene;
    scene.showGrid = false;
    render::DrawItem item;
    item.mesh = mesh;
    item.material.unlit = true;
    item.material.doubleSided = false;
    item.pickId = kLeftId;
    scene.items.push_back(item);
    const render::Camera camera = boxCamera();
    constexpr u32 kSize = 128;

    gl.renderer().settings().wireframe = false;
    const Result<Bytes> filled = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(filled);
    gl.renderer().settings().wireframe = true;
    const Result<Bytes> wire = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
    REQUIRE(wire);

    const FrameDiff diff = compareFrames(*filled, *wire, 6);
    INFO("pixels changed by wireframe: " << diff.over << " of " << diff.total);
    CHECK(diff.over > 0);

    const render::Scene defaults;
    const size_t filledCovered = nonBackground(*filled, defaults.background);
    const size_t wireCovered = nonBackground(*wire, defaults.background);
    INFO("covered pixels: " << filledCovered << " filled, " << wireCovered << " wire");
    CHECK(wireCovered < filledCovered); // the wire hull leaves most of the face at the clear colour

    // the switch never reaches the pick pass, so the box drawn in wireframe
    // still answers with its id
    CHECK(gl.renderer().pick(scene, camera, kSize, kSize, kSize / 2, kSize / 2) == kLeftId);

    gl.renderer().settings() = saved;
}

TEST_CASE("the view mode switches between lit, unlit and normals shading", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());
    const render::RenderSettings saved = gl.renderer().settings();

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(boxMesh(kBoxHalf, kBoxHalf)));
    render::Scene scene;
    scene.showGrid = false;
    render::DrawItem item;
    item.mesh = mesh;
    item.material.doubleSided = false; // material.unlit stays false: the mode alone drives shading here
    scene.items.push_back(item);
    render::Camera camera = boxCamera();
    camera.setAngles(0.5f, 0.3f); // angled, so more than one face is lit differently
    constexpr u32 kSize = 96;

    const auto renderMode = [&](render::ViewMode mode) {
        gl.renderer().settings().viewMode = mode;
        Result<Bytes> pixels = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
        REQUIRE(pixels);
        return std::move(*pixels);
    };
    const Bytes lit = renderMode(render::ViewMode::Lit);
    const Bytes unlit = renderMode(render::ViewMode::Unlit);
    const Bytes normals = renderMode(render::ViewMode::Normals);

    const FrameDiff litVsUnlit = compareFrames(lit, unlit, 6);
    const FrameDiff litVsNormals = compareFrames(lit, normals, 6);
    const FrameDiff unlitVsNormals = compareFrames(unlit, normals, 6);
    INFO("differing pixels of " << litVsUnlit.total << ": lit/unlit " << litVsUnlit.over << ", lit/normals "
                                << litVsNormals.over << ", unlit/normals " << unlitVsNormals.over);
    CHECK(litVsUnlit.over > 0);
    CHECK(litVsNormals.over > 0);
    CHECK(unlitVsNormals.over > 0);

    gl.renderer().settings() = saved;
}

TEST_CASE("MSAA leaves a diagonal edge with pixels a single sample never produces", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());
    const render::RenderSettings saved = gl.renderer().settings();

    // half small enough that the corners of the rotated quad still fit the frame
    const float half = 5.0f * std::tan(glm::radians(25.0f)) * 0.6f;
    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(quadMesh(half)));

    render::Camera camera;
    camera.setTarget(glm::vec3(0.0f));
    camera.setDistance(5.0f);
    camera.setAngles(0.0f, 0.0f);
    camera.setFov(50.0f);

    render::Scene scene;
    scene.showGrid = false;
    render::DrawItem item;
    item.mesh = mesh;
    item.material.unlit = true;
    item.material.doubleSided = false;
    // a diagonal edge in screen space, which an axis aligned quad never gives
    item.transform = glm::rotate(glm::mat4(1.0f), glm::radians(37.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    scene.items.push_back(item);

    constexpr u32 kSize = 64;
    const auto renderMsaa = [&](int samples) {
        render::RenderTarget dest;
        REQUIRE(dest.create(kSize, kSize, 0));
        dest.bind();
        gl.renderer().renderResolved(scene, camera, kSize, kSize, samples);
        return dest.readPixels();
    };
    const Bytes plain = renderMsaa(0);
    const Bytes smoothed = renderMsaa(4);

    // deep inside the shape, so untouched by antialiasing in either frame
    const Rgb foreground = pixelAt(plain, kSize, kSize / 2, kSize / 2);
    const auto intermediatePixels = [&](const Bytes& frame) {
        size_t count = 0;
        for (u32 y = 0; y < kSize; ++y) {
            for (u32 x = 0; x < kSize; ++x) {
                if (isBackground(frame, kSize, static_cast<int>(x), static_cast<int>(y), scene.background)) {
                    continue;
                }
                const Rgb p = pixelAt(frame, kSize, x, y);
                const bool matchesForeground = std::abs(p.r - foreground.r) <= 2 && std::abs(p.g - foreground.g) <= 2 &&
                                               std::abs(p.b - foreground.b) <= 2;
                if (!matchesForeground) {
                    ++count;
                }
            }
        }
        return count;
    };

    const size_t plainIntermediate = intermediatePixels(plain);
    const size_t smoothedIntermediate = intermediatePixels(smoothed);
    INFO("intermediate edge pixels: " << plainIntermediate << " without MSAA, " << smoothedIntermediate << " with 4x");
    // one sample per pixel is a binary choice between the two colours; four
    // samples resolve to a blend wherever the edge crosses a pixel
    CHECK(plainIntermediate == 0);
    CHECK(smoothedIntermediate > 0);

    gl.renderer().settings() = saved;
}

TEST_CASE("renderResolved at zero samples matches a direct render byte for byte", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    const render::Scene scene; // the default scene shows only the grid
    const render::Camera camera;
    constexpr u32 kSize = 128;

    render::RenderTarget direct;
    REQUIRE(direct.create(kSize, kSize, 0));
    direct.bind();
    gl.renderer().render(scene, camera, kSize, kSize);
    const Bytes directFrame = direct.readPixels();

    render::RenderTarget resolved;
    REQUIRE(resolved.create(kSize, kSize, 0));
    resolved.bind();
    gl.renderer().renderResolved(scene, camera, kSize, kSize, 0);
    const Bytes resolvedFrame = resolved.readPixels();

    REQUIRE(directFrame.size() == resolvedFrame.size());
    const bool identical = std::memcmp(directFrame.data(), resolvedFrame.data(), directFrame.size()) == 0;
    CHECK(identical);
}

TEST_CASE("a pass clears its own depth under a host that masks the writes", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    const render::Scene scene; // the default scene shows only the grid
    const render::Camera camera;
    constexpr u32 kSize = 128;
    constexpr size_t kTotal = static_cast<size_t>(kSize) * kSize;

    // a host is free to hand the context over with its own masks and clip in
    // place: a widget leaves depth writes off after it has composited
    const auto frameUnderHost = [&](bool maskColourAndClip) {
        render::RenderTarget target;
        REQUIRE(target.create(kSize, kSize, 0));
        target.bind();
        // what a freshly created attachment may hold, said out loud: the near
        // plane everywhere, which rejects the whole scene under GL_LEQUAL
        glDepthMask(GL_TRUE);
        glClearDepth(0.0);
        glClear(GL_DEPTH_BUFFER_BIT);
        glDepthMask(GL_FALSE);
        if (maskColourAndClip) {
            glColorMask(GL_FALSE, GL_TRUE, GL_TRUE, GL_FALSE);
            glScissor(3, 5, 7, 9);
            glEnable(GL_SCISSOR_TEST);
        }
        gl.renderer().render(scene, camera, kSize, kSize);
        return target.readPixels();
    };

    const Bytes depthOnly = frameUnderHost(false);
    const size_t depthOnlyCovered = nonBackground(depthOnly, scene.background);
    INFO("pixels away from the background: " << depthOnlyCovered << " of " << kTotal);
    CHECK(depthOnlyCovered > 0);          // the grid passed the depth test, so the clear ran
    CHECK(depthOnlyCovered < kTotal / 2); // over a frame the clear reached everywhere

    const Bytes masked = frameUnderHost(true);
    // the pass borrowed the write state of the host, it did not keep it
    GLboolean depthWrite = GL_TRUE;
    GLboolean colourMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLfloat depthClear = 1.0f;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
    glGetBooleanv(GL_COLOR_WRITEMASK, colourMask);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &depthClear);
    const bool scissorBack = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;

    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearDepth(1.0);
    glDepthMask(GL_TRUE);

    CHECK(depthWrite == GL_FALSE);
    CHECK(colourMask[0] == GL_FALSE);
    CHECK(colourMask[3] == GL_FALSE);
    CHECK(depthClear == 0.0f);
    CHECK(scissorBack);

    // a colour mask or a scissor rectangle of the host must not reach the frame
    REQUIRE(masked.size() == depthOnly.size());
    const bool identical = std::memcmp(masked.data(), depthOnly.data(), masked.size()) == 0;
    CHECK(identical);
}

TEST_CASE("renderResolved fills the destination again after a change of size", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    const render::Scene scene; // the default scene shows only the grid
    const render::Camera camera;

    // the state a host hands the context over in: a Qt widget leaves depth
    // writes off after compositing, and a colour mask or a scissor rectangle
    // of the host is just as much outside the control of the renderer
    glDepthMask(GL_FALSE);
    glColorMask(GL_FALSE, GL_TRUE, GL_TRUE, GL_FALSE);
    glScissor(3, 5, 7, 9);
    glEnable(GL_SCISSOR_TEST);

    // the destination is thrown away and made again for every size, the way
    // the framebuffer of a host widget is recreated when its window is resized
    const auto frameAt = [&](u32 width, u32 height) {
        render::RenderTarget dest;
        REQUIRE(dest.create(width, height, 0));
        dest.bind();
        gl.renderer().renderResolved(scene, camera, width, height, 4);
        return dest.readPixels();
    };

    const Bytes first = frameAt(96, 64);
    const Bytes second = frameAt(160, 112);
    const Bytes again = frameAt(160, 112);

    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);

    // a depth attachment the renderer never cleared keeps whatever the driver
    // left in it, and the grid is then rejected everywhere
    const size_t firstCover = nonBackground(first, scene.background);
    const size_t secondCover = nonBackground(second, scene.background);
    INFO("grid pixels: " << firstCover << " at the first size, " << secondCover << " after the resize");
    CHECK(firstCover > 0);
    CHECK(secondCover > 0);

    const bool identical =
        second.size() == again.size() && std::memcmp(second.data(), again.data(), second.size()) == 0;
    CHECK(identical);
}

namespace {

/// A world matrix that carries a translation alone, the row layout the files
/// and poseSkeleton use.
Mat4 jointAt(const glm::vec3& position)
{
    Mat4 matrix;
    matrix.at(3, 0) = position.x;
    matrix.at(3, 1) = position.y;
    matrix.at(3, 2) = position.z;
    return matrix;
}

} // namespace

TEST_CASE("the grid step follows the size of the model", "[render]")
{
    // the coarsest of the three that still lays four cells across the model
    CHECK(render::gridStep(40.0f) == 1.0f);
    CHECK(render::gridStep(4.0f) == 1.0f);
    CHECK(render::gridStep(3.9f) == 0.5f);
    CHECK(render::gridStep(2.0f) == 0.5f);
    CHECK(render::gridStep(1.9f) == 0.1f);
    CHECK(render::gridStep(0.2f) == 0.1f);
    // a model with no size keeps the grid an empty viewport draws
    CHECK(render::gridStep(0.0f) == 1.0f);
    CHECK(render::gridStep(-1.0f) == 1.0f);

    // the step also sets the extent, so the grid keeps its line count and a
    // tenth of a unit never turns into a filled plane
    for (const float span : {40.0f, 3.0f, 0.5f}) {
        const float step = render::gridStep(span);
        const render::LineBatch grid =
            render::makeGrid(step * render::kGridCellsPerSide, step, glm::vec4(0.5f), glm::vec4(1.0f));
        INFO("span " << span << ", step " << step);
        CHECK(grid.points.size() == 84); // 21 lines each way, two points each
        CHECK(grid.colors.size() == grid.points.size());
    }
}

TEST_CASE("a box outside the view pyramid is rejected and one inside is kept", "[render]")
{
    render::Camera camera;
    camera.setTarget(glm::vec3(0.0f));
    camera.setDistance(20.0f);
    camera.setAngles(0.0f, 0.0f);
    camera.setClip(0.5f, 100.0f);
    const glm::mat4 viewProj = camera.projection(1.0f) * camera.view();
    const render::Frustum frustum = render::frustumOf(viewProj);

    // the camera sits on +z looking at the origin, so a box at the origin is
    // in front of it and one far along an axis is not
    CHECK(render::intersects(frustum, glm::vec3(-1.0f), glm::vec3(1.0f)));
    CHECK_FALSE(render::intersects(frustum, glm::vec3(400.0f, 0.0f, 0.0f), glm::vec3(402.0f, 2.0f, 2.0f)));
    CHECK_FALSE(render::intersects(frustum, glm::vec3(-1.0f, 400.0f, -1.0f), glm::vec3(1.0f, 402.0f, 1.0f)));
    // behind the camera, and past the far plane
    CHECK_FALSE(render::intersects(frustum, glm::vec3(-1.0f, -1.0f, 40.0f), glm::vec3(1.0f, 1.0f, 42.0f)));
    CHECK_FALSE(render::intersects(frustum, glm::vec3(-1.0f, -1.0f, -200.0f), glm::vec3(1.0f, 1.0f, -198.0f)));
    // a box that reaches into the pyramid from far away is kept whole
    CHECK(render::intersects(frustum, glm::vec3(-400.0f), glm::vec3(400.0f)));

    // every plane normal points inwards, so the centre of the view is on the
    // positive side of all six
    for (const glm::vec4& plane : frustum.planes) {
        CHECK(glm::dot(glm::vec3(plane), glm::vec3(0.0f)) + plane.w > 0.0f);
        CHECK(glm::length(glm::vec3(plane)) == Approx(1.0f));
    }

    SECTION("a box carried by a transform keeps every moved corner")
    {
        glm::mat4 transform(1.0f);
        transform = glm::translate(transform, glm::vec3(10.0f, 0.0f, 0.0f));
        transform = glm::rotate(transform, glm::radians(45.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        glm::vec3 lo(0.0f);
        glm::vec3 hi(0.0f);
        render::transformBounds(transform, glm::vec3(-1.0f, -2.0f, -1.0f), glm::vec3(1.0f, 2.0f, 1.0f), lo, hi);
        const float diagonal = std::sqrt(2.0f);
        CHECK(lo.x == Approx(10.0f - diagonal).margin(1e-5));
        CHECK(hi.x == Approx(10.0f + diagonal).margin(1e-5));
        CHECK(lo.y == Approx(-2.0f));
        CHECK(hi.y == Approx(2.0f));
        CHECK(lo.z == Approx(-diagonal).margin(1e-5));
        CHECK(hi.z == Approx(diagonal).margin(1e-5));
    }
}

TEST_CASE("the joint nearest the cursor is the one a name is read off", "[render]")
{
    constexpr u32 kSize = 512;
    const glm::vec2 viewport(static_cast<float>(kSize), static_cast<float>(kSize));
    render::Camera camera;
    camera.frame(glm::vec3(-1.0f, 0.0f, -1.0f), glm::vec3(1.0f, 2.0f, 1.0f));
    const glm::mat4 viewProj = camera.projection(1.0f) * camera.view();

    const glm::vec3 stack[] = {glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 2.0f, 0.0f)};
    std::vector<Mat4> worlds;
    for (const glm::vec3& position : stack) {
        worlds.push_back(jointAt(position));
    }

    CHECK(render::nearestJoint({}, viewProj, glm::vec2(0.0f), viewport, 8.0f) == -1);
    for (size_t i = 0; i < worlds.size(); ++i) {
        const glm::ivec2 screen = projectToScreen(viewProj, stack[i], kSize, kSize);
        const glm::vec2 point(static_cast<float>(screen.x), static_cast<float>(screen.y));
        INFO("joint " << i << " at " << screen.x << ", " << screen.y);
        CHECK(render::nearestJoint(worlds, viewProj, point, viewport, 8.0f) == static_cast<int>(i));
        // a few pixels beside it is still that joint, thirty is none at all
        CHECK(render::nearestJoint(worlds, viewProj, point + glm::vec2(3.0f, 0.0f), viewport, 8.0f) ==
              static_cast<int>(i));
        CHECK(render::nearestJoint(worlds, viewProj, point + glm::vec2(30.0f, 0.0f), viewport, 8.0f) == -1);
    }

    // two joints on the same spot: the lower bone wins, so the tip does not
    // flicker between them while the cursor stands still
    const std::vector<Mat4> doubled = {worlds[1], worlds[1]};
    const glm::ivec2 middle = projectToScreen(viewProj, stack[1], kSize, kSize);
    CHECK(render::nearestJoint(doubled, viewProj, glm::vec2(static_cast<float>(middle.x), static_cast<float>(middle.y)),
                               viewport, 8.0f) == 0);

    // a joint behind the camera projects onto the frame with a negative w and
    // is left out however near the cursor its mirror image lands
    const std::vector<Mat4> behind = {jointAt(camera.position() - camera.forward() * 5.0f)};
    for (int x = 0; x < static_cast<int>(kSize); x += 64) {
        CHECK(render::nearestJoint(behind, viewProj, glm::vec2(static_cast<float>(x), viewport.y * 0.5f), viewport,
                                   1000.0f) == -1);
    }
}

TEST_CASE("camera presets frame a box along an axis", "[render]")
{
    const glm::vec3 lo(-1.0f, 0.0f, -1.0f);
    const glm::vec3 hi(1.0f, 2.0f, 1.0f);
    const glm::vec3 centre = (lo + hi) * 0.5f;

    render::Camera reference;
    reference.frame(lo, hi); // distance/target/clip planes alone, angles untouched
    const float distance = reference.distance();
    REQUIRE(distance > 0.0f);

    render::Camera front;
    front.framePreset(render::Camera::Preset::Front, lo, hi);
    CHECK(front.target() == centre);
    CHECK(front.distance() == distance);
    CHECK(front.position().x == Approx(centre.x).margin(1e-5));
    CHECK(front.position().y == Approx(centre.y).margin(1e-5));
    CHECK(front.position().z == Approx(centre.z + distance));
    CHECK(front.forward().x == Approx(0.0f).margin(1e-5));
    CHECK(front.forward().y == Approx(0.0f).margin(1e-5));
    CHECK(front.forward().z == Approx(-1.0f));

    render::Camera side;
    side.framePreset(render::Camera::Preset::Side, lo, hi);
    CHECK(side.position().x == Approx(centre.x + distance));
    CHECK(side.position().y == Approx(centre.y).margin(1e-4));
    CHECK(side.position().z == Approx(centre.z).margin(1e-4));
    CHECK(side.forward().x == Approx(-1.0f));
    CHECK(side.forward().y == Approx(0.0f).margin(1e-5));
    CHECK(side.forward().z == Approx(0.0f).margin(1e-4));

    render::Camera top;
    top.framePreset(render::Camera::Preset::Top, lo, hi);
    CHECK(top.position().x == Approx(centre.x).margin(1e-4));
    CHECK(top.position().y > centre.y + distance * 0.99f); // sits almost straight above
    CHECK(top.forward().y < -0.99f);                       // and looks almost straight down
    // the pitch stops short of vertical (the same clamp orbit dragging keeps),
    // so the look direction never runs parallel to the up vector view() hands
    // glm::lookAt; a degenerate cross product there would read back as NaN
    const glm::mat4 topView = top.view();
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            CHECK(std::isfinite(topView[column][row]));
        }
    }

    // orbiting after a preset moves the angles it set, same as after frame()
    render::Camera dragged = top;
    dragged.orbit(0.2f, 0.0f);
    CHECK(dragged.yaw() != Approx(top.yaw()));
}

TEST_CASE("fly frames and presets place the eye outside the box, facing the same way Orbit's would", "[render]")
{
    const glm::vec3 lo(-1.0f, 0.0f, -1.0f);
    const glm::vec3 hi(1.0f, 2.0f, 1.0f);
    const glm::vec3 centre = (lo + hi) * 0.5f;

    render::Camera orbitRef;
    orbitRef.frame(lo, hi);
    const float distance = orbitRef.distance();

    // frame(): fly has no target of its own to send to the centre, so it
    // places the eye the same distance away frame() would put an orbit
    // camera, back along whatever direction it already faced
    render::Camera fly;
    fly.setMode(render::Camera::Mode::Fly);
    fly.frame(lo, hi);
    CHECK(glm::length(fly.position() - centre) == Approx(distance).margin(1e-3f));
    CHECK(glm::distance(fly.position() + fly.forward() * distance, centre) < 1e-3f);

    // framePreset(): the same axis, from the same side, looking the same way
    // an Orbit camera framed with the identical preset would - Front/Side/Top
    // are not supposed to read differently just because the mode differs
    for (const render::Camera::Preset preset :
         {render::Camera::Preset::Front, render::Camera::Preset::Side, render::Camera::Preset::Top}) {
        render::Camera orbitPreset;
        orbitPreset.framePreset(preset, lo, hi);

        render::Camera flyPreset;
        flyPreset.setMode(render::Camera::Mode::Fly);
        flyPreset.framePreset(preset, lo, hi);

        INFO("preset " << static_cast<int>(preset));
        CHECK(flyPreset.position().x == Approx(orbitPreset.position().x).margin(1e-3f));
        CHECK(flyPreset.position().y == Approx(orbitPreset.position().y).margin(1e-3f));
        CHECK(flyPreset.position().z == Approx(orbitPreset.position().z).margin(1e-3f));
        CHECK(flyPreset.forward().x == Approx(orbitPreset.forward().x).margin(1e-3f));
        CHECK(flyPreset.forward().y == Approx(orbitPreset.forward().y).margin(1e-3f));
        CHECK(flyPreset.forward().z == Approx(orbitPreset.forward().z).margin(1e-3f));
    }
}

TEST_CASE("switching camera mode keeps the eye where it was and facing the same way", "[render]")
{
    render::Camera camera;
    camera.orbit(0.4f, -0.2f);
    camera.setDistance(7.5f);
    const glm::vec3 eyeBefore = camera.position();
    const glm::vec3 forwardBefore = camera.forward();

    camera.setMode(render::Camera::Mode::Fly);
    CHECK(glm::distance(camera.position(), eyeBefore) < 1e-4f);
    CHECK(glm::distance(camera.forward(), forwardBefore) < 1e-4f);

    // and back again: the round trip lands on the same eye and direction,
    // not wherever the leftover distance happens to place an orbit camera
    camera.setMode(render::Camera::Mode::Orbit);
    CHECK(glm::distance(camera.position(), eyeBefore) < 1e-3f);
    CHECK(glm::distance(camera.forward(), forwardBefore) < 1e-3f);

    // same mode again is a no-op: nothing about the eye moves
    const glm::vec3 eyeNow = camera.position();
    camera.setMode(render::Camera::Mode::Orbit);
    CHECK(camera.position() == eyeNow);
}

TEST_CASE("setLookDirection points forward() at the given direction", "[render]")
{
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    for (const glm::vec3& direction : {glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f),
                                       glm::vec3(0.3f, 0.6f, -0.2f), glm::vec3(-0.5f, -0.85f, 0.4f)}) {
        camera.setLookDirection(direction);
        const glm::vec3 expected = glm::normalize(direction);
        INFO("direction " << direction.x << ", " << direction.y << ", " << direction.z);
        CHECK(camera.forward().x == Approx(expected.x).margin(1e-4f));
        CHECK(camera.forward().y == Approx(expected.y).margin(1e-4f));
        CHECK(camera.forward().z == Approx(expected.z).margin(1e-4f));
    }

    // exactly straight up clamps to kPitchLimit instead of 90 degrees, the
    // same guard framePreset(Top) relies on: forward() stays shy of world up
    // rather than running parallel to it, which is what would send view()'s
    // glm::lookAt into a degenerate cross product
    camera.setLookDirection(glm::vec3(0.0f, 1.0f, 0.0f));
    CHECK(camera.forward().y < 1.0f);
    CHECK(camera.forward().y > 0.999f);
}

TEST_CASE("a fly step moves along the camera's own forward and right, boosted by Shift", "[render]")
{
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    camera.setLookDirection(glm::vec3(1.0f, 0.0f, 0.0f)); // facing +X
    const glm::vec3 start = camera.position();

    render::FlyInput input;
    input.forward = true;
    const float speed = 10.0f;
    const float dt = 0.5f;
    camera.move(render::flyStep(input, speed, dt));
    CHECK(glm::distance(camera.position(), start + glm::vec3(speed * dt, 0.0f, 0.0f)) < 1e-4f);

    // holding forward and right at once is one direction, not a diagonal that
    // outruns a straight press: the step still covers speed * dt in total
    input.right = true;
    const glm::vec3 step = render::flyStep(input, speed, dt);
    CHECK(glm::length(step) == Approx(speed * dt).margin(1e-4f));

    // Shift multiplies the whole step by kFlySpeedBoost
    input = render::FlyInput{};
    input.up = true;
    input.boost = true;
    CHECK(glm::length(render::flyStep(input, speed, dt)) == Approx(speed * dt * render::kFlySpeedBoost).margin(1e-4f));

    // nothing held moves nothing
    CHECK(render::flyStep(render::FlyInput{}, speed, dt) == glm::vec3(0.0f));
}

namespace {

/// forward() of a Fly camera that faces `facing` after a right-button drag of
/// `drag` pixels with the look settings `invert`.
glm::vec3 forwardAfterLook(const glm::vec3& facing, const glm::vec2& drag, render::FlyLookInvert invert)
{
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    camera.setLookDirection(facing);
    const glm::vec2 turn = render::flyLookTurn(drag, render::kFlyLookRadiansPerPixel, invert);
    camera.look(turn.x, turn.y);
    return camera.forward();
}

/// The right of the view of a camera facing `facing`, as view() builds it.
glm::vec3 rightOfView(const glm::vec3& facing)
{
    return glm::normalize(glm::cross(glm::normalize(facing), glm::vec3(0.0f, 1.0f, 0.0f)));
}

} // namespace

TEST_CASE("a look drag in Fly mode turns the view the way the hand goes", "[render]")
{
    const glm::vec2 dragRight(20.0f, 0.0f);
    const glm::vec2 dragUp(0.0f, -20.0f);
    for (const glm::vec3& facing :
         {glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.2f, -1.0f), glm::vec3(-0.6f, -0.3f, 0.7f)}) {
        const glm::vec3 before = glm::normalize(facing);
        const glm::vec3 right = rightOfView(facing);
        // the view seen: a point on the right of the screen is the one the
        // eye turns toward after a drag right; a drag up raises the view
        CHECK(glm::dot(forwardAfterLook(facing, dragRight, {}) - before, right) > 0.01f);
        CHECK(forwardAfterLook(facing, dragUp, {}).y > before.y + 0.01f);
        // a drag along one axis leaves the other alone
        CHECK(forwardAfterLook(facing, dragRight, {}).y == Approx(before.y).margin(1e-4f));
        CHECK(std::abs(glm::dot(forwardAfterLook(facing, dragUp, {}) - before, right)) < 1e-4f);
    }
    // the setting of an axis turns that axis alone the other way
    const glm::vec3 facing(1.0f, 0.0f, 0.0f);
    const glm::vec3 right = rightOfView(facing);
    CHECK(glm::dot(forwardAfterLook(facing, dragRight, {true, false}) - facing, right) < -0.01f);
    CHECK(forwardAfterLook(facing, dragUp, {true, false}).y > 0.01f);
    CHECK(glm::dot(forwardAfterLook(facing, dragRight, {false, true}) - facing, right) > 0.01f);
    CHECK(forwardAfterLook(facing, dragUp, {false, true}).y < -0.01f);
    CHECK(glm::dot(forwardAfterLook(facing, dragRight, {true, true}) - facing, right) < -0.01f);
    CHECK(forwardAfterLook(facing, dragUp, {true, true}).y < -0.01f);
    // a turn is in proportion to the drag
    const glm::vec2 turn = render::flyLookTurn(glm::vec2(10.0f, -5.0f), 0.01f, {});
    CHECK(turn.x == Approx(-0.1f));
    CHECK(turn.y == Approx(0.05f));
}

TEST_CASE("the wheel steps fly speed on a geometric ladder, clamped to a sane range", "[render]")
{
    const float speed = 10.0f;
    const float steppedUp = render::flySpeedStep(speed, 1);
    const float steppedDown = render::flySpeedStep(speed, -1);
    CHECK(steppedUp == Approx(speed * render::kFlySpeedStepFactor));
    CHECK(steppedDown == Approx(speed / render::kFlySpeedStepFactor));
    // three notches up and back down lands within rounding of where it began
    CHECK(render::flySpeedStep(render::flySpeedStep(render::flySpeedStep(speed, 1), 1), -2) == Approx(speed));
    CHECK(render::flySpeedStep(0.001f, -50) == Approx(render::kFlySpeedMin));
    CHECK(render::flySpeedStep(1'000'000.0f, 50) == Approx(render::kFlySpeedMax));
}

TEST_CASE("flying is clamped to a frame around the map box, but F always finds the way back", "[render]")
{
    const glm::vec3 lo(0.0f, 10.0f, 0.0f);
    const glm::vec3 hi(100.0f, 40.0f, 200.0f);
    const glm::vec3 centre = (lo + hi) * 0.5f;

    // a step inside the box: it goes where it says
    const glm::vec3 inside(50.0f, 25.0f, 100.0f);
    const glm::vec3 near = inside + glm::vec3(3.0f, -2.0f, 1.0f);
    CHECK(render::clampFlyStep(inside, near, lo, hi) == near);

    // horizontal: from inside, held at the box widened 2x from its centre
    const glm::vec3 farAway(1'000'000.0f, 25.0f, -1'000'000.0f);
    const glm::vec3 clampedFar = render::clampFlyStep(inside, farAway, lo, hi);
    CHECK(clampedFar.x == Approx(centre.x + (hi.x - lo.x))); // centre + half-width * 2
    CHECK(clampedFar.z == Approx(centre.z - (hi.z - lo.z))); // centre - half-depth * 2
    CHECK(clampedFar.y == Approx(25.0f));                    // y was already inside, untouched

    // vertical: the ceiling and floor sit kFlyVerticalMargin off the box
    CHECK(render::clampFlyStep(inside, glm::vec3(50.0f, 1'000.0f, 100.0f), lo, hi).y ==
          Approx(hi.y + render::kFlyVerticalMargin));
    CHECK(render::clampFlyStep(inside, glm::vec3(50.0f, -1'000.0f, 100.0f), lo, hi).y ==
          Approx(lo.y - render::kFlyVerticalMargin));
    const render::FlyFence fence = render::flyFence(lo, hi);
    CHECK(fence.min == glm::vec3(-50.0f, 10.0f - render::kFlyVerticalMargin, -100.0f));
    CHECK(fence.max == glm::vec3(150.0f, 40.0f + render::kFlyVerticalMargin, 300.0f));
}

TEST_CASE("a fly step after a framing never pulls the eye to the fence", "[render]")
{
    // the terrain box of the Tower, flat at 17.9, and the rubble on its deck
    // at 168, framed the way Shift+F frames one entity (six units round it)
    const glm::vec3 lo(0.0f, 17.94f, 0.0f);
    const glm::vec3 hi(511.0f, 17.97f, 511.0f);
    const glm::vec3 rubble(304.54f, 168.08f, 255.35f);
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    camera.setLookDirection(glm::vec3(-0.5f, -0.5f, -0.7f));
    camera.frame(rubble - glm::vec3(6.0f), rubble + glm::vec3(6.0f));
    const glm::vec3 framed = camera.position();
    // the guess: the framed eye stands above the ceiling of a fence round the
    // terrain alone, and a clamp to that fence pulls it down by fifty units
    const render::FlyFence terrainFence = render::flyFence(lo, hi);
    REQUIRE(framed.y > terrainFence.max.y + 50.0f);

    // one step of W from there: the step alone
    render::FlyInput forward;
    forward.forward = true;
    camera.move(render::flyStep(forward, 10.0f, 0.05f));
    const glm::vec3 stepped = camera.position();
    CHECK(render::clampFlyStep(framed, stepped, lo, hi) == stepped);
    CHECK(glm::length(stepped - framed) == Approx(0.5f).margin(1e-4f));

    // a step further out (E, up) from outside does not move it at all
    render::FlyInput up;
    up.up = true;
    render::Camera rising = camera;
    rising.setPosition(framed);
    rising.move(render::flyStep(up, 10.0f, 0.05f));
    CHECK(render::clampFlyStep(framed, rising.position(), lo, hi) == framed);
    // a step back inwards (Q, down) moves it by that step
    render::FlyInput down;
    down.down = true;
    render::Camera sinking = camera;
    sinking.setPosition(framed);
    sinking.move(render::flyStep(down, 10.0f, 0.05f));
    CHECK(render::clampFlyStep(framed, sinking.position(), lo, hi) == sinking.position());
}

TEST_CASE("the fence of a map holds every entity it places", "[render]")
{
    // terrain flat at 17.9 and one piece on a deck 150 units above it, one
    // marker far out on the side: the box takes in both
    render::MapScene scene;
    scene.boundsMin = glm::vec3(0.0f, 17.94f, 0.0f);
    scene.boundsMax = glm::vec3(511.0f, 17.97f, 511.0f);
    render::MapModel piece;
    piece.boundsMin = glm::vec3(-2.0f, 0.0f, -2.0f);
    piece.boundsMax = glm::vec3(2.0f, 8.0f, 2.0f);
    piece.transforms.push_back(glm::translate(glm::mat4(1.0f), glm::vec3(300.0f, 168.0f, 250.0f)));
    piece.instanceMin.push_back(glm::vec3(298.0f, 168.0f, 248.0f));
    piece.instanceMax.push_back(glm::vec3(302.0f, 176.0f, 252.0f));
    scene.objects.models.push_back(piece);
    render::MapMarkerBatch markers;
    markers.transforms.push_back(glm::translate(glm::mat4(1.0f), glm::vec3(-40.0f, 30.0f, 600.0f)));
    scene.markers.batches.push_back(markers);

    const render::PlacedBounds box = render::placedBounds(scene);
    CHECK(box.min == glm::vec3(-41.0f, 17.94f, 0.0f));
    CHECK(box.max == glm::vec3(511.0f, 176.0f, 601.0f));
    // an eye among the pieces flies there freely; the ceiling is 100 over
    // the top of the highest one
    const glm::vec3 eye(300.0f, 190.0f, 240.0f);
    const glm::vec3 ahead = eye + glm::vec3(0.0f, 0.0f, 5.0f);
    CHECK(render::clampFlyStep(eye, ahead, box.min, box.max) == ahead);
    CHECK(render::flyFence(box.min, box.max).max.y == Approx(276.0f));
}

TEST_CASE("a preset on a map turns the view about the point it looks at", "[render]")
{
    const glm::vec2 size(1200.0f, 700.0f);
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    camera.setPosition(glm::vec3(240.0f, 210.0f, 320.0f));
    camera.setLookDirection(glm::vec3(0.4f, -0.5f, -0.75f));
    const glm::vec3 point(304.54f, 168.08f, 255.35f);
    const float distance = glm::length(point - camera.position());

    for (const render::Camera::Preset preset :
         {render::Camera::Preset::Front, render::Camera::Preset::Side, render::Camera::Preset::Top}) {
        render::Camera turned = camera;
        turned.turnToPreset(preset, point);
        INFO("preset " << static_cast<int>(preset));
        CHECK(turned.mode() == render::Camera::Mode::Fly);
        CHECK(glm::length(point - turned.position()) == Approx(distance).margin(1e-3f));
        // the point in the middle of the view
        const std::optional<glm::vec2> pixel =
            render::projectToPixel(turned.projection(size.x / size.y) * turned.view(), point, size);
        REQUIRE(pixel);
        CHECK(pixel->x == Approx(size.x * 0.5f).margin(0.5f));
        CHECK(pixel->y == Approx(size.y * 0.5f).margin(0.5f));
    }
    // front: on +Z of the point looking -Z; side: on +X looking -X; top:
    // above it looking down
    render::Camera front = camera;
    front.turnToPreset(render::Camera::Preset::Front, point);
    CHECK(front.forward().z == Approx(-1.0f));
    CHECK(front.position().z == Approx(point.z + distance));
    render::Camera side = camera;
    side.turnToPreset(render::Camera::Preset::Side, point);
    CHECK(side.forward().x == Approx(-1.0f));
    CHECK(side.position().x == Approx(point.x + distance));
    render::Camera top = camera;
    top.turnToPreset(render::Camera::Preset::Top, point);
    CHECK(top.forward().y < -0.99f);
    CHECK(top.position().y > point.y + distance * 0.99f);
}

TEST_CASE("a preset of a map turns about the selection, the middle ray or the point ahead", "[render]")
{
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    camera.setPosition(glm::vec3(240.0f, 210.0f, 320.0f));
    camera.setLookDirection(glm::vec3(0.4f, -0.5f, -0.75f));
    const glm::vec3 eye = camera.position();
    const glm::vec3 selection(304.54f, 168.08f, 255.35f);
    const glm::vec3 hit(250.0f, 17.95f, 280.0f);
    const glm::vec3 fenceMiddle(255.5f, 97.0f, 255.5f);
    CHECK(render::presetPivot(selection, hit, camera, fenceMiddle) == selection);
    CHECK(render::presetPivot(std::nullopt, hit, camera, fenceMiddle) == hit);
    const glm::vec3 ahead = render::presetPivot(std::nullopt, std::nullopt, camera, fenceMiddle);
    CHECK(glm::length(ahead - eye) == Approx(glm::length(fenceMiddle - eye)));
    CHECK(glm::dot(glm::normalize(ahead - eye), camera.forward()) == Approx(1.0f));

    // a model frames as before: framePreset() of the box, in Orbit
    render::Camera model;
    model.framePreset(render::Camera::Preset::Top, glm::vec3(-1.0f), glm::vec3(1.0f));
    CHECK(model.target() == glm::vec3(0.0f));
    CHECK(model.forward().y < -0.99f);
}

namespace {

/// Largest overshoot of a point out of an oriented box, along the axes of the
/// box; zero or less means the point is inside.
f32 outsideBy(const geometry::Obb& box, const glm::vec3& point)
{
    const glm::vec3 offset = point - glm::vec3(box.center.x, box.center.y, box.center.z);
    const f32 half[3] = {box.halfSize.x, box.halfSize.y, box.halfSize.z};
    f32 worst = std::numeric_limits<f32>::lowest();
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 direction(box.axes[axis].x, box.axes[axis].y, box.axes[axis].z);
        worst = std::max(worst, std::abs(glm::dot(offset, direction)) - half[axis]);
    }
    return worst;
}

} // namespace

TEST_CASE("a static Beetle mesh renders with its own texture", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character Beetle.prp");
    REQUIRE(pack);
    const geometry::GeometryLoader geometryLoader(*pack);
    const image::TextureLoader textureLoader(*pack);

    const Result<geometry::Model> model = geometryLoader.loadModel("[FIRE_BEETLE]OBJ\\10");
    REQUIRE(model);
    const geometry::ModelMesh* slot = nullptr;
    for (const geometry::ModelMesh& candidate : model->meshes) {
        if (candidate.chunk == "[FIRE_BEETLE]MESH\\12") {
            slot = &candidate;
        }
    }
    REQUIRE(slot != nullptr);
    REQUIRE(slot->mesh != nullptr);
    const geometry::Mesh& source = *slot->mesh;
    REQUIRE(source.space == geometry::Space::Skin);

    const std::string materialChunk = slot->materialChunk.empty() ? source.materialChunk : slot->materialChunk;
    const Result<std::shared_ptr<const geometry::Material>> material = geometryLoader.material(materialChunk);
    REQUIRE(material);
    const geometry::TextureSlot* diffuse = (*material)->diffuse();
    REQUIRE(diffuse != nullptr);
    REQUIRE(diffuse->resolved);

    const Result<image::Image> picture = textureLoader.load(diffuse->chunk);
    REQUIRE(picture);
    CHECK(image::isCompressed(picture->format));

    auto texture = std::make_shared<render::GpuTexture>();
    REQUIRE(texture->upload(*picture, true)); // a colour map, so sRGB
    CHECK(texture->levels() == picture->mipCount());

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(source));
    CHECK(mesh->vertexCount() == static_cast<u32>(source.vertices.size()));
    CHECK(mesh->indexCount() == static_cast<u32>(source.indices.size()));
    CHECK(source.layout.stride == 53); // the skinned declaration, uploaded at its own stride

    // the rotation out of skin space is what puts the beetle on its feet: only
    // the right one drops every vertex into the game space box of the record,
    // which the stored vertices themselves lie far outside of
    f32 rotatedOutside = std::numeric_limits<f32>::lowest();
    f32 storedOutside = std::numeric_limits<f32>::lowest();
    const glm::mat4 toGame = render::spaceToGame(source.space);
    for (const geometry::Vertex& v : source.vertices) {
        const glm::vec3 stored(v.position.x, v.position.y, v.position.z);
        rotatedOutside =
            std::max(rotatedOutside, outsideBy(source.gameBounds, glm::vec3(toGame * glm::vec4(stored, 1.0f))));
        storedOutside = std::max(storedOutside, outsideBy(source.gameBounds, stored));
    }
    INFO("outside the game space box: rotated " << rotatedOutside << ", stored " << storedOutside);
    CHECK(rotatedOutside <= 1e-3f);
    CHECK(storedOutside > 0.1f);

    render::Scene scene;
    scene.showGrid = false;
    render::DrawItem item;
    item.mesh = mesh;
    item.material.diffuse = texture;
    item.material.doubleSided = false; // back faces have to be culled away
    item.transform = render::spaceToGame(source.space);
    scene.items.push_back(item);

    glm::vec3 boundsMin(0.0f);
    glm::vec3 boundsMax(0.0f);
    render::obbBounds(model->bounds, boundsMin, boundsMax);
    render::Camera camera;
    camera.frame(boundsMin, boundsMax);

    constexpr u32 kSize = 512;
    const Result<Bytes> pixels = gl.renderer().renderToImage(scene, camera, kSize, kSize);
    REQUIRE(pixels);
    REQUIRE(pixels->size() == static_cast<size_t>(kSize) * kSize * 4);
    CHECK(writeTga(renderDumpDir() / "beetle_static.tga", kSize, kSize, *pixels));

    // statistics instead of golden pixels: shading and filtering differ between
    // drivers, coverage and average hue do not
    const u8 clear[3] = {static_cast<u8>(scene.background.r * 255.0f + 0.5f),
                         static_cast<u8>(scene.background.g * 255.0f + 0.5f),
                         static_cast<u8>(scene.background.b * 255.0f + 0.5f)};
    size_t covered = 0;
    u64 sum[3] = {0, 0, 0};
    for (size_t i = 0; i < pixels->size(); i += 4) {
        const int d0 = std::abs(static_cast<int>((*pixels)[i]) - clear[0]);
        const int d1 = std::abs(static_cast<int>((*pixels)[i + 1]) - clear[1]);
        const int d2 = std::abs(static_cast<int>((*pixels)[i + 2]) - clear[2]);
        if (d0 <= 2 && d1 <= 2 && d2 <= 2) {
            continue;
        }
        ++covered;
        sum[0] += (*pixels)[i];
        sum[1] += (*pixels)[i + 1];
        sum[2] += (*pixels)[i + 2];
    }
    const size_t total = static_cast<size_t>(kSize) * kSize;
    INFO("covered pixels: " << covered << " of " << total);
    REQUIRE(covered > total / 50); // the model box frames the whole beetle loosely
    CHECK(covered < total * 4 / 5);

    const int mean[3] = {static_cast<int>(sum[0] / covered), static_cast<int>(sum[1] / covered),
                         static_cast<int>(sum[2] / covered)};
    INFO("mean colour: " << mean[0] << ", " << mean[1] << ", " << mean[2]);
    const int spread = std::max({mean[0], mean[1], mean[2]}) - std::min({mean[0], mean[1], mean[2]});
    CHECK(spread > 8);   // the texture landed: the average is not a grey
    CHECK(mean[0] > 20); // and it is not a black silhouette either
}

TEST_CASE("GPU skinning of the Beetle matches the CPU reference frame", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character Beetle.prp");
    REQUIRE(pack);
    const geometry::GeometryLoader geometryLoader(*pack);
    const image::TextureLoader textureLoader(*pack);

    const Result<geometry::Model> model = geometryLoader.loadModel("[FIRE_BEETLE]OBJ\\10");
    REQUIRE(model);
    REQUIRE(model->hasSkeleton());
    const geometry::Skeleton& skeleton = *model->skeleton;

    // the Run clip sampled at game frame 5 on the record fps, the way the
    // golden numbers of the CPU reference were taken
    std::optional<geometry::Animation> run;
    for (const std::string& chunk : model->animations) {
        Result<geometry::Animation> clip = geometryLoader.loadAnimation(chunk);
        REQUIRE(clip);
        if (clip->name == "Run") {
            run = std::move(*clip);
            break;
        }
    }
    REQUIRE(run.has_value());
    REQUIRE(run->fps.has_value());
    const u64 timeUs = static_cast<u64>(std::llround(5.0 * 1e6 / static_cast<f64>(*run->fps)));

    // both slots go up once: the skinned body and the prop tied to one bone
    struct Slot
    {
        const geometry::ModelMesh* source = nullptr;
        std::shared_ptr<render::GpuMesh> mesh;
        std::shared_ptr<render::GpuTexture> texture;
    };
    std::vector<Slot> slots;
    for (const geometry::ModelMesh& candidate : model->meshes) {
        REQUIRE(candidate.mesh != nullptr);
        Slot slot;
        slot.source = &candidate;
        slot.mesh = std::make_shared<render::GpuMesh>();
        REQUIRE(slot.mesh->upload(*candidate.mesh));
        const std::string materialChunk =
            candidate.materialChunk.empty() ? candidate.mesh->materialChunk : candidate.materialChunk;
        if (!materialChunk.empty()) {
            const Result<std::shared_ptr<const geometry::Material>> material = geometryLoader.material(materialChunk);
            REQUIRE(material);
            const geometry::TextureSlot* diffuse = (*material)->diffuse();
            if (diffuse != nullptr && diffuse->resolved) {
                const Result<image::Image> picture = textureLoader.load(diffuse->chunk);
                REQUIRE(picture);
                slot.texture = std::make_shared<render::GpuTexture>();
                REQUIRE(slot.texture->upload(*picture, true));
            }
        }
        slots.push_back(std::move(slot));
    }
    REQUIRE(slots.size() == 2);

    glm::vec3 boundsMin(0.0f);
    glm::vec3 boundsMax(0.0f);
    render::obbBounds(model->bounds, boundsMin, boundsMax);
    render::Camera camera;
    camera.frame(boundsMin, boundsMax);
    constexpr u32 kSize = 512;

    // one camera, one shader: the GPU path deforms in the vertex stage, the
    // CPU path uploads the skinVertices result and draws it statically; both
    // run unlit because the CPU reference produces no posed normals
    const auto renderPose = [&](const std::vector<Mat4>& worlds, bool gpuPath) {
        render::Scene scene;
        scene.showGrid = false;
        for (const Slot& slot : slots) {
            render::DrawItem item;
            item.material.diffuse = slot.texture;
            item.material.unlit = true;
            item.material.doubleSided = false;
            if (gpuPath) {
                item.mesh = slot.mesh;
                item.skinMatrices = render::skinPalette(*slot.source->mesh, skeleton, worlds);
            } else {
                const std::vector<Vec3> positions = geometry::skinVertices(*slot.source->mesh, skeleton, worlds);
                item.mesh = std::make_shared<render::GpuMesh>();
                REQUIRE(item.mesh->upload(staticCopy(*slot.source->mesh, positions)));
            }
            scene.items.push_back(std::move(item));
        }
        Result<Bytes> pixels = gl.renderer().renderToImage(scene, camera, kSize, kSize);
        REQUIRE(pixels);
        return std::move(*pixels);
    };

    const std::vector<Mat4> runWorlds = geometry::poseSkeleton(skeleton, *run, geometry::bind(*run, skeleton), timeUs);
    const std::vector<Mat4> restWorlds = geometry::poseSkeleton(skeleton, geometry::Animation{}, {}, 0);

    const Bytes gpuRun = renderPose(runWorlds, true);
    const Bytes cpuRun = renderPose(runWorlds, false);
    const Bytes gpuRest = renderPose(restWorlds, true);
    const Bytes cpuRest = renderPose(restWorlds, false);

    const std::filesystem::path dir = renderDumpDir();
    CHECK(writeTga(dir / "beetle_skin_gpu.tga", kSize, kSize, gpuRun));
    CHECK(writeTga(dir / "beetle_skin_cpu.tga", kSize, kSize, cpuRun));
    CHECK(writeTga(dir / "beetle_rest_gpu.tga", kSize, kSize, gpuRest));
    CHECK(writeTga(dir / "beetle_rest_cpu.tga", kSize, kSize, cpuRest));

    const render::Scene defaults;
    const size_t covered = nonBackground(gpuRun, defaults.background);
    INFO("covered pixels: " << covered << " of " << static_cast<size_t>(kSize) * kSize);
    CHECK(covered > static_cast<size_t>(kSize) * kSize / 50);

    // fewer than 0.5 percent of the pixels may disagree past the sum
    // threshold of 6; those are the MSAA edges resolving fractionally
    // different coverage of almost equal triangles
    const FrameDiff runDiff = compareFrames(gpuRun, cpuRun, 6);
    INFO("run frame: " << runDiff.over << " of " << runDiff.total << " pixels over 6, max sum " << runDiff.maxSum);
    CHECK(runDiff.over * 200 < runDiff.total);
    const FrameDiff restDiff = compareFrames(gpuRest, cpuRest, 6);
    INFO("rest frame: " << restDiff.over << " of " << restDiff.total << " pixels over 6, max sum " << restDiff.maxSum);
    CHECK(restDiff.over * 200 < restDiff.total);

    // the pose actually landed: the run frame differs visibly from the rest
    const FrameDiff poseDiff = compareFrames(gpuRun, gpuRest, 6);
    INFO("run against rest: " << poseDiff.over << " differing pixels");
    CHECK(poseDiff.over > poseDiff.total / 100);
}

TEST_CASE("the posed Beetle is picked in its pose and drawn under the overlays", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character Beetle.prp");
    REQUIRE(pack);
    const geometry::GeometryLoader geometryLoader(*pack);
    const image::TextureLoader textureLoader(*pack);

    const Result<geometry::Model> model = geometryLoader.loadModel("[FIRE_BEETLE]OBJ\\10");
    REQUIRE(model);
    REQUIRE(model->hasSkeleton());
    const geometry::Skeleton& skeleton = *model->skeleton;

    std::optional<geometry::Animation> run;
    for (const std::string& chunk : model->animations) {
        Result<geometry::Animation> clip = geometryLoader.loadAnimation(chunk);
        REQUIRE(clip);
        if (clip->name == "Run") {
            run = std::move(*clip);
            break;
        }
    }
    REQUIRE(run.has_value());
    REQUIRE(run->fps.has_value());
    const u64 timeUs = static_cast<u64>(std::llround(5.0 * 1e6 / static_cast<f64>(*run->fps)));

    // the ids belong to the draw item, so any two distinct values do
    constexpr u32 kBodyId = 12;
    constexpr u32 kPropId = 34;

    struct Slot
    {
        const geometry::ModelMesh* source = nullptr;
        std::shared_ptr<render::GpuMesh> mesh;
        std::shared_ptr<render::GpuTexture> texture;
        u32 pickId = 0;
    };
    std::vector<Slot> slots;
    for (const geometry::ModelMesh& candidate : model->meshes) {
        REQUIRE(candidate.mesh != nullptr);
        Slot slot;
        slot.source = &candidate;
        slot.pickId = candidate.chunk == "[FIRE_BEETLE]MESH\\12" ? kBodyId : kPropId;
        slot.mesh = std::make_shared<render::GpuMesh>();
        REQUIRE(slot.mesh->upload(*candidate.mesh));
        const std::string materialChunk =
            candidate.materialChunk.empty() ? candidate.mesh->materialChunk : candidate.materialChunk;
        if (!materialChunk.empty()) {
            const Result<std::shared_ptr<const geometry::Material>> material = geometryLoader.material(materialChunk);
            REQUIRE(material);
            const geometry::TextureSlot* diffuse = (*material)->diffuse();
            if (diffuse != nullptr && diffuse->resolved) {
                const Result<image::Image> picture = textureLoader.load(diffuse->chunk);
                REQUIRE(picture);
                slot.texture = std::make_shared<render::GpuTexture>();
                REQUIRE(slot.texture->upload(*picture, true));
            }
        }
        slots.push_back(std::move(slot));
    }
    REQUIRE(slots.size() == 2);
    const Slot* body = nullptr;
    for (const Slot& slot : slots) {
        if (slot.pickId == kBodyId) {
            body = &slot;
        }
    }
    REQUIRE(body != nullptr);

    const std::vector<Mat4> runWorlds = geometry::poseSkeleton(skeleton, *run, geometry::bind(*run, skeleton), timeUs);
    const std::vector<Mat4> restWorlds = geometry::poseSkeleton(skeleton, geometry::Animation{}, {}, 0);

    const auto sceneFor = [&](const std::vector<Mat4>& worlds, bool selectBody) {
        render::Scene scene;
        scene.showGrid = false;
        for (const Slot& slot : slots) {
            render::DrawItem item;
            item.mesh = slot.mesh;
            item.material.diffuse = slot.texture;
            item.material.doubleSided = false;
            item.pickId = slot.pickId;
            item.selected = selectBody && slot.pickId == kBodyId;
            item.skinMatrices = render::skinPalette(*slot.source->mesh, skeleton, worlds);
            scene.items.push_back(std::move(item));
        }
        return scene;
    };

    glm::vec3 boundsMin(0.0f);
    glm::vec3 boundsMax(0.0f);
    render::obbBounds(model->bounds, boundsMin, boundsMax);
    render::Camera camera;
    camera.frame(boundsMin, boundsMax);
    constexpr u32 kSize = 512;
    const glm::mat4 viewProj = camera.projection(1.0f) * camera.view();

    const render::Scene runScene = sceneFor(runWorlds, false);
    const render::Scene restScene = sceneFor(restWorlds, false);
    // no multisampling: a background pixel of these frames really is empty
    const Result<Bytes> runFrame = gl.renderer().renderToImage(runScene, camera, kSize, kSize, 0);
    REQUIRE(runFrame);
    const Result<Bytes> restFrame = gl.renderer().renderToImage(restScene, camera, kSize, kSize, 0);
    REQUIRE(restFrame);

    // the middle of the back: the centre of the posed body, seen by a camera
    // that looks down at the shell
    const std::vector<Vec3> posed = geometry::skinVertices(*body->source->mesh, skeleton, runWorlds);
    REQUIRE_FALSE(posed.empty());
    glm::vec3 centre(0.0f);
    for (const Vec3& p : posed) {
        centre += glm::vec3(p.x, p.y, p.z);
    }
    centre /= static_cast<float>(posed.size());
    const glm::ivec2 back = projectToScreen(viewProj, centre, kSize, kSize);
    INFO("the back of the beetle at " << back.x << ", " << back.y);
    CHECK(gl.renderer().pick(runScene, camera, kSize, kSize, static_cast<u32>(back.x), static_cast<u32>(back.y)) ==
          kBodyId);

    // a place the body filled in the rest shape and left in the pose: the pick
    // there answers the body before the pose and nothing after it, which a pick
    // pass drawing the rest shape could not do
    std::optional<glm::ivec2> vacated;
    int tried = 0;
    for (u32 y = 1; y + 1 < kSize && !vacated.has_value(); ++y) {
        for (u32 x = 1; x + 1 < kSize && !vacated.has_value(); ++x) {
            bool wasBody = true;
            bool isEmpty = true;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int px = static_cast<int>(x) + dx;
                    const int py = static_cast<int>(y) + dy;
                    wasBody = wasBody && !isBackground(*restFrame, kSize, px, py, restScene.background);
                    isEmpty = isEmpty && isBackground(*runFrame, kSize, px, py, runScene.background);
                }
            }
            if (!wasBody || !isEmpty || ++tried > 24) {
                continue;
            }
            // and the rest pixel has to be the body, not the prop beside it
            if (gl.renderer().pick(restScene, camera, kSize, kSize, x, y) == kBodyId) {
                vacated = glm::ivec2(static_cast<int>(x), static_cast<int>(y));
            }
        }
    }
    REQUIRE(vacated.has_value());
    INFO("left behind by the pose at " << vacated->x << ", " << vacated->y);
    CHECK(gl.renderer().pick(runScene, camera, kSize, kSize, static_cast<u32>(vacated->x),
                             static_cast<u32>(vacated->y)) == 0);

    // the overlays: the box of the model record and the posed skeleton
    render::Scene overlays = sceneFor(runWorlds, false);
    overlays.lines.push_back(render::makeObb(model->bounds, glm::vec4(0.25f, 0.9f, 0.45f, 1.0f)));
    overlays.lines.push_back(render::makeSkeleton(skeleton, runWorlds, glm::length(boundsMax - boundsMin) * 0.012f,
                                                  glm::vec4(1.0f, 0.4f, 0.2f, 1.0f),
                                                  glm::vec4(0.4f, 0.85f, 1.0f, 1.0f)));
    CHECK(overlays.lines[0].points.size() == 24); // twelve edges
    CHECK_FALSE(overlays.lines[1].depthTest);     // bones sit inside the mesh
    const size_t joints = static_cast<size_t>(std::count_if(
        skeleton.bones.begin(), skeleton.bones.end(), [](const geometry::Bone& bone) { return bone.parent >= 0; }));
    CHECK(overlays.lines[1].points.size() == (joints + skeleton.bones.size() * 3) * 2);
    const Result<Bytes> overlayFrame = gl.renderer().renderToImage(overlays, camera, kSize, kSize, 0);
    REQUIRE(overlayFrame);
    CHECK(writeTga(renderDumpDir() / "beetle_overlays.tga", kSize, kSize, *overlayFrame));

    // the skeleton lands over the beetle and not only beside it: without the
    // depth test the bones show through the shell they sit inside
    size_t insideBody = 0;
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            const size_t i = (static_cast<size_t>(y) * kSize + x) * 4;
            const bool covered =
                !isBackground(*runFrame, kSize, static_cast<int>(x), static_cast<int>(y), runScene.background);
            if (covered && ((*overlayFrame)[i] != (*runFrame)[i] || (*overlayFrame)[i + 1] != (*runFrame)[i + 1])) {
                ++insideBody;
            }
        }
    }
    INFO("overlay pixels over the body: " << insideBody);
    CHECK(insideBody > 200);

    // the selection widens the silhouette instead of only tinting it
    const render::Scene selectedScene = sceneFor(runWorlds, true);
    const Result<Bytes> selectedFrame = gl.renderer().renderToImage(selectedScene, camera, kSize, kSize, 0);
    REQUIRE(selectedFrame);
    CHECK(writeTga(renderDumpDir() / "beetle_selected.tga", kSize, kSize, *selectedFrame));
    const size_t plainCover = nonBackground(*runFrame, runScene.background);
    const size_t selectedCover = nonBackground(*selectedFrame, runScene.background);
    INFO("covered pixels: " << plainCover << " plain, " << selectedCover << " selected");
    CHECK(selectedCover > plainCover);
}

namespace {

/// Pixels a thumbnail actually covered: the clear is fully transparent, so
/// anything the model wrote carries alpha.
size_t opaquePixels(const Bytes& rgba)
{
    size_t covered = 0;
    for (size_t i = 3; i < rgba.size(); i += 4) {
        covered += rgba[i] > 0 ? 1 : 0;
    }
    return covered;
}

} // namespace

TEST_CASE("a thumbnail file name is safe and follows the asset key", "[render]")
{
    AssetRef ref;
    ref.kind = AssetKind::Model;
    ref.file = "Resources/Character Beetle.prp";
    ref.chunk = "[FIRE_BEETLE]OBJ\\10";
    ref.name = "Beetle: body/head";
    const std::string name = render::thumbnailFileName(ref);
    INFO(name);

    CHECK(name.size() <= 45); // 24 of prefix, an underscore, 16 of hash, ".tga"
    CHECK(name.rfind(".tga") == name.size() - 4);
    for (const char c : name) {
        // nothing a file system or a shell would read as anything but a name
        CHECK(static_cast<unsigned char>(c) < 128);
        CHECK(c != '\\');
        CHECK(c != '/');
        CHECK(c != ':');
        CHECK(c != ' ');
        CHECK(c != '[');
        CHECK(c != ']');
    }
    CHECK(render::thumbnailFileName(ref) == name); // same key, same file

    AssetRef renamed = ref;
    renamed.name = "something else";
    renamed.kind = AssetKind::Unknown;
    CHECK(render::thumbnailFileName(renamed) == name); // display fields play no part

    AssetRef otherChunk = ref;
    otherChunk.chunk = "[FIRE_BEETLE]OBJ\\11";
    CHECK(render::thumbnailFileName(otherChunk) != name);

    AssetRef otherFile = ref;
    otherFile.file = "Expansion/Resources/Character Beetle.prp";
    CHECK(render::thumbnailFileName(otherFile) != name);

    AssetRef looseFile;
    looseFile.file = "Maps/Level 01.omp"; // no chunk: the file name carries the prefix
    const std::string mapName = render::thumbnailFileName(looseFile);
    INFO(mapName);
    CHECK(mapName.find("Level") == 0);
    CHECK(mapName != name);
}

TEST_CASE("a synthetic model renders into a thumbnail and back out of the store", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());

    Result<container::Pack> pack = container::Pack::fromMemory(test::miniPack());
    REQUIRE(pack);

    const Result<Bytes> pixels = render::renderModelThumbnail(gl.renderer(), *pack, "[TEST]OBJ\\0", nullptr);
    REQUIRE(pixels);
    const size_t total = static_cast<size_t>(render::kThumbnailSize) * render::kThumbnailSize;
    REQUIRE(pixels->size() == total * 4);

    // the model of the mini pack stores no extent, so the frame comes from the
    // rest posed positions. What it draws is one thin triangle spanning three
    // bones, a few dozen pixels seen at an angle: the point is that it lands on
    // the tile at all and leaves the rest of it clear.
    const size_t covered = opaquePixels(*pixels);
    INFO("covered pixels: " << covered << " of " << total);
    CHECK(covered > 30);
    CHECK(covered < total);   // and the tile is not filled edge to edge
    CHECK((*pixels)[3] == 0); // the top left corner stays fully transparent

    AssetRef ref;
    ref.kind = AssetKind::Model;
    ref.file = "Synthetic/mini.prp";
    ref.chunk = "[TEST]OBJ\\0";
    const std::filesystem::path dir = renderDumpDir() / "thumbs_synthetic";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const render::ThumbnailStore store(dir);

    REQUIRE(store.write(ref, render::kThumbnailSize, *pixels));
    CHECK(std::filesystem::exists(store.fileOf(ref)));
    const Result<Bytes> stored = store.read(ref, render::kThumbnailSize);
    REQUIRE(stored);
    REQUIRE(stored->size() == pixels->size());
    CHECK(std::memcmp(stored->data(), pixels->data(), stored->size()) == 0);

    // a store asked for a size it does not hold answers with an error, not with
    // half an image
    CHECK_FALSE(store.read(ref, render::kThumbnailSize / 2));
}

TEST_CASE("the thumbnail of a model is rendered once and read back after", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    const std::filesystem::path packFile = root / "Resources" / "Character Beetle.prp";
    Result<container::Pack> pack = container::Pack::open(packFile);
    REQUIRE(pack);

    AssetRef ref;
    ref.kind = AssetKind::Model;
    ref.file = "Resources/Character Beetle.prp";
    ref.chunk = "[FIRE_BEETLE]OBJ\\10";
    ref.name = "Beetle";

    const std::filesystem::path dir = renderDumpDir() / "thumbs";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    render::ThumbnailStore store(dir);

    bool fromDisk = true;
    const auto renderStart = std::chrono::steady_clock::now();
    const Result<Bytes> rendered = store.load(gl.renderer(), ref, *pack, nullptr, render::kThumbnailSize, &fromDisk);
    const auto renderUs =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - renderStart).count();
    REQUIRE(rendered);
    CHECK_FALSE(fromDisk);
    CHECK(std::filesystem::exists(store.fileOf(ref)));

    const size_t total = static_cast<size_t>(render::kThumbnailSize) * render::kThumbnailSize;
    REQUIRE(rendered->size() == total * 4);
    const size_t covered = opaquePixels(*rendered);
    INFO("covered pixels: " << covered << " of " << total);
    CHECK(covered > total / 20); // the beetle fills a good part of the tile
    CHECK(covered < total * 9 / 10);
    CHECK((*rendered)[3] == 0); // around it the tile stays transparent

    // and it is a picture of something, not one flat colour
    u64 sum[3] = {0, 0, 0};
    for (size_t i = 0; i < rendered->size(); i += 4) {
        if ((*rendered)[i + 3] == 0) {
            continue;
        }
        sum[0] += (*rendered)[i];
        sum[1] += (*rendered)[i + 1];
        sum[2] += (*rendered)[i + 2];
    }
    const int mean[3] = {static_cast<int>(sum[0] / covered), static_cast<int>(sum[1] / covered),
                         static_cast<int>(sum[2] / covered)};
    INFO("mean colour: " << mean[0] << ", " << mean[1] << ", " << mean[2]);
    CHECK(std::max({mean[0], mean[1], mean[2]}) - std::min({mean[0], mean[1], mean[2]}) > 8);

    // the first read of a file that was just written pays for the write still
    // settling (ten milliseconds here, against a third of one after that), so
    // the steady state a later session sees is the second read
    long long cacheUs = 0;
    Result<Bytes> cached = Error("nothing read");
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto cacheStart = std::chrono::steady_clock::now();
        cached = store.load(gl.renderer(), ref, *pack, nullptr, render::kThumbnailSize, &fromDisk);
        cacheUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - cacheStart)
                      .count();
    }
    REQUIRE(cached);
    CHECK(fromDisk);
    REQUIRE(cached->size() == rendered->size());
    CHECK(std::memcmp(cached->data(), rendered->data(), cached->size()) == 0);
    INFO("rendered in " << renderUs << " us, read back in " << cacheUs << " us");
    CHECK(cacheUs * 2 < renderUs);
}

TEST_CASE("a thumbnail of an older version is drawn anew in its place", "[render][gl]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());
    Result<container::Pack> pack = container::Pack::fromMemory(test::miniPack());
    REQUIRE(pack);
    AssetRef ref;
    ref.kind = AssetKind::Model;
    ref.file = "Synthetic/mini.prp";
    ref.chunk = "[TEST]OBJ\\0";
    const std::filesystem::path dir = scratchFolder("th_thumbs_version");
    render::ThumbnailStore store(dir);

    // a file of the store's name as the stores before the version wrote it:
    // a TGA without an image id, here an opaque red tile
    const size_t total = static_cast<size_t>(render::kThumbnailSize) * render::kThumbnailSize;
    Bytes red(total * 4, 0);
    for (size_t i = 0; i < total; ++i) {
        red[i * 4] = 0xff;
        red[i * 4 + 3] = 0xff;
    }
    REQUIRE(writeTga(store.fileOf(ref), render::kThumbnailSize, render::kThumbnailSize, red));
    const Result<Bytes> stale = file::readAll(store.fileOf(ref));
    REQUIRE(stale);
    // two files of other names stay whatever the store does
    REQUIRE(writeTga(dir / "other_0123456789abcdef.tga", render::kThumbnailSize, render::kThumbnailSize, red));
    REQUIRE(file::writeAll(dir / "notes.txt", asBytes("kept")));

    bool fromDisk = true;
    const Result<Bytes> drawn = store.load(gl.renderer(), ref, *pack, nullptr, render::kThumbnailSize, &fromDisk);
    REQUIRE(drawn);
    CHECK_FALSE(fromDisk);
    CHECK((*drawn)[3] == 0); // drawn: the corner is clear, not the red tile
    const Result<Bytes> now = file::readAll(store.fileOf(ref));
    REQUIRE(now);
    const bool replaced = *now != *stale; // the old file is gone, the new one at its name
    CHECK(replaced);

    const Result<Bytes> again = store.load(gl.renderer(), ref, *pack, nullptr, render::kThumbnailSize, &fromDisk);
    REQUIRE(again);
    CHECK(fromDisk);
    const bool same = *again == *drawn;
    CHECK(same);
    CHECK(std::filesystem::exists(dir / "other_0123456789abcdef.tga"));
    CHECK(std::filesystem::exists(dir / "notes.txt"));
    std::filesystem::remove_all(dir);
}

TEST_CASE("a thumbnail draws a mesh that lives in another pack", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    // this model names its only mesh in a pack of its own namespace, which is
    // the path the application takes for one mesh slot of every twenty eight
    const std::filesystem::path packFile =
        root / "Expansion" / "SplitScreenPack" / "Resources" / "Exp - Props MP Lite.prp";
    Result<container::Pack> pack = container::Pack::open(packFile);
    REQUIRE(pack);
    const std::string chunk = "[MINION_BLACK]OBJ\\0";

    // without a source the mesh stays unresolved and there is nothing to draw
    CHECK_FALSE(render::renderModelThumbnail(gl.renderer(), *pack, chunk, nullptr));

    const ContentRoot content(root);
    REQUIRE(content.valid());
    Result<project::Catalog> catalog = project::Catalog::build(content);
    REQUIRE(catalog);
    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);
    project::PackCache packs;
    const project::InstallationPacks source(index, packs);

    const Result<Bytes> pixels = render::renderModelThumbnail(gl.renderer(), *pack, chunk, &source);
    REQUIRE(pixels);
    CHECK(writeTga(renderDumpDir() / "minion_thumbnail.tga", render::kThumbnailSize, render::kThumbnailSize, *pixels));
    const size_t total = static_cast<size_t>(render::kThumbnailSize) * render::kThumbnailSize;
    const size_t covered = opaquePixels(*pixels);
    INFO("covered pixels: " << covered << " of " << total);
    CHECK(covered > total / 40);
}

TEST_CASE("five models of the game reach the screen through the shared builder", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    const ContentRoot content(root);
    REQUIRE(content.valid());
    const Result<project::Catalog> catalog = project::Catalog::build(content);
    REQUIRE(catalog);
    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);
    project::PackCache packs;
    const project::InstallationPacks source(index, packs);

    // the chunks are looked up in the catalog rather than written down here: a
    // model is addressed by the pack that holds it and the name of its record
    struct Wanted
    {
        const char* pack;
        const char* name;
    };
    const Wanted wanted[] = {
        {"Character Beetle.prp", "Green_Beetle"},
        {"Character Minion Master.prp", "Minion master"},
        {"Character Peasant.prp", "PeasantA"},
        {"Character Sheep.prp", "Sheep"},
        {"Structures Ancient Ruins.prp", "LargeStatue_01"},
    };

    constexpr u32 kSize = 256;
    const size_t total = static_cast<size_t>(kSize) * kSize;
    for (const Wanted& want : wanted) {
        INFO("model " << want.name << " of " << want.pack);
        const project::AssetEntry* entry = nullptr;
        for (const project::AssetEntry* candidate : catalog->byKind(AssetKind::Model)) {
            if (candidate->name == want.name && file::toUtf8(candidate->file.filename()) == want.pack) {
                entry = candidate;
                break;
            }
        }
        REQUIRE(entry != nullptr);

        const Result<std::shared_ptr<const container::Pack>> pack = packs.open(entry->file);
        REQUIRE(pack);
        Result<render::ModelScene> built = render::loadModelScene(**pack, entry->chunk, &source);
        REQUIRE(built);

        render::Scene scene;
        scene.showGrid = false;
        scene.background = glm::vec4(0.12f, 0.13f, 0.16f, 1.0f); // the clear colour of the viewport
        const Status uploaded = render::uploadModelScene(*built, scene);
        std::string notes;
        for (const render::ModelPart& part : built->parts) {
            if (!part.note.empty()) {
                notes += part.name + ": " + part.note + "; ";
            }
        }
        INFO("parts left out: " << notes);
        REQUIRE(uploaded);
        REQUIRE(scene.items.size() == built->drawableParts());
        CHECK(built->triangleCount() > 0);
        INFO("parts " << built->drawableParts() << " of " << built->parts.size() << ", vertices "
                      << built->vertexCount() << ", triangles " << built->triangleCount() << ", textures "
                      << built->textureCount());

        // every part knows the item it became, the pick id names it back, and a
        // part that is not drawn says why instead of failing the load
        for (size_t i = 0; i < built->parts.size(); ++i) {
            const render::ModelPart& part = built->parts[i];
            if (!part.drawable) {
                CHECK(part.item == -1);
                CHECK_FALSE(part.note.empty());
                continue;
            }
            REQUIRE(part.item >= 0);
            REQUIRE(static_cast<size_t>(part.item) < scene.items.size());
            CHECK(scene.items[static_cast<size_t>(part.item)].pickId == static_cast<u32>(i + 1));
        }

        // the floor the viewer puts under this model: the step is the coarsest
        // that still lays kGridCellsAcrossModel cells across it
        const glm::vec3 span = built->boundsMax - built->boundsMin;
        const float longest = std::max({span.x, span.y, span.z});
        const float step = render::gridStep(longest);
        INFO("box " << span.x << " x " << span.y << " x " << span.z << ", grid step " << step);
        CHECK(longest / step >= render::kGridCellsAcrossModel);

        render::Camera camera;
        camera.frame(built->boundsMin, built->boundsMax);
        const Result<Bytes> pixels = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(pixels);
        REQUIRE(pixels->size() == total * 4);

        const u8 clear[3] = {static_cast<u8>(scene.background.r * 255.0f + 0.5f),
                             static_cast<u8>(scene.background.g * 255.0f + 0.5f),
                             static_cast<u8>(scene.background.b * 255.0f + 0.5f)};
        size_t covered = 0;
        for (size_t i = 0; i < pixels->size(); i += 4) {
            const int d0 = std::abs(static_cast<int>((*pixels)[i]) - clear[0]);
            const int d1 = std::abs(static_cast<int>((*pixels)[i + 1]) - clear[1]);
            const int d2 = std::abs(static_cast<int>((*pixels)[i + 2]) - clear[2]);
            covered += (d0 + d1 + d2 > 6) ? 1 : 0;
        }
        INFO("covered pixels: " << covered << " of " << total);
        CHECK(covered > total / 20); // a framed model fills a good part of the frame
        CHECK(covered < total * 19 / 20);

        std::string file = std::string("model_") + want.name + ".tga";
        std::replace(file.begin(), file.end(), ' ', '_');
        CHECK(writeTga(renderDumpDir() / file, kSize, kSize, *pixels));
    }
}

TEST_CASE("the Beetle plays its Run clip through the shared builder", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    const ContentRoot content(root);
    REQUIRE(content.valid());
    const Result<project::Catalog> catalog = project::Catalog::build(content);
    REQUIRE(catalog);
    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);
    project::PackCache packs;
    const project::InstallationPacks source(index, packs);

    const project::AssetEntry* entry = nullptr;
    for (const project::AssetEntry* candidate : catalog->byKind(AssetKind::Model)) {
        if (candidate->name == "Green_Beetle" && file::toUtf8(candidate->file.filename()) == "Character Beetle.prp") {
            entry = candidate;
            break;
        }
    }
    REQUIRE(entry != nullptr);
    const Result<std::shared_ptr<const container::Pack>> pack = packs.open(entry->file);
    REQUIRE(pack);
    Result<render::ModelScene> loaded = render::loadModelScene(**pack, entry->chunk, &source);
    REQUIRE(loaded);
    auto built = std::make_shared<render::ModelScene>(std::move(*loaded));

    render::Scene scene;
    scene.showGrid = false;
    REQUIRE(render::uploadModelScene(*built, scene));

    // the clips reach the panel through the scene the viewport already holds
    REQUIRE_FALSE(built->animations.empty());
    render::AnimationPlayer player;
    player.setModel(built);
    const int runIndex = player.findClip("Run");
    REQUIRE(runIndex >= 0);
    player.selectClip(runIndex);
    const geometry::Animation* run = player.current();
    REQUIRE(run != nullptr);
    INFO("Run: " << player.frameCount() << " frames at " << player.fps() << " fps, " << player.boundTracks() << " of "
                 << player.trackCount() << " tracks on bones");
    // the record stores 15.0001, not a round 15
    CHECK(std::abs(player.fps() - 15.0f) < 0.001f);
    CHECK(player.frameCount() > 1);
    CHECK(player.boundTracks() > 0);

    render::Camera camera;
    camera.frame(built->boundsMin, built->boundsMax);
    constexpr u32 kSize = 512;
    const size_t total = static_cast<size_t>(kSize) * kSize;

    // what the viewport does on every frame: the palettes of the pose go onto
    // the items that were uploaded from the same parts
    const auto applyPose = [&]() {
        for (size_t i = 0; i < built->parts.size(); ++i) {
            const render::ModelPart& part = built->parts[i];
            const std::vector<glm::mat4>& palette = player.palette(i);
            if (part.item >= 0 && !palette.empty()) {
                scene.items[static_cast<size_t>(part.item)].skinMatrices = palette;
            }
        }
    };
    const auto renderScene = [&](const render::Scene& drawn) {
        Result<Bytes> pixels = gl.renderer().renderToImage(drawn, camera, kSize, kSize, 0);
        REQUIRE(pixels);
        REQUIRE(pixels->size() == total * 4);
        return std::move(*pixels);
    };

    player.seek(0);
    CHECK(player.frame() == 0);
    applyPose();
    const Bytes first = renderScene(scene);

    // the time the golden reference of the CPU skinning was taken at, frame 5
    // of the clip on its own rate
    player.seek(333333);
    CHECK(player.timeUs() == 333333);
    CHECK(player.frame() == 5);
    applyPose();
    const Bytes fifth = renderScene(scene);

    CHECK(writeTga(renderDumpDir() / "beetle_run_frame0.tga", kSize, kSize, first));
    CHECK(writeTga(renderDumpDir() / "beetle_run_frame5.tga", kSize, kSize, fifth));

    const size_t covered = nonBackground(fifth, scene.background);
    INFO("covered pixels: " << covered << " of " << total);
    CHECK(covered > total / 50);

    const FrameDiff moved = compareFrames(first, fifth, 6);
    INFO("frame 0 against frame 5: " << moved.over << " differing pixels of " << moved.total);
    CHECK(moved.over > moved.total / 100);

    // the overlays of the viewer over the same frame: the skeleton in the pose
    // the player holds and the oriented box of the record, both line batches
    // beside the items rather than items of their own
    const geometry::Skeleton* posedSkeleton = built->skeleton();
    REQUIRE(posedSkeleton != nullptr);
    REQUIRE_FALSE(player.worlds().empty());
    const glm::vec3 modelSpan = built->boundsMax - built->boundsMin;
    const float longest = std::max({modelSpan.x, modelSpan.y, modelSpan.z});
    INFO("model box " << modelSpan.x << " x " << modelSpan.y << " x " << modelSpan.z << ", grid step "
                      << render::gridStep(longest));
    render::Scene overlaid = scene;
    overlaid.lines.push_back(render::makeSkeleton(*posedSkeleton, player.worlds(), glm::length(modelSpan) * 0.012f,
                                                  glm::vec4(1.0f, 0.45f, 0.15f, 1.0f),
                                                  glm::vec4(1.0f, 0.78f, 0.35f, 1.0f)));
    overlaid.lines.push_back(render::makeObb(built->model.bounds, glm::vec4(0.25f, 0.9f, 0.45f, 1.0f)));
    const Bytes overlayFrame = renderScene(overlaid);
    CHECK(writeTga(renderDumpDir() / "beetle_run_frame5_overlays.tga", kSize, kSize, overlayFrame));

    const size_t overlayCovered = nonBackground(overlayFrame, overlaid.background);
    const FrameDiff drawn = compareFrames(fifth, overlayFrame, 6);
    INFO("covered pixels: " << covered << " plain, " << overlayCovered << " with the overlays; " << drawn.over
                            << " changed");
    CHECK(overlayCovered > covered); // the box reaches past the beetle
    CHECK(drawn.over > 0);

    // a line the overlays put on empty background answers nothing: the pick
    // pass draws items alone, so a batch can never take an id
    std::optional<glm::ivec2> onLine;
    for (u32 y = 0; y < kSize && !onLine.has_value(); ++y) {
        for (u32 x = 0; x < kSize && !onLine.has_value(); ++x) {
            const int px = static_cast<int>(x);
            const int py = static_cast<int>(y);
            if (isBackground(fifth, kSize, px, py, scene.background) &&
                !isBackground(overlayFrame, kSize, px, py, scene.background)) {
                onLine = glm::ivec2(px, py);
            }
        }
    }
    REQUIRE(onLine.has_value());
    INFO("an overlay line over the background at " << onLine->x << ", " << onLine->y);
    CHECK(gl.renderer().pick(overlaid, camera, kSize, kSize, static_cast<u32>(onLine->x),
                             static_cast<u32>(onLine->y)) == 0);

    // the pose of the player is the pose of the reference: the CPU skinning of
    // the same time covers the same share of the frame. Both go up unlit,
    // since the reference deforms positions and leaves the normals at rest.
    const geometry::Skeleton* skeleton = built->skeleton();
    REQUIRE(skeleton != nullptr);
    const std::vector<Mat4> worlds = geometry::poseSkeleton(*skeleton, *run, geometry::bind(*run, *skeleton), 333333);
    render::Scene reference;
    reference.showGrid = false;
    for (const render::ModelPart& part : built->parts) {
        if (part.item < 0) {
            continue;
        }
        render::DrawItem item = scene.items[static_cast<size_t>(part.item)];
        item.material.unlit = true;
        if (!part.skinMatrices.empty()) {
            const std::vector<Vec3> positions = geometry::skinVertices(*part.mesh, *skeleton, worlds);
            item.mesh = std::make_shared<render::GpuMesh>();
            REQUIRE(item.mesh->upload(staticCopy(*part.mesh, positions)));
            item.skinMatrices.clear();
            item.transform = glm::mat4(1.0f);
        }
        reference.items.push_back(std::move(item));
    }
    for (render::DrawItem& item : scene.items) {
        item.material.unlit = true;
    }
    const size_t gpuCovered = nonBackground(renderScene(scene), scene.background);
    const size_t cpuCovered = nonBackground(renderScene(reference), reference.background);
    INFO("covered pixels: " << gpuCovered << " on the GPU, " << cpuCovered << " on the CPU reference");
    REQUIRE(cpuCovered > 0);
    CHECK(gpuCovered * 10 > cpuCovered * 9);
    CHECK(gpuCovered * 10 < cpuCovered * 11);
}

TEST_CASE("a lone prop is drawn where the local node of its record puts it", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    // a severed head of the female characters: no model of its own pack
    // names it, so it is drawn on its own, and its record hangs it on a node
    // carrying the quarter turn of skin space
    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character Catherine.prp");
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    Result<geometry::Mesh> head = loader.loadMesh("[FEMALE]MESH\\119");
    REQUIRE(head);
    CHECK(head->name == "Dead_Head_B31");
    CHECK_FALSE(head->skinned);
    REQUIRE_FALSE(head->localNodes.empty());
    CHECK(head->space == geometry::Space::Skin);

    // as stored the vertices lie outside the game space box of the record;
    // placed by the node they sit inside it
    const glm::mat4 placement = render::placementOf(*head);
    f32 storedOutside = std::numeric_limits<f32>::lowest();
    f32 placedOutside = std::numeric_limits<f32>::lowest();
    for (const geometry::Vertex& v : head->vertices) {
        const glm::vec3 stored(v.position.x, v.position.y, v.position.z);
        storedOutside = std::max(storedOutside, outsideBy(head->gameBounds, stored));
        placedOutside =
            std::max(placedOutside, outsideBy(head->gameBounds, glm::vec3(placement * glm::vec4(stored, 1.0f))));
    }
    INFO("outside the game space box: stored " << storedOutside << ", placed " << placedOutside);
    CHECK(storedOutside > 0.1f);
    CHECK(placedOutside <= 1e-2f);

    auto mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(mesh->upload(*head));
    // framed on both boxes at once, so the head as stored and the head placed
    // are both in the picture
    glm::vec3 boundsMin(0.0f);
    glm::vec3 boundsMax(0.0f);
    render::obbBounds(head->gameBounds, boundsMin, boundsMax);
    glm::vec3 storedMin(0.0f);
    glm::vec3 storedMax(0.0f);
    render::obbBounds(head->bounds, storedMin, storedMax);
    boundsMin = glm::min(boundsMin, storedMin);
    boundsMax = glm::max(boundsMax, storedMax);
    render::Camera camera;
    camera.framePreset(render::Camera::Preset::Front, boundsMin, boundsMax);

    constexpr u32 kSize = 384;
    const auto frame = [&](const glm::mat4& transform, const char* file) {
        render::Scene scene;
        scene.showGrid = true;
        render::DrawItem item;
        item.mesh = mesh;
        item.transform = transform;
        scene.items.push_back(item);
        const Result<Bytes> pixels = gl.renderer().renderToImage(scene, camera, kSize, kSize);
        REQUIRE(pixels);
        CHECK(writeTga(renderDumpDir() / file, kSize, kSize, *pixels));
        return nonBackground(*pixels, scene.background);
    };
    const size_t before = frame(glm::mat4(1.0f), "prop_head_before.tga");
    const size_t after = frame(placement, "prop_head_after.tga");
    CHECK(before > 0);
    CHECK(after > 0);
}

TEST_CASE("the colour element darkens a pedestal with baked shading", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    REQUIRE(gl.context().makeCurrent());

    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Env Elf - Green Minion Cave.prp");
    REQUIRE(pack);
    Result<render::ModelScene> built = render::loadModelScene(*pack, "[SPAWNINGPIT_ROCKS]OBJ\\22", nullptr);
    REQUIRE(built);
    REQUIRE(built->drawableParts() >= 1);
    size_t coloredParts = 0;
    for (const render::ModelPart& part : built->parts) {
        coloredParts += part.mesh && part.mesh->hasVertexColors() ? 1 : 0;
    }
    REQUIRE(coloredParts >= 1);

    render::Scene scene;
    scene.showGrid = false;
    REQUIRE(render::uploadModelScene(*built, scene));
    render::Camera camera;
    camera.frame(built->boundsMin, built->boundsMax);

    constexpr u32 kSize = 384;
    render::RenderSettings& settings = gl.renderer().settings();
    const bool previous = settings.vertexColors;
    const auto meanBrightness = [&](bool on, const char* file) {
        settings.vertexColors = on;
        const Result<Bytes> pixels = gl.renderer().renderToImage(scene, camera, kSize, kSize);
        REQUIRE(pixels);
        CHECK(writeTga(renderDumpDir() / file, kSize, kSize, *pixels));
        const u8 clear[3] = {static_cast<u8>(scene.background.r * 255.0f + 0.5f),
                             static_cast<u8>(scene.background.g * 255.0f + 0.5f),
                             static_cast<u8>(scene.background.b * 255.0f + 0.5f)};
        u64 sum = 0;
        size_t covered = 0;
        for (size_t i = 0; i < pixels->size(); i += 4) {
            if (std::abs(static_cast<int>((*pixels)[i]) - clear[0]) <= 2 &&
                std::abs(static_cast<int>((*pixels)[i + 1]) - clear[1]) <= 2 &&
                std::abs(static_cast<int>((*pixels)[i + 2]) - clear[2]) <= 2) {
                continue;
            }
            ++covered;
            sum += (*pixels)[i] + (*pixels)[i + 1] + (*pixels)[i + 2];
        }
        REQUIRE(covered > 0);
        return static_cast<double>(sum) / static_cast<double>(covered * 3);
    };
    const double without = meanBrightness(false, "vertex_colours_off.tga");
    const double with = meanBrightness(true, "vertex_colours_on.tga");
    settings.vertexColors = previous;
    INFO("mean brightness of the pedestal: " << without << " without the colours, " << with << " with them");
    // the vertices of the pedestal carry greys averaging 100 of 255; the lit
    // term drops by that much and the ambient and the gamma encoding keep the
    // frame at about four fifths of its brightness (79 against 101 measured)
    CHECK(with < without * 0.9);
    CHECK(with > without * 0.5);
}

TEST_CASE("the picture cache of a model scene names the packs it drew a picture of", "[render]")
{
    const std::filesystem::path path = std::filesystem::path("Resources") / "Mini.prp";
    Result<container::Pack> pack = container::Pack::fromMemory(test::miniPack(), path);
    REQUIRE(pack);
    render::PictureCache pictures;
    render::ModelSceneOptions options;
    options.pictures = &pictures;
    const Result<render::ModelScene> scene = render::loadModelScene(*pack, "[TEST]OBJ\\0", nullptr, options);
    REQUIRE(scene);
    REQUIRE(scene->parts.front().diffuse);
    CHECK(pictures.files() == std::vector<std::filesystem::path>{path});
    // read again through the same cache: the pack is named once
    REQUIRE(render::loadModelScene(*pack, "[TEST]OBJ\\0", nullptr, options));
    CHECK(pictures.files().size() == 1);
    // a slot that gave nothing drew nothing of its pack
    render::PictureCache empty;
    empty.put(*pack, "[TEST]TX\\9", nullptr);
    CHECK(empty.files().empty());
}

TEST_CASE("a model scene reads without its clips and shares its pictures through a cache", "[render]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(test::miniPack());
    REQUIRE(pack);

    const Result<render::ModelScene> whole = render::loadModelScene(*pack, "[TEST]OBJ\\0", nullptr);
    REQUIRE(whole);
    REQUIRE(whole->drawableParts() == 1);
    CHECK(whole->animations.size() == 1);
    REQUIRE(whole->parts.front().diffuse);

    // the way a map reads its models: no clips, the one loader of the pack,
    // the pictures shared between the calls
    const geometry::GeometryLoader loader(*pack, nullptr);
    render::PictureCache pictures;
    render::ModelSceneOptions options;
    options.animations = false;
    options.loader = &loader;
    options.pictures = &pictures;
    const Result<render::ModelScene> first = render::loadModelScene(*pack, "[TEST]OBJ\\0", nullptr, options);
    REQUIRE(first);
    CHECK(first->animations.empty());
    REQUIRE(first->drawableParts() == 1);
    CHECK(pictures.size() == 1);
    CHECK(first->parts.front().textureChunk == whole->parts.front().textureChunk);
    CHECK(first->parts.front().look.blendMode == whole->parts.front().look.blendMode);

    const Result<render::ModelScene> second = render::loadModelScene(*pack, "[TEST]OBJ\\0", nullptr, options);
    REQUIRE(second);
    REQUIRE(second->drawableParts() == 1);
    // the same picture and the same mesh as the call before, not another
    // reading of either; a call without the cache decodes its own copy
    CHECK(second->parts.front().diffuse == first->parts.front().diffuse);
    CHECK(second->parts.front().mesh == first->parts.front().mesh);
    CHECK(whole->parts.front().diffuse != first->parts.front().diffuse);
    CHECK(pictures.size() == 1);

    // a slot that gave nothing is remembered as nothing
    CHECK_FALSE(pictures.find(*pack, "[TEST]TX\\9").has_value());
    pictures.put(*pack, "[TEST]TX\\9", nullptr);
    const std::optional<std::shared_ptr<const image::Image>> none = pictures.find(*pack, "[TEST]TX\\9");
    REQUIRE(none.has_value());
    CHECK(*none == nullptr);
    CHECK(pictures.size() == 2);
}
