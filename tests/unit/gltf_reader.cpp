#include "gltf_reader.hpp"

#include <th/core/file.hpp>

#include <algorithm>
#include <cstring>
#include <set>

namespace thtest {

using namespace th;

namespace {

constexpr u32 kGlbMagic = 0x46546C67;
constexpr u32 kGlbJsonChunk = 0x4E4F534A;
constexpr u32 kGlbBinChunk = 0x004E4942;

u32 readU32(ByteSpan data, size_t at)
{
    return u32(data[at]) | (u32(data[at + 1]) << 8) | (u32(data[at + 2]) << 16) | (u32(data[at + 3]) << 24);
}

int base64Value(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

Bytes fromBase64(std::string_view text)
{
    Bytes out;
    out.reserve(text.size() / 4 * 3);
    u32 block = 0;
    int held = 0;
    for (const char c : text) {
        const int value = base64Value(c);
        if (value < 0) {
            continue;
        }
        block = (block << 6) | static_cast<u32>(value);
        held += 6;
        if (held >= 8) {
            held -= 8;
            out.push_back(static_cast<u8>((block >> held) & 0xFFu));
        }
    }
    return out;
}

/// Percent decoding, since the writer escapes the brackets a record chunk
/// brings into a file name.
std::string fromUri(std::string_view uri)
{
    std::string out;
    out.reserve(uri.size());
    for (size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size()) {
            const auto digit = [](char c) -> int {
                if (c >= '0' && c <= '9') {
                    return c - '0';
                }
                if (c >= 'A' && c <= 'F') {
                    return c - 'A' + 10;
                }
                if (c >= 'a' && c <= 'f') {
                    return c - 'a' + 10;
                }
                return -1;
            };
            const int hi = digit(uri[i + 1]);
            const int lo = digit(uri[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>(hi * 16 + lo));
                i += 2;
                continue;
            }
        }
        out.push_back(uri[i]);
    }
    return out;
}

size_t componentSize(long long componentType)
{
    switch (componentType) {
    case 5120:
    case 5121: return 1;
    case 5122:
    case 5123: return 2;
    case 5125:
    case 5126: return 4;
    default: return 0;
    }
}

size_t componentCount(const std::string& type)
{
    if (type == "SCALAR") {
        return 1;
    }
    if (type == "VEC2") {
        return 2;
    }
    if (type == "VEC3") {
        return 3;
    }
    if (type == "VEC4") {
        return 4;
    }
    if (type == "MAT4") {
        return 16;
    }
    return 0;
}

/// Everything the reader needs to pull one accessor out of the buffer, once
/// the accessor has been checked against its view.
struct Window
{
    size_t offset = 0;
    size_t count = 0;
    size_t component = 0;
    size_t components = 0;
    long long componentType = 0;
    bool ok = false;
};

class Reader
{
public:
    Reader(GltfDocument& document) : m_doc(document) {}

    void fail(std::string message) { m_doc.problems.push_back(std::move(message)); }

    [[nodiscard]] const json::Value& array(const char* key) const { return m_doc.json.get(key); }

    [[nodiscard]] size_t countOf(const char* key) const { return m_doc.json.get(key).size(); }

    /// An index into one of the top level arrays, checked and reported.
    bool inRange(long long index, const char* key, const std::string& where)
    {
        if (index < 0 || static_cast<size_t>(index) >= countOf(key)) {
            fail(where + ": " + key + " index " + std::to_string(index) + " is out of range (" +
                 std::to_string(countOf(key)) + ")");
            return false;
        }
        return true;
    }

    Window window(long long accessorIndex, const std::string& where)
    {
        Window out;
        if (!inRange(accessorIndex, "accessors", where)) {
            return out;
        }
        const json::Value& accessor = array("accessors").asArray()[static_cast<size_t>(accessorIndex)];
        const long long viewIndex = accessor.get("bufferView").asInt(-1);
        if (!inRange(viewIndex, "bufferViews", where)) {
            return out;
        }
        const json::Value& view = array("bufferViews").asArray()[static_cast<size_t>(viewIndex)];
        const long long buffer = view.get("buffer").asInt(-1);
        if (!inRange(buffer, "buffers", where)) {
            return out;
        }
        out.componentType = accessor.get("componentType").asInt(0);
        out.component = componentSize(out.componentType);
        out.components = componentCount(accessor.get("type").asString());
        out.count = static_cast<size_t>(accessor.get("count").asInt(0));
        if (out.component == 0 || out.components == 0) {
            fail(where + ": accessor " + std::to_string(accessorIndex) + " has no readable type");
            return out;
        }
        if (out.count == 0) {
            fail(where + ": accessor " + std::to_string(accessorIndex) + " holds no element");
            return out;
        }
        const auto viewOffset = static_cast<size_t>(view.get("byteOffset").asInt(0));
        const auto viewLength = static_cast<size_t>(view.get("byteLength").asInt(0));
        const auto accessorOffset = static_cast<size_t>(accessor.get("byteOffset").asInt(0));
        if (viewOffset % 4 != 0) {
            fail(where + ": buffer view " + std::to_string(viewIndex) + " starts at " + std::to_string(viewOffset) +
                 ", which is not a multiple of four");
        }
        if (accessorOffset % out.component != 0) {
            fail(where + ": accessor " + std::to_string(accessorIndex) + " starts at " +
                 std::to_string(accessorOffset) + " inside its view, which its component size does not divide");
        }
        if ((viewOffset + accessorOffset) % out.component != 0) {
            fail(where + ": accessor " + std::to_string(accessorIndex) +
                 " does not start on a multiple of its component size in the buffer");
        }
        const size_t needed = out.count * out.component * out.components;
        if (accessorOffset + needed > viewLength) {
            fail(where + ": accessor " + std::to_string(accessorIndex) + " wants " + std::to_string(needed) +
                 " bytes but its view holds " + std::to_string(viewLength - std::min(viewLength, accessorOffset)));
            return out;
        }
        if (viewOffset + viewLength > m_doc.buffer.size()) {
            fail(where + ": buffer view " + std::to_string(viewIndex) + " runs past the end of the buffer");
            return out;
        }
        out.offset = viewOffset + accessorOffset;
        out.ok = true;
        return out;
    }

    [[nodiscard]] f32 readF32(size_t at) const
    {
        u32 bits = readU32(ByteSpan(m_doc.buffer), at);
        f32 value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }

    [[nodiscard]] u32 readIndex(const Window& w, size_t element) const
    {
        const size_t at = w.offset + element * w.component;
        if (w.component == 2) {
            return u32(m_doc.buffer[at]) | (u32(m_doc.buffer[at + 1]) << 8);
        }
        return readU32(ByteSpan(m_doc.buffer), at);
    }

private:
    GltfDocument& m_doc;
};

} // namespace

size_t GltfDocument::triangleCount() const
{
    size_t count = 0;
    for (const GltfMesh& mesh : meshes) {
        for (const GltfPrimitive& primitive : mesh.primitives) {
            count += primitive.indices.size() / 3;
        }
    }
    return count;
}

std::string GltfDocument::report() const
{
    std::string out;
    for (const std::string& problem : problems) {
        out += problem;
        out += '\n';
    }
    return out;
}

int GltfDocument::findNode(const std::string& name) const
{
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

GltfDocument readGltf(const std::filesystem::path& path)
{
    GltfDocument doc;
    Reader reader(doc);
    const Result<Bytes> raw = file::readAll(path);
    if (!raw) {
        doc.problems.push_back(raw.error().message);
        return doc;
    }

    std::string text;
    if (raw->size() >= 12 && readU32(ByteSpan(*raw), 0) == kGlbMagic) {
        doc.binary = true;
        const u32 version = readU32(ByteSpan(*raw), 4);
        const u32 total = readU32(ByteSpan(*raw), 8);
        if (version != 2) {
            reader.fail("the GLB header says version " + std::to_string(version));
        }
        if (total != raw->size()) {
            reader.fail("the GLB header says " + std::to_string(total) + " bytes, the file holds " +
                        std::to_string(raw->size()));
        }
        size_t at = 12;
        size_t chunk = 0;
        while (at + 8 <= raw->size()) {
            const u32 length = readU32(ByteSpan(*raw), at);
            const u32 type = readU32(ByteSpan(*raw), at + 4);
            at += 8;
            if (length % 4 != 0) {
                reader.fail("GLB chunk " + std::to_string(chunk) + " is " + std::to_string(length) +
                            " bytes, which four does not divide");
            }
            if (at + length > raw->size()) {
                reader.fail("GLB chunk " + std::to_string(chunk) + " runs past the end of the file");
                break;
            }
            if (chunk == 0) {
                if (type != kGlbJsonChunk) {
                    reader.fail("the first GLB chunk is not the JSON one");
                }
                text.assign(reinterpret_cast<const char*>(raw->data() + at), length);
            } else if (type == kGlbBinChunk) {
                doc.buffer.assign(raw->begin() + static_cast<long long>(at),
                                  raw->begin() + static_cast<long long>(at + length));
            }
            at += length;
            ++chunk;
        }
        if (at != raw->size()) {
            reader.fail("the GLB chunks do not fill the file");
        }
    } else {
        text.assign(reinterpret_cast<const char*>(raw->data()), raw->size());
    }

    Result<json::Value> parsed = json::parse(text);
    if (!parsed) {
        doc.problems.push_back("the document is not JSON: " + parsed.error().message);
        return doc;
    }
    doc.json = std::move(*parsed);

    if (doc.json.get("asset").get("version").asString() != "2.0") {
        reader.fail("asset.version is not 2.0");
    }

    // the one buffer: bytes beside the document, inside a data URI, or the BIN
    // chunk of a GLB that was read above
    const json::Value& buffers = doc.json.get("buffers");
    if (buffers.size() > 1) {
        reader.fail("the document holds " + std::to_string(buffers.size()) + " buffers, the writer makes one");
    }
    if (buffers.size() == 1) {
        const json::Value& buffer = buffers.asArray()[0];
        const std::string uri = buffer.get("uri").asString();
        if (!uri.empty()) {
            if (uri.starts_with("data:")) {
                const size_t comma = uri.find(',');
                doc.buffer = comma == std::string::npos ? Bytes{} : fromBase64(std::string_view(uri).substr(comma + 1));
            } else {
                const Result<Bytes> side = file::readAll(path.parent_path() / file::fromUtf8(fromUri(uri)));
                if (!side) {
                    reader.fail("the buffer file is missing: " + uri);
                } else {
                    doc.buffer = *side;
                }
            }
        } else if (!doc.binary) {
            reader.fail("the buffer names no uri and the document is not a GLB");
        }
        const auto declared = static_cast<size_t>(buffer.get("byteLength").asInt(-1));
        if (declared != doc.buffer.size()) {
            reader.fail("the buffer says " + std::to_string(declared) + " bytes, the reader found " +
                        std::to_string(doc.buffer.size()));
        }
    }

    // pictures, so that a test can read one back with a library of its own
    for (const json::Value& image : doc.json.get("images").asArray()) {
        GltfImage entry;
        entry.name = image.get("name").asString();
        const std::string uri = image.get("uri").asString();
        if (image.has("bufferView")) {
            entry.embedded = true;
            const long long view = image.get("bufferView").asInt(-1);
            if (reader.inRange(view, "bufferViews", "image")) {
                const json::Value& value = doc.json.get("bufferViews").asArray()[static_cast<size_t>(view)];
                const auto at = static_cast<size_t>(value.get("byteOffset").asInt(0));
                const auto length = static_cast<size_t>(value.get("byteLength").asInt(0));
                if (at + length > doc.buffer.size()) {
                    reader.fail("the picture " + entry.name + " runs past the end of the buffer");
                } else {
                    entry.bytes.assign(doc.buffer.begin() + static_cast<long long>(at),
                                       doc.buffer.begin() + static_cast<long long>(at + length));
                }
            }
            if (image.get("mimeType").asString() != "image/png") {
                reader.fail("the embedded picture " + entry.name + " carries no PNG mime type");
            }
        } else if (uri.starts_with("data:")) {
            entry.embedded = true;
            const size_t comma = uri.find(',');
            entry.bytes = comma == std::string::npos ? Bytes{} : fromBase64(std::string_view(uri).substr(comma + 1));
        } else if (!uri.empty()) {
            entry.uri = uri;
            const Result<Bytes> side = file::readAll(path.parent_path() / file::fromUtf8(fromUri(uri)));
            if (!side) {
                reader.fail("the picture file is missing: " + uri);
            } else {
                entry.bytes = *side;
            }
        } else {
            reader.fail("an image entry names neither a uri nor a buffer view");
        }
        doc.images.push_back(std::move(entry));
    }

    // textures point at images, materials at textures
    std::vector<int> imageOfTexture;
    for (const json::Value& texture : doc.json.get("textures").asArray()) {
        const long long source = texture.get("source").asInt(-1);
        imageOfTexture.push_back(reader.inRange(source, "images", "texture") ? static_cast<int>(source) : -1);
    }
    const auto textureImage = [&](const json::Value& holder, const char* key, const std::string& where) {
        if (!holder.has(key)) {
            return -1;
        }
        const long long index = holder.get(key).get("index").asInt(-1);
        if (!reader.inRange(index, "textures", where)) {
            return -1;
        }
        return imageOfTexture[static_cast<size_t>(index)];
    };
    for (const json::Value& material : doc.json.get("materials").asArray()) {
        GltfMaterial entry;
        entry.name = material.get("name").asString();
        const json::Value& pbr = material.get("pbrMetallicRoughness");
        entry.baseColorTexture = textureImage(pbr, "baseColorTexture", "material " + entry.name);
        entry.normalTexture = textureImage(material, "normalTexture", "material " + entry.name);
        entry.metallic = pbr.get("metallicFactor").asNumber(1);
        entry.roughness = pbr.get("roughnessFactor").asNumber(1);
        entry.alphaMode = material.get("alphaMode").asString("OPAQUE");
        entry.alphaCutoff = material.get("alphaCutoff").asNumber(0.5);
        entry.doubleSided = material.get("doubleSided").asBool(false);
        if (entry.alphaMode != "OPAQUE" && entry.alphaMode != "MASK" && entry.alphaMode != "BLEND") {
            reader.fail("the material " + entry.name + " names the alpha mode " + entry.alphaMode);
        }
        doc.materials.push_back(std::move(entry));
    }

    for (const json::Value& mesh : doc.json.get("meshes").asArray()) {
        GltfMesh entry;
        entry.name = mesh.get("name").asString();
        const std::string where = "mesh " + entry.name;
        if (mesh.get("primitives").size() == 0) {
            reader.fail(where + " holds no primitive");
        }
        for (const json::Value& primitive : mesh.get("primitives").asArray()) {
            GltfPrimitive out;
            if (primitive.has("mode") && primitive.get("mode").asInt(4) != 4) {
                reader.fail(where + " draws something that is not a triangle list");
            }
            if (primitive.has("material")) {
                const long long material = primitive.get("material").asInt(-1);
                if (reader.inRange(material, "materials", where)) {
                    out.material = static_cast<int>(material);
                }
            }
            const json::Value& attributes = primitive.get("attributes");
            if (!attributes.has("POSITION")) {
                reader.fail(where + " carries no POSITION");
                entry.primitives.push_back(std::move(out));
                continue;
            }
            const long long positionIndex = attributes.get("POSITION").asInt(-1);
            const Window positions = reader.window(positionIndex, where + " POSITION");
            if (!positions.ok) {
                entry.primitives.push_back(std::move(out));
                continue;
            }
            if (positions.componentType != 5126 || positions.components != 3) {
                reader.fail(where + ": POSITION is not a float VEC3");
            }
            for (size_t i = 0; i < positions.count; ++i) {
                const size_t at = positions.offset + i * 12;
                out.positions.push_back(Vec3{reader.readF32(at), reader.readF32(at + 4), reader.readF32(at + 8)});
            }
            const json::Value& accessor = doc.json.get("accessors").asArray()[static_cast<size_t>(positionIndex)];
            if (accessor.get("min").size() == 3 && accessor.get("max").size() == 3) {
                out.hasBounds = true;
                const json::Value::Array& lo = accessor.get("min").asArray();
                const json::Value::Array& hi = accessor.get("max").asArray();
                out.min = Vec3{static_cast<f32>(lo[0].asNumber()), static_cast<f32>(lo[1].asNumber()),
                               static_cast<f32>(lo[2].asNumber())};
                out.max = Vec3{static_cast<f32>(hi[0].asNumber()), static_cast<f32>(hi[1].asNumber()),
                               static_cast<f32>(hi[2].asNumber())};
            } else {
                reader.fail(where + ": POSITION carries no min and max");
            }

            if (attributes.has("NORMAL")) {
                const Window normals = reader.window(attributes.get("NORMAL").asInt(-1), where + " NORMAL");
                if (normals.ok) {
                    out.hasNormals = true;
                    if (normals.count != positions.count) {
                        reader.fail(where + ": NORMAL counts " + std::to_string(normals.count) + " against " +
                                    std::to_string(positions.count) + " positions");
                    }
                    for (size_t i = 0; i < normals.count; ++i) {
                        const size_t at = normals.offset + i * 12;
                        out.normals.push_back(Vec3{reader.readF32(at), reader.readF32(at + 4), reader.readF32(at + 8)});
                    }
                }
            }
            if (attributes.has("TEXCOORD_0")) {
                const Window uvs = reader.window(attributes.get("TEXCOORD_0").asInt(-1), where + " TEXCOORD_0");
                if (uvs.ok) {
                    out.hasUvs = true;
                    if (uvs.count != positions.count) {
                        reader.fail(where + ": TEXCOORD_0 counts " + std::to_string(uvs.count) + " against " +
                                    std::to_string(positions.count) + " positions");
                    }
                    for (size_t i = 0; i < uvs.count; ++i) {
                        const size_t at = uvs.offset + i * 8;
                        out.uvs.push_back(Vec2{reader.readF32(at), reader.readF32(at + 4)});
                    }
                }
            }

            if (!primitive.has("indices")) {
                reader.fail(where + " draws without an index buffer");
                entry.primitives.push_back(std::move(out));
                continue;
            }
            const Window indices = reader.window(primitive.get("indices").asInt(-1), where + " indices");
            if (indices.ok) {
                if (indices.components != 1 || (indices.componentType != 5123 && indices.componentType != 5125)) {
                    reader.fail(where + ": the indices are neither unsigned short nor unsigned int scalars");
                }
                out.shortIndices = indices.componentType == 5123;
                if (indices.count % 3 != 0) {
                    reader.fail(where + ": " + std::to_string(indices.count) + " indices do not make triangles");
                }
                for (size_t i = 0; i < indices.count; ++i) {
                    const u32 value = reader.readIndex(indices, i);
                    if (value >= positions.count) {
                        reader.fail(where + ": index " + std::to_string(value) + " points past " +
                                    std::to_string(positions.count) + " vertices");
                        break;
                    }
                    out.indices.push_back(value);
                }
            }
            entry.primitives.push_back(std::move(out));
        }
        doc.meshes.push_back(std::move(entry));
    }

    for (const json::Value& node : doc.json.get("nodes").asArray()) {
        GltfNode entry;
        entry.name = node.get("name").asString();
        if (node.has("mesh")) {
            const long long mesh = node.get("mesh").asInt(-1);
            if (reader.inRange(mesh, "meshes", "node " + entry.name)) {
                entry.mesh = static_cast<int>(mesh);
            }
        }
        for (const json::Value& child : node.get("children").asArray()) {
            const long long index = child.asInt(-1);
            if (reader.inRange(index, "nodes", "node " + entry.name)) {
                entry.children.push_back(static_cast<int>(index));
            }
        }
        doc.nodes.push_back(std::move(entry));
    }
    // a node belongs to one parent, which is what keeps the nodes a forest
    std::set<int> claimed;
    for (const GltfNode& node : doc.nodes) {
        for (const int child : node.children) {
            if (!claimed.insert(child).second) {
                doc.problems.push_back("node " + std::to_string(child) + " hangs under more than one parent");
            }
        }
    }

    const long long scene = doc.json.get("scene").asInt(-1);
    if (!reader.inRange(scene, "scenes", "scene")) {
        return doc;
    }
    for (const json::Value& node :
         doc.json.get("scenes").asArray()[static_cast<size_t>(scene)].get("nodes").asArray()) {
        const long long index = node.asInt(-1);
        if (reader.inRange(index, "nodes", "scene")) {
            doc.sceneNodes.push_back(static_cast<int>(index));
            if (claimed.count(static_cast<int>(index)) != 0) {
                doc.problems.push_back("the scene names node " + std::to_string(index) + ", which has a parent");
            }
        }
    }
    return doc;
}

} // namespace thtest
