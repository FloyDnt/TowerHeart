#pragma once

#include <th/container/pack.hpp>
#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/model.hpp>
#include <th/image/image.hpp>
#include <th/map/map.hpp>
#include <th/map/template_index.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace th::render {

/// Opens pack files by path for the object builder. The application hands its
/// pack cache over, a test the few packs it wrote. A pack has to stay alive
/// for as long as the builder runs, which every cache of the project layer
/// guarantees by handing out shared pointers.
class PackOpener
{
public:
    PackOpener() = default;
    PackOpener(const PackOpener&) = delete;
    PackOpener& operator=(const PackOpener&) = delete;
    virtual ~PackOpener() = default;

    [[nodiscard]] virtual Result<std::shared_ptr<const container::Pack>> open(const std::filesystem::path& file) = 0;
};

/// One placed entity behind an instance matrix. The matrix itself lives in
/// MapModel::transforms, at the same index, because that array goes to the GPU
/// as it is.
struct MapInstance
{
    u32 entityId = 0;
    u32 templateId = 0;
    u32 group = 0;  // index into map.groups
    u32 entity = 0; // index into the entities of that group
    f32 scale = 1.0f;
    /// Field 33 of the template: how far away the game still draws the
    /// entity, in world units. Zero on the many templates that carry none,
    /// and those are drawn at any distance.
    f32 viewDistance = 0.0f;
    map::EntityFamily family = map::EntityFamily::Object;
    /// The template carries a random scale range and the entity a seed byte,
    /// so the scale above came out of the two rather than being the plain one.
    bool seeded = false;
    /// The model behind this instance is one of the stand-ins the map editor
    /// draws for itself (see isEditorHelperModel).
    bool editorHelper = false;
};

/// One drawable slot of a placed model: the mesh, its colour map and the
/// matrix that brings the mesh into game space. Every instance of the model
/// draws every one of these, which makes a slot one batch.
struct MapModelPart
{
    std::shared_ptr<const geometry::Mesh> mesh;
    std::shared_ptr<const image::Image> diffuse;
    std::string textureChunk;
    /// Space change of the mesh, and for a mesh tied to a single bone the
    /// matrix of that bone: applied before the instance matrix.
    glm::mat4 transform{1.0f};
    /// Box of the part in game space, transform already applied and the
    /// instance matrix not yet.
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    u32 triangleCount = 0;
    /// Item of the Scene the batch was uploaded into, -1 while there is none.
    int item = -1;
};

/// A model record read once and placed wherever the map asks for it.
struct MapModel
{
    std::string chunk;
    std::string name;
    std::filesystem::path pack; // the file the record was read from
    /// The record came out of the environment pack of the map rather than out
    /// of the first pack by sorted path.
    bool fromEnvironmentPack = false;
    /// The model carries a skeleton and its skinned parts were baked into
    /// their rest pose, so the batches hold plain game space vertices.
    bool restBaked = false;
    std::vector<MapModelPart> parts;
    /// One matrix per placement, in the order the entities were walked.
    std::vector<glm::mat4> transforms;
    std::vector<MapInstance> instances; // aligned with transforms
    /// World box of every placement: the box of the whole model carried
    /// through its matrix. Aligned with transforms, precomputed so a frustum
    /// pass over the copies costs plane tests alone.
    std::vector<glm::vec3> instanceMin;
    std::vector<glm::vec3> instanceMax;
    /// Pick id of the first instance; the rest follow it one by one, so the
    /// id of instance i is pickBase + i. Zero until numberMapPicks() ran, and
    /// the batch then goes up without per instance ids.
    u32 pickBase = 0;
    glm::vec3 boundsMin{0.0f}; // union of the part boxes
    glm::vec3 boundsMax{0.0f};
};

/// Why the entities of a map did or did not become instances. Everything here
/// is data about the game, not a fault: a third of the entities of a map are
/// logic, triggers and spawn markers that name no model at all.
struct MapObjectStats
{
    size_t entities = 0;             // entities of the file, every group
    size_t placed = 0;               // of those, the ones that became instances
    size_t noTemplateId = 0;         // field 11 is 0xFFFFFFFF
    size_t unresolvedTemplate = 0;   // no pack of the installation carries that id
    size_t templateWithoutModel = 0; // the template names no drawable record
    size_t modelMissing = 0;         // the named chunk lies in no pack
    size_t modelFailed = 0;          // the record was found but could not be read
    size_t withoutTransform = 0;     // the entity carries no position
    size_t fromEnvironmentPack = 0;  // models taken from the environment pack of the map
    size_t editorHelpers = 0;        // instances drawing a stand-in model of the editor
    size_t seededScales = 0;         // instances whose scale came out of a seed byte
    size_t scaleRanges = 0;          // instances whose template carries a scale range
    f32 minScale = 1.0f;
    f32 maxScale = 1.0f;
};

/// Every model a map places, with the instance matrices behind it. Built off
/// the OpenGL thread; uploadMapObjects() then turns the batches into draw
/// items.
struct MapObjects
{
    std::vector<MapModel> models;
    MapObjectStats stats;
    /// Pack the map names through main list item 27, empty when no pack of the
    /// installation carries that id.
    std::filesystem::path environmentPack;

    [[nodiscard]] size_t instanceCount() const;
    /// One batch per drawable slot of every placed model: the draw calls the
    /// objects of the map cost before culling.
    [[nodiscard]] size_t batchCount() const;
    /// Triangles the instances add up to, copies counted.
    [[nodiscard]] u64 triangleCount() const;
};

/// Progress of the entity walk: how many entities have been looked at.
using MapObjectProgress = std::function<void(size_t done, size_t total)>;

/// Resolves every entity of `map` to a model and collects the instance
/// matrices: entity field 11 names a template, the template names a drawable
/// record, and the record is read from the environment pack of the map when
/// that pack holds it, otherwise from the first pack by sorted path. The
/// instance matrix is the position and the rotation of the entity with the
/// scale the template range and the seed byte give.
///
/// `source` resolves the meshes, materials and pictures a model names in other
/// packs and may be null. Nothing here touches OpenGL.
[[nodiscard]] MapObjects buildMapObjects(const map::Map& map, const map::TemplateIndex& templates, PackOpener& packs,
                                         const geometry::PackSource* source, const MapObjectProgress& progress = {},
                                         const CancelToken* cancel = nullptr);

/// Uploads every batch of `built` and appends it to `scene`, noting on each
/// part the item it became. The parts of one model share one instance buffer,
/// parts naming the same picture share one texture. Needs the OpenGL context
/// to be current. A model numbered by numberMapPicks() takes its per instance
/// pick ids up beside the matrices, so the batch answers with the copy that
/// was hit rather than with one id for all of them.
[[nodiscard]] Status uploadMapObjects(MapObjects& built, Scene& scene);

/// Field 11 of an entity that names no template.
inline constexpr u32 kNoTemplateId = 0xFFFFFFFFu;

/// What one entity of a map becomes on screen.
enum class EntityPlacement : u8
{
    Model,   // its template names a drawable record some pack of the installation holds
    Marker,  // it names none, but it stands somewhere, so a marker can take its place
    Skipped, // it has no place in the world at all
};

/// Sorts one entity into the three. `tpl` is the template its field 11 names,
/// null when no pack carries that id, and `modelFound` says whether a pack
/// holds the record the template names.
///
/// An entity without a position is skipped whatever else it carries: the logic
/// records of a map (sides, squads, script agents) are of that kind, and there
/// is nowhere to put a marker for them.
[[nodiscard]] EntityPlacement placementOf(const map::Entity& entity, const map::ObjectTemplate* tpl, bool modelFound);

/// Is `modelChunk` one of the stand-in models the map editor draws for
/// entities that have no shape of their own? Two namespaces of the
/// installation hold nothing else: MAPEDITOR (the point light, the trigger
/// eye, the waypoint and minion signs, the fog and effect markers, the sound
/// spheres) and WNBLOCKERS (the boxes that block minion navigation). The
/// packs of the game name those records from templates of their own, so the
/// pack a template was read from does not tell them apart - the record they
/// draw does.
[[nodiscard]] bool isEditorHelperModel(const std::string& modelChunk);

/// Scale one entity is placed at: the range of its template sampled by its
/// seed byte, `min + (max - min) * seed / 255`. An entity without a seed keeps
/// the plain size of the model, clamped into the range of the template.
[[nodiscard]] f32 instanceScale(const map::ObjectTemplate& tpl, const map::Entity& entity);

/// Instance matrix of one entity: its position and rotation with `scale` on
/// top, T * R * S. The quaternion of the file is the row-vector rotation the
/// bone records also store, so it lands here as its column-vector transpose.
[[nodiscard]] glm::mat4 instanceTransform(const map::Entity& entity, f32 scale);

} // namespace th::render
