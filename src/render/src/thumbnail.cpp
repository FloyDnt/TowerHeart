#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/image/loader.hpp>
#include <th/render/camera.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>
#include <th/render/thumbnail.hpp>

#include <algorithm>
#include <cctype>
#include <limits>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace th::render {

namespace {

/// Multisample count of a thumbnail. The model is opaque and the clear is
/// transparent, so the resolve weighs colour and alpha by the same coverage
/// and the edge pixels come out premultiplied.
constexpr int kThumbnailSamples = 4;

/// Characters of the readable prefix; everything else becomes '_'.
[[nodiscard]] bool plainChar(char c)
{
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '-' || c == '.';
}

/// 64 bit FNV-1a over the key. A hash is enough to name a cache file: a
/// collision would show one model in place of another, never corrupt anything,
/// and 64 bits are far past the tens of thousands of assets of an installation.
[[nodiscard]] u64 hashKey(std::string_view text)
{
    u64 hash = 0xcbf29ce484222325ull;
    for (const char c : text) {
        hash ^= static_cast<u64>(static_cast<unsigned char>(c));
        hash *= 0x100000001b3ull;
    }
    return hash;
}

/// Grows a box over the positions of a mesh in game space, deformed by the
/// pose when the mesh carries a palette.
void growBounds(const geometry::Mesh& mesh, const geometry::Skeleton* skeleton, const std::vector<Mat4>& worlds,
                const glm::mat4& transform, glm::vec3& min, glm::vec3& max)
{
    if (skeleton != nullptr && !mesh.skinIds.empty()) {
        for (const Vec3& p : geometry::skinVertices(mesh, *skeleton, worlds)) {
            const glm::vec3 v(p.x, p.y, p.z);
            min = glm::min(min, v);
            max = glm::max(max, v);
        }
        return;
    }
    for (const geometry::Vertex& vertex : mesh.vertices) {
        const glm::vec3 v(transform * glm::vec4(vertex.position.x, vertex.position.y, vertex.position.z, 1.0f));
        min = glm::min(min, v);
        max = glm::max(max, v);
    }
}

/// Diffuse map of a mesh slot, or null when the material, the slot or the
/// picture is missing: the renderer then draws the neutral grey it keeps,
/// which is a better thumbnail than none.
[[nodiscard]] std::shared_ptr<GpuTexture> loadDiffuse(const geometry::GeometryLoader& loader,
                                                      const container::Pack& pack, const geometry::PackSource* source,
                                                      const std::string& materialChunk)
{
    if (materialChunk.empty()) {
        return nullptr;
    }
    const Result<std::shared_ptr<const geometry::Material>> material = loader.material(materialChunk);
    if (!material) {
        return nullptr;
    }
    const geometry::TextureSlot* diffuse = (*material)->diffuse();
    if (diffuse == nullptr || !diffuse->resolved || diffuse->chunk.empty()) {
        return nullptr;
    }
    const container::Pack* home = pack.findRecord(diffuse->chunk) != nullptr ? &pack : nullptr;
    if (home == nullptr && source != nullptr) {
        home = source->packFor(diffuse->chunk);
    }
    if (home == nullptr) {
        return nullptr;
    }
    const Result<image::Image> picture = image::TextureLoader(*home).load(diffuse->chunk);
    if (!picture) {
        return nullptr;
    }
    auto texture = std::make_shared<GpuTexture>();
    if (Status status = texture->upload(*picture, true); !status) { // a colour map, so sRGB
        return nullptr;
    }
    return texture;
}

constexpr size_t kTgaHeaderSize = 18;

} // namespace

std::string thumbnailFileName(const AssetRef& ref)
{
    const std::string key = ref.toString();
    // the prefix is taken from the key as well, never from the display name:
    // two references to the same asset then always name the same file
    const std::string readable = ref.chunk.empty() ? file::toUtf8(ref.file.stem()) : ref.chunk;
    std::string prefix;
    for (const char c : readable) {
        if (prefix.size() >= 24) {
            break;
        }
        prefix.push_back(plainChar(c) ? c : '_');
    }
    if (prefix.empty()) {
        prefix = "asset";
    }
    char hash[17] = {};
    const u64 value = hashKey(key);
    for (int i = 0; i < 16; ++i) {
        hash[15 - i] = "0123456789abcdef"[(value >> (i * 4)) & 0xf];
    }
    return prefix + "_" + hash + ".tga";
}

Result<Bytes> renderModelThumbnail(Renderer& renderer, const container::Pack& pack, const std::string& chunk,
                                   const geometry::PackSource* source, u32 size)
{
    if (size == 0) {
        return Error("a thumbnail needs a size");
    }
    const geometry::GeometryLoader loader(pack, source);
    const Result<geometry::Model> model = loader.loadModel(chunk);
    if (!model) {
        return model.error();
    }

    // no clip: every bone keeps its rest local matrix, which is the pose a
    // thumbnail wants
    std::vector<Mat4> worlds;
    const geometry::Skeleton* skeleton = model->hasSkeleton() ? &*model->skeleton : nullptr;
    if (skeleton != nullptr) {
        worlds = geometry::poseSkeleton(*skeleton, geometry::Animation{}, {}, 0);
    }

    Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f); // see the header: the tile is composited by the caller

    // framed by the positions that are actually drawn, not by the box of the
    // model record: that box bounds the whole model with room to spare, and a
    // tile of a few dozen pixels cannot afford the empty margin. It costs a
    // pass over the vertices, once, before the image goes into the cache.
    glm::vec3 min(std::numeric_limits<float>::max());
    glm::vec3 max(std::numeric_limits<float>::lowest());
    bool anyVertex = false;
    for (const geometry::ModelMesh& slot : model->meshes) {
        if (!slot.mesh || slot.mesh->vertices.empty() || slot.mesh->indices.empty()) {
            continue;
        }
        const geometry::Mesh& mesh = *slot.mesh;
        DrawItem item;
        item.mesh = std::make_shared<GpuMesh>();
        if (Status status = item.mesh->upload(mesh); !status) {
            continue;
        }
        const bool posed = skeleton != nullptr && !mesh.skinIds.empty();
        if (posed) {
            item.skinMatrices = skinPalette(mesh, *skeleton, worlds);
            if (item.skinMatrices.size() > kMaxPalette) {
                continue;
            }
        } else {
            item.transform = spaceToGame(mesh.space);
        }
        // faces are not culled: a thumbnail of a mesh wound the other way round
        // is worth more than an empty tile, and a closed mesh looks the same
        item.material.doubleSided = true;
        item.material.diffuse =
            loadDiffuse(loader, pack, source, slot.materialChunk.empty() ? mesh.materialChunk : slot.materialChunk);
        growBounds(mesh, posed ? skeleton : nullptr, worlds, item.transform, min, max);
        anyVertex = true;
        scene.items.push_back(std::move(item));
    }
    if (scene.items.empty()) {
        return Error("nothing to draw in the model " + chunk);
    }

    glm::vec3 boundsMin = min;
    glm::vec3 boundsMax = max;
    if (!anyVertex) {
        obbBounds(model->bounds, boundsMin, boundsMax);
    }
    Camera camera;
    camera.frame(boundsMin, boundsMax);
    return renderer.renderToImage(scene, camera, size, size, kThumbnailSamples);
}

ThumbnailStore::ThumbnailStore(std::filesystem::path directory) : m_directory(std::move(directory)) {}

std::filesystem::path ThumbnailStore::fileOf(const AssetRef& ref) const
{
    return m_directory / file::fromUtf8(thumbnailFileName(ref));
}

Result<Bytes> ThumbnailStore::load(Renderer& renderer, const AssetRef& ref, const container::Pack& pack,
                                   const geometry::PackSource* source, u32 size, bool* fromDisk)
{
    if (Result<Bytes> stored = read(ref, size); stored) {
        if (fromDisk != nullptr) {
            *fromDisk = true;
        }
        return stored;
    }
    if (fromDisk != nullptr) {
        *fromDisk = false;
    }
    Result<Bytes> pixels = renderModelThumbnail(renderer, pack, ref.chunk, source, size);
    if (!pixels) {
        return pixels;
    }
    if (Status status = write(ref, size, *pixels); !status) {
        return status.error();
    }
    return pixels;
}

Result<Bytes> ThumbnailStore::read(const AssetRef& ref, u32 size) const
{
    const std::filesystem::path path = fileOf(ref);
    Result<Bytes> stored = file::readAll(path);
    if (!stored) {
        return stored.error();
    }
    const Bytes& bytes = *stored;
    const size_t pixels = static_cast<size_t>(size) * size;
    if (bytes.size() != kTgaHeaderSize + pixels * 4 || bytes[2] != 2 || bytes[16] != 32 || bytes[17] != 0x28) {
        return Error("not a thumbnail of this size: " + file::toUtf8(path));
    }
    const u32 width = static_cast<u32>(bytes[12]) | static_cast<u32>(bytes[13]) << 8;
    const u32 height = static_cast<u32>(bytes[14]) | static_cast<u32>(bytes[15]) << 8;
    if (width != size || height != size) {
        return Error("not a thumbnail of this size: " + file::toUtf8(path));
    }
    Bytes rgba(pixels * 4);
    for (size_t i = 0; i < pixels; ++i) {
        const u8* bgra = bytes.data() + kTgaHeaderSize + i * 4;
        rgba[i * 4] = bgra[2];
        rgba[i * 4 + 1] = bgra[1];
        rgba[i * 4 + 2] = bgra[0];
        rgba[i * 4 + 3] = bgra[3];
    }
    return rgba;
}

Status ThumbnailStore::write(const AssetRef& ref, u32 size, const Bytes& rgba) const
{
    const size_t pixels = static_cast<size_t>(size) * size;
    if (rgba.size() != pixels * 4) {
        return Error("thumbnail pixels do not match the size");
    }
    std::error_code ec;
    std::filesystem::create_directories(m_directory, ec);
    if (ec) {
        return Error("cannot create " + file::toUtf8(m_directory) + ": " + ec.message());
    }

    // uncompressed 32 bit TGA, first row on top
    ByteWriter w;
    w.u8v(0);
    w.u8v(0);
    w.u8v(2); // uncompressed true colour
    for (u32 i = 0; i < 5; ++i) {
        w.u8v(0);
    }
    w.u16v(0);
    w.u16v(0);
    w.u16v(static_cast<u16>(size));
    w.u16v(static_cast<u16>(size));
    w.u8v(32);
    w.u8v(0x28); // eight alpha bits, first row on top
    for (size_t i = 0; i < pixels; ++i) {
        w.u8v(rgba[i * 4 + 2]);
        w.u8v(rgba[i * 4 + 1]);
        w.u8v(rgba[i * 4]);
        w.u8v(rgba[i * 4 + 3]);
    }
    return file::writeAll(fileOf(ref), w.buffer());
}

} // namespace th::render
