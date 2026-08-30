#include <th/core/log.hpp>
#include <th/image/loader.hpp>
#include <th/render/gpu_resources.hpp>
#include <th/render/model_scene.hpp>

#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace th::render {

namespace {

constexpr const char* kLog = "model";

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

/// The diffuse map a material names, with the chunk it came from so that two
/// parts of one texture end up on one GPU texture.
struct DiffuseMap
{
    std::string chunk;
    std::shared_ptr<const image::Image> image;
};

/// Diffuse map of a material, or nothing when the material, the slot or the
/// picture is missing: the renderer then draws the neutral grey it keeps,
/// which is a better part than none.
[[nodiscard]] DiffuseMap loadDiffuse(const geometry::GeometryLoader& loader, const container::Pack& pack,
                                     const geometry::PackSource* source, const std::string& materialChunk)
{
    if (materialChunk.empty()) {
        return {};
    }
    const Result<std::shared_ptr<const geometry::Material>> material = loader.material(materialChunk);
    if (!material) {
        return {};
    }
    const geometry::TextureSlot* diffuse = (*material)->diffuse();
    if (diffuse == nullptr || !diffuse->resolved || diffuse->chunk.empty()) {
        return {};
    }
    const container::Pack* home = pack.findRecord(diffuse->chunk) != nullptr ? &pack : nullptr;
    if (home == nullptr && source != nullptr) {
        home = source->packFor(diffuse->chunk);
    }
    if (home == nullptr) {
        return {};
    }
    Result<image::Image> picture = image::TextureLoader(*home).load(diffuse->chunk);
    if (!picture) {
        return {};
    }
    return DiffuseMap{diffuse->chunk, std::make_shared<const image::Image>(std::move(*picture))};
}

/// The diffuse map of a material, read once per material record: several parts
/// of a model share one material far more often than not.
[[nodiscard]] const DiffuseMap& diffuseOf(std::unordered_map<std::string, DiffuseMap>& cache,
                                          const geometry::GeometryLoader& loader, const container::Pack& pack,
                                          const geometry::PackSource* source, const std::string& materialChunk)
{
    const auto known = cache.find(materialChunk);
    if (known != cache.end()) {
        return known->second;
    }
    return cache.emplace(materialChunk, loadDiffuse(loader, pack, source, materialChunk)).first->second;
}

/// The texture of a part, shared with the parts naming the same chunk.
[[nodiscard]] std::shared_ptr<GpuTexture> textureOf(std::unordered_map<std::string, std::shared_ptr<GpuTexture>>& cache,
                                                    const ModelPart& part)
{
    if (!part.diffuse) {
        return nullptr;
    }
    if (!part.textureChunk.empty()) {
        if (const auto known = cache.find(part.textureChunk); known != cache.end()) {
            return known->second;
        }
    }
    auto texture = std::make_shared<GpuTexture>();
    if (Status status = texture->upload(*part.diffuse, true); !status) { // a colour map, so sRGB
        return nullptr;
    }
    if (!part.textureChunk.empty()) {
        cache.emplace(part.textureChunk, texture);
    }
    return texture;
}

} // namespace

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

Result<ModelScene> loadModelScene(const container::Pack& pack, const std::string& chunk,
                                  const geometry::PackSource* source)
{
    const geometry::GeometryLoader loader(pack, source);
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
        built.animations.reserve(built.model.animations.size());
        for (const std::string& animationChunk : built.model.animations) {
            Result<geometry::Animation> clip = loader.loadAnimation(animationChunk);
            if (!clip) {
                // a clip of a shared animation pack the source does not reach
                log::warning(kLog, "{}", clip.error().message);
                continue;
            }
            built.animations.push_back(std::make_shared<const geometry::Animation>(std::move(*clip)));
        }
    }

    glm::vec3 min(std::numeric_limits<float>::max());
    glm::vec3 max(std::numeric_limits<float>::lowest());
    std::unordered_map<std::string, DiffuseMap> maps;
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
            part.transform = spaceToGame(mesh.space);
        }
        const DiffuseMap& map = diffuseOf(maps, loader, pack, source, part.materialChunk);
        part.textureChunk = map.chunk;
        part.diffuse = map.image;
        part.mesh = slot.mesh;
        part.drawable = true;
        // framed by the positions that are actually drawn, not by the box of
        // the model record
        growBounds(mesh, part.skinned ? skeleton : nullptr, built.worlds, part.transform, min, max);
        built.parts.push_back(std::move(part));
    }
    if (built.drawableParts() == 0) {
        return Error("nothing to draw in the model " + chunk);
    }
    built.boundsMin = min;
    built.boundsMax = max;
    return built;
}

Status uploadModelScene(ModelScene& built, Scene& scene)
{
    std::unordered_map<std::string, std::shared_ptr<GpuTexture>> textures;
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
        // faces are not culled: a part wound the other way round is worth more
        // on screen than an empty place, and a closed mesh looks the same
        item.material.doubleSided = true;
        item.material.diffuse = textureOf(textures, part);
        // the colour map answers for the cutout: a material record names no
        // such flag, so the alpha of the map is what says it (isCutoutAlpha)
        item.material.alphaTest = item.material.diffuse != nullptr && part.diffuse->cutoutAlpha;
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
