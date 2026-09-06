#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/version.hpp>
#include <th/export/gltf_writer.hpp>
#include <th/image/png.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace th::exporter {

namespace {

// glTF 2.0 constants: component types, buffer view targets and the GLB header.
constexpr u32 kFloat = 5126;
constexpr u32 kUnsignedShort = 5123;
constexpr u32 kUnsignedInt = 5125;
constexpr u32 kArrayBuffer = 34962;
constexpr u32 kElementArrayBuffer = 34963;
constexpr u32 kGlbMagic = 0x46546C67; // "glTF"
constexpr u32 kGlbVersion = 2;
constexpr u32 kGlbJsonChunk = 0x4E4F534A; // "JSON"
constexpr u32 kGlbBinChunk = 0x004E4942;  // "BIN\0"

/// Index the u16 form still holds: above it a primitive needs u32 indices.
constexpr size_t kShortIndexLimit = 65536;

const char* alphaModeName(GltfAlphaMode mode)
{
    switch (mode) {
    case GltfAlphaMode::Mask: return "MASK";
    case GltfAlphaMode::Blend: return "BLEND";
    case GltfAlphaMode::Opaque: break;
    }
    return "OPAQUE";
}

void appendU32(Bytes& out, u32 value)
{
    out.push_back(static_cast<u8>(value & 0xFFu));
    out.push_back(static_cast<u8>((value >> 8) & 0xFFu));
    out.push_back(static_cast<u8>((value >> 16) & 0xFFu));
    out.push_back(static_cast<u8>((value >> 24) & 0xFFu));
}

/// A file name as a URI: a chunk brings brackets and spaces along, and glTF
/// reads the uri field as an RFC 3986 reference, where neither is allowed
/// bare. Everything outside the unreserved set goes out percent encoded.
std::string percentEncode(std::string_view name)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(name.size());
    for (const char c : name) {
        const auto byte = static_cast<u8>(c);
        const bool unreserved = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
                                (byte >= '0' && byte <= '9') || byte == '-' || byte == '.' || byte == '_' ||
                                byte == '~';
        if (unreserved) {
            out.push_back(c);
            continue;
        }
        out.push_back('%');
        out.push_back(kHex[byte >> 4]);
        out.push_back(kHex[byte & 0x0F]);
    }
    return out;
}

std::string base64(ByteSpan data)
{
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 3 <= data.size(); i += 3) {
        const u32 block = (u32(data[i]) << 16) | (u32(data[i + 1]) << 8) | u32(data[i + 2]);
        out.push_back(kDigits[(block >> 18) & 0x3F]);
        out.push_back(kDigits[(block >> 12) & 0x3F]);
        out.push_back(kDigits[(block >> 6) & 0x3F]);
        out.push_back(kDigits[block & 0x3F]);
    }
    if (i < data.size()) {
        const bool two = i + 2 <= data.size();
        const u32 block = (u32(data[i]) << 16) | (two ? u32(data[i + 1]) << 8 : 0u);
        out.push_back(kDigits[(block >> 18) & 0x3F]);
        out.push_back(kDigits[(block >> 12) & 0x3F]);
        out.push_back(two ? kDigits[(block >> 6) & 0x3F] : '=');
        out.push_back('=');
    }
    return out;
}

/// The one binary blob of a document and the views and accessors cut out of
/// it. Every view starts on a four byte boundary, which satisfies both the
/// component alignment of the accessors and the chunk alignment of a GLB.
class Buffer
{
public:
    [[nodiscard]] int addView(ByteSpan data, u32 target)
    {
        pad();
        json::Value view = json::Value::object();
        view.set("buffer", 0);
        view.set("byteOffset", m_data.size());
        view.set("byteLength", data.size());
        if (target != 0) {
            view.set("target", target);
        }
        m_data.insert(m_data.end(), data.begin(), data.end());
        m_views.push(std::move(view));
        return static_cast<int>(m_views.size()) - 1;
    }

    [[nodiscard]] int addAccessor(int view, u32 componentType, const char* type, size_t count)
    {
        json::Value accessor = json::Value::object();
        accessor.set("bufferView", view);
        accessor.set("componentType", componentType);
        accessor.set("count", count);
        accessor.set("type", type);
        m_accessors.push(std::move(accessor));
        return static_cast<int>(m_accessors.size()) - 1;
    }

    /// POSITION is the one accessor glTF asks the bounds of, and a viewer
    /// frames a model by them.
    void setBounds(int accessor, const Vec3& min, const Vec3& max)
    {
        json::Value& value = m_accessors.asArray()[static_cast<size_t>(accessor)];
        value.set("min", json::Value(json::Value::Array{min.x, min.y, min.z}));
        value.set("max", json::Value(json::Value::Array{max.x, max.y, max.z}));
    }

    void pad()
    {
        while (m_data.size() % 4 != 0) {
            m_data.push_back(0);
        }
    }

    [[nodiscard]] const Bytes& bytes() const { return m_data; }
    [[nodiscard]] json::Value takeViews() { return std::move(m_views); }
    [[nodiscard]] json::Value takeAccessors() { return std::move(m_accessors); }
    [[nodiscard]] bool empty() const { return m_data.empty(); }

private:
    Bytes m_data;
    json::Value m_views = json::Value::array();
    json::Value m_accessors = json::Value::array();
};

ByteSpan spanOf(const std::vector<f32>& values)
{
    return ByteSpan(reinterpret_cast<const u8*>(values.data()), values.size() * sizeof(f32));
}

/// Does the declaration of the mesh name that element? A mesh built in memory
/// carries no declaration at all, and its vertices are then taken as they are.
bool carries(const geometry::Mesh& mesh, geometry::AttributeUsage usage)
{
    if (mesh.layout.attributes.empty()) {
        return true;
    }
    for (const geometry::VertexAttribute& attribute : mesh.layout.attributes) {
        if (attribute.usage == usage && attribute.usageIndex == 0) {
            return true;
        }
    }
    return false;
}

/// One mesh slot turned into a primitive: the positions and the normals as
/// game space holds them, the triangles back to front.
struct Primitive
{
    std::vector<f32> positions;
    std::vector<f32> normals;
    std::vector<f32> uvs;
    std::vector<u32> indices;
    Vec3 min;
    Vec3 max;
    bool hasNormals = false;
    bool hasUvs = false;
    size_t flatNormals = 0; // normals of no length, which cannot be turned into a direction
};

Primitive convert(const geometry::Mesh& mesh)
{
    Primitive out;
    const size_t count = mesh.vertices.size();
    out.hasNormals = carries(mesh, geometry::AttributeUsage::Normal);
    out.hasUvs = carries(mesh, geometry::AttributeUsage::TexCoord);
    out.positions.reserve(count * 3);
    out.normals.reserve(out.hasNormals ? count * 3 : 0);
    out.uvs.reserve(out.hasUvs ? count * 2 : 0);
    out.min = Vec3{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    out.max = Vec3{std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest(),
                   std::numeric_limits<f32>::lowest()};
    for (const geometry::Vertex& vertex : mesh.vertices) {
        const f32 x = vertex.position.x;
        const f32 y = vertex.position.y;
        const f32 z = vertex.position.z;
        out.positions.push_back(x);
        out.positions.push_back(y);
        out.positions.push_back(z);
        out.min.x = std::min(out.min.x, x);
        out.min.y = std::min(out.min.y, y);
        out.min.z = std::min(out.min.z, z);
        out.max.x = std::max(out.max.x, x);
        out.max.y = std::max(out.max.y, y);
        out.max.z = std::max(out.max.z, z);

        if (out.hasNormals) {
            f32 nx = vertex.normal.x;
            f32 ny = vertex.normal.y;
            f32 nz = vertex.normal.z;
            const f32 length = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (length > 0) {
                nx /= length;
                ny /= length;
                nz /= length;
            } else {
                ++out.flatNormals;
            }
            out.normals.push_back(nx);
            out.normals.push_back(ny);
            out.normals.push_back(nz);
        }
        if (out.hasUvs) {
            out.uvs.push_back(vertex.uv.x);
            out.uvs.push_back(vertex.uv.y);
        }
    }

    // the records wind clockwise seen from outside and glTF reads counter
    // clockwise as the front, so the last two corners swap places
    out.indices.reserve(mesh.indices.size());
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        out.indices.push_back(mesh.indices[i]);
        out.indices.push_back(mesh.indices[i + 2]);
        out.indices.push_back(mesh.indices[i + 1]);
    }
    return out;
}

/// The picture of one texture entry as a PNG file, or nothing with a reason.
Result<Bytes> encodeTexture(const GltfTexture& texture)
{
    if (!texture.image || texture.image->levels.empty()) {
        return Error("the picture holds no level");
    }
    if (texture.image->cubeMap) {
        return Error("a cube map has no place in a glTF material");
    }
    const image::MipLevel* level = texture.image->level(0, 0);
    if (level == nullptr) {
        return Error("the picture holds no base level");
    }
    const Result<Bytes> rgba = image::toRgba8(*texture.image, 0, 0);
    if (!rgba) {
        return rgba.error();
    }
    return image::encodePng(level->width, level->height, ByteSpan(*rgba));
}

Status writeFile(const std::filesystem::path& path, ByteSpan data, const GltfOptions& options, GltfOutput& output)
{
    if (!options.overwrite && std::filesystem::exists(path)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(path));
        return {};
    }
    if (!path.parent_path().empty()) {
        if (const Status status = file::ensureDirectory(path.parent_path()); !status) {
            return status;
        }
    }
    if (const Status status = file::writeAll(path, data); !status) {
        return status;
    }
    output.files.push_back(path);
    output.bytes += data.size();
    return {};
}

Bytes packGlb(const std::string& json, const Bytes& binary)
{
    const size_t jsonPad = (4 - json.size() % 4) % 4;
    const size_t binPad = (4 - binary.size() % 4) % 4;
    const size_t jsonLength = json.size() + jsonPad;
    const size_t binLength = binary.empty() ? 0 : binary.size() + binPad;
    const size_t total = 12 + 8 + jsonLength + (binary.empty() ? 0 : 8 + binLength);

    Bytes out;
    out.reserve(total);
    appendU32(out, kGlbMagic);
    appendU32(out, kGlbVersion);
    appendU32(out, static_cast<u32>(total));
    appendU32(out, static_cast<u32>(jsonLength));
    appendU32(out, kGlbJsonChunk);
    out.insert(out.end(), json.begin(), json.end());
    out.insert(out.end(), jsonPad, static_cast<u8>(' ')); // the JSON chunk pads with spaces
    if (!binary.empty()) {
        appendU32(out, static_cast<u32>(binLength));
        appendU32(out, kGlbBinChunk);
        out.insert(out.end(), binary.begin(), binary.end());
        out.insert(out.end(), binPad, static_cast<u8>(0));
    }
    return out;
}

} // namespace

Result<GltfOutput> writeGltf(const GltfScene& scene, const std::filesystem::path& outputPath,
                             const GltfOptions& options)
{
    GltfOutput output;
    const std::string stem = options.baseName.empty() ? file::toUtf8(outputPath.stem()) : options.baseName;
    const std::filesystem::path directory = outputPath.parent_path();

    Buffer buffer;
    json::Value meshes = json::Value::array();
    json::Value nodes = json::Value::array();
    json::Value children = json::Value::array();

    for (const GltfPart& part : scene.parts) {
        json::Value node = json::Value::object();
        node.set("name", part.name);
        if (!part.mesh.vertices.empty() && part.mesh.indices.size() >= 3) {
            const Primitive primitive = convert(part.mesh);
            const int positionView = buffer.addView(spanOf(primitive.positions), kArrayBuffer);
            const int position = buffer.addAccessor(positionView, kFloat, "VEC3", part.mesh.vertices.size());
            buffer.setBounds(position, primitive.min, primitive.max);

            if (primitive.flatNormals > 0) {
                output.warnings.push_back(std::to_string(primitive.flatNormals) + " normals of the slot " + part.name +
                                          " have no length and stay as they are");
            }
            json::Value attributes = json::Value::object();
            attributes.set("POSITION", position);
            if (primitive.hasNormals) {
                const int view = buffer.addView(spanOf(primitive.normals), kArrayBuffer);
                attributes.set("NORMAL", buffer.addAccessor(view, kFloat, "VEC3", part.mesh.vertices.size()));
            }
            if (primitive.hasUvs) {
                const int view = buffer.addView(spanOf(primitive.uvs), kArrayBuffer);
                attributes.set("TEXCOORD_0", buffer.addAccessor(view, kFloat, "VEC2", part.mesh.vertices.size()));
            }

            // the narrow form wherever the vertex count lets it, which is all
            // but a handful of the meshes of the game
            int indices = -1;
            if (part.mesh.vertices.size() <= kShortIndexLimit) {
                std::vector<u16> narrow(primitive.indices.size());
                for (size_t i = 0; i < primitive.indices.size(); ++i) {
                    narrow[i] = static_cast<u16>(primitive.indices[i]);
                }
                const int view =
                    buffer.addView(ByteSpan(reinterpret_cast<const u8*>(narrow.data()), narrow.size() * sizeof(u16)),
                                   kElementArrayBuffer);
                indices = buffer.addAccessor(view, kUnsignedShort, "SCALAR", narrow.size());
            } else {
                const int view = buffer.addView(ByteSpan(reinterpret_cast<const u8*>(primitive.indices.data()),
                                                         primitive.indices.size() * sizeof(u32)),
                                                kElementArrayBuffer);
                indices = buffer.addAccessor(view, kUnsignedInt, "SCALAR", primitive.indices.size());
            }

            json::Value drawn = json::Value::object();
            drawn.set("attributes", std::move(attributes));
            drawn.set("indices", indices);
            if (part.material >= 0 && static_cast<size_t>(part.material) < scene.materials.size()) {
                drawn.set("material", part.material);
            }
            json::Value mesh = json::Value::object();
            mesh.set("name", part.name);
            mesh.set("primitives", json::Value(json::Value::Array{std::move(drawn)}));
            meshes.push(std::move(mesh));
            node.set("mesh", static_cast<int>(meshes.size()) - 1);
        } else {
            output.warnings.push_back("no geometry in the slot " + part.name);
        }
        nodes.push(std::move(node));
        children.push(static_cast<int>(nodes.size()) - 1);
    }

    // the root every slot hangs under, so a viewer opens one object named
    // after the record rather than a heap of loose parts
    json::Value root = json::Value::object();
    root.set("name", scene.name);
    if (children.size() > 0) {
        root.set("children", std::move(children));
    }
    nodes.push(std::move(root));
    const int rootIndex = static_cast<int>(nodes.size()) - 1;

    json::Value images = json::Value::array();
    json::Value textures = json::Value::array();
    std::vector<int> textureIndex(scene.textures.size(), -1);
    for (size_t i = 0; i < scene.textures.size(); ++i) {
        const GltfTexture& texture = scene.textures[i];
        if (!image::pngWriterAvailable()) {
            output.warnings.push_back("this build carries no PNG writer, so the pictures stay out of the document");
            break;
        }
        // named after the record, the way every other file of a run is, so
        // that the models of one pack share one copy of a picture they all use
        const std::string fileName =
            file::safeFileName(texture.chunk.empty() ? stem + "_" + texture.name : texture.chunk) + ".png";
        const std::filesystem::path file = directory / file::fromUtf8(fileName);
        json::Value entry = json::Value::object();
        // a picture file already there is left alone: what it holds follows
        // from the chunk that names it, so encoding it again would only cost
        // time, and a pack names the same picture over and over
        if (!options.embedTextures && std::filesystem::exists(file)) {
            entry.set("uri", percentEncode(fileName));
        } else {
            const Result<Bytes> png = encodeTexture(texture);
            if (!png) {
                output.warnings.push_back("no picture for " + (texture.chunk.empty() ? texture.name : texture.chunk) +
                                          ": " + png.error().message);
                continue;
            }
            if (!options.embedTextures) {
                if (const Status status = writeFile(file, ByteSpan(*png), options, output); !status) {
                    return status.error();
                }
                entry.set("uri", percentEncode(fileName));
            } else if (options.binary) {
                entry.set("bufferView", buffer.addView(ByteSpan(*png), 0));
                entry.set("mimeType", "image/png");
            } else {
                entry.set("uri", "data:image/png;base64," + base64(ByteSpan(*png)));
            }
        }
        entry.set("name", texture.name);
        images.push(std::move(entry));
        json::Value handle = json::Value::object();
        handle.set("source", static_cast<int>(images.size()) - 1);
        textures.push(std::move(handle));
        textureIndex[i] = static_cast<int>(textures.size()) - 1;
    }

    const auto known = [&textureIndex](int slot) {
        return slot >= 0 && static_cast<size_t>(slot) < textureIndex.size() &&
               textureIndex[static_cast<size_t>(slot)] >= 0;
    };
    const auto reference = [&textureIndex](int slot) {
        json::Value value = json::Value::object();
        value.set("index", textureIndex[static_cast<size_t>(slot)]);
        return value;
    };
    json::Value materials = json::Value::array();
    for (const GltfMaterial& material : scene.materials) {
        json::Value pbr = json::Value::object();
        if (known(material.baseColorTexture)) {
            pbr.set("baseColorTexture", reference(material.baseColorTexture));
        }
        // the shading numbers of the records mean nothing established, so the
        // document asks for a plain diffuse surface: no metal, no gloss
        pbr.set("metallicFactor", 0);
        pbr.set("roughnessFactor", 1);
        json::Value entry = json::Value::object();
        entry.set("name", material.name);
        entry.set("pbrMetallicRoughness", std::move(pbr));
        if (known(material.normalTexture)) {
            entry.set("normalTexture", reference(material.normalTexture));
        }
        if (material.alphaMode != GltfAlphaMode::Opaque) {
            entry.set("alphaMode", alphaModeName(material.alphaMode));
        }
        if (material.alphaMode == GltfAlphaMode::Mask) {
            entry.set("alphaCutoff", material.alphaCutoff);
        }
        entry.set("doubleSided", material.doubleSided);
        materials.push(std::move(entry));
    }

    buffer.pad();
    json::Value asset = json::Value::object();
    asset.set("version", "2.0");
    asset.set("generator", std::string(kProductName) + " " + kVersionString);

    json::Value document = json::Value::object();
    document.set("asset", std::move(asset));
    document.set("scene", 0);
    json::Value sceneEntry = json::Value::object();
    sceneEntry.set("name", scene.name);
    sceneEntry.set("nodes", json::Value(json::Value::Array{rootIndex}));
    document.set("scenes", json::Value(json::Value::Array{std::move(sceneEntry)}));
    document.set("nodes", std::move(nodes));
    if (meshes.size() > 0) {
        document.set("meshes", std::move(meshes));
    }
    if (materials.size() > 0) {
        document.set("materials", std::move(materials));
    }
    if (images.size() > 0) {
        document.set("images", std::move(images));
        document.set("textures", std::move(textures));
    }

    const std::string binaryName = file::safeFileName(stem) + ".bin";
    if (!buffer.empty()) {
        json::Value entry = json::Value::object();
        if (!options.binary) {
            entry.set("uri", percentEncode(binaryName));
        }
        entry.set("byteLength", buffer.bytes().size());
        document.set("buffers", json::Value(json::Value::Array{std::move(entry)}));
        document.set("bufferViews", buffer.takeViews());
        document.set("accessors", buffer.takeAccessors());
    }

    if (options.binary) {
        const Bytes glb = packGlb(json::stringify(document, false), buffer.bytes());
        if (const Status status = writeFile(outputPath, ByteSpan(glb), options, output); !status) {
            return status.error();
        }
        return output;
    }

    const std::string text = json::stringify(document, true);
    if (const Status status =
            writeFile(outputPath, ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size()), options, output);
        !status) {
        return status.error();
    }
    if (!buffer.empty()) {
        if (const Status status =
                writeFile(directory / file::fromUtf8(binaryName), ByteSpan(buffer.bytes()), options, output);
            !status) {
            return status.error();
        }
    }
    return output;
}

} // namespace th::exporter
