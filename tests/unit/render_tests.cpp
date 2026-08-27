// Offscreen rendering smoke tests. They need a GPU with an OpenGL 4.5 driver,
// so every [gl] test skips itself when the context cannot be created (the CI
// runner has no GPU and stops at the legacy 1.1 software context).

#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/render/offscreen.hpp>
#include <th/render/renderer.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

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
