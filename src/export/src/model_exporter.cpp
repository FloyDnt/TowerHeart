#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/model_exporter.hpp>
#include <th/export/obj_writer.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/material_class.hpp>
#include <th/image/loader.hpp>
#include <th/project/installation_packs.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace th::exporter {

namespace {

Mat4 mul(const Mat4& a, const Mat4& b)
{
    Mat4 out;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            f32 sum = 0;
            for (int k = 0; k < 4; ++k) {
                sum += a.at(row, k) * b.at(k, col);
            }
            out.at(row, col) = sum;
        }
    }
    return out;
}

Vec3 transformPoint(const Vec3& v, const Mat4& m)
{
    return Vec3{v.x * m.at(0, 0) + v.y * m.at(1, 0) + v.z * m.at(2, 0) + m.at(3, 0),
                v.x * m.at(0, 1) + v.y * m.at(1, 1) + v.z * m.at(2, 1) + m.at(3, 1),
                v.x * m.at(0, 2) + v.y * m.at(1, 2) + v.z * m.at(2, 2) + m.at(3, 2)};
}

Vec3 transformDirection(const Vec3& v, const Mat4& m)
{
    return Vec3{v.x * m.at(0, 0) + v.y * m.at(1, 0) + v.z * m.at(2, 0),
                v.x * m.at(0, 1) + v.y * m.at(1, 1) + v.z * m.at(2, 1),
                v.x * m.at(0, 2) + v.y * m.at(1, 2) + v.z * m.at(2, 2)};
}

Vec3 normalized(const Vec3& v)
{
    const f32 length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return length > 0.0f ? Vec3{v.x / length, v.y / length, v.z / length} : v;
}

/// Rest pose palette of one slot, mirroring geometry::skinVertices: entry i is
/// inverseBind[i] * world(bone of skin id i), and the world matrix whole where
/// a rigid slot stores no bind matrices. The space change from skin to game
/// rides inside the bind matrices.
std::vector<Mat4> restPalette(const geometry::Mesh& mesh, const geometry::Skeleton& skeleton,
                              const std::vector<Mat4>& worlds)
{
    std::vector<Mat4> palette;
    palette.reserve(mesh.skinIds.size());
    for (size_t i = 0; i < mesh.skinIds.size(); ++i) {
        Mat4 world;
        const int bone = skeleton.findSkinId(mesh.skinIds[i]);
        if (bone >= 0 && static_cast<size_t>(bone) < worlds.size()) {
            world = worlds[static_cast<size_t>(bone)];
        }
        palette.push_back(i < mesh.inverseBind.size() ? mul(mesh.inverseBind[i], world) : world);
    }
    return palette;
}

/// Puts the vertices of a slot into game space: the rest pose where the slot
/// rides a bone palette, the plain space rotation where it does not. The raw
/// vertex block is dropped on the way, since nothing downstream reads it.
geometry::Mesh poseIntoGameSpace(const geometry::Mesh& mesh, const geometry::Skeleton* skeleton,
                                 const std::vector<Mat4>& worlds)
{
    geometry::Mesh out = mesh;
    out.rawVertices.clear();
    out.rawVertices.shrink_to_fit();
    if (skeleton == nullptr || mesh.skinIds.empty()) {
        if (mesh.space == geometry::Space::Game) {
            return out;
        }
        // the placement of the record: the quarter turn of skin space, or the
        // world matrix of the local node the mesh hangs on, which may scale
        const Mat4& placement = mesh.placement;
        for (geometry::Vertex& vertex : out.vertices) {
            vertex.position = transformPoint(vertex.position, placement);
            vertex.normal = normalized(transformDirection(vertex.normal, placement));
        }
        out.space = geometry::Space::Game;
        out.placement = Mat4{};
        return out;
    }

    const std::vector<Mat4> palette = restPalette(mesh, *skeleton, worlds);
    // a rigid slot stores no weights: every vertex rides its one bone whole
    if (mesh.inverseBind.empty() && palette.size() == 1) {
        for (geometry::Vertex& vertex : out.vertices) {
            vertex.position = transformPoint(vertex.position, palette[0]);
            vertex.normal = transformDirection(vertex.normal, palette[0]);
        }
        out.space = geometry::Space::Game;
        return out;
    }
    for (size_t v = 0; v < out.vertices.size(); ++v) {
        const geometry::Vertex& source = mesh.vertices[v];
        Vec3 position;
        Vec3 normal;
        for (size_t k = 0; k < 4; ++k) {
            const f32 weight = source.boneWeight[k];
            if (weight <= 0 || source.boneIndex[k] >= palette.size()) {
                continue;
            }
            const Mat4& matrix = palette[source.boneIndex[k]];
            const Vec3 p = transformPoint(source.position, matrix);
            const Vec3 n = transformDirection(source.normal, matrix);
            position.x += weight * p.x;
            position.y += weight * p.y;
            position.z += weight * p.z;
            normal.x += weight * n.x;
            normal.y += weight * n.y;
            normal.z += weight * n.z;
        }
        out.vertices[v].position = position;
        out.vertices[v].normal = normal;
    }
    out.space = geometry::Space::Game;
    return out;
}

/// The material chunk that governs a slot: the override the model carries,
/// otherwise the one the mesh record names itself.
std::string effectiveMaterial(const geometry::ModelMesh& slot)
{
    if (!slot.materialChunk.empty()) {
        return slot.materialChunk;
    }
    return slot.mesh ? slot.mesh->materialChunk : std::string();
}

/// Name a written picture takes: the stored file name without its extension,
/// or the chunk when the slot carries none.
std::string pictureName(const geometry::TextureSlot& slot)
{
    std::string name = slot.name;
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        name.resize(dot);
    }
    return name.empty() ? slot.chunk : name;
}

/// A picture whose stored format carries an alpha channel of its own.
bool carriesAlpha(const image::Image& picture)
{
    switch (picture.format) {
    case image::PixelFormat::Bc2:
    case image::PixelFormat::Bc3:
    case image::PixelFormat::Rgba8:
    case image::PixelFormat::Bgra8: return true;
    default: return false;
    }
}

/// An RGBA8 picture of the top level of `source` with `texels` as its pixels.
image::Image rgbaPicture(const image::Image& source, Bytes texels)
{
    image::Image out;
    out.name = source.name;
    out.format = image::PixelFormat::Rgba8;
    out.source = image::SourceFormat::Unknown;
    out.width = source.levels.front().width;
    out.height = source.levels.front().height;
    image::MipLevel level;
    level.width = out.width;
    level.height = out.height;
    level.data = std::move(texels);
    out.levels.push_back(std::move(level));
    return out;
}

/// The normal maps of the game keep x in alpha and y in green, the programs
/// rebuilding z; glTF reads x, y and z off red, green and blue.
Result<image::Image> normalMapAsRgb(const image::Image& map)
{
    Result<Bytes> texels = image::toRgba8(map, 0);
    if (!texels) {
        return texels.error();
    }
    Bytes out(texels->size());
    for (size_t i = 0; i + 3 < texels->size(); i += 4) {
        const u8 x = (*texels)[i + 3];
        const u8 y = (*texels)[i + 1];
        const float fx = static_cast<float>(x) / 127.5f - 1.0f;
        const float fy = static_cast<float>(y) / 127.5f - 1.0f;
        const float fz = std::sqrt(std::max(0.0f, 1.0f - fx * fx - fy * fy));
        out[i] = x;
        out[i + 1] = y;
        out[i + 2] = static_cast<u8>(std::lround((fz * 0.5f + 0.5f) * 255.0f));
        out[i + 3] = 255;
    }
    return rgbaPicture(map, std::move(out));
}

/// The colour map with the red channel of the mask as its alpha; a mask of
/// another size is sampled nearest.
Result<image::Image> withMaskAlpha(const image::Image& colour, const image::Image& mask)
{
    Result<Bytes> texels = image::toRgba8(colour, 0);
    if (!texels) {
        return texels.error();
    }
    Result<Bytes> red = image::toRgba8(mask, 0);
    if (!red) {
        return red.error();
    }
    const u32 width = colour.levels.front().width;
    const u32 height = colour.levels.front().height;
    const u32 maskWidth = mask.levels.front().width;
    const u32 maskHeight = mask.levels.front().height;
    if (width == 0 || height == 0 || maskWidth == 0 || maskHeight == 0) {
        return Error("a picture without pixels");
    }
    Bytes out = *texels;
    for (u32 y = 0; y < height; ++y) {
        const u32 my = static_cast<u32>(static_cast<u64>(y) * maskHeight / height);
        for (u32 x = 0; x < width; ++x) {
            const u32 mx = static_cast<u32>(static_cast<u64>(x) * maskWidth / width);
            out[(static_cast<size_t>(y) * width + x) * 4 + 3] = (*red)[(static_cast<size_t>(my) * maskWidth + mx) * 4];
        }
    }
    return rgbaPicture(colour, std::move(out));
}

/// The attribute a byte of the vertex colour goes out under when the program
/// reads it as a weight, named for what the weight does; null for a byte that
/// is colour or that the programs leave.
const char* weightAttribute(geometry::VertexByteUse use)
{
    switch (use) {
    case geometry::VertexByteUse::WindFlutter: return "_WIND_FLUTTER";
    case geometry::VertexByteUse::WindBend: return "_WIND_BEND";
    case geometry::VertexByteUse::WindPulse: return "_WIND_PULSE";
    default: return nullptr;
    }
}

/// How the colour element of a slot goes out under this class: the alpha in
/// COLOR_0 where it reaches the pixel, the red alone where it is the light
/// and the other bytes weights, each weight an attribute of its own, and no
/// COLOR_0 where the programs read none of the colour.
void setVertexBytes(GltfMaterial& entry, const geometry::MaterialClass* type)
{
    if (type == nullptr) {
        return;
    }
    entry.vertexAlpha = type->vertexAlpha;
    entry.vertexLight = type->vertexBytes[0] == geometry::VertexByteUse::Light;
    // Fill and the unlit Default declare no colour input at all
    entry.vertexColor = std::any_of(type->vertexBytes.begin(), type->vertexBytes.begin() + 3,
                                    [](geometry::VertexByteUse use) { return use != geometry::VertexByteUse::Unread; });
    for (u8 byte = 0; byte < 4; ++byte) {
        if (const char* attribute = weightAttribute(type->vertexBytes[byte]); attribute != nullptr) {
            entry.vertexWeights.push_back(GltfVertexWeight{attribute, byte});
        }
    }
}

/// What each attribute of the colour element holds under a class whose
/// program reads some of its bytes as weights: the byte and its use. Null on
/// a class whose colour is colour throughout, whose extras stay as they were.
json::Value vertexAttributeExtras(const geometry::MaterialClass& type)
{
    static constexpr std::array<const char*, 4> kBytes{"red", "green", "blue", "alpha"};
    const auto describe = [&type](size_t byte) {
        json::Value held = json::Value::object();
        held.set("byte", kBytes[byte]);
        held.set("use", geometry::vertexByteUseName(type.vertexBytes[byte]));
        return held;
    };
    const bool weights = std::any_of(type.vertexBytes.begin(), type.vertexBytes.end(),
                                     [](geometry::VertexByteUse use) { return weightAttribute(use) != nullptr; });
    if (!weights) {
        return json::Value();
    }
    json::Value out = json::Value::object();
    out.set("COLOR_0", describe(0));
    for (size_t byte = 0; byte < 4; ++byte) {
        if (const char* attribute = weightAttribute(type.vertexBytes[byte]); attribute != nullptr) {
            out.set(attribute, describe(byte));
        }
    }
    // an alpha neither in COLOR_0 nor a weight travels apart where it is not
    // opaque, and is what the use says when it does
    if (!type.vertexAlpha && weightAttribute(type.vertexBytes[3]) == nullptr) {
        out.set("_VERTEX_ALPHA", describe(3));
    }
    return out;
}

/// What the record says beyond glTF, for the extras of the material.
json::Value materialExtras(const geometry::Material& record, const geometry::MaterialClass* type)
{
    json::Value extras = json::Value::object();
    extras.set("shaderClass", static_cast<int>(record.shaderClass));
    if (type != nullptr) {
        extras.set("materialType", std::string(type->name));
        extras.set("shadingModel", geometry::shadingModelName(type->model));
        extras.set("vertexShader", std::string(type->vertexShader));
        extras.set("pixelShader", std::string(type->pixelShader));
        // on the wind and tree classes only the red lights the surface and
        // COLOR_0 carries it alone; green and blue are sway weights
        extras.set("vertexColorUse", geometry::vertexColorUseName(type->vertexColor));
        // whose alpha the game draws with: COLOR_0 carries the vertex alpha
        // only where it is the one that reaches the pixel
        extras.set("vertexAlpha", type->vertexAlpha ? "vertex" : "material");
        if (json::Value held = vertexAttributeExtras(*type); held.isObject()) {
            extras.set("vertexAttributes", std::move(held));
        }
    }
    extras.set("blendMode", geometry::blendModeName(geometry::blendModeOf(record)));
    if (record.flags) {
        extras.set("blendByte", static_cast<int>(*record.flags));
    }
    if (const std::optional<f32> value = geometry::scalarOf(record, geometry::materialField::kBlendValue)) {
        extras.set("blendValue", static_cast<double>(*value));
    }
    const geometry::SpecularSettings highlight = geometry::specularOf(record);
    if (highlight.set) {
        extras.set("specularPower", static_cast<double>(highlight.power));
        extras.set("specularStrength", static_cast<double>(highlight.strength));
    }
    if (type != nullptr) {
        if (const std::optional<f32> value = geometry::scalarOf(record, type->fresnelMinField);
            type->fresnelMinField != 0 && value) {
            extras.set("fresnelMin", static_cast<double>(*value));
        }
        if (const std::optional<f32> value = geometry::scalarOf(record, type->fresnelMaxField);
            type->fresnelMaxField != 0 && value) {
            extras.set("fresnelMax", static_cast<double>(*value));
        }
    }
    json::Value numbers = json::Value::object();
    for (const geometry::MaterialScalar& scalar : record.scalars) {
        numbers.set(std::to_string(scalar.field), static_cast<double>(scalar.value));
    }
    if (numbers.size() > 0) {
        extras.set("numbers", std::move(numbers));
    }
    return extras;
}

/// Reads pictures once per chunk and hands out the index of the entry in the
/// texture list of the scene, -1 for a slot no pack holds or no reader takes.
class TextureTable
{
public:
    TextureTable(const container::Pack& pack, const geometry::PackSource* source, GltfScene& scene,
                 std::vector<std::string>& warnings)
        : m_pack(pack), m_source(source), m_scene(scene), m_warnings(warnings)
    {}

    int add(const geometry::TextureSlot& slot)
    {
        if (slot.chunk.empty()) {
            return -1;
        }
        if (const auto known = m_known.find(slot.chunk); known != m_known.end()) {
            return known->second;
        }
        const int index = load(slot);
        m_known.emplace(slot.chunk, index);
        return index;
    }

    /// The normal map as the RGB picture glTF reads, built out of the two
    /// channels of the record; a map stored without alpha already holds three
    /// channels and goes out as it is.
    int addNormalMap(const geometry::TextureSlot& slot)
    {
        const std::string key = slot.chunk + "#normal";
        if (const auto known = m_known.find(key); known != m_known.end()) {
            return known->second;
        }
        int index = -1;
        if (const std::shared_ptr<const image::Image> map = picture(slot); map) {
            if (!carriesAlpha(*map)) {
                index = add(slot);
            } else if (Result<image::Image> rgb = normalMapAsRgb(*map); rgb) {
                index = derived(key, pictureName(slot) + "_normal", slot.chunk + "_normal", std::move(*rgb));
            } else {
                m_warnings.push_back(slot.chunk + ": " + rgb.error().message);
            }
        }
        m_known.emplace(key, index);
        return index;
    }

    /// The colour map with the red channel of the mask as its alpha, the
    /// channel the programs of Metal, Relief and Overlord write.
    int addWithMaskAlpha(const geometry::TextureSlot& colour, const geometry::TextureSlot& mask)
    {
        const std::string key = colour.chunk + "#alpha:" + mask.chunk;
        if (const auto known = m_known.find(key); known != m_known.end()) {
            return known->second;
        }
        int index = -1;
        const std::shared_ptr<const image::Image> colourMap = picture(colour);
        const std::shared_ptr<const image::Image> maskMap = colourMap ? picture(mask) : nullptr;
        if (colourMap && maskMap) {
            if (Result<image::Image> cut = withMaskAlpha(*colourMap, *maskMap); cut) {
                // the mask is part of the name: one colour map of the game is
                // read through two different masks, so the pair is what a
                // picture of this kind is, and two documents of one folder
                // agree on the file only when both records name it
                index = derived(key, pictureName(colour) + "_cutout_" + pictureName(mask),
                                colour.chunk + "_cutout_" + mask.chunk, std::move(*cut));
            } else {
                m_warnings.push_back(colour.chunk + ": " + cut.error().message);
            }
        } else if (colourMap) {
            // the mask is out of reach: the colour map goes out on its own
            index = add(colour);
        }
        m_known.emplace(key, index);
        return index;
    }

    /// The picture behind an index, for the reader that decides how the alpha
    /// of a material is meant to be read.
    [[nodiscard]] const image::Image* pictureAt(int index) const
    {
        if (index < 0 || static_cast<size_t>(index) >= m_scene.textures.size()) {
            return nullptr;
        }
        return m_scene.textures[static_cast<size_t>(index)].image.get();
    }

private:
    /// The plane picture a slot names, or null with a warning.
    std::shared_ptr<const image::Image> picture(const geometry::TextureSlot& slot)
    {
        if (slot.chunk.empty()) {
            return nullptr;
        }
        const container::Pack* home = m_pack.findRecord(slot.chunk) != nullptr ? &m_pack : nullptr;
        if (home == nullptr && m_source != nullptr) {
            home = m_source->packFor(slot.chunk);
        }
        if (home == nullptr) {
            m_warnings.push_back("no pack of the installation holds the picture " + slot.chunk);
            return nullptr;
        }
        Result<image::Image> loaded = image::TextureLoader(*home).load(slot.chunk);
        if (!loaded) {
            m_warnings.push_back(loaded.error().message);
            return nullptr;
        }
        if (loaded->cubeMap || loaded->empty()) {
            m_warnings.push_back("field " + std::to_string(slot.field) + " names the cube map " + slot.chunk +
                                 ", which a glTF material cannot hold");
            return nullptr;
        }
        return std::make_shared<const image::Image>(std::move(*loaded));
    }

    /// A picture built for this document rather than read from a record:
    /// `key` tells it apart from every other entry, `file` names the file it
    /// writes to, and both are built out of the chunks it came from.
    int derived(const std::string& key, std::string name, std::string file, image::Image picture)
    {
        GltfTexture texture;
        texture.chunk = key;
        texture.name = std::move(name);
        texture.file = std::move(file);
        texture.image = std::make_shared<const image::Image>(std::move(picture));
        texture.derived = true;
        m_scene.textures.push_back(std::move(texture));
        return static_cast<int>(m_scene.textures.size()) - 1;
    }

    int load(const geometry::TextureSlot& slot)
    {
        const container::Pack* home = m_pack.findRecord(slot.chunk) != nullptr ? &m_pack : nullptr;
        if (home == nullptr && m_source != nullptr) {
            home = m_source->packFor(slot.chunk);
        }
        if (home == nullptr) {
            m_warnings.push_back("no pack of the installation holds the picture " + slot.chunk);
            return -1;
        }
        Result<image::Image> picture = image::TextureLoader(*home).load(slot.chunk);
        if (!picture) {
            m_warnings.push_back(picture.error().message);
            return -1;
        }
        if (picture->cubeMap) {
            m_warnings.push_back("field " + std::to_string(slot.field) + " names the cube map " + slot.chunk +
                                 ", which a glTF material cannot hold");
            return -1;
        }
        GltfTexture texture;
        texture.chunk = slot.chunk;
        texture.name = pictureName(slot);
        texture.image = std::make_shared<const image::Image>(std::move(*picture));
        m_scene.textures.push_back(std::move(texture));
        return static_cast<int>(m_scene.textures.size()) - 1;
    }

    const container::Pack& m_pack;
    const geometry::PackSource* m_source = nullptr;
    GltfScene& m_scene;
    std::vector<std::string>& m_warnings;
    std::unordered_map<std::string, int> m_known;
};

/// How the alpha of a material reads: as its blend byte says, or cut out the
/// way the renderer draws it where the record says opaque over a colour map
/// whose alpha is a coverage mask (25 records); true in that case, which the
/// extras then name.
bool setAlphaMode(GltfMaterial& entry, const geometry::Material& record, const TextureTable& textures)
{
    const geometry::MaterialClass* type = geometry::materialClass(record.shaderClass);
    const geometry::BlendMode blend = geometry::blendModeOf(record);
    switch (blend) {
    case geometry::BlendMode::AlphaTest:
        entry.alphaMode = GltfAlphaMode::Mask;
        entry.alphaCutoff = 0.5f; // the threshold the renderer discards at
        break;
    case geometry::BlendMode::Blend:
    case geometry::BlendMode::Effect: entry.alphaMode = GltfAlphaMode::Blend; break;
    case geometry::BlendMode::Opaque: break;
    }
    const image::Image* picture = textures.pictureAt(entry.baseColorTexture);
    const bool cutByMap = blend == geometry::BlendMode::Opaque && (type == nullptr || !type->alphaFromMask) &&
                          picture != nullptr && picture->cutoutAlpha;
    if (cutByMap) {
        entry.alphaMode = GltfAlphaMode::Mask;
        entry.alphaCutoff = 0.5f;
    }
    return cutByMap;
}

/// A material record as glTF carries it: its maps read into the texture list
/// of the scene, how its alpha reads, whether it is lit, what its vertex
/// colour is, and what the record says beyond glTF as extras.
GltfMaterial materialEntry(const geometry::Material& record, const std::string& chunk, TextureTable& textures,
                           std::vector<std::string>& warnings)
{
    GltfMaterial entry;
    entry.name = record.name.empty() ? chunk : record.name;
    const geometry::MaterialClass* type = geometry::materialClass(record.shaderClass);
    const geometry::BlendMode blend = geometry::blendModeOf(record);
    const geometry::TextureSlot* mask = geometry::maskOf(record);
    if (const geometry::TextureSlot* diffuse = record.diffuse(); diffuse != nullptr) {
        // Metal, Relief and Overlord keep the alpha in the red of the mask,
        // so a cut out or blended one goes out with that channel as the
        // alpha of its colour map
        const bool maskAlpha = type != nullptr && type->alphaFromMask && blend != geometry::BlendMode::Opaque;
        entry.baseColorTexture =
            maskAlpha && mask != nullptr ? textures.addWithMaskAlpha(*diffuse, *mask) : textures.add(*diffuse);
        if (maskAlpha && mask == nullptr) {
            warnings.push_back("the material " + chunk +
                               " blends by a mask it does not name, so its alpha stays that of the colour map");
        }
    }
    if (const geometry::TextureSlot* normal = geometry::normalMapOf(record); normal != nullptr) {
        entry.normalTexture = textures.addNormalMap(*normal);
    }
    if (const geometry::TextureSlot* specular = geometry::specularColorMapOf(record); specular != nullptr) {
        entry.specularColorTexture = textures.add(*specular);
    }
    const bool cutByMap = setAlphaMode(entry, record, textures);
    // the classes whose programs carry no light say so, and the flat colour
    // of a Fill record is the whole of its surface: it has no colour map
    entry.unlit = type != nullptr && !type->lit;
    setVertexBytes(entry, type);
    if (const geometry::FillColor fill = geometry::fillColorOf(record); fill.set) {
        const bool blended = blend == geometry::BlendMode::Blend || blend == geometry::BlendMode::Effect;
        entry.baseColorFactor = {fill.r, fill.g, fill.b, blended ? geometry::blendValueOf(record) : 1.0f};
    }
    if (type == nullptr) {
        warnings.push_back("the material " + chunk + " is of the shader class " + std::to_string(record.shaderClass) +
                           " the table does not know, so only its colour map goes out");
    }
    entry.extras = materialExtras(record, type);
    if (cutByMap) {
        entry.extras.set("cutoutByColourMap", true);
    }
    return entry;
}

/// How far a card is tipped back from upright where a document lays the cards
/// out: at 30 degrees a card shows from the side at 0.87 of its height and
/// from above at 0.5 of it, so a crown reads from the side and from above.
constexpr f32 kCardTipDegrees = 30.0f;

/// The name the extras give the layout of the cards.
constexpr const char* kCardLayout = "awayFromCrownAxis";

/// The middle of a sheet of cards: the centre of the box of its anchors.
Vec3 middleOf(const std::vector<Vec3>& anchors)
{
    Vec3 lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vec3 hi{std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest()};
    for (const Vec3& a : anchors) {
        lo = Vec3{std::min(lo.x, a.x), std::min(lo.y, a.y), std::min(lo.z, a.z)};
        hi = Vec3{std::max(hi.x, a.x), std::max(hi.y, a.y), std::max(hi.z, a.z)};
    }
    return Vec3{(lo.x + hi.x) / 2.0f, (lo.y + hi.y) / 2.0f, (lo.z + hi.z) / 2.0f};
}

/// Every triangle of a mesh of cards turned over where it faces away from the
/// card it belongs to (`backs`, one per vertex) by the winding of the records,
/// whose front is clockwise seen from outside. The layout of a card swaps two
/// axes of the stored quad, which turns its front round, and the stored quads
/// are not all wound one way, so each triangle is judged by itself.
void faceCardsForward(geometry::Mesh& cards, const std::vector<Vec3>& backs)
{
    for (size_t t = 0; t + 2 < cards.indices.size(); t += 3) {
        const Vec3& a = cards.vertices[cards.indices[t]].position;
        const Vec3& b = cards.vertices[cards.indices[t + 1]].position;
        const Vec3& c = cards.vertices[cards.indices[t + 2]].position;
        const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z};
        const Vec3 v{c.x - a.x, c.y - a.y, c.z - a.z};
        const Vec3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        const Vec3& back = backs[cards.indices[t]];
        // the records' front lies against the cross product of the two edges
        if (n.x * back.x + n.y * back.y + n.z * back.z > 0.0f) {
            std::swap(cards.indices[t + 1], cards.indices[t + 2]);
        }
    }
}

/// The leaf cards of a sprite sheet laid out the way a document can hold them.
/// The game turns every card to its camera each frame and a document has no
/// camera, so each card looks away from the upright line through the middle of
/// its crown, tipped back by kCardTipDegrees: the crown shows from every side
/// and from above. A corner goes where the Tree program puts it for that frame,
/// its normal is the way its card faces, and so is the front of every triangle.
geometry::Mesh cardsLaidOut(const geometry::Mesh& sheet)
{
    geometry::Mesh out = sheet;
    out.rawVertices.clear();
    out.rawVertices.shrink_to_fit();
    const size_t count = std::min(out.vertices.size(), sheet.spriteAnchors.size());
    // the anchors go through the placement of the record and the offsets
    // through the frame alone: the program keeps the two apart
    std::vector<Vec3> anchors(count);
    for (size_t i = 0; i < count; ++i) {
        anchors[i] = transformPoint(sheet.spriteAnchors[i], sheet.placement);
    }
    const Vec3 middle = middleOf(anchors);
    std::vector<Vec3> backs(out.vertices.size(), Vec3{0.0f, 0.0f, 1.0f});
    for (size_t i = 0; i < count; ++i) {
        const geometry::CardFrame frame = geometry::cardFrameAway(anchors[i], middle, kCardTipDegrees);
        out.vertices[i].position = geometry::placeCardCorner(anchors[i], sheet.vertices[i].position, frame);
        out.vertices[i].normal = frame.back;
        backs[i] = frame.back;
    }
    faceCardsForward(out, backs);
    out.spriteAnchors.clear();
    out.space = geometry::Space::Game;
    out.placement = Mat4{};
    return out;
}

/// The extras of a mesh of leaf cards: how many cards, that the game turns
/// them to its camera, and the layout the document holds them in instead.
json::Value cardExtras(const geometry::Mesh& sheet)
{
    json::Value cards = json::Value::object();
    cards.set("count", sheet.vertices.size() / 4); // four corners to a card on every sheet of the game
    cards.set("turnedToCamera", true);
    cards.set("layout", kCardLayout);
    cards.set("tipDegrees", static_cast<double>(kCardTipDegrees));
    json::Value extras = json::Value::object();
    extras.set("cards", std::move(cards));
    return extras;
}

/// The mesh as the record stores it, without the raw vertex block nothing
/// downstream reads.
geometry::Mesh stored(const geometry::Mesh& mesh)
{
    geometry::Mesh out = mesh;
    out.rawVertices.clear();
    out.rawVertices.shrink_to_fit();
    return out;
}

/// One loader per pack the shared clips come from; the pack a loader keeps a
/// reference to has to stay open beside it.
struct OpenPack
{
    std::shared_ptr<const container::Pack> pack;
    std::unique_ptr<geometry::GeometryLoader> loader;
};

/// The shared clips the skeleton plays, scored by bone names the way the
/// viewer of the application lists them, the ones the record names itself
/// left out.
void loadSharedClips(const geometry::Skeleton& skeleton, const std::set<std::string>& own, const ExportContext& context,
                     GltfScene& scene, std::vector<std::string>& warnings)
{
    const Result<std::shared_ptr<const project::AnimationIndex>> index = context.animationIndex();
    if (!index) {
        warnings.push_back("no shared clips: " + index.error().message);
        return;
    }
    std::unordered_map<u32, OpenPack> packs;
    for (const project::AnimationMatch& matched : (*index)->match(skeleton)) {
        const project::AnimationSignature& signature = (*index)->clips()[matched.clip];
        if (own.count(signature.chunk) != 0) {
            continue;
        }
        auto opened = packs.find(signature.file);
        if (opened == packs.end()) {
            OpenPack entry;
            const std::filesystem::path& file = (*index)->files()[signature.file];
            Result<std::shared_ptr<const container::Pack>> pack = context.openPack(file);
            if (pack) {
                entry.pack = *pack;
                entry.loader = std::make_unique<geometry::GeometryLoader>(*entry.pack);
            } else {
                warnings.push_back(file::toUtf8(file) + ": " + pack.error().message);
            }
            opened = packs.emplace(signature.file, std::move(entry)).first;
        }
        if (!opened->second.loader) {
            continue;
        }
        Result<geometry::Animation> clip = opened->second.loader->loadAnimation(signature.chunk);
        if (!clip) {
            warnings.push_back(signature.chunk + ": " + clip.error().message);
            continue;
        }
        scene.animations.push_back(std::move(*clip));
    }
}

} // namespace

const char* clipSelectionName(ClipSelection selection)
{
    switch (selection) {
    case ClipSelection::None: return "none";
    case ClipSelection::All: return "all";
    case ClipSelection::Own: break;
    }
    return "own";
}

bool clipSelectionFromName(std::string_view name, ClipSelection& out)
{
    if (name == "none") {
        out = ClipSelection::None;
    } else if (name == "own") {
        out = ClipSelection::Own;
    } else if (name == "all") {
        out = ClipSelection::All;
    } else {
        return false;
    }
    return true;
}

size_t leaveOutHelperBoxes(GltfScene& scene)
{
    const auto helper = [](const GltfPart& part) { return geometry::isHelperBox(part.mesh); };
    const auto drawn = [](const GltfPart& part) { return !part.mesh.vertices.empty(); };
    const bool other = std::any_of(scene.parts.begin(), scene.parts.end(),
                                   [&](const GltfPart& part) { return drawn(part) && !helper(part); });
    if (!other) {
        return 0;
    }
    const size_t before = scene.parts.size();
    std::erase_if(scene.parts, helper);
    return before - scene.parts.size();
}

namespace {

/// The scene of a model as the options ask: without its helper boxes unless
/// ExportOptions::helperBoxes keeps them.
Result<GltfScene> asAsked(Result<GltfScene> scene, const ExportOptions& options)
{
    if (scene && !options.helperBoxes) {
        leaveOutHelperBoxes(*scene);
    }
    return scene;
}

} // namespace

Result<GltfScene> buildGltfScene(const container::Pack& pack, const std::string& chunk, const ExportContext& context,
                                 std::vector<std::string>& warnings, ClipSelection clips, SkinPose pose,
                                 bool* hasSkeleton)
{
    const bool rest = pose == SkinPose::Rest;
    project::PackCache own;
    project::PackCache& packs = context.packs != nullptr ? *context.packs : own;
    std::unique_ptr<project::InstallationPacks> source;
    if (const project::ChunkIndex* index = context.chunkIndex(); index != nullptr) {
        source = std::make_unique<project::InstallationPacks>(*index, packs);
    }

    const geometry::GeometryLoader loader(pack, source.get());
    const Result<geometry::Model> model = loader.loadModel(chunk);
    if (!model) {
        return model.error();
    }
    if (hasSkeleton != nullptr) {
        *hasSkeleton = model->hasSkeleton();
    }

    GltfScene scene;
    scene.name = model->name.empty() ? model->chunk : model->name;
    if (model->hasSkeleton() && !rest) {
        scene.skeleton = *model->skeleton;
    }
    if (model->scale.x != 1.0f || model->scale.y != 1.0f || model->scale.z != 1.0f) {
        warnings.push_back("the record carries a scale of " +
                           str::format("{}, {}, {}", model->scale.x, model->scale.y, model->scale.z) +
                           ", which the document leaves out: the geometry goes out at record size");
    }

    // the pose a model opens in: every bone on its rest local matrix
    std::vector<Mat4> worlds;
    const geometry::Skeleton* skeleton = model->hasSkeleton() ? &*model->skeleton : nullptr;
    if (skeleton != nullptr) {
        worlds = geometry::poseSkeleton(*skeleton, geometry::Animation{}, {}, 0);
    }

    TextureTable textures(pack, source.get(), scene, warnings);
    std::unordered_map<std::string, int> materialIndex;
    for (const geometry::ModelMesh& slot : model->meshes) {
        GltfPart part;
        part.name = slot.name.empty() ? slot.chunk : slot.name;
        if (!slot.mesh) {
            warnings.push_back("no pack of the installation holds the mesh " + slot.chunk);
            scene.parts.push_back(std::move(part));
            continue;
        }
        if (!slot.mesh->name.empty()) {
            part.name = slot.mesh->name;
        }
        // the leaf cards of a tree, which the game turns to its camera every
        // frame: the document holds them laid out about their crown
        std::optional<geometry::Mesh> cards;
        const geometry::Mesh& mesh = slot.mesh->isSpriteSheet() ? cards.emplace(cardsLaidOut(*slot.mesh)) : *slot.mesh;
        if (cards) {
            part.extras = cardExtras(*slot.mesh);
        }
        const bool palette = skeleton != nullptr && !mesh.skinIds.empty();
        if (rest) {
            // the palette applied once here: a skinned slot becomes game
            // space geometry and a rigid one carries the matrix of its bone,
            // which is what poseIntoGameSpace() does to either
            part.mesh = poseIntoGameSpace(mesh, skeleton, worlds);
        } else if (palette && !mesh.inverseBind.empty()) {
            // a skinned slot keeps the space of the record: the bind matrices
            // carry the change into game space, and the skin applies them
            part.mesh = stored(mesh);
            part.inverseBind = mesh.inverseBind;
            for (const i32 skinId : mesh.skinIds) {
                part.joints.push_back(skeleton->findSkinId(skinId));
            }
        } else if (palette && mesh.skinIds.size() == 1 && skeleton->findSkinId(mesh.skinIds[0]) >= 0) {
            // a rigid slot follows its one bone whole, so it hangs under the
            // node of the bone as the record stores it
            part.mesh = stored(mesh);
            part.bone = skeleton->findSkinId(mesh.skinIds[0]);
        } else {
            if (palette) {
                warnings.push_back("the slot " + part.name + " carries a palette of " +
                                   std::to_string(mesh.skinIds.size()) +
                                   " entries without bind matrices, so it goes out posed and without a skin");
            }
            part.mesh = poseIntoGameSpace(mesh, skeleton, worlds);
        }

        const std::string materialChunk = effectiveMaterial(slot);
        if (!materialChunk.empty()) {
            const auto known = materialIndex.find(materialChunk);
            if (known != materialIndex.end()) {
                part.material = known->second;
            } else {
                const Result<std::shared_ptr<const geometry::Material>> material = loader.material(materialChunk);
                int index = -1;
                if (!material) {
                    warnings.push_back(material.error().message);
                } else {
                    scene.materials.push_back(materialEntry(**material, materialChunk, textures, warnings));
                    index = static_cast<int>(scene.materials.size()) - 1;
                }
                materialIndex.emplace(materialChunk, index);
                part.material = index;
            }
        }
        scene.parts.push_back(std::move(part));
    }

    if (clips != ClipSelection::None && !rest) {
        if (skeleton == nullptr) {
            if (!model->animations.empty()) {
                warnings.push_back("the record names " + std::to_string(model->animations.size()) +
                                   " clips but carries no skeleton to play them, so they stay out");
            }
        } else {
            std::set<std::string> ownClips;
            for (const std::string& clipChunk : model->animations) {
                if (!ownClips.insert(clipChunk).second) {
                    continue;
                }
                Result<geometry::Animation> clip = loader.loadAnimation(clipChunk);
                if (!clip) {
                    warnings.push_back(clipChunk + ": " + clip.error().message);
                    continue;
                }
                scene.animations.push_back(std::move(*clip));
            }
            if (clips == ClipSelection::All) {
                loadSharedClips(*skeleton, ownClips, context, scene, warnings);
            }
        }
    }
    return scene;
}

bool ModelExporter::accepts(AssetKind kind) const
{
    return kind == AssetKind::Model;
}

Result<ExportOutput> ModelExporter::run(const AssetRef& asset, const ExportTarget& target, const ExportOptions& options,
                                        const ExportContext& context, const ProgressCallback& progress,
                                        const CancelToken& cancel)
{
    const std::string format = str::toLower(options.modelFormat);
    if (asset.chunk.empty()) {
        return Error("a model is a record of a pack, and this asset names none");
    }
    ClipSelection clips = ClipSelection::Own;
    if (!clipSelectionFromName(str::toLower(options.animations), clips)) {
        return Error("unknown animation selection: " + options.animations + " (own | all | none)");
    }
    if (format != "obj" && format != "gltf" && format != "glb") {
        return Error("unknown model format: " + options.modelFormat);
    }

    progress({0.1f, "reading the pack"});
    const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(context.resolve(asset));
    if (!pack) {
        return pack.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }

    if (format == "obj") {
        progress({0.3f, "reading the model"});
        ExportOutput output;
        bool hasSkeleton = false;
        const Result<GltfScene> scene = asAsked(buildGltfScene(**pack, asset.chunk, context, output.warnings,
                                                               ClipSelection::None, SkinPose::Rest, &hasSkeleton),
                                                options);
        if (!scene) {
            return scene.error();
        }
        if (hasSkeleton) {
            output.warnings.push_back("the record carries a skeleton, and OBJ carries no skin, so the document "
                                      "holds its rest pose without one");
        }
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }

        progress({0.7f, "writing"});
        const ObjOptions writerOptions{options.overwrite, target.baseName};
        const Result<ObjOutput> written = writeObj(*scene, target.file("obj"), writerOptions);
        if (!written) {
            return written.error();
        }
        output.written = written->files;
        output.bytes = written->bytes;
        output.warnings.insert(output.warnings.end(), written->warnings.begin(), written->warnings.end());
        return output;
    }

    GltfOptions writerOptions;
    writerOptions.binary = format == "glb";
    writerOptions.embedTextures = options.embedTextures;
    writerOptions.overwrite = options.overwrite;
    writerOptions.baseName = target.baseName;

    progress({0.3f, "reading the model"});
    ExportOutput output;
    const Result<GltfScene> scene =
        asAsked(buildGltfScene(**pack, asset.chunk, context, output.warnings, clips), options);
    if (!scene) {
        return scene.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }

    progress({0.7f, "writing"});
    const Result<GltfOutput> written =
        writeGltf(*scene, target.file(writerOptions.binary ? "glb" : "gltf"), writerOptions);
    if (!written) {
        return written.error();
    }
    output.written = written->files;
    output.bytes = written->bytes;
    output.warnings.insert(output.warnings.end(), written->warnings.begin(), written->warnings.end());
    return output;
}

} // namespace th::exporter
