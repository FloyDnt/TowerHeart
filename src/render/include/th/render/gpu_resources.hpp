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

/// Attribute locations the built-in shaders declare. A mesh binds the elements
/// of its own declaration to these, so a mesh without an element simply leaves
/// the attribute disabled and the shader falls back to a constant.
namespace attribute {
inline constexpr unsigned kPosition = 0;
inline constexpr unsigned kNormal = 1;
inline constexpr unsigned kTexCoord = 2;
inline constexpr unsigned kBoneIndices = 3;
inline constexpr unsigned kBoneWeights = 4;
/// First of the four locations a per instance mat4 takes (5, 6, 7, 8), one
/// column each. Bound with a divisor of one, so a draw walks the mesh once per
/// entry of the instance buffer.
inline constexpr unsigned kInstance = 5;
inline constexpr unsigned kInstanceColumns = 4;
/// Pick id of the copy, one unsigned integer per instance, also stepped once
/// per instance. A batch that carries these is picked copy by copy instead of
/// answering with the single id of the item.
inline constexpr unsigned kInstanceId = 9;
/// Anchor of a sprite sheet vertex (AttributeUsage::SpriteAnchor): the point
/// the quad of the vertex expands around, read by the sprite path of the
/// vertex stage.
inline constexpr unsigned kAnchor = 10;
/// Colour element of a vertex (AttributeUsage::Color), the four stored bytes
/// bound as a normalised blue, green, red, alpha quad so the shader sees rgba.
/// White where a declaration carries none.
inline constexpr unsigned kColor = 11;
} // namespace attribute

/// Bone palette entries a draw can carry, the size of the uBones array of the
/// shaders. The largest palette of the game holds 59 entries, so no mesh needs
/// splitting; a larger one is refused with an error instead of being distorted.
inline constexpr u32 kMaxPalette = 128;

class GpuMesh
{
public:
    GpuMesh() = default;
    ~GpuMesh();
    GpuMesh(GpuMesh&& other) noexcept;
    GpuMesh& operator=(GpuMesh&& other) noexcept;
    GpuMesh(const GpuMesh&) = delete;
    GpuMesh& operator=(const GpuMesh&) = delete;

    /// Uploads the mesh as one interleaved buffer laid out by its own vertex
    /// declaration, plus the triangle list in file order. A mesh that carries
    /// its raw block goes up in one call; one built in memory is written out
    /// from its decoded vertices at the same stride and offsets. Positions stay
    /// in the space the file stores them in; bringing them into game space is
    /// the job of the draw transform (placementOf) or, for skinned draws, of
    /// the bone palette.
    [[nodiscard]] Status upload(const geometry::Mesh& mesh);
    void destroy();

    [[nodiscard]] bool valid() const { return m_vao != 0; }
    [[nodiscard]] unsigned vao() const { return m_vao; }
    [[nodiscard]] u32 indexCount() const { return m_indexCount; }
    [[nodiscard]] u32 vertexCount() const { return m_vertexCount; }
    /// Bones blended into one vertex, out of the declaration: 3 where it holds
    /// three index and two weight columns, 2 where it holds two and one (both
    /// shapes occur in the game), 0 on a mesh a palette cannot deform.
    [[nodiscard]] u32 influences() const { return m_influences; }
    /// The declaration carries bone index and weight columns, so a draw with a
    /// palette can deform the mesh per vertex.
    [[nodiscard]] bool skinned() const { return m_influences != 0; }
    /// The declaration carries the colour element, bound at attribute::kColor.
    [[nodiscard]] bool hasColor() const { return m_hasColor; }
    /// Bytes of the vertex and index buffers handed to the driver.
    [[nodiscard]] u64 bytes() const { return m_bytes; }

private:
    unsigned m_vao = 0;
    unsigned m_vbo = 0;
    unsigned m_ibo = 0;
    u64 m_bytes = 0;
    u32 m_indexCount = 0;
    u32 m_vertexCount = 0;
    u32 m_influences = 0;
    bool m_hasColor = false;
};

/// Per instance transforms of one batch: a buffer of mat4 bound to the four
/// instance attribute locations with a divisor of one. Several draw items may
/// share it, which is what the parts of one model do.
class GpuInstances
{
public:
    GpuInstances() = default;
    ~GpuInstances();
    GpuInstances(GpuInstances&& other) noexcept;
    GpuInstances& operator=(GpuInstances&& other) noexcept;
    GpuInstances(const GpuInstances&) = delete;
    GpuInstances& operator=(const GpuInstances&) = delete;

    /// Uploads the matrices and, when `ids` is given, the pick id of every
    /// copy beside them in a second buffer. `ids` is either empty or as long
    /// as `transforms`.
    [[nodiscard]] Status upload(const std::vector<glm::mat4>& transforms, const std::vector<u32>& ids = {});
    void destroy();

    [[nodiscard]] bool valid() const { return m_vbo != 0; }
    [[nodiscard]] unsigned buffer() const { return m_vbo; }
    /// Buffer of the per instance pick ids, 0 when the batch carries none.
    [[nodiscard]] unsigned idBuffer() const { return m_ids; }
    [[nodiscard]] bool hasIds() const { return m_ids != 0; }
    [[nodiscard]] u32 count() const { return m_count; }
    /// Bytes of the matrices and the pick ids handed to the driver.
    [[nodiscard]] u64 bytes() const { return m_bytes; }

private:
    unsigned m_vbo = 0;
    unsigned m_ids = 0;
    u64 m_bytes = 0;
    u32 m_count = 0;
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

    /// Uploads every mip level of the first face. Block compressed levels go up
    /// compressed; `srgb` picks the sRGB internal format, which is what colour
    /// maps want and what normal or mask maps must not have.
    [[nodiscard]] Status upload(const image::Image& image, bool srgb = false);
    /// Solid colour 1x1 texture (fallback for missing maps).
    [[nodiscard]] Status uploadSolid(u8 r, u8 g, u8 b, u8 a = 255);
    void destroy();

    [[nodiscard]] bool valid() const { return m_id != 0; }
    [[nodiscard]] unsigned id() const { return m_id; }
    [[nodiscard]] u32 width() const { return m_width; }
    [[nodiscard]] u32 height() const { return m_height; }
    [[nodiscard]] u32 levels() const { return m_levels; }
    /// Bytes of the levels handed to the driver.
    [[nodiscard]] u64 bytes() const { return m_bytes; }

private:
    unsigned m_id = 0;
    u64 m_bytes = 0;
    u32 m_width = 0;
    u32 m_height = 0;
    u32 m_levels = 0;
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

    /// Resolves (if multisampled) and blits the colour attachment into
    /// `destFramebuffer`, sized to this target. Leaves GL_DRAW_FRAMEBUFFER
    /// bound to the destination and GL_READ_FRAMEBUFFER bound to this target;
    /// the caller restores whatever binding it wants afterwards.
    void blitTo(unsigned destFramebuffer) const;

    [[nodiscard]] bool valid() const { return m_fbo != 0; }
    [[nodiscard]] u32 width() const { return m_width; }
    [[nodiscard]] u32 height() const { return m_height; }

private:
    unsigned m_fbo = 0;
    unsigned m_color = 0;
    unsigned m_colorTexture = 0;
    unsigned m_depth = 0;
    u32 m_width = 0;
    u32 m_height = 0;
    int m_samples = 0;
};

/// Rotation that carries the storage space of a mesh into game space (Y up,
/// +Z forward): identity for game space data, (x, y, z) -> (x, -z, y) for the
/// skin space of skinned meshes and of meshes tied to a single bone.
[[nodiscard]] glm::mat4 spaceToGame(geometry::Space space);
/// The draw transform of a mesh placed on its own: Mesh::placement (row
/// vectors) as the column matrix glm multiplies with. Identity for a mesh
/// stored in game space, the quarter turn of spaceToGame for one in skin
/// space, the world matrix of its local node otherwise.
[[nodiscard]] glm::mat4 placementOf(const geometry::Mesh& mesh);

/// Bytes every GpuMesh, GpuInstances and GpuTexture alive holds on the card,
/// as handed to the driver: what the scenes of documents cost there, the
/// objects of the renderer itself (programs, targets) aside.
[[nodiscard]] u64 videoBytesAllocated();

/// Axis aligned box of an oriented box, corners included.
void obbBounds(const geometry::Obb& box, glm::vec3& outMin, glm::vec3& outMax);

} // namespace th::render
