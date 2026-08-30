#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/model_scene.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>

namespace th::render {

namespace {

constexpr const char* kLog = "map";

/// Namespaces whose drawable records exist for the map editor alone; a chunk
/// of either is a stand-in, not a piece of the world.
constexpr const char* kEditorNamespaces[] = {"[MAPEDITOR]", "[WNBLOCKERS]"};

/// One pack kept open with the loader reading it. A model chunk is read
/// through the loader of the pack that holds it, so the mesh and material
/// cache of that loader is shared by every template pointing into the pack.
struct PackReader
{
    std::shared_ptr<const container::Pack> pack;
    std::unique_ptr<geometry::GeometryLoader> loader;
};

/// Bakes the rest pose of a skinned part into its vertices: the palette that
/// would deform the mesh per frame is applied once here, so the batch holds
/// plain game space positions and rides the instance matrix like any prop.
/// The space change from skin to game sits in the inverse bind matrices, so
/// the result needs no rotation on top.
geometry::Mesh bakeRestPose(const geometry::Mesh& mesh, const std::vector<glm::mat4>& palette)
{
    geometry::Mesh baked = mesh;
    for (size_t i = 0; i < baked.vertices.size(); ++i) {
        const geometry::Vertex& source = mesh.vertices[i];
        const glm::vec4 position(source.position.x, source.position.y, source.position.z, 1.0f);
        const glm::vec3 normal(source.normal.x, source.normal.y, source.normal.z);
        glm::vec3 movedPosition(0.0f);
        glm::vec3 movedNormal(0.0f);
        for (u32 k = 0; k < 4; ++k) {
            const f32 weight = source.boneWeight[k];
            const size_t entry = source.boneIndex[k];
            if (weight == 0.0f || entry >= palette.size()) {
                continue;
            }
            movedPosition += weight * glm::vec3(palette[entry] * position);
            movedNormal += weight * (glm::mat3(palette[entry]) * normal);
        }
        geometry::Vertex& target = baked.vertices[i];
        target.position = Vec3{movedPosition.x, movedPosition.y, movedPosition.z};
        const float length = glm::length(movedNormal);
        if (length > 0.0f) {
            movedNormal /= length;
            target.normal = Vec3{movedNormal.x, movedNormal.y, movedNormal.z};
        }
    }
    baked.space = geometry::Space::Game;
    baked.skinned = false;
    baked.skinIds.clear();
    baked.inverseBind.clear();
    // the block of the record still holds the stored positions, and nothing
    // rewrites it here: the mesh is handed to the GPU from its decoded
    // vertices instead
    baked.rawVertices.clear();
    return baked;
}

/// Box of the drawn positions of a mesh after `transform`.
void meshBounds(const geometry::Mesh& mesh, const glm::mat4& transform, glm::vec3& min, glm::vec3& max)
{
    min = glm::vec3(std::numeric_limits<float>::max());
    max = glm::vec3(std::numeric_limits<float>::lowest());
    for (const geometry::Vertex& vertex : mesh.vertices) {
        const glm::vec3 moved(transform * glm::vec4(vertex.position.x, vertex.position.y, vertex.position.z, 1.0f));
        min = glm::min(min, moved);
        max = glm::max(max, moved);
    }
    if (mesh.vertices.empty()) {
        min = glm::vec3(0.0f);
        max = glm::vec3(0.0f);
    }
}

/// Turns a model read for the viewport into the batches a map places. A part
/// deformed by a skeleton is baked into its rest pose; a part tied to a single
/// bone rides that bone's matrix, which folds into the part transform.
MapModel modelOf(const ModelScene& scene)
{
    MapModel model;
    model.chunk = scene.model.chunk;
    model.name = scene.model.name;
    glm::vec3 min(std::numeric_limits<float>::max());
    glm::vec3 max(std::numeric_limits<float>::lowest());
    for (const ModelPart& part : scene.parts) {
        if (!part.drawable || !part.mesh) {
            continue;
        }
        MapModelPart out;
        out.diffuse = part.diffuse;
        out.textureChunk = part.textureChunk;
        out.transform = part.transform;
        if (!part.skinMatrices.empty()) {
            if (part.mesh->skinned) {
                out.mesh = std::make_shared<const geometry::Mesh>(bakeRestPose(*part.mesh, part.skinMatrices));
                model.restBaked = true;
            } else {
                // a palette of one on a mesh without bone columns: the whole
                // mesh rides that matrix, exactly as the renderer draws it
                out.mesh = part.mesh;
                out.transform = part.transform * part.skinMatrices.front();
            }
        } else {
            out.mesh = part.mesh;
        }
        out.triangleCount = part.triangleCount;
        meshBounds(*out.mesh, out.transform, out.boundsMin, out.boundsMax);
        min = glm::min(min, out.boundsMin);
        max = glm::max(max, out.boundsMax);
        model.parts.push_back(std::move(out));
    }
    if (model.parts.empty()) {
        min = glm::vec3(0.0f);
        max = glm::vec3(0.0f);
    }
    model.boundsMin = min;
    model.boundsMax = max;
    return model;
}

} // namespace

size_t MapObjects::instanceCount() const
{
    size_t count = 0;
    for (const MapModel& model : models) {
        count += model.transforms.size();
    }
    return count;
}

size_t MapObjects::batchCount() const
{
    size_t count = 0;
    for (const MapModel& model : models) {
        count += model.transforms.empty() ? 0 : model.parts.size();
    }
    return count;
}

u64 MapObjects::triangleCount() const
{
    u64 count = 0;
    for (const MapModel& model : models) {
        u64 perInstance = 0;
        for (const MapModelPart& part : model.parts) {
            perInstance += part.triangleCount;
        }
        count += perInstance * model.transforms.size();
    }
    return count;
}

EntityPlacement placementOf(const map::Entity& entity, const map::ObjectTemplate* tpl, bool modelFound)
{
    if (!entity.hasTransform) {
        return EntityPlacement::Skipped;
    }
    if (entity.templateId == kNoTemplateId || tpl == nullptr || tpl->modelChunk.empty() || !modelFound) {
        return EntityPlacement::Marker;
    }
    return EntityPlacement::Model;
}

bool isEditorHelperModel(const std::string& modelChunk)
{
    for (const char* prefix : kEditorNamespaces) {
        if (modelChunk.rfind(prefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

f32 instanceScale(const map::ObjectTemplate& tpl, const map::Entity& entity)
{
    const f32 min = tpl.scaleMin;
    const f32 max = tpl.scaleMax;
    if (!(max > min)) {
        return 1.0f;
    }
    if (!entity.seedPresent) {
        // the ranges of the game sit around one and are a tenth of a unit
        // wide, and the entities that carry no seed were never rolled, so the
        // model stands at its stored size
        return std::clamp(1.0f, min, max);
    }
    return min + (max - min) * static_cast<f32>(entity.seed) / 255.0f;
}

glm::mat4 instanceTransform(const map::Entity& entity, f32 scale)
{
    // the quaternions of the files are read the way the bone records are read:
    // the rotation they describe is the row-vector one, whose transpose is the
    // column-vector matrix glm builds from the same four numbers
    glm::quat rotation(entity.rotation.w, entity.rotation.x, entity.rotation.y, entity.rotation.z);
    const float length = glm::length(rotation);
    rotation = length > 0.0f ? rotation / length : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    glm::mat4 matrix = glm::mat4_cast(rotation);
    matrix[3] = glm::vec4(entity.position.x, entity.position.y, entity.position.z, 1.0f);
    if (scale != 1.0f) {
        matrix = glm::scale(matrix, glm::vec3(scale));
    }
    return matrix;
}

MapObjects buildMapObjects(const map::Map& map, const map::TemplateIndex& templates, PackOpener& packs,
                           const geometry::PackSource* source, const MapObjectProgress& progress,
                           const CancelToken* cancel)
{
    MapObjects built;
    // main list item 27 names a record of the environment pack, and the high
    // bits of a global id are the pack that created the record
    if (const auto found = templates.packFiles().find(map.environmentPackId()); found != templates.packFiles().end()) {
        built.environmentPack = found->second;
    }

    std::map<std::filesystem::path, PackReader> readers;
    // model chunk to the entry of built.models, -1 for a chunk that was tried
    // and could not be read: a map names the same missing record hundreds of
    // times and each of them would cost another failed read
    std::unordered_map<std::string, int> known;
    f32 minScale = std::numeric_limits<f32>::max();
    f32 maxScale = std::numeric_limits<f32>::lowest();

    const auto readerFor = [&](const std::filesystem::path& file) -> PackReader* {
        const auto open = readers.find(file);
        if (open != readers.end()) {
            return open->second.loader ? &open->second : nullptr;
        }
        PackReader reader;
        Result<std::shared_ptr<const container::Pack>> pack = packs.open(file);
        if (!pack) {
            log::warning(kLog, "{}: {}", file::toUtf8(file), pack.error().message);
            readers.emplace(file, PackReader{});
            return nullptr;
        }
        reader.pack = std::move(*pack);
        reader.loader = std::make_unique<geometry::GeometryLoader>(*reader.pack, source);
        return &readers.emplace(file, std::move(reader)).first->second;
    };

    const auto modelFor = [&](const std::string& chunk) -> int {
        if (const auto seen = known.find(chunk); seen != known.end()) {
            return seen->second;
        }
        const std::vector<std::filesystem::path>& holders = templates.modelPacksOf(chunk);
        if (holders.empty()) {
            // no pack holds it: a different miss than a record that would not read
            known.emplace(chunk, -2);
            return -2;
        }
        // the environment pack of the map wins over the first pack by sorted
        // path: copies of one template point at their own pack's copy of the
        // geometry, and the map loaded that pack for a reason
        std::filesystem::path file = holders.front();
        bool fromEnvironment = false;
        if (!built.environmentPack.empty()) {
            for (const std::filesystem::path& holder : holders) {
                if (holder == built.environmentPack) {
                    file = holder;
                    fromEnvironment = true;
                    break;
                }
            }
        }
        PackReader* reader = readerFor(file);
        if (reader == nullptr) {
            known.emplace(chunk, -1);
            return -1;
        }
        Result<ModelScene> scene = loadModelScene(*reader->pack, chunk, source);
        if (!scene) {
            log::warning(kLog, "{}: {}", chunk, scene.error().message);
            known.emplace(chunk, -1);
            return -1;
        }
        MapModel model = modelOf(*scene);
        if (model.parts.empty()) {
            known.emplace(chunk, -1);
            return -1;
        }
        model.pack = file;
        model.fromEnvironmentPack = fromEnvironment;
        const int index = static_cast<int>(built.models.size());
        built.models.push_back(std::move(model));
        known.emplace(chunk, index);
        return index;
    };

    size_t total = 0;
    for (const map::EntityGroup& group : map.groups) {
        total += group.entities.size();
    }
    size_t done = 0;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            if (cancel != nullptr && cancel->cancelled()) {
                return built;
            }
            ++done;
            if (progress && (done % 256 == 0 || done == total)) {
                progress(done, total);
            }
            const map::Entity& entity = group.entities[e];
            ++built.stats.entities;
            if (entity.templateId == kNoTemplateId) {
                ++built.stats.noTemplateId;
                continue;
            }
            const map::ObjectTemplate* tpl = templates.find(entity.templateId);
            if (tpl == nullptr) {
                ++built.stats.unresolvedTemplate;
                continue;
            }
            if (tpl->modelChunk.empty()) {
                ++built.stats.templateWithoutModel;
                continue;
            }
            if (!entity.hasTransform) {
                ++built.stats.withoutTransform;
                continue;
            }
            const int index = modelFor(tpl->modelChunk);
            if (index == -2) {
                ++built.stats.modelMissing;
                continue;
            }
            if (index < 0) {
                ++built.stats.modelFailed;
                continue;
            }

            MapModel& model = built.models[static_cast<size_t>(index)];
            MapInstance instance;
            instance.entityId = entity.id;
            instance.templateId = entity.templateId;
            instance.group = static_cast<u32>(g);
            instance.entity = static_cast<u32>(e);
            instance.family = entity.family();
            instance.scale = instanceScale(*tpl, entity);
            instance.viewDistance = tpl->viewDistance;
            instance.seeded = entity.seedPresent && tpl->scaleMax > tpl->scaleMin;
            instance.editorHelper = isEditorHelperModel(tpl->modelChunk);
            built.stats.editorHelpers += instance.editorHelper ? 1 : 0;
            if (tpl->scaleMax > tpl->scaleMin) {
                ++built.stats.scaleRanges;
                minScale = std::min(minScale, instance.scale);
                maxScale = std::max(maxScale, instance.scale);
            }
            built.stats.seededScales += instance.seeded ? 1 : 0;
            model.transforms.push_back(instanceTransform(entity, instance.scale));
            model.instances.push_back(instance);
            glm::vec3 lo(0.0f);
            glm::vec3 hi(0.0f);
            transformBounds(model.transforms.back(), model.boundsMin, model.boundsMax, lo, hi);
            model.instanceMin.push_back(lo);
            model.instanceMax.push_back(hi);
            ++built.stats.placed;
        }
    }

    for (const MapModel& model : built.models) {
        if (model.fromEnvironmentPack) {
            built.stats.fromEnvironmentPack += model.transforms.size();
        }
    }
    if (built.stats.scaleRanges > 0) {
        built.stats.minScale = minScale;
        built.stats.maxScale = maxScale;
    }
    return built;
}

Status uploadMapObjects(MapObjects& built, Scene& scene)
{
    std::unordered_map<std::string, std::shared_ptr<GpuTexture>> textures;
    for (MapModel& model : built.models) {
        for (MapModelPart& part : model.parts) {
            part.item = -1;
        }
        if (model.transforms.empty()) {
            continue;
        }
        // the ids are a run from the base of the model, so nothing beside the
        // matrices has to be kept to hand them over
        std::vector<u32> ids;
        if (model.pickBase != 0) {
            ids.resize(model.transforms.size());
            for (size_t i = 0; i < ids.size(); ++i) {
                ids[i] = model.pickBase + static_cast<u32>(i);
            }
        }
        auto instances = std::make_shared<GpuInstances>();
        if (Status status = instances->upload(model.transforms, ids); !status) {
            return status;
        }
        for (MapModelPart& part : model.parts) {
            auto gpu = std::make_shared<GpuMesh>();
            if (Status status = gpu->upload(*part.mesh); !status) {
                log::warning(kLog, "{}: {}", model.chunk, status.error().message);
                continue;
            }
            std::shared_ptr<GpuTexture> texture;
            if (part.diffuse) {
                const auto shared = textures.find(part.textureChunk);
                if (!part.textureChunk.empty() && shared != textures.end()) {
                    texture = shared->second;
                } else {
                    texture = std::make_shared<GpuTexture>();
                    if (Status status = texture->upload(*part.diffuse, true); !status) { // a colour map, so sRGB
                        texture.reset();
                    } else if (!part.textureChunk.empty()) {
                        textures.emplace(part.textureChunk, texture);
                    }
                }
            }

            DrawItem item;
            item.mesh = std::move(gpu);
            item.instances = instances;
            item.transform = part.transform;
            item.material.diffuse = std::move(texture);
            // as in the model viewer: a part wound the other way round is
            // worth more on screen than an empty place
            item.material.doubleSided = true;
            item.material.alphaTest = item.material.diffuse != nullptr && part.diffuse->cutoutAlpha;
            item.hasBounds = true;
            item.boundsMin = glm::vec3(std::numeric_limits<float>::max());
            item.boundsMax = glm::vec3(std::numeric_limits<float>::lowest());
            for (const glm::mat4& transform : model.transforms) {
                glm::vec3 lo(0.0f);
                glm::vec3 hi(0.0f);
                transformBounds(transform, part.boundsMin, part.boundsMax, lo, hi);
                item.boundsMin = glm::min(item.boundsMin, lo);
                item.boundsMax = glm::max(item.boundsMax, hi);
            }
            part.item = static_cast<int>(scene.items.size());
            scene.items.push_back(std::move(item));
        }
    }
    return Status::success();
}

} // namespace th::render
