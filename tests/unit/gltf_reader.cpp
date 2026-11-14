#include "gltf_reader.hpp"

#include <th/core/file.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace thtest {

using namespace th;

namespace {

constexpr u32 kGlbMagic = 0x46546C67;
constexpr u32 kGlbJsonChunk = 0x4E4F534A;
constexpr u32 kGlbBinChunk = 0x004E4942;

/// How far the weights of a vertex may stray from adding up to one: the
/// writer stores float32 sums of byte weights, whose error is far below this.
constexpr double kWeightTolerance = 1e-6;
/// How far a rotation key may stray from unit length.
constexpr double kQuaternionTolerance = 1e-3;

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
    size_t stride = 0; // bytes from one element to the next: the byteStride of the view, or the element itself
    long long componentType = 0;
    bool hasBounds = false; // min and max declared with as many numbers as components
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
        out.hasBounds = accessor.get("min").size() == out.components && accessor.get("max").size() == out.components;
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
        const size_t element = out.component * out.components;
        const auto byteStride = static_cast<size_t>(view.get("byteStride").asInt(0));
        // a vertex attribute element starts on four bytes, so a stride is a
        // multiple of four between 4 and 252 and holds the element
        if (view.has("byteStride") &&
            (byteStride % 4 != 0 || byteStride < 4 || byteStride > 252 || byteStride < element)) {
            fail(where + ": buffer view " + std::to_string(viewIndex) + " strides " + std::to_string(byteStride) +
                 " bytes over elements of " + std::to_string(element));
            return out;
        }
        out.stride = byteStride != 0 ? byteStride : element;
        const size_t needed = (out.count - 1) * out.stride + element;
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

    /// A window that has to be a float accessor of that shape.
    Window floats(long long accessorIndex, size_t components, const std::string& where)
    {
        const Window out = window(accessorIndex, where);
        if (out.ok && (out.componentType != 5126 || out.components != components)) {
            fail(where + ": accessor " + std::to_string(accessorIndex) + " is not a float " +
                 (components == 1    ? "SCALAR"
                  : components == 16 ? "MAT4"
                                     : "VEC" + std::to_string(components)));
        }
        return out;
    }

    [[nodiscard]] f32 readF32(size_t at) const
    {
        u32 bits = readU32(ByteSpan(m_doc.buffer), at);
        f32 value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }

    /// Element `element` of a float accessor, component `k`.
    [[nodiscard]] f32 readF32(const Window& w, size_t element, size_t k) const
    {
        return readF32(w.offset + element * w.stride + k * 4);
    }

    /// An unsigned integer of one, two or four bytes.
    [[nodiscard]] u32 readIndex(const Window& w, size_t element) const
    {
        const size_t at = w.offset + element * w.component;
        if (w.component == 1) {
            return m_doc.buffer[at];
        }
        if (w.component == 2) {
            return u32(m_doc.buffer[at]) | (u32(m_doc.buffer[at + 1]) << 8);
        }
        return readU32(ByteSpan(m_doc.buffer), at);
    }

    /// Element `element` of an unsigned integer accessor, component `k`.
    [[nodiscard]] u32 readIndex(const Window& w, size_t element, size_t k) const
    {
        Window part = w;
        part.offset = w.offset + element * w.stride;
        return readIndex(part, k);
    }

private:
    GltfDocument& m_doc;
};

void readPrimitiveSkin(Reader& reader, const json::Value& attributes, const Window& positions, const std::string& where,
                       GltfPrimitive& out)
{
    const bool hasJoints = attributes.has("JOINTS_0");
    const bool hasWeights = attributes.has("WEIGHTS_0");
    if (hasJoints != hasWeights) {
        reader.fail(where + ": JOINTS_0 and WEIGHTS_0 do not come together");
        return;
    }
    if (!hasJoints) {
        return;
    }
    const Window joints = reader.window(attributes.get("JOINTS_0").asInt(-1), where + " JOINTS_0");
    const Window weights = reader.floats(attributes.get("WEIGHTS_0").asInt(-1), 4, where + " WEIGHTS_0");
    if (!joints.ok || !weights.ok) {
        return;
    }
    out.hasSkin = true;
    if (joints.components != 4 || (joints.componentType != 5121 && joints.componentType != 5123)) {
        reader.fail(where + ": JOINTS_0 is neither an unsigned byte nor an unsigned short VEC4");
        return;
    }
    if (joints.count != positions.count || weights.count != positions.count) {
        reader.fail(where + ": JOINTS_0 counts " + std::to_string(joints.count) + " and WEIGHTS_0 " +
                    std::to_string(weights.count) + " against " + std::to_string(positions.count) + " positions");
        return;
    }
    size_t offSum = 0;
    size_t negative = 0;
    for (size_t i = 0; i < positions.count; ++i) {
        std::array<u16, 4> j{};
        std::array<f32, 4> w{};
        double sum = 0;
        for (size_t k = 0; k < 4; ++k) {
            j[k] = static_cast<u16>(reader.readIndex(joints, i, k));
            w[k] = reader.readF32(weights, i, k);
            negative += w[k] < 0 ? 1 : 0;
            sum += w[k];
        }
        offSum += std::abs(sum - 1.0) > kWeightTolerance ? 1 : 0;
        out.joints.push_back(j);
        out.weights.push_back(w);
    }
    if (offSum > 0) {
        reader.fail(where + ": the weights of " + std::to_string(offSum) + " vertices do not add up to one");
    }
    if (negative > 0) {
        reader.fail(where + ": " + std::to_string(negative) + " weights are negative");
    }
}

/// The attributes of the writer's own, their names starting with an
/// underscore: each one float per vertex and never normalised, since that is
/// the one form every reader takes for a name it does not know. Read after
/// the positions and COLOR_0 of the primitive, which they stand beside.
void readToolAttributes(Reader& reader, const json::Value& attributes, const std::string& where, GltfPrimitive& out)
{
    for (const auto& [name, index] : attributes.asObject()) {
        if (!name.starts_with("_")) {
            continue;
        }
        const Window values = reader.window(index.asInt(-1), where + " " + name);
        if (!values.ok) {
            continue;
        }
        const json::Value& accessor = reader.array("accessors").asArray()[static_cast<size_t>(index.asInt(-1))];
        if (values.componentType != 5126 || values.components != 1 || accessor.has("normalized")) {
            reader.fail(where + ": " + name + " is not a float SCALAR, the form of an attribute of the writer's own");
            continue;
        }
        if (values.count != out.positions.size()) {
            reader.fail(where + ": " + name + " counts " + std::to_string(values.count) + " against " +
                        std::to_string(out.positions.size()) + " positions");
            continue;
        }
        std::vector<f32>& read = out.toolAttributes[name];
        for (size_t i = 0; i < values.count; ++i) {
            read.push_back(reader.readF32(values, i, 0));
        }
    }
    const auto alpha = out.toolAttributes.find("_VERTEX_ALPHA");
    if (alpha == out.toolAttributes.end()) {
        return;
    }
    out.hasVertexAlpha = true;
    // the alpha goes apart only where COLOR_0 leaves it out: beside an RGB
    // one, or alone where the class reads no colour
    if (out.colorComponents == 4) {
        reader.fail(where + ": _VERTEX_ALPHA stands beside a COLOR_0 that holds the alpha");
    }
    for (const f32 value : alpha->second) {
        out.vertexAlpha.push_back(static_cast<u8>(std::lround(value * 255.0f)));
    }
}

void readNodes(Reader& reader, GltfDocument& doc)
{
    for (const json::Value& node : doc.json.get("nodes").asArray()) {
        GltfNode entry;
        entry.name = node.get("name").asString();
        const std::string where = "node " + entry.name;
        if (node.has("mesh")) {
            const long long mesh = node.get("mesh").asInt(-1);
            if (reader.inRange(mesh, "meshes", where)) {
                entry.mesh = static_cast<int>(mesh);
            }
        }
        if (node.has("skin")) {
            const long long skin = node.get("skin").asInt(-1);
            if (reader.inRange(skin, "skins", where)) {
                entry.skin = static_cast<int>(skin);
            }
            if (!node.has("mesh")) {
                reader.fail(where + " carries a skin but no mesh");
            }
        }
        for (const json::Value& child : node.get("children").asArray()) {
            const long long index = child.asInt(-1);
            if (reader.inRange(index, "nodes", where)) {
                entry.children.push_back(static_cast<int>(index));
            }
        }
        const bool trs = node.has("translation") || node.has("rotation") || node.has("scale");
        if (node.has("matrix")) {
            entry.hasMatrix = true;
            if (node.get("matrix").size() != 16) {
                reader.fail(where + ": the matrix holds " + std::to_string(node.get("matrix").size()) + " numbers");
            } else {
                for (size_t i = 0; i < 16; ++i) {
                    entry.matrix[i] = node.get("matrix").asArray()[i].asNumber();
                }
            }
            if (trs) {
                reader.fail(where + " carries both a matrix and a translation, rotation or scale");
            }
        }
        const auto vec3 = [&](const char* key, Vec3& value) {
            if (!node.has(key)) {
                return;
            }
            if (node.get(key).size() != 3) {
                reader.fail(where + ": " + key + " holds " + std::to_string(node.get(key).size()) + " numbers");
                return;
            }
            const json::Value::Array& numbers = node.get(key).asArray();
            value = Vec3{static_cast<f32>(numbers[0].asNumber()), static_cast<f32>(numbers[1].asNumber()),
                         static_cast<f32>(numbers[2].asNumber())};
        };
        vec3("translation", entry.translation);
        vec3("scale", entry.scale);
        if (node.has("rotation")) {
            if (node.get("rotation").size() != 4) {
                reader.fail(where + ": rotation holds " + std::to_string(node.get("rotation").size()) + " numbers");
            } else {
                const json::Value::Array& q = node.get("rotation").asArray();
                entry.rotation = Quat{static_cast<f32>(q[0].asNumber()), static_cast<f32>(q[1].asNumber()),
                                      static_cast<f32>(q[2].asNumber()), static_cast<f32>(q[3].asNumber())};
                const double length = std::sqrt(q[0].asNumber() * q[0].asNumber() + q[1].asNumber() * q[1].asNumber() +
                                                q[2].asNumber() * q[2].asNumber() + q[3].asNumber() * q[3].asNumber());
                if (std::abs(length - 1.0) > kQuaternionTolerance) {
                    reader.fail(where + ": the rotation is not a unit quaternion");
                }
            }
        }
        doc.nodes.push_back(std::move(entry));
    }
}

void readSkins(Reader& reader, GltfDocument& doc)
{
    for (const json::Value& skin : doc.json.get("skins").asArray()) {
        GltfSkin entry;
        entry.name = skin.get("name").asString();
        const std::string where = "skin " + entry.name;
        for (const json::Value& joint : skin.get("joints").asArray()) {
            const long long index = joint.asInt(-1);
            if (reader.inRange(index, "nodes", where)) {
                entry.joints.push_back(static_cast<int>(index));
            }
        }
        if (skin.get("joints").size() == 0) {
            reader.fail(where + " names no joint");
        }
        if (skin.has("skeleton")) {
            const long long skeleton = skin.get("skeleton").asInt(-1);
            if (reader.inRange(skeleton, "nodes", where)) {
                entry.skeleton = static_cast<int>(skeleton);
            }
        }
        if (skin.has("inverseBindMatrices")) {
            const Window matrices =
                reader.floats(skin.get("inverseBindMatrices").asInt(-1), 16, where + " inverseBindMatrices");
            if (matrices.ok) {
                if (matrices.count != skin.get("joints").size()) {
                    reader.fail(where + ": " + std::to_string(matrices.count) + " bind matrices for " +
                                std::to_string(skin.get("joints").size()) + " joints");
                }
                for (size_t i = 0; i < matrices.count; ++i) {
                    std::array<f32, 16> matrix{};
                    for (size_t k = 0; k < 16; ++k) {
                        matrix[k] = reader.readF32(matrices, i, k);
                    }
                    entry.inverseBind.push_back(matrix);
                }
            }
        }
        doc.skins.push_back(std::move(entry));
    }

    // a joint index of a vertex picks a joint of the skin of its node
    for (const GltfNode& node : doc.nodes) {
        if (node.skin < 0 || node.mesh < 0) {
            continue;
        }
        const GltfSkin& skin = doc.skins[static_cast<size_t>(node.skin)];
        for (const GltfPrimitive& primitive : doc.meshes[static_cast<size_t>(node.mesh)].primitives) {
            if (!primitive.hasSkin) {
                reader.fail("node " + node.name + " carries a skin but its mesh no JOINTS_0");
                continue;
            }
            size_t outside = 0;
            for (const std::array<u16, 4>& joints : primitive.joints) {
                for (const u16 joint : joints) {
                    outside += joint >= skin.joints.size() ? 1 : 0;
                }
            }
            if (outside > 0) {
                reader.fail("node " + node.name + ": " + std::to_string(outside) + " joint indices point past the " +
                            std::to_string(skin.joints.size()) + " joints of its skin");
            }
        }
    }
}

void readAnimations(Reader& reader, GltfDocument& doc)
{
    for (const json::Value& animation : doc.json.get("animations").asArray()) {
        GltfAnimation entry;
        entry.name = animation.get("name").asString();
        const std::string where = "animation " + entry.name;
        if (animation.get("channels").size() == 0) {
            reader.fail(where + " holds no channel");
        }
        if (animation.get("samplers").size() == 0) {
            reader.fail(where + " holds no sampler");
        }
        for (const json::Value& sampler : animation.get("samplers").asArray()) {
            GltfSampler out;
            out.interpolation = sampler.get("interpolation").asString("LINEAR");
            if (out.interpolation != "LINEAR" && out.interpolation != "STEP" && out.interpolation != "CUBICSPLINE") {
                reader.fail(where + ": a sampler interpolates by " + out.interpolation);
            }
            const Window input = reader.floats(sampler.get("input").asInt(-1), 1, where + " input");
            const Window output = reader.window(sampler.get("output").asInt(-1), where + " output");
            if (input.ok) {
                if (!input.hasBounds) {
                    reader.fail(where + ": a sampler input carries no min and max");
                }
                for (size_t i = 0; i < input.count; ++i) {
                    out.input.push_back(reader.readF32(input, i, 0));
                }
                if (out.input.front() < 0) {
                    reader.fail(where + ": a sampler starts before time zero");
                }
                for (size_t i = 1; i < out.input.size(); ++i) {
                    if (out.input[i] <= out.input[i - 1]) {
                        reader.fail(where + ": the times of a sampler do not climb strictly at key " +
                                    std::to_string(i));
                        break;
                    }
                }
            }
            if (output.ok && input.ok) {
                out.components = output.components;
                if (output.componentType != 5126) {
                    reader.fail(where + ": a sampler output is not float");
                } else {
                    const size_t expected = out.interpolation == "CUBICSPLINE" ? input.count * 3 : input.count;
                    if (output.count != expected) {
                        reader.fail(where + ": a sampler holds " + std::to_string(input.count) + " times and " +
                                    std::to_string(output.count) + " values");
                    } else {
                        for (size_t i = 0; i < output.count; ++i) {
                            for (size_t k = 0; k < output.components; ++k) {
                                out.output.push_back(reader.readF32(output, i, k));
                            }
                        }
                    }
                }
            }
            entry.samplers.push_back(std::move(out));
        }

        std::set<std::pair<int, std::string>> targeted;
        for (const json::Value& channel : animation.get("channels").asArray()) {
            GltfChannel out;
            const long long sampler = channel.get("sampler").asInt(-1);
            if (sampler < 0 || static_cast<size_t>(sampler) >= entry.samplers.size()) {
                reader.fail(where + ": a channel names sampler " + std::to_string(sampler) + " of " +
                            std::to_string(entry.samplers.size()));
            } else {
                out.sampler = static_cast<int>(sampler);
            }
            const json::Value& target = channel.get("target");
            const long long node = target.get("node").asInt(-1);
            if (reader.inRange(node, "nodes", where)) {
                out.node = static_cast<int>(node);
                if (doc.nodes[static_cast<size_t>(node)].hasMatrix) {
                    reader.fail(where + " drives the node " + doc.nodes[static_cast<size_t>(node)].name +
                                ", which spells its transform as a matrix");
                }
            }
            out.path = target.get("path").asString();
            const size_t components = out.path == "rotation"                               ? 4
                                      : (out.path == "translation" || out.path == "scale") ? 3
                                      : (out.path == "weights")                            ? 1
                                                                                           : 0;
            if (components == 0) {
                reader.fail(where + ": a channel drives the path " + out.path);
            } else if (out.sampler >= 0 && entry.samplers[static_cast<size_t>(out.sampler)].components != components &&
                       !entry.samplers[static_cast<size_t>(out.sampler)].output.empty()) {
                reader.fail(where + ": the sampler of a " + out.path + " channel holds " +
                            std::to_string(entry.samplers[static_cast<size_t>(out.sampler)].components) +
                            " components per key");
            }
            if (out.node >= 0 && !targeted.emplace(out.node, out.path).second) {
                reader.fail(where + " drives the " + out.path + " of node " +
                            doc.nodes[static_cast<size_t>(out.node)].name + " twice");
            }
            if (out.path == "rotation" && out.sampler >= 0) {
                const GltfSampler& s = entry.samplers[static_cast<size_t>(out.sampler)];
                size_t offUnit = 0;
                for (size_t i = 0; i + 4 <= s.output.size(); i += 4) {
                    const double length = std::sqrt(
                        double(s.output[i]) * s.output[i] + double(s.output[i + 1]) * s.output[i + 1] +
                        double(s.output[i + 2]) * s.output[i + 2] + double(s.output[i + 3]) * s.output[i + 3]);
                    offUnit += std::abs(length - 1.0) > kQuaternionTolerance ? 1 : 0;
                }
                if (offUnit > 0) {
                    reader.fail(where + ": " + std::to_string(offUnit) + " rotation keys are not unit quaternions");
                }
            }
            entry.channels.push_back(std::move(out));
        }
        doc.animations.push_back(std::move(entry));
    }
}

// ------------------------------------------------------------- pose evaluation

GltfMatrix fromTrs(const Vec3& t, const Quat& q, const Vec3& s)
{
    // column form: translation * rotation * scale
    const double x = q.x;
    const double y = q.y;
    const double z = q.z;
    const double w = q.w;
    GltfMatrix out;
    out.at(0, 0) = (1 - 2 * (y * y + z * z)) * s.x;
    out.at(1, 0) = (2 * (x * y + z * w)) * s.x;
    out.at(2, 0) = (2 * (x * z - y * w)) * s.x;
    out.at(0, 1) = (2 * (x * y - z * w)) * s.y;
    out.at(1, 1) = (1 - 2 * (x * x + z * z)) * s.y;
    out.at(2, 1) = (2 * (y * z + x * w)) * s.y;
    out.at(0, 2) = (2 * (x * z + y * w)) * s.z;
    out.at(1, 2) = (2 * (y * z - x * w)) * s.z;
    out.at(2, 2) = (1 - 2 * (x * x + y * y)) * s.z;
    out.at(0, 3) = t.x;
    out.at(1, 3) = t.y;
    out.at(2, 3) = t.z;
    return out;
}

/// The two keys around `seconds` and the share of the way from the first to
/// the second; outside the keys both are the nearest one.
struct KeyPair
{
    size_t a = 0;
    size_t b = 0;
    double t = 0;
};

KeyPair around(const GltfSampler& sampler, double seconds)
{
    KeyPair out;
    const std::vector<f32>& times = sampler.input;
    if (times.empty()) {
        return out;
    }
    if (seconds <= times.front()) {
        return out;
    }
    if (seconds >= times.back()) {
        out.a = out.b = times.size() - 1;
        return out;
    }
    size_t next = 1;
    while (times[next] < seconds) {
        ++next;
    }
    out.a = next - 1;
    out.b = next;
    const double span = double(times[next]) - double(times[next - 1]);
    out.t = span > 0 ? (seconds - double(times[next - 1])) / span : 1.0;
    if (sampler.interpolation == "STEP") {
        out.b = out.a;
        out.t = 0;
    }
    return out;
}

Vec3 sampleVec3(const GltfSampler& sampler, double seconds)
{
    const KeyPair k = around(sampler, seconds);
    const auto at = [&](size_t key, size_t c) { return double(sampler.output[key * 3 + c]); };
    Vec3 out;
    out.x = static_cast<f32>(at(k.a, 0) + (at(k.b, 0) - at(k.a, 0)) * k.t);
    out.y = static_cast<f32>(at(k.a, 1) + (at(k.b, 1) - at(k.a, 1)) * k.t);
    out.z = static_cast<f32>(at(k.a, 2) + (at(k.b, 2) - at(k.a, 2)) * k.t);
    return out;
}

/// Slerp between the two keys exactly as written: no flip onto the other
/// hemisphere, so keys written on opposite hemispheres would take the long
/// way round, which is what the writer has to prevent.
Quat sampleQuat(const GltfSampler& sampler, double seconds)
{
    const KeyPair k = around(sampler, seconds);
    const auto at = [&](size_t key, size_t c) { return double(sampler.output[key * 4 + c]); };
    double a[4] = {at(k.a, 0), at(k.a, 1), at(k.a, 2), at(k.a, 3)};
    const double b[4] = {at(k.b, 0), at(k.b, 1), at(k.b, 2), at(k.b, 3)};
    if (k.t <= 0 || k.a == k.b) {
        return Quat{static_cast<f32>(a[0]), static_cast<f32>(a[1]), static_cast<f32>(a[2]), static_cast<f32>(a[3])};
    }
    const double dot = std::clamp(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], -1.0, 1.0);
    const double angle = std::acos(dot);
    double wa = 1 - k.t;
    double wb = k.t;
    if (std::abs(angle) > 1e-6) {
        wa = std::sin((1 - k.t) * angle) / std::sin(angle);
        wb = std::sin(k.t * angle) / std::sin(angle);
    }
    double out[4];
    double length = 0;
    for (size_t c = 0; c < 4; ++c) {
        out[c] = wa * a[c] + wb * b[c];
        length += out[c] * out[c];
    }
    length = std::sqrt(length);
    for (double& value : out) {
        value = length > 0 ? value / length : value;
    }
    return Quat{static_cast<f32>(out[0]), static_cast<f32>(out[1]), static_cast<f32>(out[2]), static_cast<f32>(out[3])};
}

GltfMatrix inverseOf(const GltfMatrix& m)
{
    // a rigid transform (rotation, translation, possibly a scale) inverted
    // through the general 4x4 formula, to stay honest about what the node holds
    GltfMatrix out;
    const auto& a = m.m;
    double inv[16];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] +
             a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] -
             a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] +
             a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] -
              a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] -
             a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] +
             a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] -
             a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] +
              a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] +
             a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] -
             a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] +
              a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] -
              a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] -
             a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] +
             a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] -
              a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] -
              a[8] * a[2] * a[5];
    const double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (det == 0) {
        return out;
    }
    for (size_t i = 0; i < 16; ++i) {
        out.m[i] = inv[i] / det;
    }
    return out;
}

} // namespace

GltfMatrix GltfMatrix::times(const GltfMatrix& other) const
{
    GltfMatrix out;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            double sum = 0;
            for (int k = 0; k < 4; ++k) {
                sum += at(row, k) * other.at(k, col);
            }
            out.at(row, col) = sum;
        }
    }
    return out;
}

Vec3 GltfMatrix::apply(const Vec3& p) const
{
    return Vec3{static_cast<f32>(at(0, 0) * p.x + at(0, 1) * p.y + at(0, 2) * p.z + at(0, 3)),
                static_cast<f32>(at(1, 0) * p.x + at(1, 1) * p.y + at(1, 2) * p.z + at(1, 3)),
                static_cast<f32>(at(2, 0) * p.x + at(2, 1) * p.y + at(2, 2) * p.z + at(2, 3))};
}

Mat4 GltfMatrix::transposed() const
{
    Mat4 out;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            out.at(row, col) = static_cast<f32>(at(col, row));
        }
    }
    return out;
}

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

int GltfDocument::findAnimation(const std::string& name) const
{
    for (size_t i = 0; i < animations.size(); ++i) {
        if (animations[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int GltfDocument::parentOf(int node) const
{
    for (size_t i = 0; i < nodes.size(); ++i) {
        for (const int child : nodes[i].children) {
            if (child == node) {
                return static_cast<int>(i);
            }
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
                text.assign(asText(ByteSpan(*raw).subspan(at, length)));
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
        text.assign(asText(*raw));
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
            if (attributes.has("COLOR_0")) {
                const long long colorIndex = attributes.get("COLOR_0").asInt(-1);
                const Window colors = reader.window(colorIndex, where + " COLOR_0");
                if (colors.ok) {
                    out.hasColors = true;
                    // the specification takes floats or normalised integers;
                    // the writer only ever writes the byte form, with or
                    // without the alpha
                    const json::Value& colorAccessor =
                        doc.json.get("accessors").asArray()[static_cast<size_t>(colorIndex)];
                    if (colors.componentType != 5121 || (colors.components != 3 && colors.components != 4) ||
                        !colorAccessor.get("normalized").asBool(false)) {
                        reader.fail(where + ": COLOR_0 is not a normalised unsigned byte VEC3 or VEC4");
                    } else if (colors.stride % 4 != 0) {
                        reader.fail(where + ": COLOR_0 elements lie " + std::to_string(colors.stride) +
                                    " bytes apart, not on four byte boundaries");
                    } else if (colors.count != positions.count) {
                        reader.fail(where + ": COLOR_0 counts " + std::to_string(colors.count) + " against " +
                                    std::to_string(positions.count) + " positions");
                    } else {
                        out.colorComponents = colors.components;
                        for (size_t i = 0; i < colors.count; ++i) {
                            std::array<u8, 4> rgba{0, 0, 0, 255};
                            for (size_t k = 0; k < colors.components; ++k) {
                                rgba[k] = static_cast<u8>(reader.readIndex(colors, i, k));
                            }
                            out.colors.push_back(rgba);
                        }
                    }
                }
            }
            readToolAttributes(reader, attributes, where, out);
            readPrimitiveSkin(reader, attributes, positions, where, out);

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

    readNodes(reader, doc);
    // a node belongs to one parent, which is what keeps the nodes a forest
    std::set<int> claimed;
    for (const GltfNode& node : doc.nodes) {
        for (const int child : node.children) {
            if (!claimed.insert(child).second) {
                doc.problems.push_back("node " + std::to_string(child) + " hangs under more than one parent");
            }
        }
    }
    readSkins(reader, doc);
    readAnimations(reader, doc);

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

std::vector<GltfMatrix> globalTransforms(const GltfDocument& doc, int animation, double seconds)
{
    std::vector<GltfMatrix> locals(doc.nodes.size());
    for (size_t i = 0; i < doc.nodes.size(); ++i) {
        const GltfNode& node = doc.nodes[i];
        if (node.hasMatrix) {
            locals[i].m = node.matrix;
            continue;
        }
        Vec3 translation = node.translation;
        Quat rotation = node.rotation;
        Vec3 scale = node.scale;
        if (animation >= 0 && static_cast<size_t>(animation) < doc.animations.size()) {
            for (const GltfChannel& channel : doc.animations[static_cast<size_t>(animation)].channels) {
                if (channel.node != static_cast<int>(i) || channel.sampler < 0) {
                    continue;
                }
                const GltfSampler& sampler =
                    doc.animations[static_cast<size_t>(animation)].samplers[static_cast<size_t>(channel.sampler)];
                if (sampler.input.empty() || sampler.output.size() < sampler.input.size() * sampler.components) {
                    continue;
                }
                if (channel.path == "translation") {
                    translation = sampleVec3(sampler, seconds);
                } else if (channel.path == "scale") {
                    scale = sampleVec3(sampler, seconds);
                } else if (channel.path == "rotation") {
                    rotation = sampleQuat(sampler, seconds);
                }
            }
        }
        locals[i] = fromTrs(translation, rotation, scale);
    }

    // parents first: a child's global is its parent's times its own; nodes
    // are not ordered in a glTF file, so walk down from the scene roots
    std::vector<GltfMatrix> globals(doc.nodes.size());
    std::vector<int> parent(doc.nodes.size(), -1);
    for (size_t i = 0; i < doc.nodes.size(); ++i) {
        for (const int child : doc.nodes[i].children) {
            parent[static_cast<size_t>(child)] = static_cast<int>(i);
        }
    }
    std::vector<int> stack;
    for (size_t i = 0; i < doc.nodes.size(); ++i) {
        if (parent[i] < 0) {
            globals[i] = locals[i];
            stack.push_back(static_cast<int>(i));
        }
    }
    while (!stack.empty()) {
        const int node = stack.back();
        stack.pop_back();
        for (const int child : doc.nodes[static_cast<size_t>(node)].children) {
            globals[static_cast<size_t>(child)] =
                globals[static_cast<size_t>(node)].times(locals[static_cast<size_t>(child)]);
            stack.push_back(child);
        }
    }
    return globals;
}

std::vector<Vec3> worldPositions(const GltfDocument& doc, int node, const std::vector<GltfMatrix>& globals)
{
    std::vector<Vec3> out;
    if (node < 0 || static_cast<size_t>(node) >= doc.nodes.size() || doc.nodes[static_cast<size_t>(node)].mesh < 0) {
        return out;
    }
    const GltfNode& holder = doc.nodes[static_cast<size_t>(node)];
    const GltfMesh& mesh = doc.meshes[static_cast<size_t>(holder.mesh)];
    if (holder.skin < 0) {
        for (const GltfPrimitive& primitive : mesh.primitives) {
            for (const Vec3& p : primitive.positions) {
                out.push_back(globals[static_cast<size_t>(node)].apply(p));
            }
        }
        return out;
    }

    // skinning matrix per joint: inverse(global of the mesh node) *
    // global(joint) * inverseBind(joint), the formula of the specification
    const GltfSkin& skin = doc.skins[static_cast<size_t>(holder.skin)];
    const GltfMatrix meshInverse = inverseOf(globals[static_cast<size_t>(node)]);
    std::vector<GltfMatrix> jointMatrices;
    for (size_t j = 0; j < skin.joints.size(); ++j) {
        GltfMatrix bind;
        if (j < skin.inverseBind.size()) {
            for (size_t k = 0; k < 16; ++k) {
                bind.m[k] = skin.inverseBind[j][k];
            }
        }
        jointMatrices.push_back(meshInverse.times(globals[static_cast<size_t>(skin.joints[j])]).times(bind));
    }
    for (const GltfPrimitive& primitive : mesh.primitives) {
        for (size_t v = 0; v < primitive.positions.size(); ++v) {
            double x = 0;
            double y = 0;
            double z = 0;
            if (v < primitive.joints.size()) {
                for (size_t k = 0; k < 4; ++k) {
                    const double w = primitive.weights[v][k];
                    const u16 joint = primitive.joints[v][k];
                    if (w == 0 || joint >= jointMatrices.size()) {
                        continue;
                    }
                    const GltfMatrix& m = jointMatrices[joint];
                    const Vec3& p = primitive.positions[v];
                    x += w * (m.at(0, 0) * p.x + m.at(0, 1) * p.y + m.at(0, 2) * p.z + m.at(0, 3));
                    y += w * (m.at(1, 0) * p.x + m.at(1, 1) * p.y + m.at(1, 2) * p.z + m.at(1, 3));
                    z += w * (m.at(2, 0) * p.x + m.at(2, 1) * p.y + m.at(2, 2) * p.z + m.at(2, 3));
                }
            }
            out.push_back(Vec3{static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)});
        }
    }
    return out;
}

bool shortArcs(const GltfSampler& sampler)
{
    if (sampler.components != 4) {
        return true;
    }
    for (size_t i = 4; i + 4 <= sampler.output.size(); i += 4) {
        double dot = 0;
        for (size_t k = 0; k < 4; ++k) {
            dot += double(sampler.output[i - 4 + k]) * sampler.output[i + k];
        }
        if (dot < 0) {
            return false;
        }
    }
    return true;
}

} // namespace thtest
