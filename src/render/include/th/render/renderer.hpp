#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/render/camera.hpp>
#include <th/render/gpu_resources.hpp>
#include <th/render/scene.hpp>

#include <functional>
#include <string>

namespace th::render {

/// Function that resolves OpenGL entry points (wglGetProcAddress, Qt's
/// QOpenGLContext::getProcAddress, ...). Supplied by whoever owns the context.
using ProcLoader = std::function<void*(const char*)>;

struct RenderStats
{
    u32 drawCalls = 0;
    u32 triangles = 0;
    u32 lines = 0;
};

/// Forward renderer for the viewport and for offscreen thumbnails. One
/// instance per OpenGL context; all calls happen on the context thread.
class Renderer
{
public:
    Renderer() = default;
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    /// Loads GL functions and builds the built-in shaders.
    [[nodiscard]] Status initialize(const ProcLoader& loader);
    void shutdown();
    [[nodiscard]] bool ready() const { return m_ready; }

    /// Renders the scene into the currently bound framebuffer.
    void render(const Scene& scene, const Camera& camera, u32 width, u32 height);

    /// Renders the pick ids of `scene` and returns the id under (x, y)
    /// (window coordinates, top-left origin); 0 when nothing is hit.
    [[nodiscard]] u32 pick(const Scene& scene, const Camera& camera, u32 width, u32 height, u32 x, u32 y);

    /// Renders into an offscreen target and returns RGBA8 pixels, top row first.
    [[nodiscard]] Result<Bytes> renderToImage(const Scene& scene, const Camera& camera, u32 width, u32 height,
                                              int samples = 4);

    [[nodiscard]] const RenderStats& stats() const { return m_stats; }
    [[nodiscard]] const std::string& gpuName() const { return m_gpuName; }
    [[nodiscard]] const std::string& glVersion() const { return m_glVersion; }

private:
    /// What a walk over the scene items draws: the shaded image, the pick ids,
    /// or the grown silhouette that borders selected items.
    enum class Pass
    {
        Main,
        Pick,
        Outline
    };

    /// `outline` is the silhouette growth in clip space units, used by the
    /// outline pass alone; the other passes pass zero and draw unchanged.
    void drawItems(const Scene& scene, const glm::mat4& viewProj, Pass pass, const glm::vec2& outline);
    void drawLines(const Scene& scene, const glm::mat4& viewProj);

    bool m_ready = false;
    ShaderProgram m_meshShader;
    ShaderProgram m_lineShader;
    ShaderProgram m_pickShader;
    ShaderProgram m_outlineShader;
    GpuTexture m_neutralTexture;
    unsigned m_lineVao = 0;
    unsigned m_lineVbo = 0;
    unsigned m_boneUbo = 0;
    RenderTarget m_pickTarget;
    RenderStats m_stats;
    std::string m_gpuName;
    std::string m_glVersion;
};

} // namespace th::render
