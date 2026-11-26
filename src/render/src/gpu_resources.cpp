#include <th/render/gpu_resources.hpp>

#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

namespace th::render {

namespace {

GLenum internalFormatOf(image::PixelFormat format, bool srgb)
{
    switch (format) {
    case image::PixelFormat::Bc1:
        return srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT : GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
    case image::PixelFormat::Bc2:
        return srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT : GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
    case image::PixelFormat::Bc3:
        return srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
    case image::PixelFormat::Rgba8:
    case image::PixelFormat::Bgra8: return srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    case image::PixelFormat::Rgb8:
    case image::PixelFormat::Bgr8: return srgb ? GL_SRGB8 : GL_RGB8;
    case image::PixelFormat::Gray8: return GL_R8;
    case image::PixelFormat::Unknown: break;
    }
    return 0;
}

GLenum uploadFormatOf(image::PixelFormat format)
{
    switch (format) {
    case image::PixelFormat::Rgba8: return GL_RGBA;
    case image::PixelFormat::Bgra8: return GL_BGRA;
    case image::PixelFormat::Rgb8: return GL_RGB;
    case image::PixelFormat::Bgr8: return GL_BGR;
    case image::PixelFormat::Gray8: return GL_RED;
    default: return 0;
    }
}

/// Highest sample count worth asking for; drivers cap it themselves.
constexpr GLfloat kMaxAnisotropy = 8.0f;

void applySampling(u32 levels)
{
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(levels - 1));
    // trilinear once the file brings a chain; a lone level has nothing to blend
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (levels > 1 && GLAD_GL_EXT_texture_filter_anisotropic) {
        // a property of the driver, asked once rather than per picture
        static const GLfloat limit = []() {
            GLfloat value = 1.0f;
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &value);
            return value;
        }();
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(limit, kMaxAnisotropy));
    }
}

/// True when every level of the chain is the half of the one before, the
/// shape immutable storage lays out; a file whose chain stops short or skips
/// a step takes the level by level path instead.
bool regularChain(const image::Image& image, u32 levels)
{
    u32 width = image.width;
    u32 height = image.height;
    for (u32 level = 0; level < levels; ++level) {
        const image::MipLevel& mip = image.levels[level];
        if (mip.width != width || mip.height != height) {
            return false;
        }
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    return true;
}

/// Vertex buffer with the stride and the element offsets of the file, written
/// out from the decoded vertices. Only the elements the parser decodes are
/// written; the rest keep their place. Used for a mesh built in memory (a
/// terrain tile, a baked rest pose): a mesh read from a record hands over its
/// own block instead.
Bytes vertexBufferOf(const geometry::Mesh& mesh)
{
    const size_t stride = mesh.layout.stride;
    Bytes buffer(mesh.vertices.size() * stride, 0);
    for (const geometry::VertexAttribute& element : mesh.layout.attributes) {
        const size_t offset = element.offset;
        for (size_t i = 0; i < mesh.vertices.size(); ++i) {
            const geometry::Vertex& v = mesh.vertices[i];
            u8* target = buffer.data() + i * stride + offset;
            switch (element.usage) {
            case geometry::AttributeUsage::Position: std::memcpy(target, &v.position, sizeof(Vec3)); break;
            case geometry::AttributeUsage::Normal: std::memcpy(target, &v.normal, sizeof(Vec3)); break;
            case geometry::AttributeUsage::SpriteAnchor:
                if (i < mesh.spriteAnchors.size()) {
                    std::memcpy(target, &mesh.spriteAnchors[i], sizeof(Vec3));
                }
                break;
            case geometry::AttributeUsage::TexCoord:
                if (element.usageIndex == 0) {
                    std::memcpy(target, &v.uv, sizeof(Vec2));
                }
                break;
            case geometry::AttributeUsage::BoneIndices:
                if (element.usageIndex < 4) {
                    *target = v.boneIndex[element.usageIndex];
                }
                break;
            case geometry::AttributeUsage::BoneWeights:
                // the parser normalised byte / 255, so this recovers the byte
                if (element.usageIndex < 4) {
                    *target = static_cast<u8>(v.boneWeight[element.usageIndex] * 255.0f + 0.5f);
                }
                break;
            case geometry::AttributeUsage::Color:
                if (element.usageIndex == 0) {
                    std::memcpy(target, &v.color, sizeof(u32));
                }
                break;
            default: break;
            }
        }
    }
    return buffer;
}

/// Binds the declaration elements the shaders read. Everything else stays
/// disabled, so the shader sees its own default for a missing element.
/// `influences` is the bone count per vertex: the index columns are bound as
/// that many bytes and the weight columns as one fewer, the last weight being
/// implied by the format.
void bindAttributes(const geometry::VertexLayout& layout, u32 influences)
{
    const GLsizei stride = static_cast<GLsizei>(layout.stride);
    for (const geometry::VertexAttribute& element : layout.attributes) {
        void* offset = reinterpret_cast<void*>(static_cast<uintptr_t>(element.offset));
        switch (element.usage) {
        case geometry::AttributeUsage::Position:
            glEnableVertexAttribArray(attribute::kPosition);
            glVertexAttribPointer(attribute::kPosition, 3, GL_FLOAT, GL_FALSE, stride, offset);
            break;
        case geometry::AttributeUsage::Normal:
            glEnableVertexAttribArray(attribute::kNormal);
            glVertexAttribPointer(attribute::kNormal, 3, GL_FLOAT, GL_FALSE, stride, offset);
            break;
        case geometry::AttributeUsage::SpriteAnchor:
            glEnableVertexAttribArray(attribute::kAnchor);
            glVertexAttribPointer(attribute::kAnchor, 3, GL_FLOAT, GL_FALSE, stride, offset);
            break;
        case geometry::AttributeUsage::TexCoord:
            if (element.usageIndex == 0) {
                glEnableVertexAttribArray(attribute::kTexCoord);
                glVertexAttribPointer(attribute::kTexCoord, 2, GL_FLOAT, GL_FALSE, stride, offset);
            }
            break;
        case geometry::AttributeUsage::BoneIndices:
            // consecutive bytes read as one integer attribute
            if (element.usageIndex == 0 && influences != 0) {
                glEnableVertexAttribArray(attribute::kBoneIndices);
                glVertexAttribIPointer(attribute::kBoneIndices, static_cast<GLint>(influences), GL_UNSIGNED_BYTE,
                                       stride, offset);
            }
            break;
        case geometry::AttributeUsage::BoneWeights:
            // normalised: the shader sees byte / 255, the weight rule of the files
            if (element.usageIndex == 0 && influences != 0) {
                glEnableVertexAttribArray(attribute::kBoneWeights);
                glVertexAttribPointer(attribute::kBoneWeights, static_cast<GLint>(influences - 1), GL_UNSIGNED_BYTE,
                                      GL_TRUE, stride, offset);
            }
            break;
        case geometry::AttributeUsage::Color:
            // the bytes lie blue, green, red, alpha; GL_BGRA swaps them into rgba
            if (element.usageIndex == 0) {
                glEnableVertexAttribArray(attribute::kColor);
                glVertexAttribPointer(attribute::kColor, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, stride, offset);
            }
            break;
        default: break;
        }
    }
}

/// The shaders read the bone bytes and the weight bytes as one attribute each,
/// which requires the columns of a usage to sit next to each other in usage
/// index order. Every declaration of the game does; anything else is refused
/// here instead of being bound wrong. `outCount` takes the number of columns.
Status checkBoneColumns(const geometry::VertexLayout& layout, geometry::AttributeUsage usage, const char* what,
                        u32& outCount)
{
    u32 count = 0;
    u32 base = 0;
    for (const geometry::VertexAttribute& element : layout.attributes) {
        if (element.usage != usage) {
            continue;
        }
        if (element.size != 1 || element.usageIndex != count) {
            return Error(std::string(what) + " columns out of usage index order in the vertex declaration");
        }
        if (count == 0) {
            base = element.offset;
        } else if (element.offset != base + count) {
            return Error(std::string(what) + " columns are not consecutive bytes in the vertex declaration");
        }
        ++count;
    }
    outCount = count;
    return Status::success();
}

/// Bones blended into one vertex of `mesh` (0 for a rigid one), or why the
/// skin shader cannot hold its bone columns or its palette.
Result<u32> skinInfluencesOf(const geometry::Mesh& mesh)
{
    u32 indexColumns = 0;
    u32 weightColumns = 0;
    if (Status s = checkBoneColumns(mesh.layout, geometry::AttributeUsage::BoneIndices, "bone index", indexColumns);
        !s) {
        return s.error();
    }
    if (Status s = checkBoneColumns(mesh.layout, geometry::AttributeUsage::BoneWeights, "bone weight", weightColumns);
        !s) {
        return s.error();
    }
    // A vertex carries one weight column fewer than it has bones: the last
    // weight completes the sum to one and is not stored. The installation
    // writes two shapes, 3 + 2 on 1332 skinned meshes and 2 + 1 on the other 62.
    if (indexColumns + weightColumns != 0 && (indexColumns != weightColumns + 1 || indexColumns > 3)) {
        return Error("bone columns the skin shader cannot hold: " + std::to_string(indexColumns) + " index and " +
                     std::to_string(weightColumns) + " weight");
    }
    const size_t palette = std::max(mesh.skinIds.size(), mesh.inverseBind.size());
    if (palette > kMaxPalette) {
        return Error("bone palette of " + std::to_string(palette) + " entries exceeds the limit of " +
                     std::to_string(kMaxPalette) + " (the game never goes past 59)");
    }
    return indexColumns;
}

/// Writes the levels of the first face of `image` into the bound texture,
/// into the storage glTexStorage2D allocated when `immutable`, and gives
/// the bytes handed to the driver.
u64 writeLevels(const image::Image& image, GLenum internalFormat, bool compressed, bool immutable)
{
    const u32 levels = image.mipCount();
    u64 bytes = 0;
    for (u32 level = 0; level < levels; ++level) {
        const image::MipLevel& mip = image.levels[level];
        const auto width = static_cast<GLsizei>(mip.width);
        const auto height = static_cast<GLsizei>(mip.height);
        const auto index = static_cast<GLint>(level);
        if (compressed && immutable) {
            glCompressedTexSubImage2D(GL_TEXTURE_2D, index, 0, 0, width, height, internalFormat,
                                      static_cast<GLsizei>(mip.data.size()), mip.data.data());
        } else if (compressed) {
            glCompressedTexImage2D(GL_TEXTURE_2D, index, internalFormat, width, height, 0,
                                   static_cast<GLsizei>(mip.data.size()), mip.data.data());
        } else if (immutable) {
            glTexSubImage2D(GL_TEXTURE_2D, index, 0, 0, width, height, uploadFormatOf(image.format), GL_UNSIGNED_BYTE,
                            mip.data.data());
        } else {
            glTexImage2D(GL_TEXTURE_2D, index, static_cast<GLint>(internalFormat), width, height, 0,
                         uploadFormatOf(image.format), GL_UNSIGNED_BYTE, mip.data.data());
        }
        bytes += mip.data.size();
    }
    return bytes;
}

/// What the objects of scenes hold on the card, kept as they are made and
/// freed; read by videoBytesAllocated().
std::atomic<u64> g_videoBytes{0};

void addVideoBytes(u64& held, u64 bytes)
{
    held += bytes;
    g_videoBytes += bytes;
}

void dropVideoBytes(u64& held)
{
    g_videoBytes -= held;
    held = 0;
}

} // namespace

u64 videoBytesAllocated()
{
    return g_videoBytes.load();
}

// ---------------------------------------------------------------- GpuMesh

GpuMesh::~GpuMesh()
{
    destroy();
}

GpuMesh::GpuMesh(GpuMesh&& other) noexcept
{
    *this = std::move(other);
}

GpuMesh& GpuMesh::operator=(GpuMesh&& other) noexcept
{
    if (this != &other) {
        destroy();
        m_vao = std::exchange(other.m_vao, 0u);
        m_vbo = std::exchange(other.m_vbo, 0u);
        m_ibo = std::exchange(other.m_ibo, 0u);
        m_bytes = std::exchange(other.m_bytes, u64{0});
        m_indexCount = std::exchange(other.m_indexCount, 0u);
        m_vertexCount = std::exchange(other.m_vertexCount, 0u);
        m_influences = std::exchange(other.m_influences, 0u);
        m_hasColor = std::exchange(other.m_hasColor, false);
    }
    return *this;
}

Status GpuMesh::upload(const geometry::Mesh& mesh)
{
    destroy();
    if (mesh.vertices.empty()) {
        return Error("mesh without vertices");
    }
    if (mesh.layout.stride == 0) {
        return Error("mesh without a vertex declaration");
    }
    const Result<u32> influences = skinInfluencesOf(mesh);
    if (!influences) {
        return influences.error();
    }
    // the block of a record goes up as it lies; only a mesh built in memory
    // has to be written out first
    const bool raw = mesh.rawVertices.size() == mesh.vertices.size() * mesh.layout.stride;
    const Bytes written = raw ? Bytes{} : vertexBufferOf(mesh);
    const Bytes& buffer = raw ? mesh.rawVertices : written;

    GLint previousVao = 0;
    GLint previousBuffer = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousBuffer);

    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(buffer.size()), buffer.data(), GL_STATIC_DRAW);
    addVideoBytes(m_bytes, buffer.size());
    bindAttributes(mesh.layout, *influences);

    // the triangle list goes up in file order: triangle n of the buffer stays
    // triangle n of the record, which is what picking and the stored per
    // triangle order rely on
    if (!mesh.indices.empty()) {
        glGenBuffers(1, &m_ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(u32)),
                     mesh.indices.data(), GL_STATIC_DRAW);
        addVideoBytes(m_bytes, mesh.indices.size() * sizeof(u32));
    }
    glBindVertexArray(static_cast<GLuint>(previousVao));
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(previousBuffer));

    m_indexCount = static_cast<u32>(mesh.indices.size());
    m_vertexCount = static_cast<u32>(mesh.vertices.size());
    m_influences = *influences;
    m_hasColor = mesh.layout.hasColor();
    return Status::success();
}

void GpuMesh::destroy()
{
    if (m_ibo) {
        glDeleteBuffers(1, &m_ibo);
    }
    if (m_vbo) {
        glDeleteBuffers(1, &m_vbo);
    }
    if (m_vao) {
        glDeleteVertexArrays(1, &m_vao);
    }
    m_vao = m_vbo = m_ibo = 0;
    dropVideoBytes(m_bytes);
    m_indexCount = m_vertexCount = 0;
    m_influences = 0;
    m_hasColor = false;
}

// ----------------------------------------------------------- GpuInstances

GpuInstances::~GpuInstances()
{
    destroy();
}

GpuInstances::GpuInstances(GpuInstances&& other) noexcept
{
    *this = std::move(other);
}

GpuInstances& GpuInstances::operator=(GpuInstances&& other) noexcept
{
    if (this != &other) {
        destroy();
        m_vbo = std::exchange(other.m_vbo, 0u);
        m_ids = std::exchange(other.m_ids, 0u);
        m_bytes = std::exchange(other.m_bytes, u64{0});
        m_count = std::exchange(other.m_count, 0u);
    }
    return *this;
}

Status GpuInstances::upload(const std::vector<glm::mat4>& transforms, const std::vector<u32>& ids)
{
    if (transforms.empty()) {
        destroy();
        return Error("no instances to upload");
    }
    if (!ids.empty() && ids.size() != transforms.size()) {
        return Error("the instance batch holds " + std::to_string(transforms.size()) + " matrices but " +
                     std::to_string(ids.size()) + " pick ids");
    }
    GLint previousBuffer = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousBuffer);
    dropVideoBytes(m_bytes); // a refill replaces the storage of both buffers
    // the buffer objects survive a refill: the culling of a map fills these
    // once per frame in flight, and glBufferData already orphans the storage
    if (!m_vbo) {
        glGenBuffers(1, &m_vbo);
    }
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(transforms.size() * sizeof(glm::mat4)), transforms.data(),
                 GL_STREAM_DRAW);
    addVideoBytes(m_bytes, transforms.size() * sizeof(glm::mat4));
    if (!ids.empty()) {
        if (!m_ids) {
            glGenBuffers(1, &m_ids);
        }
        glBindBuffer(GL_ARRAY_BUFFER, m_ids);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(ids.size() * sizeof(u32)), ids.data(), GL_STREAM_DRAW);
        addVideoBytes(m_bytes, ids.size() * sizeof(u32));
    } else if (m_ids) {
        glDeleteBuffers(1, &m_ids);
        m_ids = 0;
    }
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(previousBuffer));
    m_count = static_cast<u32>(transforms.size());
    return Status::success();
}

void GpuInstances::destroy()
{
    if (m_vbo) {
        glDeleteBuffers(1, &m_vbo);
    }
    if (m_ids) {
        glDeleteBuffers(1, &m_ids);
    }
    m_vbo = 0;
    m_ids = 0;
    dropVideoBytes(m_bytes);
    m_count = 0;
}

// ------------------------------------------------------------- GpuTexture

GpuTexture::~GpuTexture()
{
    destroy();
}

GpuTexture::GpuTexture(GpuTexture&& other) noexcept
{
    *this = std::move(other);
}

GpuTexture& GpuTexture::operator=(GpuTexture&& other) noexcept
{
    if (this != &other) {
        destroy();
        m_id = std::exchange(other.m_id, 0u);
        m_bytes = std::exchange(other.m_bytes, u64{0});
        m_width = std::exchange(other.m_width, 0u);
        m_height = std::exchange(other.m_height, 0u);
        m_levels = std::exchange(other.m_levels, 0u);
    }
    return *this;
}

Status GpuTexture::upload(const image::Image& image, bool srgb)
{
    destroy();
    if (image.empty()) {
        return Error("image without pixel data");
    }
    const bool compressed = image::isCompressed(image.format);
    if (compressed && !GLAD_GL_EXT_texture_compression_s3tc) {
        return Error("the driver has no S3TC support");
    }
    const GLenum internalFormat = internalFormatOf(image.format, srgb);
    if (internalFormat == 0) {
        return Error("unsupported pixel format for the GPU");
    }

    GLint previousTexture = 0;
    GLint previousAlignment = 4;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousAlignment);

    glGenTextures(1, &m_id);
    glBindTexture(GL_TEXTURE_2D, m_id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1); // MipLevel rows are packed

    // only the first face; cube maps reach the renderer with reflection mapping
    const u32 levels = image.mipCount();
    // the whole chain is allocated at once and the levels written into it: a
    // texture grown level by level is validated by the driver on every call,
    // which over the hundreds of pictures of a map is most of the upload
    const bool immutable = regularChain(image, levels);
    if (immutable) {
        glTexStorage2D(GL_TEXTURE_2D, static_cast<GLsizei>(levels), internalFormat, static_cast<GLsizei>(image.width),
                       static_cast<GLsizei>(image.height));
    }
    addVideoBytes(m_bytes, writeLevels(image, internalFormat, compressed, immutable));
    applySampling(levels);

    glPixelStorei(GL_UNPACK_ALIGNMENT, previousAlignment);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    m_width = image.width;
    m_height = image.height;
    m_levels = levels;
    return Status::success();
}

Status GpuTexture::uploadSolid(u8 r, u8 g, u8 b, u8 a)
{
    image::Image image;
    image.format = image::PixelFormat::Rgba8;
    image.width = image.height = 1;
    image::MipLevel mip;
    mip.width = mip.height = 1;
    mip.data = {r, g, b, a};
    image.levels.push_back(std::move(mip));
    return upload(image, false);
}

void GpuTexture::destroy()
{
    if (m_id) {
        glDeleteTextures(1, &m_id);
    }
    m_id = 0;
    dropVideoBytes(m_bytes);
    m_width = m_height = m_levels = 0;
}

// ---------------------------------------------------------- ShaderProgram

ShaderProgram::~ShaderProgram()
{
    destroy();
}

ShaderProgram::ShaderProgram(ShaderProgram&& other) noexcept
{
    *this = std::move(other);
}

ShaderProgram& ShaderProgram::operator=(ShaderProgram&& other) noexcept
{
    if (this != &other) {
        destroy();
        m_id = std::exchange(other.m_id, 0u);
    }
    return *this;
}

namespace {

Result<GLuint> compileStage(GLenum stage, const std::string& source)
{
    const GLuint shader = glCreateShader(stage);
    const char* text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char info[2048];
        GLsizei length = 0;
        glGetShaderInfoLog(shader, sizeof(info), &length, info);
        glDeleteShader(shader);
        return Error(std::string("shader compile error: ") + std::string(info, static_cast<size_t>(length)));
    }
    return shader;
}

} // namespace

Status ShaderProgram::build(const std::string& vertexSource, const std::string& fragmentSource)
{
    destroy();
    Result<GLuint> vs = compileStage(GL_VERTEX_SHADER, vertexSource);
    if (!vs) {
        return vs.error();
    }
    Result<GLuint> fs = compileStage(GL_FRAGMENT_SHADER, fragmentSource);
    if (!fs) {
        glDeleteShader(*vs);
        return fs.error();
    }
    m_id = glCreateProgram();
    glAttachShader(m_id, *vs);
    glAttachShader(m_id, *fs);
    glLinkProgram(m_id);
    glDeleteShader(*vs);
    glDeleteShader(*fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(m_id, GL_LINK_STATUS, &ok);
    if (!ok) {
        char info[2048];
        GLsizei length = 0;
        glGetProgramInfoLog(m_id, sizeof(info), &length, info);
        destroy();
        return Error(std::string("shader link error: ") + std::string(info, static_cast<size_t>(length)));
    }
    return Status::success();
}

void ShaderProgram::destroy()
{
    if (m_id) {
        glDeleteProgram(m_id);
    }
    m_id = 0;
}

void ShaderProgram::use() const
{
    glUseProgram(m_id);
}

int ShaderProgram::uniform(const char* name) const
{
    return glGetUniformLocation(m_id, name);
}

void ShaderProgram::set(const char* name, const glm::mat4& value) const
{
    glUniformMatrix4fv(uniform(name), 1, GL_FALSE, glm::value_ptr(value));
}

void ShaderProgram::set(const char* name, const glm::vec3& value) const
{
    glUniform3fv(uniform(name), 1, glm::value_ptr(value));
}

void ShaderProgram::set(const char* name, const glm::vec4& value) const
{
    glUniform4fv(uniform(name), 1, glm::value_ptr(value));
}

void ShaderProgram::set(const char* name, float value) const
{
    glUniform1f(uniform(name), value);
}

void ShaderProgram::set(const char* name, int value) const
{
    glUniform1i(uniform(name), value);
}

// ----------------------------------------------------------- RenderTarget

RenderTarget::~RenderTarget()
{
    destroy();
}

RenderTarget::RenderTarget(RenderTarget&& other) noexcept
{
    *this = std::move(other);
}

RenderTarget& RenderTarget::operator=(RenderTarget&& other) noexcept
{
    if (this != &other) {
        destroy();
        m_fbo = std::exchange(other.m_fbo, 0u);
        m_color = std::exchange(other.m_color, 0u);
        m_colorTexture = std::exchange(other.m_colorTexture, 0u);
        m_depth = std::exchange(other.m_depth, 0u);
        m_width = std::exchange(other.m_width, 0u);
        m_height = std::exchange(other.m_height, 0u);
        m_samples = std::exchange(other.m_samples, 0);
    }
    return *this;
}

Status RenderTarget::create(u32 width, u32 height, int samples)
{
    destroy();
    if (width == 0 || height == 0) {
        return Error("render target with a zero size");
    }
    m_width = width;
    m_height = height;
    m_samples = samples;
    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);

    if (samples > 0) {
        // multisampled attachments have to be renderbuffers
        glGenRenderbuffers(1, &m_color);
        glBindRenderbuffer(GL_RENDERBUFFER, m_color);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, static_cast<GLsizei>(width),
                                         static_cast<GLsizei>(height));
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_color);
    } else {
        // a texture, so the result can also be sampled (thumbnails)
        glGenTextures(1, &m_colorTexture);
        glBindTexture(GL_TEXTURE_2D, m_colorTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_colorTexture, 0);
    }

    glGenRenderbuffers(1, &m_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, m_depth);
    if (samples > 0) {
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(width),
                                         static_cast<GLsizei>(height));
    } else {
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(width),
                              static_cast<GLsizei>(height));
    }
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_depth);

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        destroy();
        return Error("incomplete framebuffer");
    }
    return Status::success();
}

void RenderTarget::destroy()
{
    if (m_depth) {
        glDeleteRenderbuffers(1, &m_depth);
    }
    if (m_color) {
        glDeleteRenderbuffers(1, &m_color);
    }
    if (m_colorTexture) {
        glDeleteTextures(1, &m_colorTexture);
    }
    if (m_fbo) {
        glDeleteFramebuffers(1, &m_fbo);
    }
    m_fbo = m_color = m_colorTexture = m_depth = 0;
    m_width = m_height = 0;
}

void RenderTarget::bind() const
{
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glViewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
}

void RenderTarget::bindDefault(unsigned defaultFramebuffer)
{
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebuffer);
}

Bytes RenderTarget::readPixels() const
{
    Bytes pixels(static_cast<size_t>(m_width) * m_height * 4);
    if (m_samples > 0) {
        // resolve into a temporary single sample target first
        RenderTarget resolved;
        if (!resolved.create(m_width, m_height, 0)) {
            return pixels;
        }
        blitTo(resolved.m_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, resolved.m_fbo);
        glReadPixels(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height), GL_RGBA, GL_UNSIGNED_BYTE,
                     pixels.data());
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
        glReadPixels(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height), GL_RGBA, GL_UNSIGNED_BYTE,
                     pixels.data());
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    image::flipRgba8(pixels, m_width, m_height); // GL reads bottom-up
    return pixels;
}

void RenderTarget::blitTo(unsigned destFramebuffer) const
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(destFramebuffer));
    glBlitFramebuffer(0, 0, static_cast<GLint>(m_width), static_cast<GLint>(m_height), 0, 0,
                      static_cast<GLint>(m_width), static_cast<GLint>(m_height), GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

// -------------------------------------------------------------- converters

glm::mat4 spaceToGame(geometry::Space space)
{
    if (space != geometry::Space::Skin) {
        return glm::mat4(1.0f);
    }
    // (x, y, z) -> (x, -z, y): a quarter turn about X, columns as glm stores them
    glm::mat4 rotation(1.0f);
    rotation[1] = glm::vec4(0.0f, 0.0f, 1.0f, 0.0f);
    rotation[2] = glm::vec4(0.0f, -1.0f, 0.0f, 0.0f);
    return rotation;
}

glm::mat4 placementOf(const geometry::Mesh& mesh)
{
    // a row-vector matrix is the transpose of the column one glm applies, and
    // glm stores columns first: column c of the result is row c of the record
    glm::mat4 out(1.0f);
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            out[col][row] = mesh.placement.at(col, row);
        }
    }
    return out;
}

void obbBounds(const geometry::Obb& box, glm::vec3& outMin, glm::vec3& outMax)
{
    const glm::vec3 center(box.center.x, box.center.y, box.center.z);
    glm::vec3 extent(0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 direction(box.axes[axis].x, box.axes[axis].y, box.axes[axis].z);
        const float half = axis == 0 ? box.halfSize.x : (axis == 1 ? box.halfSize.y : box.halfSize.z);
        extent += glm::abs(direction * half);
    }
    outMin = center - extent;
    outMax = center + extent;
}

} // namespace th::render
