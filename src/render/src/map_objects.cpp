#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/model_scene.hpp>

#include <algorithm>
#include <chrono>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>

namespace th::render {

namespace {

constexpr const char* kLog = "map";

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
    baked.placement = Mat4{};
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

/// The batch of one drawable part of a model read for the viewport. A part
/// deformed by a skeleton is baked into its rest pose; a part tied to a single
/// bone rides that bone's matrix, which folds into the part transform.
MapModelPart mapPartOf(const ModelPart& part)
{
    MapModelPart out;
    out.diffuse = part.diffuse;
    out.textureChunk = part.textureChunk;
    out.look = part.look;
    out.transform = part.transform;
    if (!part.skinMatrices.empty()) {
        if (part.mesh->skinned) {
            out.mesh = std::make_shared<const geometry::Mesh>(bakeRestPose(*part.mesh, part.skinMatrices));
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
    return out;
}

/// Turns a model read for the viewport into the batches a map places, with
/// the box of the model (boxParts) and the box of everything it draws.
MapModel modelOf(const ModelScene& scene)
{
    MapModel model;
    model.chunk = scene.model.chunk;
    model.name = scene.model.name;
    const std::vector<size_t> boxed = boxParts(scene.parts);
    glm::vec3 min(std::numeric_limits<float>::max());
    glm::vec3 max(std::numeric_limits<float>::lowest());
    glm::vec3 drawnMin = min;
    glm::vec3 drawnMax = max;
    for (size_t i = 0; i < scene.parts.size(); ++i) {
        const ModelPart& part = scene.parts[i];
        if (!part.drawable || !part.mesh) {
            continue;
        }
        model.restBaked = model.restBaked || (!part.skinMatrices.empty() && part.mesh->skinned);
        MapModelPart out = mapPartOf(part);
        drawnMin = glm::min(drawnMin, out.boundsMin);
        drawnMax = glm::max(drawnMax, out.boundsMax);
        if (std::binary_search(boxed.begin(), boxed.end(), i)) {
            min = glm::min(min, out.boundsMin);
            max = glm::max(max, out.boundsMax);
        }
        model.parts.push_back(std::move(out));
    }
    if (model.parts.empty()) {
        min = max = drawnMin = drawnMax = glm::vec3(0.0f);
    }
    model.boundsMin = min;
    model.boundsMax = max;
    model.drawnMin = drawnMin;
    model.drawnMax = drawnMax;
    return model;
}

/// The walk of buildMapObjects() over the entities of a map: the packs it has
/// opened, the models it has read and the scale range it has seen.
class ObjectWalk
{
public:
    ObjectWalk(const map::TemplateIndex& templates, PackOpener& packs, const MapObjectOptions& options,
               MapObjects& built)
        : m_templates(templates), m_packs(packs), m_options(options), m_built(built)
    {}

    /// Entity `e` of group `g`: an instance of its model, a piece its state
    /// shown draws nothing for, or a count of why neither.
    void place(const map::Entity& entity, u32 g, u32 e);

    /// The counts that sum over the whole walk.
    void finish();

private:
    PackReader* readerFor(const std::filesystem::path& file);
    /// The entry of the models for `chunk`: -2 when no pack holds it, -1 when
    /// the record could not be read, kHelperBoxesAlone when it holds helper
    /// boxes alone and they are hidden.
    int modelFor(const std::string& chunk);
    static constexpr int kHelperBoxesAlone = -3;
    void addInstance(MapModel& model, const MapInstance& instance, const map::Entity& entity, bool ranged);

    const map::TemplateIndex& m_templates;
    PackOpener& m_packs;
    const MapObjectOptions& m_options;
    MapObjects& m_built;
    std::map<std::filesystem::path, PackReader> m_readers;
    // the pictures of every model of the map, decoded once each
    PictureCache m_pictures;
    // model chunk to the entry of the models, -1 or -2 for a chunk that was
    // tried and failed: a map names the same missing record hundreds of times
    // and each of them would cost another failed read
    std::unordered_map<std::string, int> m_known;
    f32 m_minScale = std::numeric_limits<f32>::max();
    f32 m_maxScale = std::numeric_limits<f32>::lowest();
};

PackReader* ObjectWalk::readerFor(const std::filesystem::path& file)
{
    const auto open = m_readers.find(file);
    if (open != m_readers.end()) {
        return open->second.loader ? &open->second : nullptr;
    }
    PackReader reader;
    Result<std::shared_ptr<const container::Pack>> pack = m_packs.open(file);
    if (!pack) {
        log::warning(kLog, "{}: {}", file::toUtf8(file), pack.error().message);
        m_readers.emplace(file, PackReader{});
        return nullptr;
    }
    reader.pack = std::move(*pack);
    reader.loader = std::make_unique<geometry::GeometryLoader>(*reader.pack, m_options.source);
    return &m_readers.emplace(file, std::move(reader)).first->second;
}

int ObjectWalk::modelFor(const std::string& chunk)
{
    if (const auto seen = m_known.find(chunk); seen != m_known.end()) {
        return seen->second;
    }
    bool fromEnvironment = false;
    const std::filesystem::path* holder =
        map::modelPackFor(m_templates, m_built.environmentPack, chunk, &fromEnvironment);
    if (holder == nullptr) {
        // no pack holds it: a different miss than a record that would not read
        m_known.emplace(chunk, -2);
        return -2;
    }
    const std::filesystem::path file = *holder;
    PackReader* reader = readerFor(file);
    if (reader == nullptr) {
        m_known.emplace(chunk, -1);
        return -1;
    }
    // through the loader of the pack, so a mesh or a material two models
    // share is parsed once; without the clips, which a copy standing in its
    // rest pose never plays
    ModelSceneOptions options;
    options.animations = false;
    options.loader = reader->loader.get();
    options.pictures = &m_pictures;
    Result<ModelScene> scene = loadModelScene(*reader->pack, chunk, m_options.source, options);
    if (!scene) {
        log::warning(kLog, "{}: {}", chunk, scene.error().message);
        m_known.emplace(chunk, -1);
        return -1;
    }
    if (!m_options.helperBoxes && geometry::helperBoxesAlone(scene->model)) {
        // drawn as the helper boxes are: a piece that names it draws nothing
        m_known.emplace(chunk, kHelperBoxesAlone);
        return kHelperBoxesAlone;
    }
    if (!m_options.helperBoxes) {
        hideHelperBoxes(*scene); // the helper boxes left out of a model that draws anything else
    }
    MapModel model = modelOf(*scene);
    if (model.parts.empty()) {
        m_known.emplace(chunk, -1);
        return -1;
    }
    model.pack = file;
    model.fromEnvironmentPack = fromEnvironment;
    const int index = static_cast<int>(m_built.models.size());
    m_built.models.push_back(std::move(model));
    m_known.emplace(chunk, index);
    return index;
}

void ObjectWalk::place(const map::Entity& entity, u32 g, u32 e)
{
    MapObjectStats& stats = m_built.stats;
    ++stats.entities;
    if (entity.templateId == kNoTemplateId) {
        ++stats.noTemplateId;
        return;
    }
    const map::ObjectTemplate* tpl = m_templates.find(entity.templateId);
    if (tpl == nullptr) {
        ++stats.unresolvedTemplate;
        return;
    }
    const std::optional<int> shown = m_options.stage.shownState(entity, m_options.state);
    const std::string standIn = map::standInModel(*tpl, shown);
    // the stand-in is drawn as the helper boxes are, with or without a list
    const std::string chunk = m_options.helperBoxes && !standIn.empty() ? standIn : map::drawnModel(*tpl, shown);
    if (chunk.empty()) {
        // a piece whose state shown has no model draws nothing, not even a
        // marker; it keeps a place for its pick
        if ((tpl->hasStates() || !standIn.empty()) && entity.hasTransform) {
            m_built.undrawn.push_back({entity.id, entity.templateId, g, e, instanceTransform(entity, 1.0f)});
        } else {
            ++stats.templateWithoutModel;
        }
        return;
    }
    if (!entity.hasTransform) {
        ++stats.withoutTransform;
        return;
    }
    const int index = modelFor(chunk);
    if (index == kHelperBoxesAlone) {
        m_built.undrawn.push_back({entity.id, entity.templateId, g, e, instanceTransform(entity, 1.0f), chunk});
        return;
    }
    if (index < 0) {
        ++(index == -2 ? stats.modelMissing : stats.modelFailed);
        return;
    }
    MapInstance instance;
    instance.entityId = entity.id;
    instance.templateId = entity.templateId;
    instance.group = g;
    instance.entity = e;
    instance.family = entity.family();
    instance.scale = instanceScale(*tpl, entity);
    instance.viewDistance = tpl->viewDistance;
    instance.seeded = entity.seedPresent && tpl->scaleMax > tpl->scaleMin;
    instance.editorHelper = isEditorHelperModel(chunk);
    addInstance(m_built.models[static_cast<size_t>(index)], instance, entity, tpl->scaleMax > tpl->scaleMin);
}

void ObjectWalk::addInstance(MapModel& model, const MapInstance& instance, const map::Entity& entity, bool ranged)
{
    MapObjectStats& stats = m_built.stats;
    stats.editorHelpers += instance.editorHelper ? 1 : 0;
    if (ranged) {
        ++stats.scaleRanges;
        m_minScale = std::min(m_minScale, instance.scale);
        m_maxScale = std::max(m_maxScale, instance.scale);
    }
    stats.seededScales += instance.seeded ? 1 : 0;
    model.transforms.push_back(instanceTransform(entity, instance.scale));
    model.instances.push_back(instance);
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    transformBounds(model.transforms.back(), model.drawnMin, model.drawnMax, lo, hi);
    model.instanceMin.push_back(lo);
    model.instanceMax.push_back(hi);
    ++stats.placed;
}

void ObjectWalk::finish()
{
    m_built.pictureFiles = m_pictures.files();
    for (const MapModel& model : m_built.models) {
        if (model.fromEnvironmentPack) {
            m_built.stats.fromEnvironmentPack += model.transforms.size();
        }
    }
    if (m_built.stats.scaleRanges > 0) {
        m_built.stats.minScale = m_minScale;
        m_built.stats.maxScale = m_maxScale;
    }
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

glm::mat4 instanceTransform(const map::Entity& entity, f32 scale)
{
    // The transpose of the row-vector matrix of the records, which is the
    // column form glm and the instance buffer read. Transposing costs nothing
    // here: the row-major array of a row-vector matrix is the column-major
    // array of its transpose, so element (i, j) of the one is element (i, j)
    // of the other - glm indexes [column][row], the stored form [row][column].
    const Mat4 stored = map::instanceMatrix(entity, scale);
    glm::mat4 matrix(1.0f);
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            matrix[i][j] = stored.at(i, j);
        }
    }
    return matrix;
}

MapObjects buildMapObjects(const map::Map& map, const map::TemplateIndex& templates, PackOpener& packs,
                           const MapObjectOptions& options)
{
    MapObjects built;
    built.state = options.state;
    built.helperBoxes = options.helperBoxes;
    built.stage = options.stage;
    // main list item 27 names a record of the environment pack, and the high
    // bits of a global id are the pack that created the record
    if (const auto found = templates.packFiles().find(map.environmentPackId()); found != templates.packFiles().end()) {
        built.environmentPack = found->second;
    }
    ObjectWalk walk(templates, packs, options, built);
    const size_t total = map.entityCount();
    size_t done = 0;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            if (options.cancel != nullptr && options.cancel->cancelled()) {
                return built;
            }
            ++done;
            if (options.progress && (done % 256 == 0 || done == total)) {
                options.progress(done, total);
            }
            walk.place(group.entities[e], static_cast<u32>(g), static_cast<u32>(e));
        }
    }
    walk.finish();
    return built;
}

Status uploadMapObjects(MapObjects& built, Scene& scene)
{
    MapObjectUploader uploader;
    const Result<size_t> left = uploader.uploadSome(built, scene, std::numeric_limits<double>::infinity());
    return left ? Status::success() : Status(left.error());
}

void MapObjectUploader::reset()
{
    m_uploader = MaterialUploader{};
    m_next = 0;
}

Result<size_t> MapObjectUploader::uploadSome(MapObjects& built, Scene& scene, double budgetMs)
{
    const auto started = std::chrono::steady_clock::now();
    if (m_next == 0) {
        for (MapModel& model : built.models) {
            for (MapModelPart& part : model.parts) {
                part.item = -1;
            }
        }
    }
    for (; m_next < built.models.size(); ++m_next) {
        MapModel& model = built.models[m_next];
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
            return status.error();
        }
        for (MapModelPart& part : model.parts) {
            auto gpu = std::make_shared<GpuMesh>();
            if (Status status = gpu->upload(*part.mesh); !status) {
                log::warning(kLog, "{}: {}", model.chunk, status.error().message);
                continue;
            }
            DrawItem item;
            item.mesh = std::move(gpu);
            item.instances = instances;
            item.transform = part.transform;
            // the leaves of the trees: quads around anchors, facing the camera
            item.spriteSheet = part.mesh->isSpriteSheet();
            // as in the model viewer: a part wound the other way round is
            // worth more on screen than an empty place
            item.material.doubleSided = true;
            m_uploader.apply(item.material, part.textureChunk, part.diffuse, part.look);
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
        const double spent =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        if (spent >= budgetMs) {
            ++m_next;
            break;
        }
    }
    return built.models.size() - m_next;
}

} // namespace th::render
