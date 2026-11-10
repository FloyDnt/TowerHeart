#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/render/camera.hpp>
#include <th/render/gpu_resources.hpp>
#include <th/render/scene.hpp>

#include <functional>
#include <memory>
#include <string>

#ifndef NDEBUG
#include <chrono>
#include <filesystem>
#include <vector>
#endif

namespace th::render {

/// Function that resolves OpenGL entry points (wglGetProcAddress, Qt's
/// QOpenGLContext::getProcAddress, ...). Supplied by whoever owns the context.
using ProcLoader = std::function<void*(const char*)>;

struct RenderStats
{
    u32 drawCalls = 0;
    /// Triangles submitted, instance copies counted: an instanced batch pays
    /// its index count once per instance.
    u64 triangles = 0;
    u32 lines = 0;
    /// Instance copies of the instanced draws of the frame.
    u32 instances = 0;
    /// Draw items the frustum rejected before they cost a draw call.
    u32 culled = 0;
};

/// What the main pass shades a fragment with. Unlit and Normals both skip
/// lighting; Normals also skips the texture and shows the (possibly skinned)
/// world space normal as a colour instead.
enum class ViewMode
{
    Lit,
    Unlit,
    Normals
};

/// Display switches a viewport offers that are not part of the scene itself:
/// they live on the Renderer, last only for the session, and are never saved
/// to a project. Scene::background stays where it always has, next to the
/// other display state (selection colour and width) it already carried.
struct RenderSettings
{
    /// Only the main pass draws in wireframe; picking, the outline pass and
    /// the line overlays are unaffected.
    bool wireframe = false;
    ViewMode viewMode = ViewMode::Lit;
    /// Global switch over Scene::fog, the way wireframe overrides nothing but
    /// the look: an overview camera stands past the fog end of every map
    /// preset and would see nothing but fog, so the app offers to hold it back.
    bool fog = true;
    /// Global switch over Scene::sky: the sky grid of a map preset drawn
    /// behind the map, held back the same way the fog can be.
    bool sky = true;
    /// Global switch over the colour element of the vertices: the baked
    /// shading the artists painted into the vertices, multiplied into the lit
    /// colour the way the programs of the game do it; off, every vertex reads
    /// white.
    bool vertexColors = true;
    /// 0 disables the internal MSAA target: render() then draws straight into
    /// whatever framebuffer is bound, the cheapest path and the one offscreen
    /// callers (thumbnails, picking) always take. A positive count is only
    /// consumed by renderResolved().
    int msaaSamples = 4;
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

    [[nodiscard]] RenderSettings& settings() { return m_settings; }
    [[nodiscard]] const RenderSettings& settings() const { return m_settings; }

    /// Renders the scene into the currently bound framebuffer.
    void render(const Scene& scene, const Camera& camera, u32 width, u32 height);

    /// Renders into an internal target of the given sample count (recreated
    /// when the size or the count changes) and blits the result into the
    /// framebuffer that is bound when this is called. This is the MSAA path
    /// for the viewport, which cannot get multisampling from QOpenGLWidget's
    /// own framebuffer; `samples == 0` still goes through the internal target
    /// and the blit, which is what the byte-for-byte regression against
    /// render() below exercises.
    void renderResolved(const Scene& scene, const Camera& camera, u32 width, u32 height, int samples);

    /// Renders the pick ids of `scene` and returns the id under (x, y)
    /// (window coordinates, top-left origin); 0 when nothing is hit.
    [[nodiscard]] u32 pick(const Scene& scene, const Camera& camera, u32 width, u32 height, u32 x, u32 y);

    /// Renders into an offscreen target and returns RGBA8 pixels, top row first.
    [[nodiscard]] Result<Bytes> renderToImage(const Scene& scene, const Camera& camera, u32 width, u32 height,
                                              int samples = 4);

    [[nodiscard]] const RenderStats& stats() const { return m_stats; }
    [[nodiscard]] const std::string& gpuName() const { return m_gpuName; }
    [[nodiscard]] const std::string& glVersion() const { return m_glVersion; }

#ifndef NDEBUG
    /// GPU time of the passes of the last render(), read back through
    /// GL_TIME_ELAPSED queries. The read blocks until the frame is done, which
    /// a debug build spends gladly for exact numbers; release builds have
    /// neither the queries nor the wait.
    struct PassTimes
    {
        double mainMs = 0.0;
        double outlineMs = 0.0;
        double linesMs = 0.0;
    };

    [[nodiscard]] const PassTimes& passTimes() const { return m_passTimes; }
#endif

    /// Debug builds only: rebuilds any built-in program whose shaders/*.vert or
    /// *.frag changed on disk since the last check (throttled to a couple of
    /// times a second internally, so it is safe to call once per redraw). A
    /// compile error is logged and the program already running keeps going.
    /// Release builds embed every shader at build time and this call is a
    /// no-op.
    void reloadChangedShaders();

private:
#ifndef NDEBUG
    /// One built-in program tracked for hot reload, with the file mtimes seen
    /// at its last successful (re)build.
    struct ReloadEntry
    {
        ShaderProgram* program;
        std::filesystem::path vertexPath;
        std::filesystem::path fragmentPath;
        std::filesystem::file_time_type vertexMtime{};
        std::filesystem::file_time_type fragmentMtime{};
        const char* name;
    };

    void watchForReload(ShaderProgram& program, const char* vertexFile, const char* fragmentFile, const char* name);
#endif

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
    /// The items into the pick buffer; the counters stay those of the last frame.
    void drawPickPass(const Scene& scene, const glm::mat4& viewProj);
    /// The program of a pass: the pick ids, the outline colour, or the shading.
    [[nodiscard]] const ShaderProgram& programOf(Pass pass) const;
    /// The uniforms a pass sets once for all its items: the camera, the
    /// sampler units, and in the main pass the lights, the fog and the view
    /// mode (and the wireframe switch).
    void setPassUniforms(const ShaderProgram& shader, const Scene& scene, const glm::mat4& viewProj, Pass pass) const;
    void setMainPassUniforms(const ShaderProgram& shader, const Scene& scene) const;
    /// The face culling and the depth writes of a pass, and the bone palette
    /// buffer bound.
    void setPassState(const ShaderProgram& shader, const Scene& scene, Pass pass) const;
    /// Whether the pass draws the item at all: the round of its blending in
    /// the main pass, a mesh to draw, no blended item in the pick pass, the
    /// selected items alone in the outline pass.
    [[nodiscard]] static bool takesPart(const DrawItem& item, Pass pass, bool blended);
    /// One item: its pose and skinning palette, its material and textures,
    /// the face culling of its material, the draw call and the counters.
    void drawItem(const ShaderProgram& shader, const DrawItem& item, Pass pass);
    void bindPickMaterial(const ShaderProgram& shader, const DrawItem& item, bool perInstancePick) const;
    void bindMainMaterial(const ShaderProgram& shader, const DrawItem& item) const;
    void bindTerrainMaps(const ShaderProgram& shader, const TerrainMaps& terrain) const;
    /// A map of the material bound to its unit, the neutral texture when the
    /// material carries none; `flag` says which.
    bool bindOptionalMap(const ShaderProgram& shader, unsigned unit, const char* flag,
                         const std::shared_ptr<GpuTexture>& map) const;
    /// The draw call of an item, instanced when it is a batch, counted in the
    /// stats of the frame.
    void submitDraw(const DrawItem& item, u32 instances);
    void drawLines(const Scene& scene, const glm::mat4& viewProj);
    /// The sky grid of the scene over the cleared frame, before the main
    /// pass: one triangle over the frame, no depth.
    void drawSky(const Scene& scene, const glm::mat4& viewProj);

    bool m_ready = false;
    ShaderProgram m_meshShader;
    ShaderProgram m_lineShader;
    ShaderProgram m_skyShader;
    ShaderProgram m_pickShader;
    ShaderProgram m_outlineShader;
    GpuTexture m_neutralTexture;
    unsigned m_lineVao = 0;
    unsigned m_lineVbo = 0;
    unsigned m_boneUbo = 0;
    RenderTarget m_pickTarget;
    RenderTarget m_resolveTarget; // renderResolved()'s internal MSAA-or-not target
    int m_resolveSamples = -1;    // forces a rebuild on the first call
    RenderSettings m_settings;
    RenderStats m_stats;
    glm::vec3 m_eye{0.0f}; // camera position of the frame, for the fog fade
    /// Right, up and back of the camera of the frame in world space, the
    /// axes a sprite sheet lays its quads along.
    glm::mat3 m_cameraAxes{1.0f};
    std::string m_gpuName;
    std::string m_glVersion;
#ifndef NDEBUG
    std::vector<ReloadEntry> m_reloadEntries;
    std::chrono::steady_clock::time_point m_lastReloadCheck{};
    unsigned m_passQueries[3] = {0, 0, 0};
    PassTimes m_passTimes;
#endif
};

} // namespace th::render
