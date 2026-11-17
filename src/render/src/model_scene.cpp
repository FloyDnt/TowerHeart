#include <th/core/log.hpp>
#include <th/image/loader.hpp>
#include <th/render/gpu_resources.hpp>
#include <th/render/model_scene.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace th::render {

namespace {

constexpr const char* kLog = "model";

/// Grows a box over the positions of a mesh in game space, deformed by the
/// pose when the mesh carries a palette. A sprite sheet is bounded by its
/// anchors grown by the longest corner offset, since a quad may face any way.
void growBounds(const geometry::Mesh& mesh, const geometry::Skeleton* skeleton, const std::vector<Mat4>& worlds,
                const glm::mat4& transform, glm::vec3& min, glm::vec3& max)
{
    if (mesh.isSpriteSheet()) {
        float reach = 0.0f;
        for (const geometry::Vertex& vertex : mesh.vertices) {
            reach = std::max(reach, glm::length(glm::vec3(vertex.position.x, vertex.position.y, vertex.position.z)));
        }
        for (const Vec3& anchor : mesh.spriteAnchors) {
            const glm::vec3 v(transform * glm::vec4(anchor.x, anchor.y, anchor.z, 1.0f));
            min = glm::min(min, v - glm::vec3(reach));
            max = glm::max(max, v + glm::vec3(reach));
        }
        return;
    }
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

/// Frames a model by the positions its box parts draw, not by the box of the
/// model record.
void boundModel(ModelScene& built)
{
    const geometry::Skeleton* skeleton = built.skeleton();
    glm::vec3 min(std::numeric_limits<float>::max());
    glm::vec3 max(std::numeric_limits<float>::lowest());
    for (const size_t i : boxParts(built.parts)) {
        const ModelPart& part = built.parts[i];
        growBounds(*part.mesh, part.skinned ? skeleton : nullptr, built.worlds, part.transform, min, max);
    }
    built.boundsMin = min;
    built.boundsMax = max;
}

/// The diffuse map a material names, with the chunk it came from so that two
/// parts of one texture end up on one GPU texture.
struct DiffuseMap
{
    std::string chunk;
    std::shared_ptr<const image::Image> image;
};

/// Everything a material record gives the renderer, read once per record.
struct MaterialMaps
{
    DiffuseMap diffuse;
    MaterialLook look;
};

/// The plane picture a slot names, out of its own pack or another one, or
/// null when the slot is empty, unresolved, unreadable or a cube map. With a
/// cache, a picture asked for before is handed out again rather than decoded.
[[nodiscard]] std::shared_ptr<const image::Image> loadPicture(const container::Pack& pack,
                                                              const geometry::PackSource* source,
                                                              const geometry::TextureSlot& slot, PictureCache* cache)
{
    if (!slot.resolved || slot.chunk.empty()) {
        return nullptr;
    }
    const container::Pack* home = pack.findRecord(slot.chunk) != nullptr ? &pack : nullptr;
    if (home == nullptr && source != nullptr) {
        home = source->packFor(slot.chunk);
    }
    if (home == nullptr) {
        return nullptr;
    }
    if (cache != nullptr) {
        if (const std::optional<std::shared_ptr<const image::Image>> known = cache->find(*home, slot.chunk)) {
            return *known;
        }
    }
    Result<image::Image> picture = image::TextureLoader(*home).load(slot.chunk);
    std::shared_ptr<const image::Image> out;
    if (picture && !picture->cubeMap) {
        out = std::make_shared<const image::Image>(std::move(*picture));
    }
    if (cache != nullptr) {
        cache->put(*home, slot.chunk, out);
    }
    return out;
}

/// Reads the look of a material record: the blend byte and the highlight off
/// the record, the pictures of its class roles out of the packs, the cutout
/// off the byte and the colour map handed in. A slot no reachable pack holds,
/// or a cube map where a plane picture is wanted, leaves its picture null.
[[nodiscard]] MaterialLook lookOf(const geometry::Material& material, const container::Pack& pack,
                                  const geometry::PackSource* source, const image::Image* diffuse, PictureCache* cache);

/// The maps of a material, or nothing when the material is missing: the
/// renderer then draws the neutral grey it keeps, which is a better part than
/// none.
[[nodiscard]] MaterialMaps loadMaterialMaps(const geometry::GeometryLoader& loader, const container::Pack& pack,
                                            const geometry::PackSource* source, const std::string& materialChunk,
                                            PictureCache* pictures)
{
    MaterialMaps maps;
    if (materialChunk.empty()) {
        return maps;
    }
    const Result<std::shared_ptr<const geometry::Material>> material = loader.material(materialChunk);
    if (!material) {
        return maps;
    }
    if (const geometry::TextureSlot* diffuse = (*material)->diffuse(); diffuse != nullptr) {
        maps.diffuse.image = loadPicture(pack, source, *diffuse, pictures);
        if (maps.diffuse.image) {
            maps.diffuse.chunk = diffuse->chunk;
        }
    }
    maps.look = lookOf(**material, pack, source, maps.diffuse.image.get(), pictures);
    return maps;
}

/// The maps of a material, read once per material record: several parts of a
/// model share one material far more often than not.
[[nodiscard]] const MaterialMaps& mapsOf(std::unordered_map<std::string, MaterialMaps>& cache,
                                         const geometry::GeometryLoader& loader, const container::Pack& pack,
                                         const geometry::PackSource* source, const std::string& materialChunk,
                                         PictureCache* pictures)
{
    const auto known = cache.find(materialChunk);
    if (known != cache.end()) {
        return known->second;
    }
    return cache.emplace(materialChunk, loadMaterialMaps(loader, pack, source, materialChunk, pictures)).first->second;
}

/// A pack and a chunk as one key. The address stands for the pack: the
/// cache lives no longer than one build, and every pack of a build is held
/// open by the caller for all of it.
std::string pictureKey(const container::Pack& pack, const std::string& chunk)
{
    return std::to_string(reinterpret_cast<std::uintptr_t>(&pack)) + "|" + chunk;
}

} // namespace

std::optional<std::shared_ptr<const image::Image>> PictureCache::find(const container::Pack& pack,
                                                                      const std::string& chunk) const
{
    const auto known = m_pictures.find(pictureKey(pack, chunk));
    if (known == m_pictures.end()) {
        return std::nullopt;
    }
    return known->second;
}

void PictureCache::put(const container::Pack& pack, const std::string& chunk,
                       std::shared_ptr<const image::Image> picture)
{
    if (picture && std::find(m_files.begin(), m_files.end(), pack.path()) == m_files.end()) {
        m_files.push_back(pack.path());
    }
    m_pictures[pictureKey(pack, chunk)] = std::move(picture);
}

namespace {

MaterialLook lookOf(const geometry::Material& material, const container::Pack& pack, const geometry::PackSource* source,
                    const image::Image* diffuse, PictureCache* cache)
{
    MaterialLook look;
    look.blendMode = geometry::blendModeOf(material);
    look.blendValue = geometry::blendValueOf(material);
    const geometry::MaterialClass* type = geometry::materialClass(material.shaderClass);
    look.alphaFromMask = type != nullptr && type->alphaFromMask;
    const bool blended = look.blendMode == geometry::BlendMode::Blend || look.blendMode == geometry::BlendMode::Effect;
    look.cutout = !blended && (look.blendMode == geometry::BlendMode::AlphaTest ||
                               (!look.alphaFromMask && diffuse != nullptr && diffuse->cutoutAlpha));
    const geometry::SpecularSettings highlight = geometry::specularOf(material);
    if (highlight.set) {
        look.specularPower = highlight.power;
        look.specularStrength = highlight.strength;
    }
    look.unlit = type != nullptr && !type->lit;
    look.vertexColor = type != nullptr ? type->vertexColor : geometry::VertexColorUse::Tint;
    if (const geometry::FillColor fill = geometry::fillColorOf(material); fill.set) {
        look.flatColor = true;
        look.color = glm::vec3(fill.r, fill.g, fill.b);
    }
    if (const geometry::TextureSlot* slot = geometry::normalMapOf(material); slot != nullptr) {
        look.normalMap = loadPicture(pack, source, *slot, cache);
        look.normalMapChunk = slot->chunk;
    }
    if (const geometry::TextureSlot* slot = geometry::specularColorMapOf(material); slot != nullptr) {
        look.specularMap = loadPicture(pack, source, *slot, cache);
        look.specularMapChunk = slot->chunk;
    }
    if (const geometry::TextureSlot* slot = geometry::maskOf(material); slot != nullptr) {
        look.mask = loadPicture(pack, source, *slot, cache);
        look.maskChunk = slot->chunk;
    }
    return look;
}

} // namespace

std::shared_ptr<GpuTexture> MaterialUploader::textureOf(const std::string& chunk, const image::Image& image, bool srgb)
{
    // a picture is keyed with the colour space it went up in: a colour map
    // is sRGB, a normal map or a mask is not
    const std::string key = chunk + (srgb ? "#srgb" : "#linear");
    if (!chunk.empty()) {
        if (const auto known = m_textures.find(key); known != m_textures.end()) {
            return known->second;
        }
    }
    auto texture = std::make_shared<GpuTexture>();
    if (Status status = texture->upload(image, srgb); !status) {
        return nullptr;
    }
    if (!chunk.empty()) {
        m_textures.emplace(key, texture);
    }
    return texture;
}

void MaterialUploader::apply(DrawMaterial& material, const std::string& diffuseChunk,
                             const std::shared_ptr<const image::Image>& diffuse, const MaterialLook& look)
{
    material.diffuse = diffuse ? textureOf(diffuseChunk, *diffuse, true) : nullptr;
    material.normalMap = look.normalMap ? textureOf(look.normalMapChunk, *look.normalMap, false) : nullptr;
    material.specularMap = look.specularMap ? textureOf(look.specularMapChunk, *look.specularMap, true) : nullptr;
    material.mask = look.mask ? textureOf(look.maskChunk, *look.mask, false) : nullptr;
    // the class says where the alpha is; without that picture there is
    // nothing honest to test, so such a part draws whole
    material.alphaFromMask = look.alphaFromMask && material.mask != nullptr;
    material.alphaTest = look.cutout && (look.alphaFromMask ? material.alphaFromMask : material.diffuse != nullptr);
    material.blend = look.blendMode == geometry::BlendMode::Blend || look.blendMode == geometry::BlendMode::Effect;
    material.unlit = look.unlit;
    material.vertexColor = look.vertexColor;
    material.flatColor = look.flatColor;
    material.color = glm::vec4(look.color, look.blendValue);
    material.specularPower = look.specularPower;
    // a handful of Metal records state a negative strength (-2 to -1); the
    // program of the game would turn their highlight into a shadow and their
    // bumps inside out, which reads as a slip of the artist, so the viewer
    // draws them without a highlight rather than with a dark one
    material.specularStrength = std::max(0.0f, look.specularStrength);
}

const geometry::Skeleton* ModelScene::skeleton() const
{
    return model.hasSkeleton() ? &*model.skeleton : nullptr;
}

size_t ModelScene::drawableParts() const
{
    size_t count = 0;
    for (const ModelPart& part : parts) {
        count += part.drawable ? 1 : 0;
    }
    return count;
}

u32 ModelScene::vertexCount() const
{
    u32 count = 0;
    for (const ModelPart& part : parts) {
        count += part.drawable ? part.vertexCount : 0;
    }
    return count;
}

u32 ModelScene::triangleCount() const
{
    u32 count = 0;
    for (const ModelPart& part : parts) {
        count += part.drawable ? part.triangleCount : 0;
    }
    return count;
}

size_t ModelScene::textureCount() const
{
    std::unordered_set<std::string> chunks;
    for (const ModelPart& part : parts) {
        if (part.drawable && part.diffuse) {
            chunks.insert(part.textureChunk);
        }
    }
    return chunks.size();
}

bool isHelperBox(const geometry::Mesh& mesh)
{
    // a cube with a normal of its own on every face: four corners per face
    constexpr size_t kVertices = 24;
    constexpr size_t kIndices = 36;
    constexpr float kHalf = 0.5f;
    // 457 of the boxes lie within a millionth of the halves; the pivot block
    // of Armory_Block_001 is 0.0004 off, the next box of that shape 0.0085
    constexpr float kTolerance = 1e-3f;
    if (mesh.vertices.size() != kVertices || mesh.indices.size() != kIndices) {
        return false;
    }
    const glm::mat4 placement = placementOf(mesh);
    glm::vec3 lo(std::numeric_limits<float>::max());
    glm::vec3 hi(std::numeric_limits<float>::lowest());
    for (const geometry::Vertex& vertex : mesh.vertices) {
        const glm::vec3 p(placement * glm::vec4(vertex.position.x, vertex.position.y, vertex.position.z, 1.0f));
        if (glm::any(glm::greaterThan(glm::abs(glm::abs(p) - kHalf), glm::vec3(kTolerance)))) {
            return false;
        }
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    // every corner at a half on every axis, and both halves met on each
    return glm::all(glm::lessThan(lo, glm::vec3(0.0f))) && glm::all(glm::greaterThan(hi, glm::vec3(0.0f)));
}

std::vector<size_t> boxParts(const std::vector<ModelPart>& parts)
{
    std::vector<size_t> body;
    std::vector<size_t> helpers;
    for (size_t i = 0; i < parts.size(); ++i) {
        const ModelPart& part = parts[i];
        if (!part.drawable || !part.mesh) {
            continue;
        }
        (isHelperBox(*part.mesh) ? helpers : body).push_back(i);
    }
    return body.empty() ? helpers : body;
}

Result<ModelScene> loadModelScene(const container::Pack& pack, const std::string& chunk,
                                  const geometry::PackSource* source, const ModelSceneOptions& options)
{
    std::optional<geometry::GeometryLoader> own;
    if (options.loader == nullptr) {
        own.emplace(pack, source);
    }
    const geometry::GeometryLoader& loader = options.loader != nullptr ? *options.loader : *own;
    Result<geometry::Model> model = loader.loadModel(chunk);
    if (!model) {
        return model.error();
    }

    ModelScene built;
    built.model = std::move(*model);
    const geometry::Skeleton* skeleton = built.skeleton();
    if (skeleton != nullptr) {
        // no clip: every bone keeps its rest local matrix, which is the pose a
        // model opens in
        built.worlds = geometry::poseSkeleton(*skeleton, geometry::Animation{}, {}, 0);
        built.animations.reserve(options.animations ? built.model.animations.size() : 0);
        for (size_t i = 0; options.animations && i < built.model.animations.size(); ++i) {
            const std::string& animationChunk = built.model.animations[i];
            Result<geometry::Animation> clip = loader.loadAnimation(animationChunk);
            if (!clip) {
                // a clip of a shared animation pack the source does not reach
                log::warning(kLog, "{}", clip.error().message);
                continue;
            }
            built.animations.push_back(std::make_shared<const geometry::Animation>(std::move(*clip)));
        }
    }

    std::unordered_map<std::string, MaterialMaps> maps;
    built.parts.reserve(built.model.meshes.size());
    for (const geometry::ModelMesh& slot : built.model.meshes) {
        ModelPart part;
        part.chunk = slot.chunk;
        part.name = slot.name;
        if (!slot.mesh) {
            part.note = "missing";
            built.parts.push_back(std::move(part));
            continue;
        }
        const geometry::Mesh& mesh = *slot.mesh;
        if (!mesh.name.empty()) {
            part.name = mesh.name;
        }
        part.materialChunk = slot.materialChunk.empty() ? mesh.materialChunk : slot.materialChunk;
        part.vertexCount = static_cast<u32>(mesh.vertices.size());
        part.triangleCount = static_cast<u32>(mesh.indices.size() / 3);
        part.skinned = skeleton != nullptr && !mesh.skinIds.empty();
        part.spriteSheet = mesh.isSpriteSheet();
        if (mesh.vertices.empty() || mesh.indices.empty()) {
            part.note = "no geometry";
            built.parts.push_back(std::move(part));
            continue;
        }
        if (part.skinned) {
            part.skinMatrices = skinPalette(mesh, *skeleton, built.worlds);
            if (part.skinMatrices.size() > kMaxPalette) {
                part.note = "bone palette of " + std::to_string(part.skinMatrices.size()) + " entries";
                part.skinMatrices.clear();
                built.parts.push_back(std::move(part));
                continue;
            }
        } else {
            part.transform = placementOf(mesh);
        }
        const MaterialMaps& map = mapsOf(maps, loader, pack, source, part.materialChunk, options.pictures);
        part.textureChunk = map.diffuse.chunk;
        part.diffuse = map.diffuse.image;
        part.look = map.look;
        part.mesh = slot.mesh;
        part.drawable = true;
        built.parts.push_back(std::move(part));
    }
    if (built.drawableParts() == 0) {
        return Error("nothing to draw in the model " + chunk);
    }
    boundModel(built);
    return built;
}

Status uploadModelScene(ModelScene& built, Scene& scene)
{
    MaterialUploader uploader;
    size_t uploaded = 0;
    for (size_t i = 0; i < built.parts.size(); ++i) {
        ModelPart& part = built.parts[i];
        part.item = -1;
        if (!part.drawable || !part.mesh) {
            continue;
        }
        auto gpu = std::make_shared<GpuMesh>();
        if (Status status = gpu->upload(*part.mesh); !status) {
            part.drawable = false;
            part.note = status.error().message;
            continue;
        }
        DrawItem item;
        item.mesh = std::move(gpu);
        item.transform = part.transform;
        item.skinMatrices = part.skinMatrices;
        item.pickId = static_cast<u32>(i + 1);
        item.visible = part.visible;
        item.spriteSheet = part.spriteSheet;
        // faces are not culled: a part wound the other way round is worth more
        // on screen than an empty place, and a closed mesh looks the same
        item.material.doubleSided = true;
        // the blend byte of the record says how the part blends or cuts out,
        // its class where the other maps and the highlight are
        uploader.apply(item.material, part.textureChunk, part.diffuse, part.look);
        part.item = static_cast<int>(scene.items.size());
        scene.items.push_back(std::move(item));
        ++uploaded;
    }
    if (uploaded == 0) {
        return Error("nothing of the model " + built.model.chunk + " reached the GPU");
    }
    return Status::success();
}

} // namespace th::render
