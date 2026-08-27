// Offscreen rendering smoke tests. They need a GPU with an OpenGL 4.5 driver,
// so every [gl] test skips itself when the context cannot be created (the CI
// runner has no GPU and stops at the legacy 1.1 software context).

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/loader.hpp>
#include <th/render/offscreen.hpp>
#include <th/render/renderer.hpp>

#include <glad/glad.h>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <utility>

using namespace th;

namespace {

/// Creates the offscreen context and the renderer once per test run; every
/// [gl] test shares them and skips with the stored reason when the machine
/// cannot provide OpenGL 4.5.
class GlFixture
{
public:
    static GlFixture& instance()
    {
        static GlFixture fixture;
        return fixture;
    }

    [[nodiscard]] bool ready() const { return m_context != nullptr; }
    [[nodiscard]] const std::string& failure() const { return m_failure; }
    [[nodiscard]] render::OffscreenContext& context() { return *m_context; }
    [[nodiscard]] render::Renderer& renderer() { return m_renderer; }

private:
    GlFixture()
    {
        Result<std::unique_ptr<render::OffscreenContext>> context = render::OffscreenContext::create(4, 5);
        if (!context) {
            m_failure = context.error().message;
            return;
        }
        m_context = std::move(*context);
        if (Status status = m_renderer.initialize(m_context->procLoader()); !status) {
            m_failure = status.error().message;
            m_context.reset();
        }
    }

    // declared before the renderer so the renderer is destroyed first, while
    // the context is still current
    std::unique_ptr<render::OffscreenContext> m_context;
    render::Renderer m_renderer;
    std::string m_failure;
};

/// Uncompressed 32 bit TGA with the first row on top, for looking at the
/// rendered image outside the test run.
Status writeTga(const std::filesystem::path& path, u32 width, u32 height, const Bytes& rgba)
{
    ByteWriter w;
    w.u8v(0);
    w.u8v(0);
    w.u8v(2); // uncompressed true colour
    for (u32 i = 0; i < 5; ++i) {
        w.u8v(0);
    }
    w.u16v(0);
    w.u16v(0);
    w.u16v(static_cast<u16>(width));
    w.u16v(static_cast<u16>(height));
    w.u8v(32);
    w.u8v(0x28); // eight alpha bits, first row on top
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        w.u8v(rgba[i + 2]);
        w.u8v(rgba[i + 1]);
        w.u8v(rgba[i]);
        w.u8v(rgba[i + 3]);
    }
    return file::writeAll(path, w.buffer());
}

} // namespace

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

    Result<Bytes> second = gl.renderer().renderToImage(scene, camera, kSize, kSize);
    REQUIRE(second);
    CHECK(*first == *second);

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "towerheart_render";
    std::filesystem::create_directories(dir);
    CHECK(writeTga(dir / "grid_256.tga", kSize, kSize, *first));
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

/// Unit quad in the XY plane facing +Z, declared the way a mesh record is:
/// position, normal and one uv layer, elements in declaration order. Triangles
/// are wound clockwise seen from +Z, as the files wind them.
geometry::Mesh quadMesh(float half)
{
    geometry::Mesh mesh;
    mesh.name = "quad";
    mesh.layout.stride = 32;
    mesh.layout.attributes = {
        {0, 0, geometry::AttributeUsage::Position, 2, 0, 12},
        {0, 0, geometry::AttributeUsage::Normal, 2, 12, 12},
        {0, 0, geometry::AttributeUsage::TexCoord, 1, 24, 8},
    };
    const f32 corners[4][2] = {{-half, -half}, {-half, half}, {half, half}, {half, -half}};
    const f32 uvs[4][2] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}}; // v grows downwards
    for (int i = 0; i < 4; ++i) {
        geometry::Vertex v;
        v.position = {corners[i][0], corners[i][1], 0.0f};
        v.normal = {0.0f, 0.0f, 1.0f};
        v.uv = {uvs[i][0], uvs[i][1]};
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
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
    glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
    glViewport(0, 0, 17, 19);

    render::Scene scene;
    render::DrawItem item;
    item.mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(item.mesh->upload(quadMesh(1.0f)));
    item.material.doubleSided = false;
    scene.items.push_back(item);
    const render::Camera camera;
    REQUIRE(gl.renderer().renderToImage(scene, camera, 64, 64, 0));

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

    glDisable(GL_CULL_FACE); // back to the defaults the other tests expect
    glDepthFunc(GL_LESS);
    glCullFace(GL_BACK);
}

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::filesystem::path renderDumpDir()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "towerheart_render";
    std::filesystem::create_directories(dir);
    return dir;
}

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
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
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
