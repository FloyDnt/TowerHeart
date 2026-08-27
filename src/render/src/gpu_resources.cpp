#include <th/render/gpu_resources.hpp>

#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>

#include <utility>

// S3TC / sRGB enums in case the loader was generated without the extensions
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT 0x83F2
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT 0x8C4D
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT 0x8C4E
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT 0x8C4F
#endif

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

} // namespace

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
        m_indexCount = std::exchange(other.m_indexCount, 0u);
        m_vertexCount = std::exchange(other.m_vertexCount, 0u);
    }
    return *this;
}

Status GpuMesh::upload(const std::vector<GpuVertex>& vertices, const std::vector<u32>& indices)
{
    destroy();
    if (vertices.empty()) {
        return Error("mesh without vertices");
    }
    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(GpuVertex)), vertices.data(),
                 GL_STATIC_DRAW);

    const GLsizei stride = sizeof(GpuVertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(GpuVertex, position)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(GpuVertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(GpuVertex, uv)));
    glEnableVertexAttribArray(3);
    glVertexAttribIPointer(3, 4, GL_UNSIGNED_INT, stride, reinterpret_cast<void*>(offsetof(GpuVertex, bones)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(GpuVertex, weights)));

    if (!indices.empty()) {
        glGenBuffers(1, &m_ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(u32)), indices.data(),
                     GL_STATIC_DRAW);
    }
    glBindVertexArray(0);
    m_indexCount = static_cast<u32>(indices.size());
    m_vertexCount = static_cast<u32>(vertices.size());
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
    m_indexCount = m_vertexCount = 0;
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
        m_width = std::exchange(other.m_width, 0u);
        m_height = std::exchange(other.m_height, 0u);
    }
    return *this;
}

Status GpuTexture::upload(const image::Image& image, bool srgb)
{
    destroy();
    if (image.empty()) {
        return Error("image without pixel data");
    }
    const GLenum internalFormat = internalFormatOf(image.format, srgb);
    if (internalFormat == 0) {
        return Error("unsupported pixel format for the GPU");
    }
    glGenTextures(1, &m_id);
    glBindTexture(GL_TEXTURE_2D, m_id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    const size_t levelCount = image.cubeMap ? image.levels.size() / 6 : image.levels.size();
    for (size_t level = 0; level < levelCount; ++level) {
        const image::MipLevel& mip = image.levels[level];
        if (image::isCompressed(image.format)) {
            glCompressedTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), internalFormat,
                                   static_cast<GLsizei>(mip.width), static_cast<GLsizei>(mip.height), 0,
                                   static_cast<GLsizei>(mip.data.size()), mip.data.data());
        } else {
            glTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), static_cast<GLint>(internalFormat),
                         static_cast<GLsizei>(mip.width), static_cast<GLsizei>(mip.height), 0,
                         uploadFormatOf(image.format), GL_UNSIGNED_BYTE, mip.data.data());
        }
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(levelCount - 1));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, levelCount > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (levelCount == 1) {
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1000);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    m_width = image.width;
    m_height = image.height;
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
    m_width = m_height = 0;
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

void ShaderProgram::setMatrices(const char* name, const std::vector<glm::mat4>& values) const
{
    if (!values.empty()) {
        glUniformMatrix4fv(uniform(name), static_cast<GLsizei>(values.size()), GL_FALSE,
                           glm::value_ptr(values.front()));
    }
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
        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved.m_fbo);
        glBlitFramebuffer(0, 0, static_cast<GLint>(m_width), static_cast<GLint>(m_height), 0, 0,
                          static_cast<GLint>(m_width), static_cast<GLint>(m_height), GL_COLOR_BUFFER_BIT, GL_NEAREST);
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

// -------------------------------------------------------------- converters

std::vector<GpuVertex> toGpuVertices(const geometry::Mesh& mesh)
{
    std::vector<GpuVertex> out;
    out.reserve(mesh.vertices.size());
    for (const geometry::Vertex& v : mesh.vertices) {
        GpuVertex g;
        if (mesh.space == geometry::Space::Skin) {
            g.position = glm::vec3(v.position.x, -v.position.z, v.position.y);
            g.normal = glm::vec3(v.normal.x, -v.normal.z, v.normal.y);
        } else {
            g.position = glm::vec3(v.position.x, v.position.y, v.position.z);
            g.normal = glm::vec3(v.normal.x, v.normal.y, v.normal.z);
        }
        g.uv = glm::vec2(v.uv.x, v.uv.y);
        g.bones = glm::uvec4(v.boneIndex[0], v.boneIndex[1], v.boneIndex[2], v.boneIndex[3]);
        g.weights = glm::vec4(v.boneWeight[0], v.boneWeight[1], v.boneWeight[2], v.boneWeight[3]);
        out.push_back(g);
    }
    return out;
}

std::vector<u32> toGpuIndices(const geometry::Mesh& mesh)
{
    std::vector<u32> out;
    out.reserve(mesh.indices.size());
    // files store clockwise triangles; OpenGL front faces are counter clockwise
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        out.push_back(mesh.indices[i]);
        out.push_back(mesh.indices[i + 2]);
        out.push_back(mesh.indices[i + 1]);
    }
    return out;
}

} // namespace th::render
