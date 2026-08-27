#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/model.hpp>
#include <th/image/image.hpp>

#include <glm/glm.hpp>

#include <string>
#include <vector>

// Thin owners of OpenGL objects. They are created and destroyed on the
// thread that owns the context (the viewport widget). Handles are plain
// GLuint values stored as unsigned so the headers stay free of GL includes.
namespace th::render {

struct GpuVertex
{
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
    glm::uvec4 bones; // indices into the skin matrices (0 when unused)
    glm::vec4 weights;
};

class GpuMesh
{
public:
    GpuMesh() = default;
    ~GpuMesh();
    GpuMesh(GpuMesh&& other) noexcept;
    GpuMesh& operator=(GpuMesh&& other) noexcept;
    GpuMesh(const GpuMesh&) = delete;
    GpuMesh& operator=(const GpuMesh&) = delete;

    /// Uploads a triangle list. `indices` may be empty for non-indexed data.
    [[nodiscard]] Status upload(const std::vector<GpuVertex>& vertices, const std::vector<u32>& indices);
    void destroy();

    [[nodiscard]] bool valid() const { return m_vao != 0; }
    [[nodiscard]] unsigned vao() const { return m_vao; }
    [[nodiscard]] u32 indexCount() const { return m_indexCount; }
    [[nodiscard]] u32 vertexCount() const { return m_vertexCount; }

private:
    unsigned m_vao = 0;
    unsigned m_vbo = 0;
    unsigned m_ibo = 0;
    u32 m_indexCount = 0;
    u32 m_vertexCount = 0;
};

class GpuTexture
{
public:
    GpuTexture() = default;
    ~GpuTexture();
    GpuTexture(GpuTexture&& other) noexcept;
    GpuTexture& operator=(GpuTexture&& other) noexcept;
    GpuTexture(const GpuTexture&) = delete;
    GpuTexture& operator=(const GpuTexture&) = delete;

    /// Uploads every mip level; block compressed formats stay compressed.
    [[nodiscard]] Status upload(const image::Image& image, bool srgb = false);
    /// Solid colour 1x1 texture (fallback for missing maps).
    [[nodiscard]] Status uploadSolid(u8 r, u8 g, u8 b, u8 a = 255);
    void destroy();

    [[nodiscard]] bool valid() const { return m_id != 0; }
    [[nodiscard]] unsigned id() const { return m_id; }
    [[nodiscard]] u32 width() const { return m_width; }
    [[nodiscard]] u32 height() const { return m_height; }

private:
    unsigned m_id = 0;
    u32 m_width = 0;
    u32 m_height = 0;
};

class ShaderProgram
{
public:
    ShaderProgram() = default;
    ~ShaderProgram();
    ShaderProgram(ShaderProgram&& other) noexcept;
    ShaderProgram& operator=(ShaderProgram&& other) noexcept;
    ShaderProgram(const ShaderProgram&) = delete;
    ShaderProgram& operator=(const ShaderProgram&) = delete;

    [[nodiscard]] Status build(const std::string& vertexSource, const std::string& fragmentSource);
    void destroy();
    void use() const;

    [[nodiscard]] bool valid() const { return m_id != 0; }
    [[nodiscard]] unsigned id() const { return m_id; }
    [[nodiscard]] int uniform(const char* name) const;

    void set(const char* name, const glm::mat4& value) const;
    void set(const char* name, const glm::vec3& value) const;
    void set(const char* name, const glm::vec4& value) const;
    void set(const char* name, float value) const;
    void set(const char* name, int value) const;
    void setMatrices(const char* name, const std::vector<glm::mat4>& values) const;

private:
    unsigned m_id = 0;
};

/// Colour + depth render target used for offscreen rendering (thumbnails,
/// picking buffers) and for the viewport itself when it needs MSAA resolve.
/// Single sampled targets render into a colour texture; multisampled ones
/// use renderbuffers and resolve on read.
class RenderTarget
{
public:
    RenderTarget() = default;
    ~RenderTarget();
    RenderTarget(RenderTarget&& other) noexcept;
    RenderTarget& operator=(RenderTarget&& other) noexcept;
    RenderTarget(const RenderTarget&) = delete;
    RenderTarget& operator=(const RenderTarget&) = delete;

    [[nodiscard]] Status create(u32 width, u32 height, int samples = 0);
    void destroy();
    void bind() const;
    static void bindDefault(unsigned defaultFramebuffer = 0);

    /// Reads the colour attachment as RGBA8, top row first.
    [[nodiscard]] Bytes readPixels() const;

    [[nodiscard]] bool valid() const { return m_fbo != 0; }
    [[nodiscard]] u32 width() const { return m_width; }
    [[nodiscard]] u32 height() const { return m_height; }
    /// Colour texture of a single sampled target; 0 when multisampled.
    [[nodiscard]] unsigned colorTexture() const { return m_colorTexture; }

private:
    unsigned m_fbo = 0;
    unsigned m_color = 0;
    unsigned m_colorTexture = 0;
    unsigned m_depth = 0;
    u32 m_width = 0;
    u32 m_height = 0;
    int m_samples = 0;
};

/// Converts a parsed mesh into GPU vertices in game space (skinned meshes
/// are rotated out of their storage space, triangles are flipped to CCW).
[[nodiscard]] std::vector<GpuVertex> toGpuVertices(const geometry::Mesh& mesh);
[[nodiscard]] std::vector<u32> toGpuIndices(const geometry::Mesh& mesh);

} // namespace th::render
