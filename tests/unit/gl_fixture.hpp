#pragma once

// Shared by every test file that renders: one offscreen context for the whole
// run, plus the small helpers around it. The pieces are inline rather than in
// an anonymous namespace so that two test files share one context instead of
// creating one each.

#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/render/offscreen.hpp>
#include <th/render/renderer.hpp>

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace th::test {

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
inline Status writeTga(const std::filesystem::path& path, u32 width, u32 height, const Bytes& rgba)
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

/// Installation the [game] tests read; empty when the variable is not set.
inline std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Where the rendered frames of a run are left behind.
inline std::filesystem::path renderDumpDir()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "towerheart_render";
    std::filesystem::create_directories(dir);
    return dir;
}

} // namespace th::test
