// The helper box of the models: a mesh of 24 vertices and 12 triangles with
// its corners at -0.5 and 0.5, left out of the box of a model that draws
// anything else (render::boxParts). Made parts, the throne and the hull piece
// of the Tower, and the census of the installation ([.sweep]).

#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/core/content_root.hpp>
#include <th/export/gltf_writer.hpp>
#include <th/export/map_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/model_exporter.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/map/template_index.hpp>
#include <th/render/gpu_resources.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/model_scene.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

const std::string kThroneModel = "[OVERLORDTOWER_BROKEN_OPTIMIZED]OBJ\\140";
const std::string kHullModel = "[OVERLORDTOWER_BROKEN_OPTIMIZED]OBJ\\23";

/// A box of 24 vertices, four corners on each face, and 12 triangles, its
/// corners at `centre` plus or minus `half`.
std::shared_ptr<geometry::Mesh> boxMesh(const glm::vec3& centre, const glm::vec3& half)
{
    auto mesh = std::make_shared<geometry::Mesh>();
    for (int axis = 0; axis < 3; ++axis) {
        for (const float side : {-1.0f, 1.0f}) {
            const u32 first = static_cast<u32>(mesh->vertices.size());
            for (int corner = 0; corner < 4; ++corner) {
                glm::vec3 p = centre;
                p[axis] += side * half[axis];
                p[(axis + 1) % 3] += ((corner & 1) != 0 ? 1.0f : -1.0f) * half[(axis + 1) % 3];
                p[(axis + 2) % 3] += ((corner & 2) != 0 ? 1.0f : -1.0f) * half[(axis + 2) % 3];
                geometry::Vertex vertex;
                vertex.position = Vec3{p.x, p.y, p.z};
                mesh->vertices.push_back(vertex);
            }
            for (const u32 k : {0u, 1u, 3u, 0u, 3u, 2u}) {
                mesh->indices.push_back(first + k);
            }
        }
    }
    return mesh;
}

render::ModelPart partOf(std::shared_ptr<const geometry::Mesh> mesh)
{
    render::ModelPart part;
    part.mesh = std::move(mesh);
    part.drawable = true;
    return part;
}

/// The box of the positions of a part as its transform places them.
void boxOf(const render::ModelPart& part, glm::vec3& lo, glm::vec3& hi)
{
    lo = glm::vec3(std::numeric_limits<float>::max());
    hi = glm::vec3(std::numeric_limits<float>::lowest());
    for (const geometry::Vertex& vertex : part.mesh->vertices) {
        const glm::vec3 p(part.transform * glm::vec4(vertex.position.x, vertex.position.y, vertex.position.z, 1.0f));
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
}

bool holds(const glm::vec3& lo, const glm::vec3& hi, const Vec3& point)
{
    const glm::vec3 p(point.x, point.y, point.z);
    return glm::all(glm::greaterThanEqual(p, lo)) && glm::all(glm::lessThanEqual(p, hi));
}

render::ModelScene modelOf(const Installation& installation, const std::string& chunk)
{
    const container::Pack* pack = installation.source->packFor(chunk);
    INFO(chunk);
    REQUIRE(pack != nullptr);
    Result<render::ModelScene> built = render::loadModelScene(*pack, chunk, installation.source.get());
    REQUIRE(built);
    return std::move(*built);
}

} // namespace

TEST_CASE("the box of a model leaves its helper box out while it draws anything else", "[render]")
{
    const std::shared_ptr<const geometry::Mesh> helper = boxMesh(glm::vec3(0.0f), glm::vec3(0.5f));
    const std::shared_ptr<const geometry::Mesh> body =
        boxMesh(glm::vec3(56.7f, 1.5f, 4.0f), glm::vec3(1.4f, 1.5f, 1.2f));
    CHECK(render::isHelperBox(*helper));
    CHECK_FALSE(render::isHelperBox(*body));
    // the shape away from the origin, of another size, or moved by the
    // placement of its mesh is a part like any other
    CHECK_FALSE(render::isHelperBox(*boxMesh(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.5f))));
    CHECK_FALSE(render::isHelperBox(*boxMesh(glm::vec3(0.0f), glm::vec3(0.6f))));
    std::shared_ptr<geometry::Mesh> placed = boxMesh(glm::vec3(0.0f), glm::vec3(0.5f));
    placed->placement.at(3, 0) = 3.0f;
    CHECK_FALSE(render::isHelperBox(*placed));

    // a body with a helper box, either way round (the throne names it second,
    // the hull piece of the tower first): the body alone
    CHECK(render::boxParts({partOf(body), partOf(helper)}) == std::vector<size_t>{0});
    CHECK(render::boxParts({partOf(helper), partOf(body), partOf(body)}) == std::vector<size_t>{1, 2});
    // the helper box alone keeps it, and so does a body alone
    CHECK(render::boxParts({partOf(helper)}) == std::vector<size_t>{0});
    CHECK(render::boxParts({partOf(helper), partOf(helper)}) == std::vector<size_t>{0, 1});
    CHECK(render::boxParts({partOf(body)}) == std::vector<size_t>{0});
    // a slot whose mesh no pack holds is no part of the box
    render::ModelPart missing;
    missing.note = "missing";
    CHECK(render::boxParts({missing, partOf(helper)}) == std::vector<size_t>{1});
    CHECK(render::boxParts({missing}).empty());
}

TEST_CASE("a view and an export leave the helper box out of a model that draws anything else", "[render][export]")
{
    const std::shared_ptr<const geometry::Mesh> helper = boxMesh(glm::vec3(0.0f), glm::vec3(0.5f));
    const std::shared_ptr<const geometry::Mesh> body =
        boxMesh(glm::vec3(56.7f, 1.5f, 4.0f), glm::vec3(1.4f, 1.5f, 1.2f));
    render::ModelScene scene;
    scene.parts = {partOf(body), partOf(helper)};
    render::hideHelperBoxes(scene);
    CHECK(scene.parts[0].drawable);
    CHECK_FALSE(scene.parts[1].drawable);
    // a model of helper boxes alone keeps them, as its box does
    render::ModelScene alone;
    alone.parts = {partOf(helper)};
    render::hideHelperBoxes(alone);
    CHECK(alone.parts[0].drawable);

    // an export: the slot of the box taken out, the body kept; alone it stays
    exporter::GltfScene written;
    written.parts.resize(2);
    written.parts[0].mesh = *body;
    written.parts[1].mesh = *helper;
    CHECK(exporter::leaveOutHelperBoxes(written) == 1);
    REQUIRE(written.parts.size() == 1);
    CHECK_FALSE(geometry::isHelperBox(written.parts[0].mesh));
    exporter::GltfScene lone;
    lone.parts.resize(1);
    lone.parts[0].mesh = *helper;
    CHECK(exporter::leaveOutHelperBoxes(lone) == 0);
    CHECK(lone.parts.size() == 1);
}

TEST_CASE("the throne of the tower draws and exports without its helper box unless asked", "[render][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    REQUIRE(TemplateFixture::instance().index() != nullptr);
    // the model viewer
    render::ModelScene throne = modelOf(*installation, kThroneModel);
    render::hideHelperBoxes(throne);
    CHECK(throne.parts[0].drawable);
    CHECK_FALSE(throne.parts[1].drawable);

    // the map: the throne draws one part, two with the helper boxes asked for
    const Result<map::Map> tower = map::loadMap(mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(tower);
    CachePacks opener(installation->packs);
    std::map<bool, size_t> parts;
    for (const bool shown : {false, true}) {
        render::MapObjectOptions options;
        options.source = installation->source.get();
        options.helperBoxes = shown;
        const render::MapObjects objects =
            render::buildMapObjects(*tower, *TemplateFixture::instance().index(), opener, options);
        CHECK(objects.helperBoxes == shown);
        for (const render::MapModel& model : objects.models) {
            parts[shown] += model.chunk == kThroneModel ? model.parts.size() : 0;
        }
    }
    CHECK(parts == std::map<bool, size_t>{{false, 1}, {true, 2}});

    // the document of an export
    exporter::ExportContext context;
    context.gameRoot = root;
    context.packs = &installation->packs;
    context.catalog = installation->catalog.get();
    const container::Pack* pack = installation->source->packFor(kThroneModel);
    REQUIRE(pack != nullptr);
    std::vector<std::string> warnings;
    Result<exporter::GltfScene> scene = exporter::buildGltfScene(*pack, kThroneModel, context, warnings);
    REQUIRE(scene);
    REQUIRE(scene->parts.size() == 2);
    CHECK(exporter::leaveOutHelperBoxes(*scene) == 1);
    CHECK(scene->parts.size() == 1);
}

TEST_CASE("the throne of the tower is boxed by its throne mesh and the hull piece by its other meshes",
          "[render][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);

    // the throne mesh and the helper box at the origin, which carries the
    // volumes of the model and the sphere it reports
    const render::ModelScene throne = modelOf(*installation, kThroneModel);
    REQUIRE(throne.parts.size() == 2);
    CHECK(throne.parts[1].chunk == "[OVERLORDTOWER_BROKEN_OPTIMIZED]MESH\\0");
    CHECK(throne.parts[1].materialChunk.empty());
    CHECK(render::isHelperBox(*throne.parts[1].mesh));
    CHECK_FALSE(throne.parts[1].mesh->boxes.empty());
    CHECK(render::boxParts(throne.parts) == std::vector<size_t>{0});
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    boxOf(throne.parts[0], lo, hi);
    CHECK(throne.boundsMin == lo);
    CHECK(throne.boundsMax == hi);
    CHECK(lo.x == Approx(55.26f).margin(0.01f));
    CHECK(hi.x == Approx(58.07f).margin(0.01f));
    CHECK(holds(lo, hi, throne.model.volumeSphere.center));

    // the hull piece names that very box first, with the floor material of
    // the pack: its box is the one of its other 17 meshes, and the sphere it
    // reports, the throne's, lies outside it
    const render::ModelScene hull = modelOf(*installation, kHullModel);
    REQUIRE(hull.parts.size() == 18);
    CHECK(hull.parts[0].chunk == throne.parts[1].chunk);
    CHECK(hull.parts[0].materialChunk == "[OVERLORDTOWER_BROKEN_OPTIMIZED]MAT\\0");
    const std::vector<size_t> boxed = render::boxParts(hull.parts);
    CHECK(boxed.size() == 17);
    CHECK(boxed.front() == 1);
    const Vec3& sphere = hull.model.volumeSphere.center;
    CHECK(sphere.x == throne.model.volumeSphere.center.x);
    CHECK(sphere.y == throne.model.volumeSphere.center.y);
    CHECK(sphere.z == throne.model.volumeSphere.center.z);
    CHECK_FALSE(holds(hull.boundsMin, hull.boundsMax, sphere));
}

namespace {

bool endsWith(const std::string& text, const std::string& tail)
{
    return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}

std::string lowered(std::string text)
{
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

/// The name of the material a chunk names, "(none)" for no chunk.
std::string materialName(const geometry::GeometryLoader& loader, const std::string& chunk)
{
    if (chunk.empty()) {
        return "(none)";
    }
    const Result<std::shared_ptr<const geometry::Material>> material = loader.material(chunk);
    return material ? (*material)->name : "(unresolved)";
}

/// The helper boxes among the mesh records of the installation.
struct MeshCount
{
    size_t meshes = 0;
    size_t boxes = 0;
    size_t lambert = 0; // the name ends in lambert1, the default shader of the modelling tool
    size_t volumes = 0; // field 50 carries volumes
    std::map<std::string, size_t> crossing;
    std::map<std::string, size_t> ownMaterial; // by the name of the material the record names itself
    std::set<std::string> chunks;
};

void countMeshRecords(MeshCount& count, const geometry::GeometryLoader& loader)
{
    for (const container::AssetRecord* record : loader.meshes()) {
        const Result<std::shared_ptr<const geometry::Mesh>> mesh = loader.mesh(record->chunk);
        if (!mesh) {
            continue;
        }
        ++count.meshes;
        const geometry::Mesh& m = **mesh;
        if (!render::isHelperBox(m)) {
            continue;
        }
        ++count.boxes;
        const bool lambert = endsWith(m.name, "lambert1");
        count.lambert += lambert ? 1 : 0;
        count.volumes += m.boxes.empty() ? 0 : 1;
        count.crossing[std::string(lambert ? "lambert1" : "other name") + (m.boxes.empty() ? "" : ", volumes")] += 1;
        count.ownMaterial[materialName(loader, m.materialChunk)] += 1;
        count.chunks.insert(m.chunk);
    }
}

/// A model record with a helper box beside other meshes, the pack held: the
/// cache may drop a pack it no longer holds.
struct BesideRecord
{
    std::shared_ptr<const container::Pack> pack;
    std::string chunk;
    std::string helperKey; // the pack and the chunk of its first helper box
};

/// The mesh slots of the model records: the helper boxes and the slots
/// without a material that are no helper box.
struct SlotCount
{
    size_t models = 0;
    size_t boxModels = 0;
    size_t slots = 0;
    std::map<std::string, size_t> material; // of a helper box slot, by name
    size_t lambert = 0;
    size_t volumes = 0;
    size_t onBone = 0; // the slot rides a bone of the model
    size_t alone = 0;  // models of helper boxes alone
    std::map<std::string, size_t> carrier;
    std::map<std::string, size_t> bare;
    std::set<std::string> named;          // mesh chunks some slot names
    std::map<std::string, size_t> namers; // pack and helper box chunk -> model records naming it
    std::set<std::string> aloneChunks;
    std::set<std::string> besideChunks;
    std::vector<BesideRecord> beside;
};

std::string bareKind(const geometry::Mesh& mesh)
{
    const std::string name = lowered(mesh.name);
    const auto has = [&name](const char* word) { return name.find(word) != std::string::npos; };
    if (mesh.isSpriteSheet()) {
        return "sprite sheet";
    }
    if (has("walk")) {
        return "walk mesh";
    }
    if (has("coll") || has("phys") || has("hit") || has("footprint")) {
        return "collision by its name";
    }
    return mesh.vertices.size() == 24 && mesh.indices.size() == 36 ? "box of another size or place" : "other";
}

void countHelperSlot(SlotCount& count, const geometry::GeometryLoader& loader, const geometry::ModelMesh& slot,
                     const std::string& material)
{
    const geometry::Mesh& mesh = *slot.mesh;
    ++count.slots;
    count.material[materialName(loader, material)] += 1;
    count.lambert += endsWith(mesh.name, "lambert1") ? 1 : 0;
    count.volumes += mesh.boxes.empty() ? 0 : 1;
    count.onBone += slot.skinIds.empty() ? 0 : 1;
}

void countModelRecord(SlotCount& count, const geometry::GeometryLoader& loader,
                      const std::shared_ptr<const container::Pack>& pack, const geometry::Model& model)
{
    ++count.models;
    std::string helperKey;
    size_t others = 0;
    bool boxCarries = false;
    bool otherCarries = false;
    for (const geometry::ModelMesh& slot : model.meshes) {
        if (!slot.mesh) {
            continue;
        }
        count.named.insert(slot.mesh->chunk);
        const std::string material = slot.materialChunk.empty() ? slot.mesh->materialChunk : slot.materialChunk;
        if (render::isHelperBox(*slot.mesh)) {
            const std::string key = file::toUtf8(pack->path()) + "|" + slot.mesh->chunk;
            count.namers[key] += helperKey == key ? 0 : 1;
            helperKey = helperKey.empty() ? key : helperKey;
            boxCarries = boxCarries || !slot.mesh->boxes.empty();
            countHelperSlot(count, loader, slot, material);
            continue;
        }
        ++others;
        otherCarries = otherCarries || !slot.mesh->boxes.empty();
        count.bare[bareKind(*slot.mesh)] += material.empty() ? 1 : 0;
    }
    if (helperKey.empty()) {
        return;
    }
    ++count.boxModels;
    if (others == 0) {
        ++count.alone;
        count.aloneChunks.insert(model.chunk);
        return;
    }
    count.besideChunks.insert(model.chunk);
    count.beside.push_back({pack, model.chunk, helperKey});
    count.carrier[otherCarries ? "another mesh" : boxCarries ? "the helper box" : "none"] += 1;
}

/// The models with a helper box beside other meshes as the viewer reads
/// them: the sphere they report against their box, and whether the box
/// leaves a helper box out.
struct PosedCount
{
    size_t read = 0;
    size_t sphereInside = 0;
    size_t sphereOutside = 0;
    size_t noSphere = 0;
    size_t outsideShared = 0;        // of those outside, the ones whose helper box another model of the pack names
    std::set<std::string> shrinking; // a corner of a helper box lies outside the box of the model
    size_t shrinks = 0;
};

bool helperOutside(const render::ModelScene& scene)
{
    for (const render::ModelPart& part : scene.parts) {
        if (!part.drawable || !part.mesh || !render::isHelperBox(*part.mesh)) {
            continue;
        }
        const glm::mat4 place = part.skinMatrices.empty() ? part.transform : part.skinMatrices.front();
        for (const geometry::Vertex& vertex : part.mesh->vertices) {
            const glm::vec3 p(place * glm::vec4(vertex.position.x, vertex.position.y, vertex.position.z, 1.0f));
            if (!holds(scene.boundsMin - 1e-3f, scene.boundsMax + 1e-3f, Vec3{p.x, p.y, p.z})) {
                return true;
            }
        }
    }
    return false;
}

void countPosed(PosedCount& count, const SlotCount& slots, const geometry::PackSource& source)
{
    for (const BesideRecord& record : slots.beside) {
        const Result<render::ModelScene> scene = render::loadModelScene(*record.pack, record.chunk, &source);
        if (!scene) {
            continue;
        }
        ++count.read;
        if (helperOutside(*scene)) {
            ++count.shrinks;
            count.shrinking.insert(record.chunk);
        }
        if (scene->model.volumeSphere.empty()) {
            ++count.noSphere;
        } else if (holds(scene->boundsMin, scene->boundsMax, scene->model.volumeSphere.center)) {
            ++count.sphereInside;
        } else {
            ++count.sphereOutside;
            count.outsideShared += slots.namers.at(record.helperKey) > 1 ? 1 : 0;
        }
    }
}

/// The pieces of the maps whose model in state 0 holds a helper box.
struct PlacedBoxes
{
    std::map<std::string, size_t> beside; // by map
    std::map<std::string, size_t> alone;
    std::map<std::string, size_t> shrinking;
    std::set<std::string> towerStates; // the models the states of the tower's pieces name
};

struct BoxCensus
{
    MeshCount meshes;
    SlotCount slots;
    PosedCount posed;
    PlacedBoxes placed;
};

void countPlaced(BoxCensus& census, const map::Map& m, const std::string& name)
{
    const map::TemplateIndex& index = *TemplateFixture::instance().index();
    PlacedBoxes& placed = census.placed;
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            const map::ObjectTemplate* tpl = index.find(entity.templateId);
            if (tpl == nullptr) {
                continue;
            }
            const bool piece = entity.family() == map::EntityFamily::Structure;
            for (int n = 0; name == "Tower.omp" && piece && tpl->hasStates() && n < 8; ++n) {
                const std::string chunk = map::stateModel(*tpl, n);
                if (!chunk.empty()) {
                    placed.towerStates.insert(chunk);
                }
            }
            // what the map draws when it opens: a piece in state 0, a prop the
            // model of its template
            const std::string chunk = map::drawnModel(*tpl, piece ? std::optional<int>(0) : std::nullopt);
            placed.beside[name] += census.slots.besideChunks.count(chunk);
            placed.alone[name] += census.slots.aloneChunks.count(chunk);
            placed.shrinking[name] += census.posed.shrinking.count(chunk);
        }
    }
}

/// The sum of the counts, and how many of them are not zero.
std::pair<size_t, size_t> total(const std::map<std::string, size_t>& counts)
{
    std::pair<size_t, size_t> out{0, 0};
    for (const auto& entry : counts) {
        out.first += entry.second;
        out.second += entry.second > 0 ? 1 : 0;
    }
    return out;
}

void runCensus(BoxCensus& census, const std::filesystem::path& root)
{
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    REQUIRE(TemplateFixture::instance().index() != nullptr);
    std::vector<ContentFile> maps;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == ContentKind::Map) {
            maps.push_back(f);
        }
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        const Result<std::shared_ptr<const container::Pack>> pack = installation->packs.open(f.path);
        REQUIRE(pack);
        const geometry::GeometryLoader loader(**pack, installation->source.get());
        countMeshRecords(census.meshes, loader);
        for (const container::AssetRecord* record : loader.models()) {
            if (const Result<geometry::Model> model = loader.loadModel(record->chunk); model) {
                countModelRecord(census.slots, loader, *pack, *model);
            }
        }
    }
    countPosed(census.posed, census.slots, *installation->source);
    for (const ContentFile& f : maps) {
        const Result<map::Map> m = map::loadMap(f.path);
        REQUIRE(m);
        countPlaced(census, *m, file::toUtf8(f.relative.filename()));
    }
}

/// The mesh records of that shape: what they are named, what they carry,
/// which material they name themselves.
void checkMeshRecords(const BoxCensus& census)
{
    const MeshCount& meshes = census.meshes;
    CHECK(meshes.meshes == 26'666);
    CHECK(meshes.boxes == 458);
    CHECK(meshes.chunks.size() == 306); // the rest are copies of a namespace in another pack
    size_t unnamed = 0;
    for (const std::string& chunk : meshes.chunks) {
        unnamed += census.slots.named.count(chunk) == 0 ? 1 : 0;
    }
    CHECK(unnamed == 83);
    CHECK(meshes.lambert == 328);
    CHECK(meshes.volumes == 328);
    CHECK(meshes.crossing ==
          std::map<std::string, size_t>{
              {"lambert1", 101}, {"lambert1, volumes", 227}, {"other name", 29}, {"other name, volumes", 101}});
    CHECK(meshes.ownMaterial == std::map<std::string, size_t>{{"(none)", 457}, {"PQ_MAT_Hall_Mirror", 1}});
}

/// The slots of the model records that name such a mesh, and the slots
/// without a material that are no helper box.
void checkModelSlots(const SlotCount& slots)
{
    CHECK(slots.models == 7'741);
    CHECK(slots.boxModels == 496);
    CHECK(slots.slots == 514);
    CHECK(slots.lambert == 374);
    CHECK(slots.volumes == 437);
    CHECK(slots.onBone == 10); // torch and candle blocks, a dummy rig, a dummy bed, a door spawner
    CHECK(slots.material == std::map<std::string, size_t>{{"(none)", 497},
                                                          {"Black", 6},
                                                          {"Default Material", 2},
                                                          {"Overlord gate", 1},
                                                          {"TW_MAT_HullAreas_base", 4},
                                                          {"TW_MAT_MainFloorBase", 1},
                                                          {"black", 2},
                                                          {"grey", 1}});
    CHECK(slots.alone == 136);
    CHECK(slots.beside.size() == 360);
    CHECK(slots.carrier == std::map<std::string, size_t>{{"another mesh", 5}, {"none", 33}, {"the helper box", 322}});
    // the slots without a material that are no helper box: walk meshes,
    // collision named so, boxes of another size or place, sprite sheets and
    // meshes of what the model shows (fire barricade pieces, beer taps)
    CHECK(slots.bare == std::map<std::string, size_t>{{"box of another size or place", 38},
                                                      {"collision by its name", 79},
                                                      {"other", 246},
                                                      {"sprite sheet", 9},
                                                      {"walk mesh", 39}});
}

} // namespace

TEST_CASE("census of the helper boxes of the models", "[.sweep][model][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    BoxCensus census;
    runCensus(census, root);
    checkMeshRecords(census);
    checkModelSlots(census.slots);

    // the models with another mesh as the viewer reads them: the sphere they
    // report lies outside their box on 22 (the hull piece of the tower names
    // the helper box of the throne, which carries the throne's volumes), and
    // the box loses a helper box that stood outside it on 159
    const PosedCount& posed = census.posed;
    CHECK(posed.read == 360);
    CHECK(posed.sphereInside == 298);
    CHECK(posed.sphereOutside == 22);
    CHECK(posed.noSphere == 40);
    CHECK(posed.outsideShared == 2); // the hull piece and the rose vases
    CHECK(posed.shrinks == 159);

    // the pieces whose model in state 0 holds a helper box
    const PlacedBoxes& placed = census.placed;
    CHECK(total(placed.beside) == std::pair<size_t, size_t>{1'940, 31});
    CHECK(total(placed.alone) == std::pair<size_t, size_t>{4, 3});
    CHECK(total(placed.shrinking) == std::pair<size_t, size_t>{320, 25}); // their box shrinks, the tower 77
    CHECK(placed.towerStates.size() == 237);
    size_t towerBoxes = 0;
    for (const std::string& chunk : placed.towerStates) {
        towerBoxes += census.slots.besideChunks.count(chunk) + census.slots.aloneChunks.count(chunk);
    }
    CHECK(towerBoxes == 16);
}

namespace {

/// A model record of helper boxes alone: the packs that hold it, its name, the
/// names of its meshes and the materials its slots name.
struct AloneModel
{
    std::set<std::string> packs;
    std::string name;
    std::set<std::string> meshes;
    std::set<std::string> materials;
    bool volumes = false;
};

void collectAlone(std::map<std::string, AloneModel>& out, const geometry::GeometryLoader& loader,
                  const std::string& pack, const geometry::Model& model)
{
    AloneModel found;
    for (const geometry::ModelMesh& slot : model.meshes) {
        if (!slot.mesh) {
            continue;
        }
        if (!render::isHelperBox(*slot.mesh)) {
            return;
        }
        found.meshes.insert(slot.mesh->name);
        found.materials.insert(
            materialName(loader, slot.materialChunk.empty() ? slot.mesh->materialChunk : slot.materialChunk));
        found.volumes = found.volumes || !slot.mesh->boxes.empty();
    }
    if (!found.meshes.empty()) {
        AloneModel& kept = out.emplace(model.chunk, std::move(found)).first->second;
        kept.packs.insert(pack);
        kept.name = model.name;
    }
}

/// Every place a map names a model of helper boxes alone: the model of the
/// template, or the link of a state.
std::vector<std::string> alonePlaces(const std::map<std::string, AloneModel>& alone, const map::Map& m,
                                     const std::string& name)
{
    const map::TemplateIndex& index = *TemplateFixture::instance().index();
    std::vector<std::string> out;
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            const map::ObjectTemplate* tpl = index.find(entity.templateId);
            for (size_t n = 0; tpl != nullptr && n <= tpl->states.size(); ++n) {
                const std::string& chunk = n == 0 ? tpl->modelChunk : tpl->states[n - 1].chunk;
                const auto found = alone.find(chunk);
                if (found == alone.end()) {
                    continue;
                }
                const AloneModel& model = found->second;
                out.push_back(name + "\t" + group.name + "\t" + std::to_string(entity.id) + "\t" + entity.scriptName +
                              "\t" + tpl->name + "\t" + (n == 0 ? "template" : "state " + std::to_string(n - 1)) +
                              "\t" + chunk + "\t" + model.name + "\t" + *model.meshes.begin() + "\t" +
                              *model.materials.begin() + "\t" + (model.volumes ? "volumes" : "-") + "\t" +
                              std::to_string(entity.position.x) + "," + std::to_string(entity.position.y) + "," +
                              std::to_string(entity.position.z));
            }
        }
    }
    return out;
}

} // namespace

TEST_CASE("research: the models of helper boxes alone the maps place", "[research][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    REQUIRE(TemplateFixture::instance().index() != nullptr);
    std::map<std::string, AloneModel> alone;
    std::vector<std::string> lines;
    std::vector<ContentFile> maps;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == ContentKind::Map) {
            maps.push_back(f);
        } else if (f.kind == ContentKind::ResourcePack) {
            const Result<std::shared_ptr<const container::Pack>> pack = installation->packs.open(f.path);
            REQUIRE(pack);
            const geometry::GeometryLoader loader(**pack, installation->source.get());
            for (const container::AssetRecord* record : loader.models()) {
                if (const Result<geometry::Model> model = loader.loadModel(record->chunk); model) {
                    collectAlone(alone, loader, file::toUtf8(f.relative.filename()), *model);
                }
            }
        }
    }
    for (const auto& [chunk, model] : alone) {
        lines.push_back("model\t" + chunk + "\t" + model.name + "\t" + std::to_string(model.packs.size()) + "\t" +
                        *model.meshes.begin() + "\t" + *model.materials.begin());
    }
    size_t places = 0;
    for (const ContentFile& f : maps) {
        const Result<map::Map> m = map::loadMap(f.path);
        REQUIRE(m);
        for (std::string& line : alonePlaces(alone, *m, file::toUtf8(f.relative.filename()))) {
            lines.push_back("place\t" + std::move(line));
            ++places;
        }
    }
    std::string text;
    for (const std::string& line : lines) {
        text += line + "\n";
    }
    REQUIRE(file::writeAll(scratchFolder("th_helper_alone") / "alone.tsv", asBytes(text)));
    // 136 records, 92 chunks, of which the maps place four through the model
    // of a template (field 50): Forge Walkplanes and Armory_Interface on the
    // Tower, Dungeon Balustrade Walkplane on Tower_Dungeon, FLOOR_ARENA on
    // Tower_Spawnpit; no state links one
    size_t records = 0;
    for (const auto& entry : alone) {
        records += entry.second.packs.size();
    }
    CHECK(alone.size() == 92);
    CHECK(records == 136);
    CHECK(places == 4);
}

namespace {

/// The four models of helper boxes alone the maps place, by map, and the
/// entity that names each.
struct PlacedAlone
{
    const char* folder;
    const char* file;
    std::set<std::string> models;
    std::vector<u32> entities;
};

const std::vector<PlacedAlone>& placedAlone()
{
    static const std::vector<PlacedAlone> placed{
        {"Tower", "Tower.omp", {"[OVERLORD_TOWER]OBJ\\96", "[OVERLORD_TOWER]OBJ\\69"}, {33'554'664, 33'554'670}},
        {"Tower", "Tower_Dungeon.omp", {"[STRUCTURE_DUNGEON_TOWER]OBJ\\49"}, {33'554'455}},
        {"Tower", "Tower_Spawnpit.omp", {"[STRUCTURE_LAVASET]OBJ\\134"}, {33'556'300}},
    };
    return placed;
}

/// The undrawn piece of `objects` that holds entity `id`; null for none.
const render::MapUndrawnPiece* undrawnOf(const render::MapObjects& objects, u32 id)
{
    for (const render::MapUndrawnPiece& piece : objects.undrawn) {
        if (piece.entityId == id) {
            return &piece;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("the models of helper boxes alone the maps place leave the listings as the helper boxes do",
          "[model][map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const map::TemplateIndex& index = *TemplateFixture::instance().index();
    const exporter::PackOpen open = [&installation](const std::filesystem::path& file) {
        return installation->packs.open(file);
    };
    for (const PlacedAlone& placed : placedAlone()) {
        INFO(placed.file);
        const Result<map::Map> m = map::loadMap(mapFile(root, placed.folder, placed.file));
        REQUIRE(m);
        // the report of thcli map and of an export: drawnModel names none of them,
        // read from their own packs or through the installation alike
        const std::set<std::string> own = exporter::helperBoxModels(exporter::EntityReport{*m, index}, open, nullptr);
        CHECK(own == placed.models);
        CHECK(exporter::helperBoxModels(exporter::EntityReport{*m, index}, open, installation->source.get()) == own);
        const exporter::EntityReport report{*m, index, nullptr, 0, false, &own};
        for (const u32 id : placed.entities) {
            const map::Entity* entity = exporter::findMapEntity(*m, id);
            REQUIRE(entity != nullptr);
            const map::ObjectTemplate* tpl = index.find(entity->templateId);
            REQUIRE(tpl != nullptr);
            CHECK(report.drawnModel(*entity, *tpl).empty());
            CHECK(placed.models.count(
                      exporter::EntityReport{*m, index, nullptr, 0, true, &own}.drawnModel(*entity, *tpl)) == 1);
        }
    }
}

TEST_CASE("the floor of the arena of the Spawning Pit is drawn and written as the helper boxes are",
          "[model][map][export][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const map::TemplateIndex& index = *TemplateFixture::instance().index();
    const Result<map::Map> m = map::loadMap(mapFile(root, "Tower", "Tower_Spawnpit.omp"));
    REQUIRE(m);
    constexpr u32 kArena = 33'556'300;
    // the view: undrawn, held by a pick, named in the Inspector; drawn with the boxes
    CachePacks opener(installation->packs);
    render::MapObjectOptions options;
    options.source = installation->source.get();
    const render::MapObjects hidden = render::buildMapObjects(*m, index, opener, options);
    const render::MapUndrawnPiece* arena = undrawnOf(hidden, kArena);
    REQUIRE(arena != nullptr);
    CHECK(arena->helperBoxModel == "[STRUCTURE_LAVASET]OBJ\\134");
    options.helperBoxes = true;
    const render::MapObjects shown = render::buildMapObjects(*m, index, opener, options);
    CHECK(undrawnOf(shown, kArena) == nullptr);
    CHECK(shown.stats.placed == hidden.stats.placed + 1);
    // the export: left out, and kept with --helper-boxes
    exporter::ExportContext context;
    context.gameRoot = root;
    context.packs = &installation->packs;
    context.catalog = installation->catalog.get();
    exporter::ExportOptions exported;
    exported.mapTerrainTexture = 0;
    std::vector<std::string> warnings;
    const Result<exporter::MapGltfScene> left = exporter::buildMapGltfScene(*m, index, context, exported, warnings);
    REQUIRE(left);
    CHECK(left->leftOut == std::set<std::string>{"[STRUCTURE_LAVASET]OBJ\\134"});
    CHECK(left->counts.placed == hidden.stats.placed);
    exported.helperBoxes = true;
    const Result<exporter::MapGltfScene> kept = exporter::buildMapGltfScene(*m, index, context, exported, warnings);
    REQUIRE(kept);
    CHECK(kept->leftOut.empty());
    CHECK(kept->counts.placed == left->counts.placed + 1);
}
