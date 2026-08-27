#include "shaders.hpp"

#include <th/core/log.hpp>
#include <th/render/renderer.hpp>

#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>

namespace th::render {

namespace {

constexpr const char* kLog = "render";

struct LineVertex
{
    glm::vec3 position;
    glm::vec4 color;
};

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

    if (Status s = m_meshShader.build(shaders::kMeshVertex, shaders::kMeshFragment); !s) {
        return s;
    }
    if (Status s = m_lineShader.build(shaders::kLineVertex, shaders::kLineFragment); !s) {
        return s;
    }
    if (Status s = m_pickShader.build(shaders::kMeshVertex, shaders::kPickFragment); !s) {
        return s;
    }
    if (Status s = m_whiteTexture.uploadSolid(255, 255, 255); !s) {
        return s;
    }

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
    m_whiteTexture.destroy();
    m_pickTarget.destroy();
    if (m_lineVbo) {
        glDeleteBuffers(1, &m_lineVbo);
    }
    if (m_lineVao) {
        glDeleteVertexArrays(1, &m_lineVao);
    }
    m_lineVao = m_lineVbo = 0;
    m_ready = false;
}

void Renderer::render(const Scene& scene, const Camera& camera, u32 width, u32 height)
{
    if (!m_ready || width == 0 || height == 0) {
        return;
    }
    m_stats = {};
    glViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
    glClearColor(scene.background.r, scene.background.g, scene.background.b, scene.background.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const glm::mat4 viewProj = camera.projection(aspect) * camera.view();

    drawItems(scene, camera, viewProj, false);
    drawLines(scene, viewProj);
}

void Renderer::drawItems(const Scene& scene, const Camera& camera, const glm::mat4& viewProj, bool pickPass)
{
    const ShaderProgram& shader = pickPass ? m_pickShader : m_meshShader;
    shader.use();
    shader.set("uViewProj", viewProj);
    if (!pickPass) {
        shader.set("uLightDir", glm::normalize(scene.light.direction));
        shader.set("uLightColor", scene.light.color * scene.light.intensity);
        shader.set("uAmbient", scene.light.ambient);
        shader.set("uCameraPos", camera.position());
        shader.set("uDiffuse", 0);
    }

    for (const DrawItem& item : scene.items) {
        if (!item.visible || !item.mesh || !item.mesh->valid()) {
            continue;
        }
        if (pickPass && item.pickId == 0) {
            continue;
        }
        shader.set("uModel", item.transform);
        const bool skinned = !item.skinMatrices.empty();
        shader.set("uSkinned", skinned ? 1 : 0);
        if (skinned) {
            shader.setMatrices("uBones", item.skinMatrices);
        }
        if (pickPass) {
            glUniform1ui(shader.uniform("uPickId"), item.pickId);
        } else {
            const GpuTexture* texture =
                item.material.diffuse && item.material.diffuse->valid() ? item.material.diffuse.get() : &m_whiteTexture;
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, texture->id());
            shader.set("uHasTexture", 1);
            shader.set("uColor", item.material.color);
            shader.set("uUnlit", item.material.unlit ? 1 : 0);
            shader.set("uAlphaTest", item.material.alphaTest ? 1 : 0);
            shader.set("uSelected", item.selected ? 1 : 0);
        }
        if (item.material.doubleSided) {
            glDisable(GL_CULL_FACE);
        } else {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
        }

        glBindVertexArray(item.mesh->vao());
        if (item.mesh->indexCount() > 0) {
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(item.mesh->indexCount()), GL_UNSIGNED_INT, nullptr);
            m_stats.triangles += item.mesh->indexCount() / 3;
        } else {
            glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(item.mesh->vertexCount()));
            m_stats.triangles += item.mesh->vertexCount() / 3;
        }
        ++m_stats.drawCalls;
    }
    glBindVertexArray(0);
    glDisable(GL_CULL_FACE);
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

u32 Renderer::pick(const Scene& scene, const Camera& camera, u32 width, u32 height, u32 x, u32 y)
{
    if (!m_ready || width == 0 || height == 0 || x >= width || y >= height) {
        return 0;
    }
    GLint previous = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
    if (!m_pickTarget.valid() || m_pickTarget.width() != width || m_pickTarget.height() != height) {
        if (!m_pickTarget.create(width, height, 0)) {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
            return 0;
        }
    }
    m_pickTarget.bind();
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);

    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const glm::mat4 viewProj = camera.projection(aspect) * camera.view();
    drawItems(scene, camera, viewProj, true);

    u8 pixel[4] = {0, 0, 0, 0};
    glReadPixels(static_cast<GLint>(x), static_cast<GLint>(height - 1 - y), 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
    glEnable(GL_BLEND);
    return static_cast<u32>(pixel[0]) | (static_cast<u32>(pixel[1]) << 8) | (static_cast<u32>(pixel[2]) << 16) |
           (static_cast<u32>(pixel[3]) << 24);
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

} // namespace th::render
