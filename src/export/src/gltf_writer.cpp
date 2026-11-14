#include "texture_file.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/version.hpp>
#include <th/export/gltf_writer.hpp>
#include <th/image/png.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <set>
#include <utility>

namespace th::exporter {

namespace {

// glTF 2.0 constants: component types, buffer view targets and the GLB header.
constexpr u32 kUnsignedByte = 5121;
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
/// Joint index the u8 form of JOINTS_0 still holds.
constexpr size_t kByteJointLimit = 256;
/// Influences one JOINTS_n/WEIGHTS_n pair carries, and the most a vertex of
/// the records holds: three bone columns, two stored weights and the third
/// weight made up to one.
constexpr size_t kInfluences = 4;

/// A rest matrix whose rows stray further than this from unit length carries
/// a scale; one whose rows are less orthogonal than this is no rotation at all.
constexpr f64 kScaleTolerance = 1e-4;
constexpr f64 kOrthogonalTolerance = 1e-3;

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
    [[nodiscard]] int addView(ByteSpan data, u32 target, size_t byteStride = 0)
    {
        pad();
        json::Value view = json::Value::object();
        view.set("buffer", 0);
        view.set("byteOffset", m_data.size());
        view.set("byteLength", data.size());
        if (byteStride != 0) {
            view.set("byteStride", byteStride);
        }
        if (target != 0) {
            view.set("target", target);
        }
        m_data.insert(m_data.end(), data.begin(), data.end());
        m_views.push(std::move(view));
        return static_cast<int>(m_views.size()) - 1;
    }

    [[nodiscard]] int addAccessor(int view, u32 componentType, const char* type, size_t count, bool normalized = false)
    {
        json::Value accessor = json::Value::object();
        accessor.set("bufferView", view);
        accessor.set("componentType", componentType);
        if (normalized) {
            accessor.set("normalized", true);
        }
        accessor.set("count", count);
        accessor.set("type", type);
        m_accessors.push(std::move(accessor));
        return static_cast<int>(m_accessors.size()) - 1;
    }

    /// One view and one accessor over a float array.
    [[nodiscard]] int addFloats(const std::vector<f32>& values, const char* type, size_t count, u32 target)
    {
        const int view =
            addView(ByteSpan(reinterpret_cast<const u8*>(values.data()), values.size() * sizeof(f32)), target);
        return addAccessor(view, kFloat, type, count);
    }

    /// POSITION is the one accessor glTF asks the bounds of, and a viewer
    /// frames a model by them.
    void setBounds(int accessor, const Vec3& min, const Vec3& max)
    {
        json::Value& value = m_accessors.asArray()[static_cast<size_t>(accessor)];
        value.set("min", json::Value(json::Value::Array{min.x, min.y, min.z}));
        value.set("max", json::Value(json::Value::Array{max.x, max.y, max.z}));
    }

    /// The input of an animation sampler carries its bounds as well, so a
    /// viewer knows how long a clip runs without reading the buffer.
    void setBounds(int accessor, f32 min, f32 max)
    {
        json::Value& value = m_accessors.asArray()[static_cast<size_t>(accessor)];
        value.set("min", json::Value(json::Value::Array{min}));
        value.set("max", json::Value(json::Value::Array{max}));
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

/// An attribute of the tool's own, its name starting with an underscore, as
/// one float per vertex. A reader that finds an integer accessor under such a
/// name may make an integer attribute of it and then refuse the normalised
/// values it is handed, the whole file with them; floats it takes as they are.
void setToolAttribute(json::Value& attributes, const std::string& name, Buffer& buffer, const std::vector<f32>& values)
{
    attributes.set(name, buffer.addFloats(values, "SCALAR", values.size(), kArrayBuffer));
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
/// they lie, the triangles back to front.
struct Primitive
{
    std::vector<f32> positions;
    std::vector<f32> normals;
    std::vector<f32> uvs;
    std::vector<u8> colors; // red, green, blue, alpha per vertex
    std::vector<u32> indices;
    Vec3 min;
    Vec3 max;
    bool hasNormals = false;
    bool hasUvs = false;
    bool hasColors = false;
    size_t flatNormals = 0; // normals of no length, which cannot be turned into a direction
};

Primitive convert(const geometry::Mesh& mesh)
{
    Primitive out;
    const size_t count = mesh.vertices.size();
    out.hasNormals = carries(mesh, geometry::AttributeUsage::Normal);
    out.hasUvs = carries(mesh, geometry::AttributeUsage::TexCoord);
    // only a declared colour element: a mesh built in memory reads white and
    // has nothing to say
    out.hasColors = mesh.hasVertexColors();
    out.positions.reserve(count * 3);
    out.normals.reserve(out.hasNormals ? count * 3 : 0);
    out.uvs.reserve(out.hasUvs ? count * 2 : 0);
    out.colors.reserve(out.hasColors ? count * 4 : 0);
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
        if (out.hasColors) {
            // the word holds the file bytes blue, green, red, alpha
            out.colors.push_back(static_cast<u8>((vertex.color >> 16) & 0xFFu));
            out.colors.push_back(static_cast<u8>((vertex.color >> 8) & 0xFFu));
            out.colors.push_back(static_cast<u8>(vertex.color & 0xFFu));
            out.colors.push_back(static_cast<u8>((vertex.color >> 24) & 0xFFu));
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

/// One byte of every vertex colour over 255, the value a program reads: 0
/// red, 1 green, 2 blue, 3 alpha.
std::vector<f32> channelOver255(const std::vector<u8>& rgba, size_t channel)
{
    std::vector<f32> out(rgba.size() / 4);
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<f32>(rgba[i * 4 + channel]) / 255.0f;
    }
    return out;
}

/// The colour element of a slot by what the program of its material makes of
/// each byte: COLOR_0 holds what the program multiplies into the surface, the
/// alpha with it where the alpha reaches the pixel and the red as a grey where
/// the red alone is the light, and is left out where the program reads no
/// colour; a byte the program reads as a weight goes out as a float attribute
/// of its own; an alpha left out of COLOR_0 and of the weights travels as
/// _VERTEX_ALPHA where it is not opaque. A slot without a material keeps the
/// bytes as stored and the alpha apart.
void setColorAttributes(json::Value& attributes, const Primitive& primitive, const GltfMaterial* material,
                        Buffer& buffer)
{
    const size_t count = primitive.colors.size() / 4;
    std::vector<u8> rgba = primitive.colors;
    if (material != nullptr && material->vertexLight) {
        for (size_t i = 0; i < count; ++i) {
            rgba[i * 4 + 1] = rgba[i * 4];
            rgba[i * 4 + 2] = rgba[i * 4];
        }
    }
    const bool alphaInColour = material != nullptr && material->vertexAlpha;
    if (material == nullptr || material->vertexColor) {
        // a vertex attribute element starts on four bytes, so three colour
        // bytes are read through a stride over all four
        const int view = buffer.addView(ByteSpan(rgba.data(), rgba.size()), kArrayBuffer, alphaInColour ? 0 : 4);
        attributes.set("COLOR_0",
                       buffer.addAccessor(view, kUnsignedByte, alphaInColour ? "VEC4" : "VEC3", count, true));
    }
    bool alphaIsWeight = false;
    if (material != nullptr) {
        for (const GltfVertexWeight& weight : material->vertexWeights) {
            setToolAttribute(attributes, weight.attribute, buffer, channelOver255(primitive.colors, weight.byte));
            alphaIsWeight = alphaIsWeight || weight.byte == 3;
        }
    }
    bool opaque = true;
    for (size_t i = 0; i < count; ++i) {
        opaque = opaque && primitive.colors[i * 4 + 3] == 255;
    }
    if (!alphaInColour && !alphaIsWeight && !opaque) {
        setToolAttribute(attributes, "_VERTEX_ALPHA", buffer, channelOver255(primitive.colors, 3));
    }
}

/// The asset block of a document: the version of glTF and the tool that wrote it.
json::Value assetJson()
{
    json::Value asset = json::Value::object();
    asset.set("version", "2.0");
    asset.set("generator", std::string(kProductName) + " " + kVersionString);
    return asset;
}

/// The extras of a slot set on the object it goes out as, when it has any.
void setExtras(json::Value& target, const json::Value& extras)
{
    if (extras.isObject() && extras.size() > 0) {
        target.set("extras", extras);
    }
}

/// The triangles of a primitive as an index accessor: the narrow form wherever
/// the vertex count lets it, which is all but a handful of the meshes of the
/// game.
int addIndices(Buffer& buffer, const std::vector<u32>& indices, size_t vertexCount)
{
    if (vertexCount <= kShortIndexLimit) {
        std::vector<u16> narrow(indices.size());
        for (size_t i = 0; i < indices.size(); ++i) {
            narrow[i] = static_cast<u16>(indices[i]);
        }
        const int view = buffer.addView(
            ByteSpan(reinterpret_cast<const u8*>(narrow.data()), narrow.size() * sizeof(u16)), kElementArrayBuffer);
        return buffer.addAccessor(view, kUnsignedShort, "SCALAR", narrow.size());
    }
    const int view = buffer.addView(ByteSpan(reinterpret_cast<const u8*>(indices.data()), indices.size() * sizeof(u32)),
                                    kElementArrayBuffer);
    return buffer.addAccessor(view, kUnsignedInt, "SCALAR", indices.size());
}

/// The influences of every vertex laid out for JOINTS_0 and WEIGHTS_0: the
/// palette entries a vertex names with their weights, a bone named twice
/// merged into one entry, the rest of the four slots left at joint 0 with no
/// weight. The weights go out as they are: the loader made the last one up to
/// one already, and a renormalisation would only move them off the game.
struct Influences
{
    std::vector<u16> joints;
    std::vector<f32> weights;
    size_t dropped = 0; // influences naming an entry the palette does not hold
};

Influences gatherInfluences(const geometry::Mesh& mesh, size_t paletteSize)
{
    Influences out;
    out.joints.reserve(mesh.vertices.size() * kInfluences);
    out.weights.reserve(mesh.vertices.size() * kInfluences);
    for (const geometry::Vertex& vertex : mesh.vertices) {
        std::array<std::pair<u16, f32>, kInfluences> slots{};
        size_t used = 0;
        for (size_t k = 0; k < kInfluences; ++k) {
            const f32 weight = vertex.boneWeight[k];
            if (weight <= 0) {
                continue;
            }
            if (vertex.boneIndex[k] >= paletteSize) {
                ++out.dropped;
                continue;
            }
            const auto joint = static_cast<u16>(vertex.boneIndex[k]);
            bool merged = false;
            for (size_t j = 0; j < used; ++j) {
                if (slots[j].first == joint) {
                    slots[j].second += weight;
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                slots[used++] = {joint, weight};
            }
        }
        for (const auto& [joint, weight] : slots) {
            out.joints.push_back(joint);
            out.weights.push_back(weight);
        }
    }
    return out;
}

/// The rest matrix of a bone taken apart into what a glTF node holds. The
/// matrix is stored for row vectors, so row i of its upper 3x3 is the scaled
/// image of axis i: the scale is the length of the row and the rotation is
/// what is left once the rows are unit long.
struct Trs
{
    Vec3 translation;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};
    bool scaled = false;   // some row was not unit long
    bool skewed = false;   // the rows are not orthogonal: no rotation at all
    bool mirrored = false; // the rows make a left handed triple
};

/// Quaternion of a rotation matrix given in row-vector form: the same formula
/// as for a column matrix with the off-diagonal terms swapped, since the two
/// forms are transposes of one another.
Quat quaternionOf(const f64 n[3][3])
{
    f64 x = 0;
    f64 y = 0;
    f64 z = 0;
    f64 w = 1;
    const f64 trace = n[0][0] + n[1][1] + n[2][2];
    if (trace > 0) {
        const f64 s = std::sqrt(trace + 1.0) * 2.0; // 4w
        w = s / 4.0;
        x = (n[1][2] - n[2][1]) / s;
        y = (n[2][0] - n[0][2]) / s;
        z = (n[0][1] - n[1][0]) / s;
    } else if (n[0][0] > n[1][1] && n[0][0] > n[2][2]) {
        const f64 s = std::sqrt(1.0 + n[0][0] - n[1][1] - n[2][2]) * 2.0; // 4x
        x = s / 4.0;
        w = (n[1][2] - n[2][1]) / s;
        y = (n[0][1] + n[1][0]) / s;
        z = (n[0][2] + n[2][0]) / s;
    } else if (n[1][1] > n[2][2]) {
        const f64 s = std::sqrt(1.0 + n[1][1] - n[0][0] - n[2][2]) * 2.0; // 4y
        y = s / 4.0;
        w = (n[2][0] - n[0][2]) / s;
        x = (n[0][1] + n[1][0]) / s;
        z = (n[1][2] + n[2][1]) / s;
    } else {
        const f64 s = std::sqrt(1.0 + n[2][2] - n[0][0] - n[1][1]) * 2.0; // 4z
        z = s / 4.0;
        w = (n[0][1] - n[1][0]) / s;
        x = (n[0][2] + n[2][0]) / s;
        y = (n[1][2] + n[2][1]) / s;
    }
    const f64 length = std::sqrt(x * x + y * y + z * z + w * w);
    if (length > 0) {
        x /= length;
        y /= length;
        z /= length;
        w /= length;
    }
    return Quat{static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z), static_cast<f32>(w)};
}

Trs decompose(const Mat4& m)
{
    Trs out;
    out.translation = Vec3{m.at(3, 0), m.at(3, 1), m.at(3, 2)};
    f64 n[3][3];
    f64 scale[3];
    for (int row = 0; row < 3; ++row) {
        const f64 a = m.at(row, 0);
        const f64 b = m.at(row, 1);
        const f64 c = m.at(row, 2);
        scale[row] = std::sqrt(a * a + b * b + c * c);
        if (scale[row] <= 0) {
            out.skewed = true;
            n[row][0] = row == 0 ? 1.0 : 0.0;
            n[row][1] = row == 1 ? 1.0 : 0.0;
            n[row][2] = row == 2 ? 1.0 : 0.0;
            continue;
        }
        n[row][0] = a / scale[row];
        n[row][1] = b / scale[row];
        n[row][2] = c / scale[row];
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = i + 1; j < 3; ++j) {
            const f64 dot = n[i][0] * n[j][0] + n[i][1] * n[j][1] + n[i][2] * n[j][2];
            out.skewed = out.skewed || std::abs(dot) > kOrthogonalTolerance;
        }
    }
    const f64 det = n[0][0] * (n[1][1] * n[2][2] - n[1][2] * n[2][1]) -
                    n[0][1] * (n[1][0] * n[2][2] - n[1][2] * n[2][0]) +
                    n[0][2] * (n[1][0] * n[2][1] - n[1][1] * n[2][0]);
    if (det < 0) {
        // a left handed triple: one axis is turned around, which a negative
        // scale on that axis says
        out.mirrored = true;
        for (f64& value : n[2]) {
            value = -value;
        }
        scale[2] = -scale[2];
    }
    for (int i = 0; i < 3; ++i) {
        out.scaled = out.scaled || std::abs(scale[i] - 1.0) > kScaleTolerance;
    }
    out.scale = Vec3{static_cast<f32>(scale[0]), static_cast<f32>(scale[1]), static_cast<f32>(scale[2])};
    out.rotation = quaternionOf(n);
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

/// The nodes of a document before they become JSON: the slots that stand on
/// their own first, then the bones, then the root, and the instances of a
/// scene of several models behind it. A slot written as a primitive of a
/// group takes no node of its own and answers -1.
struct NodeTable
{
    std::vector<int> partNode; // one entry per part, -1 for a grouped one
    size_t parts = 0;          // of those, the ones that became a node
    size_t bones = 0;
    size_t instances = 0;

    [[nodiscard]] int part(size_t index) const { return partNode[index]; }
    [[nodiscard]] int bone(size_t index) const { return static_cast<int>(parts + index); }
    [[nodiscard]] int root() const { return static_cast<int>(parts + bones); }
    [[nodiscard]] int instance(size_t index) const { return static_cast<int>(parts + bones + 1 + index); }
    [[nodiscard]] size_t count() const { return parts + bones + 1 + instances; }
};

/// Turns q onto the hemisphere of the previous key, so that an interpolating
/// viewer takes the short arc between them. The records hold antipodal pairs
/// on 8 730 neighbouring frames of the game; both spell the same rotation.
Quat sameHemisphere(const Quat& previous, Quat q)
{
    const f32 dot = previous.x * q.x + previous.y * q.y + previous.z * q.z + previous.w * q.w;
    if (dot < 0) {
        q = Quat{-q.x, -q.y, -q.z, -q.w};
    }
    return q;
}

/// The clips of the scene as animations: one per clip, a rotation channel per
/// track on the frame grid of the record and a translation channel per track
/// holding position keys. Tracks naming no bone of the skeleton are counted
/// into a warning, the way the game ignores them.
json::Value writeAnimations(const GltfScene& scene, const NodeTable& table, Buffer& buffer,
                            std::vector<std::string>& warnings)
{
    json::Value animations = json::Value::array();
    for (const geometry::Animation& clip : scene.animations) {
        const std::vector<int> boneOf = geometry::bind(clip, scene.skeleton);
        json::Value channels = json::Value::array();
        json::Value samplers = json::Value::array();
        std::set<std::pair<int, std::string>> targeted;
        size_t unbound = 0;
        size_t repeated = 0;
        size_t frozen = 0;

        const auto addChannel = [&](int node, const char* path, const std::vector<f32>& times,
                                    const std::vector<f32>& values, const char* type) {
            if (!targeted.emplace(node, path).second) {
                ++repeated;
                return;
            }
            const int input = buffer.addFloats(times, "SCALAR", times.size(), 0);
            buffer.setBounds(input, times.front(), times.back());
            const int output = buffer.addFloats(values, type, times.size(), 0);
            json::Value sampler = json::Value::object();
            sampler.set("input", input);
            sampler.set("output", output);
            sampler.set("interpolation", "LINEAR");
            samplers.push(std::move(sampler));
            json::Value target = json::Value::object();
            target.set("node", node);
            target.set("path", path);
            json::Value channel = json::Value::object();
            channel.set("sampler", static_cast<int>(samplers.size()) - 1);
            channel.set("target", std::move(target));
            channels.push(std::move(channel));
        };

        for (size_t t = 0; t < clip.tracks.size(); ++t) {
            const geometry::BoneTrack& track = clip.tracks[t];
            const int bone = t < boneOf.size() ? boneOf[t] : -1;
            if (bone < 0) {
                ++unbound;
                continue;
            }
            const int node = table.bone(static_cast<size_t>(bone));

            if (!track.rotations.empty()) {
                // frames sit on the fps grid of the record; the track scale
                // stands in only where the record stores no fps, as the game
                // samples them
                const f64 rate = clip.fps ? static_cast<f64>(*clip.fps) : static_cast<f64>(track.framesPerUs) * 1e6;
                if (track.rotations.size() == 1 || rate > 0) {
                    std::vector<f32> times;
                    std::vector<f32> values;
                    times.reserve(track.rotations.size());
                    values.reserve(track.rotations.size() * 4);
                    Quat previous{0, 0, 0, 1};
                    for (size_t i = 0; i < track.rotations.size(); ++i) {
                        times.push_back(track.rotations.size() == 1 ? 0.0f
                                                                    : static_cast<f32>(static_cast<f64>(i) / rate));
                        const Quat q = i == 0 ? track.rotations[i] : sameHemisphere(previous, track.rotations[i]);
                        values.push_back(q.x);
                        values.push_back(q.y);
                        values.push_back(q.z);
                        values.push_back(q.w);
                        previous = q;
                    }
                    addChannel(node, "rotation", times, values, "VEC4");
                } else {
                    ++frozen;
                }
            }

            if (!track.positions.empty()) {
                // keys at their own times; a key at the time of the one before
                // it replaces that one, since the input has to climb strictly
                std::vector<f32> times;
                std::vector<f32> values;
                for (const geometry::PositionKey& key : track.positions) {
                    const auto time = static_cast<f32>(static_cast<f64>(key.timeUs) / 1e6);
                    if (!times.empty() && time <= times.back()) {
                        values.resize(values.size() - 3);
                    } else {
                        times.push_back(time);
                    }
                    values.push_back(key.value.x);
                    values.push_back(key.value.y);
                    values.push_back(key.value.z);
                }
                addChannel(node, "translation", times, values, "VEC3");
            }
        }

        const std::string label = clip.name.empty() ? clip.chunk : clip.name;
        if (unbound > 0) {
            warnings.push_back(std::to_string(unbound) + " tracks of the clip " + label +
                               " name no bone of the skeleton and stay out");
        }
        if (repeated > 0) {
            warnings.push_back(std::to_string(repeated) + " tracks of the clip " + label +
                               " drive a bone another track already drives and stay out");
        }
        if (frozen > 0) {
            warnings.push_back(std::to_string(frozen) + " rotation tracks of the clip " + label +
                               " carry frames but no rate and stay out");
        }
        if (channels.size() == 0) {
            warnings.push_back("the clip " + label + " drives no bone of the skeleton and is left out");
            continue;
        }
        json::Value animation = json::Value::object();
        animation.set("name", label);
        animation.set("channels", std::move(channels));
        animation.set("samplers", std::move(samplers));
        animations.push(std::move(animation));
    }
    return animations;
}

} // namespace

Result<GltfOutput> writeGltf(const GltfScene& scene, const std::filesystem::path& outputPath,
                             const GltfOptions& options)
{
    GltfOutput output;
    const std::string stem = options.baseName.empty() ? file::toUtf8(outputPath.stem()) : options.baseName;
    const std::filesystem::path directory = outputPath.parent_path();

    // which group holds which part; a part of a group is a primitive of the
    // mesh of that group rather than a node of its own
    std::vector<int> groupOf(scene.parts.size(), -1);
    for (size_t g = 0; g < scene.groups.size(); ++g) {
        for (const int part : scene.groups[g].parts) {
            if (part >= 0 && static_cast<size_t>(part) < groupOf.size()) {
                groupOf[static_cast<size_t>(part)] = static_cast<int>(g);
            }
        }
    }

    NodeTable table;
    table.partNode.resize(scene.parts.size(), -1);
    for (size_t p = 0; p < scene.parts.size(); ++p) {
        if (groupOf[p] < 0) {
            table.partNode[p] = static_cast<int>(table.parts++);
        }
    }
    table.bones = scene.skeleton.bones.size();
    table.instances = scene.instances.size();
    std::vector<json::Value> nodes(table.count());
    std::vector<json::Value> childrenOf(table.count());
    for (json::Value& children : childrenOf) {
        children = json::Value::array();
    }
    const auto hang = [&](int parent, int child) { childrenOf[static_cast<size_t>(parent)].push(child); };

    // every bone a node with the rest transform taken apart; the roots of the
    // skeleton hang under the root of the model
    size_t scaledBones = 0;
    size_t skewedBones = 0;
    for (size_t b = 0; b < scene.skeleton.bones.size(); ++b) {
        const geometry::Bone& bone = scene.skeleton.bones[b];
        const Trs trs = decompose(bone.localRest);
        json::Value node = json::Value::object();
        node.set("name", bone.name);
        if (trs.translation.x != 0 || trs.translation.y != 0 || trs.translation.z != 0) {
            node.set("translation",
                     json::Value(json::Value::Array{trs.translation.x, trs.translation.y, trs.translation.z}));
        }
        if (trs.rotation.x != 0 || trs.rotation.y != 0 || trs.rotation.z != 0 || trs.rotation.w != 1) {
            node.set("rotation",
                     json::Value(json::Value::Array{trs.rotation.x, trs.rotation.y, trs.rotation.z, trs.rotation.w}));
        }
        if (trs.scaled || trs.mirrored) {
            node.set("scale", json::Value(json::Value::Array{trs.scale.x, trs.scale.y, trs.scale.z}));
            ++scaledBones;
        }
        skewedBones += trs.skewed ? 1 : 0;
        nodes[static_cast<size_t>(table.bone(b))] = std::move(node);
        const bool parentKnown = bone.parent >= 0 && static_cast<size_t>(bone.parent) < b;
        hang(parentKnown ? table.bone(static_cast<size_t>(bone.parent)) : table.root(), table.bone(b));
    }
    if (scaledBones > 0) {
        output.warnings.push_back(std::to_string(scaledBones) +
                                  " bones carry a scale in their rest matrix, which the node keeps and a clip "
                                  "driving the bone drops");
    }
    if (skewedBones > 0) {
        output.warnings.push_back(std::to_string(skewedBones) +
                                  " bones carry a rest matrix that is no rotation, so their node holds the "
                                  "nearest rotation");
    }

    Buffer buffer;
    json::Value meshes = json::Value::array();
    json::Value skins = json::Value::array();
    std::vector<json::Value> groupPrimitives(scene.groups.size());
    for (json::Value& primitives : groupPrimitives) {
        primitives = json::Value::array();
    }
    for (size_t p = 0; p < scene.parts.size(); ++p) {
        const GltfPart& part = scene.parts[p];
        const int group = groupOf[p];
        json::Value node = json::Value::object();
        node.set("name", part.name);
        if (group >= 0 && (!part.joints.empty() || part.bone >= 0)) {
            output.warnings.push_back("the slot " + part.name +
                                      " rides a skeleton and is placed by nodes as well, so it goes out without "
                                      "either");
        }
        const bool skinned = group < 0 && !part.joints.empty() && table.bones > 0;
        const bool rigid = group < 0 && !skinned && part.bone >= 0 && static_cast<size_t>(part.bone) < table.bones;
        if (group < 0 && part.bone >= 0 && !rigid && !skinned) {
            output.warnings.push_back("the slot " + part.name + " names a bone the skeleton does not hold");
        }
        if (group < 0 && !part.joints.empty() && !skinned) {
            output.warnings.push_back("the slot " + part.name + " carries a palette but the scene no skeleton");
        }

        if (!part.mesh.vertices.empty() && part.mesh.indices.size() >= 3) {
            const Primitive primitive = convert(part.mesh);
            const size_t vertexCount = part.mesh.vertices.size();
            const int position = buffer.addFloats(primitive.positions, "VEC3", vertexCount, kArrayBuffer);
            buffer.setBounds(position, primitive.min, primitive.max);

            if (primitive.flatNormals > 0) {
                output.warnings.push_back(std::to_string(primitive.flatNormals) + " normals of the slot " + part.name +
                                          " have no length and stay as they are");
            }
            json::Value attributes = json::Value::object();
            attributes.set("POSITION", position);
            if (primitive.hasNormals) {
                attributes.set("NORMAL", buffer.addFloats(primitive.normals, "VEC3", vertexCount, kArrayBuffer));
            }
            if (primitive.hasUvs) {
                attributes.set("TEXCOORD_0", buffer.addFloats(primitive.uvs, "VEC2", vertexCount, kArrayBuffer));
            }
            if (primitive.hasColors) {
                const bool known = part.material >= 0 && static_cast<size_t>(part.material) < scene.materials.size();
                setColorAttributes(attributes, primitive,
                                   known ? &scene.materials[static_cast<size_t>(part.material)] : nullptr, buffer);
            }

            if (skinned) {
                const Influences influences = gatherInfluences(part.mesh, part.joints.size());
                if (influences.dropped > 0) {
                    output.warnings.push_back(std::to_string(influences.dropped) + " influences of the slot " +
                                              part.name + " name no entry of the palette and stay out");
                }
                int joints = -1;
                if (part.joints.size() <= kByteJointLimit) {
                    std::vector<u8> narrow(influences.joints.size());
                    for (size_t i = 0; i < narrow.size(); ++i) {
                        narrow[i] = static_cast<u8>(influences.joints[i]);
                    }
                    const int view = buffer.addView(ByteSpan(narrow.data(), narrow.size()), kArrayBuffer);
                    joints = buffer.addAccessor(view, kUnsignedByte, "VEC4", vertexCount);
                } else {
                    const int view = buffer.addView(ByteSpan(reinterpret_cast<const u8*>(influences.joints.data()),
                                                             influences.joints.size() * sizeof(u16)),
                                                    kArrayBuffer);
                    joints = buffer.addAccessor(view, kUnsignedShort, "VEC4", vertexCount);
                }
                attributes.set("JOINTS_0", joints);
                attributes.set("WEIGHTS_0", buffer.addFloats(influences.weights, "VEC4", vertexCount, kArrayBuffer));

                // the skin over the palette of this slot: the bind matrices are
                // per slot in the records, so two slots never share one
                json::Value jointNodes = json::Value::array();
                std::vector<f32> bind;
                bind.reserve(part.joints.size() * 16);
                size_t loose = 0;
                for (size_t i = 0; i < part.joints.size(); ++i) {
                    const int bone = part.joints[i];
                    const bool known = bone >= 0 && static_cast<size_t>(bone) < table.bones;
                    loose += known ? 0 : 1;
                    jointNodes.push(known ? table.bone(static_cast<size_t>(bone)) : table.root());
                    // sixteen floats as stored: the row-major array of a row
                    // vector matrix is the column-major array of its transpose
                    const Mat4 matrix = i < part.inverseBind.size() ? part.inverseBind[i] : Mat4{};
                    bind.insert(bind.end(), std::begin(matrix.m), std::end(matrix.m));
                }
                if (loose > 0) {
                    output.warnings.push_back(std::to_string(loose) + " palette entries of the slot " + part.name +
                                              " name no bone of the skeleton and ride the root");
                }
                json::Value skin = json::Value::object();
                skin.set("name", part.name);
                skin.set("inverseBindMatrices", buffer.addFloats(bind, "MAT4", part.joints.size(), 0));
                skin.set("skeleton", table.root());
                skin.set("joints", std::move(jointNodes));
                skins.push(std::move(skin));
                node.set("skin", static_cast<int>(skins.size()) - 1);
            }

            json::Value drawn = json::Value::object();
            drawn.set("attributes", std::move(attributes));
            drawn.set("indices", addIndices(buffer, primitive.indices, vertexCount));
            if (part.material >= 0 && static_cast<size_t>(part.material) < scene.materials.size()) {
                drawn.set("material", part.material);
            }
            if (group >= 0) {
                setExtras(drawn, part.extras);
                groupPrimitives[static_cast<size_t>(group)].push(std::move(drawn));
            } else {
                json::Value mesh = json::Value::object();
                mesh.set("name", part.name);
                mesh.set("primitives", json::Value(json::Value::Array{std::move(drawn)}));
                setExtras(mesh, part.extras);
                meshes.push(std::move(mesh));
                node.set("mesh", static_cast<int>(meshes.size()) - 1);
            }
        } else {
            output.warnings.push_back("no geometry in the slot " + part.name);
        }
        if (group >= 0) {
            continue;
        }
        nodes[static_cast<size_t>(table.part(p))] = std::move(node);
        // a rigid slot follows its bone by hanging under it; everything else
        // hangs under the root, a skin ignoring the transform of its own node
        hang(rigid ? table.bone(static_cast<size_t>(part.bone)) : table.root(), table.part(p));
    }

    // one mesh per group, the parts of the group its primitives, and one node
    // per copy over it
    std::vector<int> groupMesh(scene.groups.size(), -1);
    for (size_t g = 0; g < scene.groups.size(); ++g) {
        if (groupPrimitives[g].size() == 0) {
            output.warnings.push_back("no geometry in the group " + scene.groups[g].name);
            continue;
        }
        json::Value mesh = json::Value::object();
        mesh.set("name", scene.groups[g].name);
        mesh.set("primitives", std::move(groupPrimitives[g]));
        meshes.push(std::move(mesh));
        groupMesh[g] = static_cast<int>(meshes.size()) - 1;
    }
    for (size_t i = 0; i < scene.instances.size(); ++i) {
        const GltfInstance& instance = scene.instances[i];
        json::Value node = json::Value::object();
        node.set("name", instance.name);
        // the sixteen floats as stored: the row-major array of a row vector
        // matrix is the column-major array of its transpose, which is the
        // order a glTF node holds
        json::Value::Array matrix;
        matrix.reserve(16);
        for (const f32 value : instance.transform.m) {
            matrix.push_back(value);
        }
        node.set("matrix", json::Value(std::move(matrix)));
        if (instance.group >= 0 && static_cast<size_t>(instance.group) < groupMesh.size() &&
            groupMesh[static_cast<size_t>(instance.group)] >= 0) {
            node.set("mesh", groupMesh[static_cast<size_t>(instance.group)]);
        }
        nodes[static_cast<size_t>(table.instance(i))] = std::move(node);
        const bool hasParent = instance.parent >= 0 && static_cast<size_t>(instance.parent) < i;
        hang(hasParent ? table.instance(static_cast<size_t>(instance.parent)) : table.root(), table.instance(i));
    }

    json::Value animations = json::Value::array();
    if (table.bones > 0) {
        animations = writeAnimations(scene, table, buffer, output.warnings);
    } else if (!scene.animations.empty()) {
        output.warnings.push_back(std::to_string(scene.animations.size()) +
                                  " clips came with a scene that holds no skeleton and stay out");
    }

    // the root every slot and bone hangs under, so a viewer opens one object
    // named after the record rather than a heap of loose parts
    json::Value root = json::Value::object();
    root.set("name", scene.name);
    nodes[static_cast<size_t>(table.root())] = std::move(root);
    json::Value nodeArray = json::Value::array();
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (childrenOf[i].size() > 0) {
            nodes[i].set("children", std::move(childrenOf[i]));
        }
        nodeArray.push(std::move(nodes[i]));
    }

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
        const std::string fileName = textureFileName(texture, stem);
        const std::filesystem::path file = directory / file::fromUtf8(fileName);
        json::Value entry = json::Value::object();
        // a picture file already there is left alone: what it holds follows
        // from the chunk that names it, so encoding it again would only cost
        // time, and a pack names the same picture over and over
        if (!options.embedTextures && !texture.derived && std::filesystem::exists(file)) {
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
    bool specularUsed = false;
    bool unlitUsed = false;
    for (const GltfMaterial& material : scene.materials) {
        json::Value pbr = json::Value::object();
        if (known(material.baseColorTexture)) {
            pbr.set("baseColorTexture", reference(material.baseColorTexture));
        }
        // white is the default of the document, so only a material that
        // carries a colour of its own writes the factor
        if (material.baseColorFactor != std::array<f32, 4>{1.0f, 1.0f, 1.0f, 1.0f}) {
            json::Value factor = json::Value::array();
            for (const f32 component : material.baseColorFactor) {
                factor.push(json::Value(static_cast<double>(component)));
            }
            pbr.set("baseColorFactor", std::move(factor));
        }
        // the highlight of the game is a Phong exponent and a multiplier,
        // which no roughness stands for honestly, so the document asks for a
        // plain diffuse surface and carries the numbers as extras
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
        json::Value extensions = json::Value::object();
        if (known(material.specularColorTexture)) {
            json::Value specular = json::Value::object();
            specular.set("specularColorTexture", reference(material.specularColorTexture));
            extensions.set("KHR_materials_specular", std::move(specular));
            specularUsed = true;
        }
        if (material.unlit) {
            extensions.set("KHR_materials_unlit", json::Value::object());
            unlitUsed = true;
        }
        if (extensions.size() > 0) {
            entry.set("extensions", std::move(extensions));
        }
        if (material.extras.isObject() && material.extras.size() > 0) {
            entry.set("extras", material.extras);
        }
        materials.push(std::move(entry));
    }

    buffer.pad();
    json::Value document = json::Value::object();
    document.set("asset", assetJson());
    setExtras(document, scene.extras);
    json::Value extensionsUsed = json::Value::array();
    if (specularUsed) {
        extensionsUsed.push(json::Value("KHR_materials_specular"));
    }
    if (unlitUsed) {
        extensionsUsed.push(json::Value("KHR_materials_unlit"));
    }
    if (extensionsUsed.size() > 0) {
        document.set("extensionsUsed", std::move(extensionsUsed));
    }
    document.set("scene", 0);
    json::Value sceneEntry = json::Value::object();
    sceneEntry.set("name", scene.name);
    sceneEntry.set("nodes", json::Value(json::Value::Array{table.root()}));
    document.set("scenes", json::Value(json::Value::Array{std::move(sceneEntry)}));
    document.set("nodes", std::move(nodeArray));
    if (meshes.size() > 0) {
        document.set("meshes", std::move(meshes));
    }
    if (skins.size() > 0) {
        document.set("skins", std::move(skins));
    }
    if (animations.size() > 0) {
        document.set("animations", std::move(animations));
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
    if (const Status status = writeFile(outputPath, asBytes(text), options, output); !status) {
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
