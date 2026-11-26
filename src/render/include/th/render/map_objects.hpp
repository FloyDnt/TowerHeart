#pragma once

#include <th/container/pack.hpp>
#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/model.hpp>
#include <th/image/image.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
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
    /// The rest of the material: its blend mode, highlight and other maps.
    MaterialLook look;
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
    /// World box of every placement: the drawn box of the model carried
    /// through its matrix. Aligned with transforms, precomputed so a frustum
    /// pass over the copies costs plane tests alone.
    std::vector<glm::vec3> instanceMin;
    std::vector<glm::vec3> instanceMax;
    /// Pick id of the first instance; the rest follow it one by one, so the
    /// id of instance i is pickBase + i. Zero until numberMapPicks() ran, and
    /// the batch then goes up without per instance ids.
    u32 pickBase = 0;
    /// Box of the model: the union of the boxes of the parts boxParts()
    /// names, so without a helper box beside other parts. The box of a pick,
    /// its pivot and the framing of a selection.
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    /// Union of the boxes of every part, a helper box too: everything a copy
    /// draws, so the box it is culled by.
    glm::vec3 drawnMin{0.0f};
    glm::vec3 drawnMax{0.0f};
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

/// A structure piece whose template lists states and whose state shown has no
/// model, a piece that names the stand-in, or one whose model holds helper
/// boxes alone while they are hidden: nothing is drawn for it, neither a model
/// nor a marker, so the viewport cannot pick it, but it keeps a pick id, so a
/// selection made elsewhere (the Outliner) holds it and the gizmo stands at
/// its place.
struct MapUndrawnPiece
{
    u32 entityId = 0;
    u32 templateId = 0;
    u32 group = 0;             // index into map.groups
    u32 entity = 0;            // index into the entities of that group
    glm::mat4 transform{1.0f}; // its instance matrix at the plain scale
    /// The model of helper boxes alone left out (geometry::helperBoxesAlone);
    /// empty for any other piece.
    std::string helperBoxModel;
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
    /// The state the structure pieces whose template lists states are drawn
    /// in, and the pieces it has no model for, in the order of the entities.
    int state = 0;
    std::vector<MapUndrawnPiece> undrawn;
    /// The states a stage of the story gives single pieces over `state`, and
    /// which of its scripts gave each (MapObjectOptions::stage).
    map::StageStates stage;
    /// The states in which a placed piece has a model, with the count of those
    /// pieces (map::structureStateCounts); filled by whoever builds the scene.
    std::vector<map::StateCount> stateCounts;
    /// The scripts of the map a stage can be made of, a base before what is
    /// laid over it (map::stageScripts); filled by whoever builds the scene.
    std::vector<map::ScriptStates> stageScripts;
    /// The meta ints the scripts that set states read by a constant name
    /// (ScriptStates::ints); filled by whoever builds the scene.
    std::set<std::string> metaIntsRead;
    /// The helper boxes were drawn (MapObjectOptions::helperBoxes).
    bool helperBoxes = false;

    /// The state a piece is drawn in: the one the stage gives it, else `state`.
    [[nodiscard]] int stateOf(u32 entityId) const { return stage.stateOf(entityId, state); }
    /// The same for an entity of any family: none for a destructible prop no
    /// stage gives a state (map::StageStates::shownState).
    [[nodiscard]] std::optional<int> shownState(const map::Entity& entity) const
    {
        return stage.shownState(entity, state);
    }
    /// The packs the pictures of the models were read from, each once.
    std::vector<std::filesystem::path> pictureFiles;

    [[nodiscard]] size_t instanceCount() const;
    /// One batch per drawable slot of every placed model: the draw calls the
    /// objects of the map cost before culling.
    [[nodiscard]] size_t batchCount() const;
    /// Triangles the instances add up to, copies counted.
    [[nodiscard]] u64 triangleCount() const;
};

/// Progress of the entity walk: how many entities have been looked at.
using MapObjectProgress = std::function<void(size_t done, size_t total)>;

/// How buildMapObjects() reads the models of a map.
struct MapObjectOptions
{
    /// Resolves the meshes, materials and pictures a model names in other
    /// packs; may be null.
    const geometry::PackSource* source = nullptr;
    MapObjectProgress progress;
    const CancelToken* cancel = nullptr;
    /// The state the structure pieces whose template lists states are drawn
    /// in (map::drawnModel); 0 when a map opens.
    int state = 0;
    /// A stage of the story: the states its scripts give single pieces, drawn
    /// over `state` (map::stageStates); empty when a map opens.
    map::StageStates stage;
    /// Draw the helper boxes of the models; off (the default) they are left
    /// out of a model that draws anything else (hideHelperBoxes), and a model
    /// of helper boxes alone is not drawn at all (MapUndrawnPiece).
    bool helperBoxes = false;
};

/// Resolves every entity of `map` to a model and collects the instance
/// matrices: entity field 11 names a template, the template names a drawable
/// record (the one of the state shown, for a structure template that lists
/// states), and the record is read from the environment pack of the map when
/// that pack holds it, otherwise from the first pack by sorted path. The
/// instance matrix is the position and the rotation of the entity with the
/// scale the template range and the seed byte give. Nothing here touches
/// OpenGL.
[[nodiscard]] MapObjects buildMapObjects(const map::Map& map, const map::TemplateIndex& templates, PackOpener& packs,
                                         const MapObjectOptions& options);

/// Uploads every batch of `built` and appends it to `scene`, noting on each
/// part the item it became. The parts of one model share one instance buffer,
/// parts naming the same picture share one texture. Needs the OpenGL context
/// to be current. A model numbered by numberMapPicks() takes its per instance
/// pick ids up beside the matrices, so the batch answers with the copy that
/// was hit rather than with one id for all of them.
[[nodiscard]] Status uploadMapObjects(MapObjects& built, Scene& scene);

/// The same upload a slice at a time: every call takes the next models of
/// the map until its time budget is spent, so a viewport can spread the work
/// over its frames instead of holding the interface for the whole map. The
/// pictures the models share go up once across the calls, and the end state
/// is the one uploadMapObjects() produces in a single call.
class MapObjectUploader
{
public:
    /// Uploads models from where the last call stopped until `budgetMs` of
    /// wall time has passed, at least one model per call so the upload always
    /// ends. The first call of a map drops the item numbers of every part, so
    /// a model still waiting is not taken for one uploaded last time. Returns
    /// how many models are still waiting.
    [[nodiscard]] Result<size_t> uploadSome(MapObjects& built, Scene& scene, double budgetMs);

    /// Starts over, for another map or the same one uploaded again.
    void reset();

    /// Models uploaded so far.
    [[nodiscard]] size_t uploaded() const { return m_next; }

private:
    MaterialUploader m_uploader;
    size_t m_next = 0;
};

// Where an entity of a map stands and what it draws is arithmetic over the
// records alone, so it lives in th_map, free of glm and of a context: the map
// exporter reads the same placements without linking a renderer.
using map::EntityPlacement;
using map::instanceScale;
using map::isEditorHelperModel;
using map::kNoTemplateId;
using map::placementOf;

/// Instance matrix of one entity: map::instanceMatrix in the column-vector
/// form glm and the GPU read, which is its transpose.
[[nodiscard]] glm::mat4 instanceTransform(const map::Entity& entity, f32 scale);

} // namespace th::render
