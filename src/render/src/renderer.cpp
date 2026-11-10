#include "shaders_embedded.hpp"

#include <th/core/log.hpp>
#include <th/render/renderer.hpp>

#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <optional>
#include <utility>

#ifndef NDEBUG
#include <th/core/file.hpp>
#endif

namespace th::render {

namespace {

constexpr const char* kLog = "render";

/// Right, up and back of a camera in world space: the rows of the rotation
/// part of its view matrix, which is the transpose of the camera basis.
glm::mat3 cameraAxesOf(const glm::mat4& view)
{
    return glm::mat3(glm::vec3(view[0][0], view[1][0], view[2][0]), glm::vec3(view[0][1], view[1][1], view[2][1]),
                     glm::vec3(view[0][2], view[1][2], view[2][2]));
}

struct LineVertex
{
    glm::vec3 position;
    glm::vec4 color;
};

/// Saves the pieces of pipeline state a pass touches and puts them back, so the
/// host that owns the context (the viewport widget, a thumbnail job) finds it
/// exactly as it left it.
class StateGuard
{
public:
    StateGuard()
    {
        glGetIntegerv(GL_VIEWPORT, m_viewport);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, m_clearColor);
        glGetIntegerv(GL_CURRENT_PROGRAM, &m_program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &m_vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m_arrayBuffer);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &m_activeTexture);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_texture);
        glGetIntegerv(GL_POLYGON_MODE, m_polygonMode);
        glGetIntegerv(GL_DEPTH_FUNC, &m_depthFunc);
        glGetIntegerv(GL_CULL_FACE_MODE, &m_cullMode);
        glGetIntegerv(GL_FRONT_FACE, &m_frontFace);
        glGetIntegerv(GL_BLEND_SRC_RGB, &m_blendSrc);
        glGetIntegerv(GL_BLEND_DST_RGB, &m_blendDst);
        glGetFloatv(GL_DEPTH_CLEAR_VALUE, &m_depthClear);
        glGetBooleanv(GL_COLOR_WRITEMASK, m_colorMask);
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &m_uniformBuffer);
        glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 0, &m_uniformBufferBase);
        glGetInteger64i_v(GL_UNIFORM_BUFFER_START, 0, &m_uniformBufferStart);
        glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE, 0, &m_uniformBufferSize);
        m_depthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
        m_depthWrite = GL_TRUE;
        glGetBooleanv(GL_DEPTH_WRITEMASK, &m_depthWrite);
        m_blend = glIsEnabled(GL_BLEND) == GL_TRUE;
        m_cull = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
        m_scissor = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
    }

    ~StateGuard()
    {
        glViewport(m_viewport[0], m_viewport[1], m_viewport[2], m_viewport[3]);
        glClearColor(m_clearColor[0], m_clearColor[1], m_clearColor[2], m_clearColor[3]);
        glUseProgram(static_cast<GLuint>(m_program));
        // core profile only accepts GL_FRONT_AND_BACK; the two values the query
        // returns are always equal in practice
        glPolygonMode(GL_FRONT_AND_BACK, static_cast<GLenum>(m_polygonMode[0]));
        glBindVertexArray(static_cast<GLuint>(m_vao));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(m_arrayBuffer));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(m_texture));
        glActiveTexture(static_cast<GLenum>(m_activeTexture));
        glDepthFunc(static_cast<GLenum>(m_depthFunc));
        glDepthMask(m_depthWrite);
        glClearDepth(static_cast<GLdouble>(m_depthClear));
        glColorMask(m_colorMask[0], m_colorMask[1], m_colorMask[2], m_colorMask[3]);
        glCullFace(static_cast<GLenum>(m_cullMode));
        glFrontFace(static_cast<GLenum>(m_frontFace));
        glBlendFunc(static_cast<GLenum>(m_blendSrc), static_cast<GLenum>(m_blendDst));
        // the indexed bind also moves the generic binding, so it goes first
        if (m_uniformBufferSize > 0) {
            glBindBufferRange(GL_UNIFORM_BUFFER, 0, static_cast<GLuint>(m_uniformBufferBase),
                              static_cast<GLintptr>(m_uniformBufferStart),
                              static_cast<GLsizeiptr>(m_uniformBufferSize));
        } else {
            glBindBufferBase(GL_UNIFORM_BUFFER, 0, static_cast<GLuint>(m_uniformBufferBase));
        }
        glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(m_uniformBuffer));
        setEnabled(GL_DEPTH_TEST, m_depthTest);
        setEnabled(GL_BLEND, m_blend);
        setEnabled(GL_CULL_FACE, m_cull);
        setEnabled(GL_SCISSOR_TEST, m_scissor);
    }

    StateGuard(const StateGuard&) = delete;
    StateGuard& operator=(const StateGuard&) = delete;

private:
    static void setEnabled(GLenum capability, bool on)
    {
        if (on) {
            glEnable(capability);
        } else {
            glDisable(capability);
        }
    }

    GLint m_viewport[4] = {0, 0, 0, 0};
    GLfloat m_clearColor[4] = {0, 0, 0, 0};
    GLint m_program = 0;
    GLint m_vao = 0;
    GLint m_arrayBuffer = 0;
    GLint m_activeTexture = GL_TEXTURE0;
    GLint m_texture = 0;
    GLint m_polygonMode[2] = {GL_FILL, GL_FILL};
    GLint m_depthFunc = GL_LESS;
    GLint m_cullMode = GL_BACK;
    GLint m_frontFace = GL_CCW;
    GLint m_blendSrc = GL_ONE;
    GLint m_blendDst = GL_ZERO;
    GLint m_uniformBuffer = 0;
    GLint m_uniformBufferBase = 0;
    GLint64 m_uniformBufferStart = 0;
    GLint64 m_uniformBufferSize = 0;
    GLfloat m_depthClear = 1.0f;
    GLboolean m_depthWrite = GL_TRUE;
    GLboolean m_colorMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    bool m_depthTest = false;
    bool m_blend = false;
    bool m_cull = false;
    bool m_scissor = false;
};

/// Binds the instance buffers to the attribute locations of the vertex stage:
/// the matrix over four locations, one column each, and the pick id of the
/// copy over one more when the batch carries ids. Everything steps once per
/// instance. The state lands on the vertex array of the mesh, so it is taken
/// down again after the draw: the same mesh may be drawn without instances by
/// the next item.
void bindInstanceBuffer(const GpuInstances& instances)
{
    glBindBuffer(GL_ARRAY_BUFFER, instances.buffer());
    for (unsigned column = 0; column < attribute::kInstanceColumns; ++column) {
        const unsigned location = attribute::kInstance + column;
        glEnableVertexAttribArray(location);
        glVertexAttribPointer(location, 4, GL_FLOAT, GL_FALSE, static_cast<GLsizei>(sizeof(glm::mat4)),
                              reinterpret_cast<void*>(static_cast<uintptr_t>(column * sizeof(glm::vec4))));
        glVertexAttribDivisor(location, 1);
    }
    if (instances.hasIds()) {
        glBindBuffer(GL_ARRAY_BUFFER, instances.idBuffer());
        glEnableVertexAttribArray(attribute::kInstanceId);
        // an integer attribute, so it goes in unconverted
        glVertexAttribIPointer(attribute::kInstanceId, 1, GL_UNSIGNED_INT, static_cast<GLsizei>(sizeof(u32)), nullptr);
        glVertexAttribDivisor(attribute::kInstanceId, 1);
    }
}

void unbindInstanceBuffer()
{
    for (unsigned column = 0; column < attribute::kInstanceColumns; ++column) {
        glDisableVertexAttribArray(attribute::kInstance + column);
    }
    glDisableVertexAttribArray(attribute::kInstanceId);
}

/// The masks and the clip of the host decide what a clear reaches, and a host
/// is free to leave them anywhere: a widget hands the context back with depth
/// writes off after it has composited. A depth clear that inherits that is a
/// no-op, and a colour or depth attachment created for the new size then keeps
/// whatever the driver had in that memory, which rejects every fragment of the
/// pass. StateGuard hands all of it back to the host.
void takeWriteState()
{
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glClearDepth(1.0);
}

} // namespace

Renderer::~Renderer()
{
    shutdown();
}

Status Renderer::initialize(const ProcLoader& loader)
{
    shutdown();
    // glad needs a plain function pointer, so resolve the entry points with a
    // thread-local forwarder
    static thread_local const ProcLoader* s_loader = nullptr;
    s_loader = &loader;
    const auto forwarder = [](const char* name) -> void* { return s_loader ? (*s_loader)(name) : nullptr; };
    if (!gladLoadGLLoader(forwarder)) {
        s_loader = nullptr;
        return Error("failed to load OpenGL entry points");
    }
    s_loader = nullptr;

    const GLubyte* renderer = glGetString(GL_RENDERER);
    const GLubyte* version = glGetString(GL_VERSION);
    m_gpuName = renderer ? reinterpret_cast<const char*>(renderer) : "?";
    m_glVersion = version ? reinterpret_cast<const char*>(version) : "?";
    log::info(kLog, "OpenGL {} on {}", m_glVersion, m_gpuName);
    if (!GLAD_GL_EXT_texture_compression_s3tc) {
        log::warning(kLog, "no S3TC support: block compressed textures cannot be uploaded");
    }

    if (Status s = m_meshShader.build(shaders::kMeshVertex, shaders::kMeshFragment); !s) {
        return s;
    }
    if (Status s = m_lineShader.build(shaders::kLineVertex, shaders::kLineFragment); !s) {
        return s;
    }
    if (Status s = m_skyShader.build(shaders::kSkyVertex, shaders::kSkyFragment); !s) {
        return s;
    }
    if (Status s = m_pickShader.build(shaders::kMeshVertex, shaders::kPickFragment); !s) {
        return s;
    }
    if (Status s = m_outlineShader.build(shaders::kMeshVertex, shaders::kOutlineFragment); !s) {
        return s;
    }
    // stands in for a missing diffuse map: mid grey in linear space
    if (Status s = m_neutralTexture.uploadSolid(128, 128, 128); !s) {
        return s;
    }
    // a mesh without the colour element leaves the attribute disabled and the
    // shader reads this instead: white, the neutral multiplier
    glVertexAttrib4f(attribute::kColor, 1.0f, 1.0f, 1.0f, 1.0f);

#ifndef NDEBUG
    m_reloadEntries.clear();
    watchForReload(m_meshShader, "mesh.vert", "mesh.frag", "mesh");
    watchForReload(m_lineShader, "line.vert", "line.frag", "line");
    watchForReload(m_skyShader, "sky.vert", "sky.frag", "sky");
    watchForReload(m_pickShader, "mesh.vert", "pick.frag", "pick");
    watchForReload(m_outlineShader, "mesh.vert", "outline.frag", "outline");
    m_lastReloadCheck = std::chrono::steady_clock::now();
    glGenQueries(3, m_passQueries);
#endif

    glGenVertexArrays(1, &m_lineVao);
    glGenBuffers(1, &m_lineVbo);
    glBindVertexArray(m_lineVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_lineVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LineVertex),
                          reinterpret_cast<void*>(offsetof(LineVertex, position)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(LineVertex),
                          reinterpret_cast<void*>(offsetof(LineVertex, color)));
    glBindVertexArray(0);

    // bone palette of the current draw item, refilled per skinned draw
    glGenBuffers(1, &m_boneUbo);
    glBindBuffer(GL_UNIFORM_BUFFER, m_boneUbo);
    glBufferData(GL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(kMaxPalette * sizeof(glm::mat4)), nullptr, GL_STREAM_DRAW);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);

    m_ready = true;
    return Status::success();
}

void Renderer::shutdown()
{
    if (!m_ready) {
        return;
    }
    m_meshShader.destroy();
    m_lineShader.destroy();
    m_pickShader.destroy();
    m_outlineShader.destroy();
    m_neutralTexture.destroy();
    m_pickTarget.destroy();
    m_resolveTarget.destroy();
    m_resolveSamples = -1;
#ifndef NDEBUG
    m_reloadEntries.clear();
    if (m_passQueries[0]) {
        glDeleteQueries(3, m_passQueries);
    }
    m_passQueries[0] = m_passQueries[1] = m_passQueries[2] = 0;
    m_passTimes = {};
#endif
    if (m_lineVbo) {
        glDeleteBuffers(1, &m_lineVbo);
    }
    if (m_lineVao) {
        glDeleteVertexArrays(1, &m_lineVao);
    }
    if (m_boneUbo) {
        glDeleteBuffers(1, &m_boneUbo);
    }
    m_lineVao = m_lineVbo = m_boneUbo = 0;
    m_ready = false;
}

/// The uVertexColor switch of the shaded stage: 0 leaves the vertex colour
/// alone, 1 multiplies the lit colour by it, 2 by its red alone.
int vertexColorModeOf(const DrawItem& item, bool enabled)
{
    if (!enabled || !item.mesh || !item.mesh->hasColor()) {
        return 0;
    }
    switch (item.material.vertexColor) {
    case geometry::VertexColorUse::Tint: return 1;
    case geometry::VertexColorUse::LightOnly: return 2;
    case geometry::VertexColorUse::Ignored: break;
    }
    return 0;
}

void Renderer::render(const Scene& scene, const Camera& camera, u32 width, u32 height)
{
    if (!m_ready || width == 0 || height == 0) {
        return;
    }
    const StateGuard guard;
    m_stats = {};
    takeWriteState();
    glViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
    glClearColor(scene.background.r, scene.background.g, scene.background.b, scene.background.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const glm::mat4 viewProj = camera.projection(aspect) * camera.view();
    m_eye = camera.position(); // the fog of the main pass fades by eye distance
    m_cameraAxes = cameraAxesOf(camera.view());

#ifndef NDEBUG
    // exact GPU time per pass, at the price of a wait for the whole frame at
    // the end; a query pair may not nest, so the passes are timed one by one
    const auto timePass = [this](unsigned slot, const auto& pass) {
        if (m_passQueries[slot] == 0) {
            pass();
            return;
        }
        glBeginQuery(GL_TIME_ELAPSED, m_passQueries[slot]);
        pass();
        glEndQuery(GL_TIME_ELAPSED);
    };
#else
    const auto timePass = [](unsigned, const auto& pass) { pass(); };
#endif

    if (m_settings.sky && scene.sky.enabled) {
        drawSky(scene, viewProj);
    }
    timePass(0, [&] { drawItems(scene, viewProj, Pass::Main, glm::vec2(0.0f)); });
    const bool anySelected = std::any_of(scene.items.begin(), scene.items.end(),
                                         [](const DrawItem& item) { return item.selected && item.visible; });
    timePass(1, [&] {
        if (anySelected && scene.selectionWidth > 0.0f) {
            // clip space spans two units over the frame, so this is the wanted
            // border width in pixels, the same on both axes
            const glm::vec2 outline(2.0f * scene.selectionWidth / static_cast<float>(width),
                                    2.0f * scene.selectionWidth / static_cast<float>(height));
            drawItems(scene, viewProj, Pass::Outline, outline);
        }
    });
    timePass(2, [&] { drawLines(scene, viewProj); });

#ifndef NDEBUG
    if (m_passQueries[0] != 0) {
        GLuint64 elapsed[3] = {0, 0, 0};
        for (unsigned i = 0; i < 3; ++i) {
            glGetQueryObjectui64v(m_passQueries[i], GL_QUERY_RESULT, &elapsed[i]);
        }
        m_passTimes.mainMs = static_cast<double>(elapsed[0]) / 1e6;
        m_passTimes.outlineMs = static_cast<double>(elapsed[1]) / 1e6;
        m_passTimes.linesMs = static_cast<double>(elapsed[2]) / 1e6;
    }
#endif
}

void Renderer::renderResolved(const Scene& scene, const Camera& camera, u32 width, u32 height, int samples)
{
    if (!m_ready || width == 0 || height == 0) {
        return;
    }
    GLint previousFbo = 0;
    GLint previousViewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);
    glGetIntegerv(GL_VIEWPORT, previousViewport);

    if (!m_resolveTarget.valid() || m_resolveTarget.width() != width || m_resolveTarget.height() != height ||
        m_resolveSamples != samples) {
        if (!m_resolveTarget.create(width, height, samples)) {
            // draw straight into what was already bound rather than leave the
            // viewport blank over a target the driver would not give us
            log::error(kLog, "MSAA target of {} samples could not be created, drawing without it", samples);
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
            glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
            render(scene, camera, width, height);
            return;
        }
        m_resolveSamples = samples;
    }
    m_resolveTarget.bind();
    render(scene, camera, width, height);
    // render() has handed the clip of the host back by now, and a blit obeys
    // the scissor of its destination just like a draw would
    const bool scissor = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
    glDisable(GL_SCISSOR_TEST);
    m_resolveTarget.blitTo(static_cast<unsigned>(previousFbo));
    if (scissor) {
        glEnable(GL_SCISSOR_TEST);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
}

namespace {

/// The model matrix of an item and whether its mesh is skinned by the
/// palette of the item.
struct ItemPose
{
    glm::mat4 model{1.0f};
    bool skinned = false;
};

/// The pose of an item; none, logged once per item, when its palette cannot
/// be drawn: one past the limit of the buffer, or more than one entry on a
/// mesh without bone columns.
std::optional<ItemPose> poseOf(const DrawItem& item)
{
    const std::vector<glm::mat4>& palette = item.skinMatrices;
    if (palette.size() > kMaxPalette) {
        if (!std::exchange(item.skipLogged, true)) {
            log::error(kLog, "draw item skipped: bone palette of {} entries exceeds the limit of {}", palette.size(),
                       kMaxPalette);
        }
        return std::nullopt;
    }
    ItemPose pose{item.transform, !palette.empty()};
    if (pose.skinned && !item.mesh->skinned()) {
        if (palette.size() != 1) {
            if (!std::exchange(item.skipLogged, true)) {
                log::error(kLog, "draw item skipped: a palette of {} entries on a mesh without bone columns",
                           palette.size());
            }
            return std::nullopt;
        }
        // a mesh without bone columns rides its single palette entry whole
        pose.model = item.transform * palette.front();
        pose.skinned = false;
    }
    return pose;
}

} // namespace

const ShaderProgram& Renderer::programOf(Pass pass) const
{
    return pass == Pass::Pick ? m_pickShader : (pass == Pass::Outline ? m_outlineShader : m_meshShader);
}

void Renderer::setPassUniforms(const ShaderProgram& shader, const Scene& scene, const glm::mat4& viewProj,
                               Pass pass) const
{
    shader.use();
    shader.set("uViewProj", viewProj);
    // the sprite sheets lay their quads along the camera, in every pass alike,
    // so that a leaf is picked and outlined where it is drawn
    shader.set("uCameraRight", m_cameraAxes[0]);
    shader.set("uCameraUp", m_cameraAxes[1]);
    shader.set("uCameraBack", m_cameraAxes[2]);
    if (pass == Pass::Pick) {
        // the cut out items sample their colour map here too, for their alpha,
        // or the mask that carries it
        shader.set("uDiffuse", 0);
        shader.set("uMask", 1);
    }
    if (pass == Pass::Main) {
        setMainPassUniforms(shader, scene);
    }
}

void Renderer::setMainPassUniforms(const ShaderProgram& shader, const Scene& scene) const
{
    shader.set("uLightDir", glm::normalize(scene.light.direction));
    shader.set("uLightColor", scene.light.color * scene.light.intensity);
    shader.set("uAmbient", scene.light.ambient);
    shader.set("uLight2Dir", glm::normalize(scene.light.direction2));
    shader.set("uLight2Color", scene.light.color2);
    // the terrain takes the lights nearest to the eye, as many as the pass of
    // the game takes
    const std::vector<ScenePointLight> nearest = nearestPointLights(scene.pointLights, m_eye, kTerrainPointLights);
    shader.set("uPointCount", static_cast<int>(nearest.size()));
    for (size_t i = 0; i < nearest.size(); ++i) {
        const std::string index = "[" + std::to_string(i) + "]";
        shader.set(("uPointPos" + index).c_str(), nearest[i].position);
        shader.set(("uPointColor" + index).c_str(), nearest[i].color);
        shader.set(("uPointAtt" + index).c_str(), nearest[i].attenuation);
    }
    const bool fog = m_settings.fog && scene.fog.enabled && scene.fog.end > scene.fog.start;
    shader.set("uFogEnabled", fog ? 1 : 0);
    if (fog) {
        shader.set("uFogColor", scene.fog.color);
        glUniform2f(shader.uniform("uFogRange"), scene.fog.start, scene.fog.end);
    }
    shader.set("uCameraPos", m_eye);
    shader.set("uDiffuse", 0);
    shader.set("uCells", 1);
    shader.set("uSideA", 2);
    shader.set("uSideB", 3);
    shader.set("uSideC", 4);
    shader.set("uSideD", 5);
    shader.set("uNormalMap", 6);
    shader.set("uSpecularMap", 7);
    shader.set("uMask", 8);
    shader.set("uSelectTint", glm::vec3(scene.selectionColor));
    shader.set("uViewMode", static_cast<int>(m_settings.viewMode));
    if (m_settings.wireframe) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    }
}

void Renderer::setPassState(const ShaderProgram& shader, const Scene& scene, Pass pass) const
{
    // the files wind triangles clockwise seen from outside and the space
    // rotation of skinned data keeps that handedness, so the front face is CW
    // and index buffers stay in file order
    glFrontFace(GL_CW);
    if (pass == Pass::Outline) {
        // only the far side of the grown hull is kept, which leaves a border
        // exactly where the item itself does not cover the frame; it must not
        // stamp depth, or the overlays behind it would be cut away
        shader.set("uColor", scene.selectionColor);
        glCullFace(GL_FRONT);
        glEnable(GL_CULL_FACE);
        glDepthMask(GL_FALSE);
    } else {
        glCullFace(GL_BACK);
    }
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_boneUbo);
}

void Renderer::drawItems(const Scene& scene, const glm::mat4& viewProj, Pass pass, const glm::vec2& outline)
{
    const ShaderProgram& shader = programOf(pass);
    setPassUniforms(shader, scene, viewProj, pass);
    glUniform2f(shader.uniform("uOutline"), outline.x, outline.y);
    setPassState(shader, scene, pass);

    // a box that misses the frame costs nothing but this test. The outline
    // pass is left out: its silhouette grows a few pixels past the box
    const Frustum frustum = frustumOf(viewProj);
    const bool cull = pass != Pass::Outline;

    // blended items come after the opaque ones and leave the depth buffer
    // alone; the pick and outline passes have one round and ignore the switch
    const int rounds = pass == Pass::Main ? 2 : 1;
    for (int round = 0; round < rounds; ++round) {
        const bool blended = round == 1;
        if (blended) {
            glDepthMask(GL_FALSE);
        }
        for (const DrawItem& item : scene.items) {
            if (!takesPart(item, pass, blended)) {
                continue;
            }
            if (cull && item.hasBounds && !intersects(frustum, item.boundsMin, item.boundsMax)) {
                ++m_stats.culled;
                continue;
            }
            drawItem(shader, item, pass);
        }
    }
    glBindVertexArray(0);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); // wireframe never leaks into the next pass
}

bool Renderer::takesPart(const DrawItem& item, Pass pass, bool blended)
{
    if (pass == Pass::Main && item.material.blend != blended) {
        return false;
    }
    if (!item.visible || !item.mesh || !item.mesh->valid()) {
        return false;
    }
    if (pass == Pass::Pick && item.material.blend) {
        // one sees through it, so it neither answers nor hides what stands
        // behind it
        return false;
    }
    return pass != Pass::Outline || item.selected;
}

void Renderer::drawItem(const ShaderProgram& shader, const DrawItem& item, Pass pass)
{
    const u32 instances = item.instances ? item.instances->count() : 0;
    if (item.instances && instances == 0) {
        return; // a batch whose instances went away draws nothing
    }
    // the copies of a batch stand for entities of their own, so the batch
    // answers with the id of the copy that was hit
    const bool perInstancePick = instances > 0 && item.instances->hasIds();
    const std::optional<ItemPose> pose = poseOf(item);
    if (!pose) {
        return;
    }
    shader.set("uModel", pose->model);
    shader.set("uInfluences", pose->skinned ? static_cast<int>(item.mesh->influences()) : 0);
    shader.set("uInstanced", instances > 0 ? 1 : 0);
    shader.set("uSprite", item.spriteSheet ? 1 : 0);
    if (pose->skinned) {
        glBufferSubData(GL_UNIFORM_BUFFER, 0, static_cast<GLsizeiptr>(item.skinMatrices.size() * sizeof(glm::mat4)),
                        item.skinMatrices.data());
    }
    if (pass == Pass::Pick) {
        bindPickMaterial(shader, item, perInstancePick);
    } else if (pass == Pass::Main) {
        bindMainMaterial(shader, item);
    }
    // a border is a silhouette, so the two sided switch of the material has
    // no say in the outline pass
    if (pass != Pass::Outline) {
        if (item.material.doubleSided) {
            glDisable(GL_CULL_FACE);
        } else {
            glEnable(GL_CULL_FACE);
        }
    }
    submitDraw(item, instances);
}

void Renderer::bindPickMaterial(const ShaderProgram& shader, const DrawItem& item, bool perInstancePick) const
{
    // an item without an id still draws, with an id of zero: it answers
    // nothing and hides what stands behind it, which is what the landscape of
    // a map does for its objects
    glUniform1ui(shader.uniform("uPickId"), item.pickId);
    shader.set("uInstancePick", perInstancePick ? 1 : 0);
    shader.set("uAlphaTest", item.material.alphaTest ? 1 : 0);
    if (!item.material.alphaTest) {
        return;
    }
    const GpuTexture* texture =
        item.material.diffuse && item.material.diffuse->valid() ? item.material.diffuse.get() : &m_neutralTexture;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture->id());
    const bool fromMask = item.material.alphaFromMask && item.material.mask && item.material.mask->valid();
    if (fromMask) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, item.material.mask->id());
        glActiveTexture(GL_TEXTURE0);
    }
    shader.set("uAlphaFromMask", fromMask ? 1 : 0);
}

void Renderer::bindMainMaterial(const ShaderProgram& shader, const DrawItem& item) const
{
    const DrawMaterial& material = item.material;
    const GpuTexture* texture =
        material.diffuse && material.diffuse->valid() ? material.diffuse.get() : &m_neutralTexture;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture->id());
    const TerrainMaps* terrain = material.terrain.get();
    shader.set("uTerrain", terrain ? 1 : 0);
    if (terrain) {
        bindTerrainMaps(shader, *terrain);
    }
    // the other maps of the record: each bound to its own unit, a switch
    // saying whether the unit holds anything
    bindOptionalMap(shader, 6, "uHasNormalMap", material.normalMap);
    bindOptionalMap(shader, 7, "uHasSpecularMap", material.specularMap);
    const bool mask = bindOptionalMap(shader, 8, "uHasMask", material.mask);
    glActiveTexture(GL_TEXTURE0);
    shader.set("uAlphaFromMask", material.alphaFromMask && mask ? 1 : 0);
    shader.set("uSpecularPower", material.specularPower);
    shader.set("uSpecularStrength", material.specularStrength);
    shader.set("uSpecularColor", material.specularColor);
    shader.set("uColor", material.color);
    shader.set("uUnlit", material.unlit ? 1 : 0);
    shader.set("uFlatColor", material.flatColor ? 1 : 0);
    shader.set("uVertexColor", vertexColorModeOf(item, m_settings.vertexColors));
    shader.set("uAlphaTest", material.alphaTest ? 1 : 0);
    shader.set("uSelected", item.selected ? 1 : 0);
}

void Renderer::bindTerrainMaps(const ShaderProgram& shader, const TerrainMaps& terrain) const
{
    const auto bindUnit = [this](unsigned unit, const GpuTexture& map) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, map.valid() ? map.id() : m_neutralTexture.id());
    };
    bindUnit(1, terrain.cells);
    for (unsigned side = 0; side < terrain.sides.size(); ++side) {
        // a side the set does not carry paints neutral grey
        bindUnit(2 + side, terrain.sides[side]);
    }
    glActiveTexture(GL_TEXTURE0);
    shader.set("uTileSpan", terrain.tileSpan);
    shader.set("uSideSpan", terrain.sideSpan);
}

bool Renderer::bindOptionalMap(const ShaderProgram& shader, unsigned unit, const char* flag,
                               const std::shared_ptr<GpuTexture>& map) const
{
    const bool present = map && map->valid();
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, present ? map->id() : m_neutralTexture.id());
    shader.set(flag, present ? 1 : 0);
    return present;
}

void Renderer::submitDraw(const DrawItem& item, u32 instances)
{
    glBindVertexArray(item.mesh->vao());
    if (instances > 0) {
        bindInstanceBuffer(*item.instances);
    }
    const u32 copies = instances > 0 ? instances : 1;
    if (item.mesh->indexCount() > 0) {
        if (instances > 0) {
            glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(item.mesh->indexCount()), GL_UNSIGNED_INT,
                                    nullptr, static_cast<GLsizei>(instances));
        } else {
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(item.mesh->indexCount()), GL_UNSIGNED_INT, nullptr);
        }
        m_stats.triangles += static_cast<u64>(item.mesh->indexCount() / 3) * copies;
    } else {
        if (instances > 0) {
            glDrawArraysInstanced(GL_TRIANGLES, 0, static_cast<GLsizei>(item.mesh->vertexCount()),
                                  static_cast<GLsizei>(instances));
        } else {
            glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(item.mesh->vertexCount()));
        }
        m_stats.triangles += static_cast<u64>(item.mesh->vertexCount() / 3) * copies;
    }
    if (instances > 0) {
        unbindInstanceBuffer();
        m_stats.instances += instances;
    }
    ++m_stats.drawCalls;
}

void Renderer::drawSky(const Scene& scene, const glm::mat4& viewProj)
{
    m_skyShader.use();
    m_skyShader.set("uInvViewProj", glm::inverse(viewProj));
    m_skyShader.set("uBackground", scene.background);
    m_skyShader.set("uAzimuthOffset", scene.sky.azimuthOffset);
    glUniform3fv(m_skyShader.uniform("uColors"), static_cast<GLsizei>(scene.sky.colors.size()),
                 glm::value_ptr(scene.sky.colors[0]));
    // the triangle comes out of the vertex id; the line array object is bound
    // only because the core profile draws nothing without one
    glBindVertexArray(m_lineVao);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glBindVertexArray(0);
    ++m_stats.drawCalls;
}

void Renderer::drawLines(const Scene& scene, const glm::mat4& viewProj)
{
    std::vector<LineVertex> vertices;
    m_lineShader.use();
    m_lineShader.set("uViewProj", viewProj);

    auto flush = [&](const LineBatch& batch) {
        if (vertices.empty()) {
            return;
        }
        m_lineShader.set("uModel", batch.transform);
        if (batch.depthTest) {
            glEnable(GL_DEPTH_TEST);
        } else {
            glDisable(GL_DEPTH_TEST);
        }
        glBindVertexArray(m_lineVao);
        glBindBuffer(GL_ARRAY_BUFFER, m_lineVbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(LineVertex)), vertices.data(),
                     GL_STREAM_DRAW);
        glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(vertices.size()));
        m_stats.lines += static_cast<u32>(vertices.size() / 2);
        ++m_stats.drawCalls;
        vertices.clear();
    };

    if (scene.showGrid) {
        const LineBatch grid = makeGrid(scene.gridSize, scene.gridSize / 10.0f, glm::vec4(0.35f, 0.37f, 0.42f, 0.6f),
                                        glm::vec4(0.6f, 0.6f, 0.65f, 0.9f));
        for (size_t i = 0; i < grid.points.size(); ++i) {
            vertices.push_back({grid.points[i], grid.colors[i]});
        }
        flush(grid);
    }
    for (const LineBatch& batch : scene.lines) {
        if (!batch.visible) {
            continue;
        }
        for (size_t i = 0; i < batch.points.size(); ++i) {
            const glm::vec4 color = i < batch.colors.size() ? batch.colors[i] : glm::vec4(1.0f);
            vertices.push_back({batch.points[i], color});
        }
        flush(batch);
    }
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::drawPickPass(const Scene& scene, const glm::mat4& viewProj)
{
    const RenderStats frame = m_stats;
    drawItems(scene, viewProj, Pass::Pick, glm::vec2(0.0f));
    m_stats = frame;
}

u32 Renderer::pick(const Scene& scene, const Camera& camera, u32 width, u32 height, u32 x, u32 y)
{
    if (!m_ready || width == 0 || height == 0 || x >= width || y >= height) {
        return 0;
    }
    const StateGuard guard;
    GLint previous = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
    if (!m_pickTarget.valid() || m_pickTarget.width() != width || m_pickTarget.height() != height) {
        if (!m_pickTarget.create(width, height, 0)) {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
            return 0;
        }
    }
    m_pickTarget.bind();
    takeWriteState();
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_BLEND);

    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const glm::mat4 viewProj = camera.projection(aspect) * camera.view();
    m_cameraAxes = cameraAxesOf(camera.view());
    // the same vertex stage as the shaded pass, fed the same bone palette: a
    // posed item is picked in its pose, not in its rest shape
    drawPickPass(scene, viewProj);

    u8 pixel[4] = {0, 0, 0, 0};
    glReadPixels(static_cast<GLint>(x), static_cast<GLint>(height - 1 - y), 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
    return pickIdOf({pixel[0], pixel[1], pixel[2], pixel[3]});
}

Result<Bytes> Renderer::renderToImage(const Scene& scene, const Camera& camera, u32 width, u32 height, int samples)
{
    if (!m_ready) {
        return Error("renderer is not initialised");
    }
    // the caller's framebuffer and viewport come back on every path
    GLint previousFbo = 0;
    GLint previousViewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);
    glGetIntegerv(GL_VIEWPORT, previousViewport);
    const auto restore = [&] {
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
        glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    };

    RenderTarget target;
    if (Status s = target.create(width, height, samples); !s) {
        restore();
        return s.error();
    }
    target.bind();
    render(scene, camera, width, height);
    Bytes pixels = target.readPixels();
    restore();
    return pixels;
}

#ifndef NDEBUG

void Renderer::watchForReload(ShaderProgram& program, const char* vertexFile, const char* fragmentFile,
                              const char* name)
{
    ReloadEntry entry;
    entry.program = &program;
    entry.vertexPath = std::filesystem::path(TH_SHADER_SOURCE_DIR) / vertexFile;
    entry.fragmentPath = std::filesystem::path(TH_SHADER_SOURCE_DIR) / fragmentFile;
    entry.name = name;
    std::error_code vertexEc;
    std::error_code fragmentEc;
    const auto vertexMtime = std::filesystem::last_write_time(entry.vertexPath, vertexEc);
    const auto fragmentMtime = std::filesystem::last_write_time(entry.fragmentPath, fragmentEc);
    if (!vertexEc && !fragmentEc) {
        entry.vertexMtime = vertexMtime;
        entry.fragmentMtime = fragmentMtime;
    }
    // a missing file (built binary run from a folder without the source tree)
    // leaves both mtimes at the epoch, and the check below never rebuilds it
    m_reloadEntries.push_back(entry);
}

void Renderer::reloadChangedShaders()
{
    if (m_reloadEntries.empty()) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastReloadCheck < std::chrono::milliseconds(500)) {
        return;
    }
    m_lastReloadCheck = now;

    for (ReloadEntry& entry : m_reloadEntries) {
        std::error_code vertexEc;
        std::error_code fragmentEc;
        const auto vertexMtime = std::filesystem::last_write_time(entry.vertexPath, vertexEc);
        const auto fragmentMtime = std::filesystem::last_write_time(entry.fragmentPath, fragmentEc);
        if (vertexEc || fragmentEc) {
            continue; // shaders/ is not next to the binary; leave the built-in program alone
        }
        if (vertexMtime == entry.vertexMtime && fragmentMtime == entry.fragmentMtime) {
            continue;
        }
        entry.vertexMtime = vertexMtime;
        entry.fragmentMtime = fragmentMtime;

        Result<Bytes> vertexBytes = file::readAll(entry.vertexPath);
        Result<Bytes> fragmentBytes = file::readAll(entry.fragmentPath);
        if (!vertexBytes || !fragmentBytes) {
            log::error(kLog, "shader reload of {} failed: could not read the source file", entry.name);
            continue;
        }
        const std::string vertexSource(vertexBytes->begin(), vertexBytes->end());
        const std::string fragmentSource(fragmentBytes->begin(), fragmentBytes->end());

        ShaderProgram rebuilt;
        Status status = rebuilt.build(vertexSource, fragmentSource);
        if (!status) {
            log::error(kLog, "shader reload of {} failed, keeping the program already running: {}", entry.name,
                       status.error().message);
            continue;
        }
        *entry.program = std::move(rebuilt);
        log::info(kLog, "reloaded shader: {}", entry.name);
    }
}

#else

void Renderer::reloadChangedShaders() {}

#endif

} // namespace th::render
