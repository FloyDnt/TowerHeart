#include <th/render/map_markers.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <iterator>
#include <memory>

namespace th::render {

namespace {

/// Position, normal and one texture coordinate, the layout the built-in mesh
/// shader reads. The marker body is built here, so the stride is the tight one.
constexpr u32 kMarkerStride = 32;

/// Colours of the families, in the order of kEntityFamilies. Linear values.
/// They are told apart by hue rather than by brightness, so a marker keeps its
/// family against the earth and stone of a map and against the water plane.
constexpr glm::vec3 kFamilyColors[kFamilyCount] = {
    {0.10f, 0.32f, 0.80f}, // objects, blue
    {0.42f, 0.16f, 0.75f}, // structures, violet
    {0.85f, 0.25f, 0.03f}, // destructible props, orange
    {0.16f, 0.60f, 0.20f}, // items, green
    {0.70f, 0.04f, 0.05f}, // spawners, red
    {0.95f, 0.55f, 0.05f}, // lights and zones, amber
    {0.42f, 0.44f, 0.47f}, // logic, grey
};

/// A family byte no map of the game carries; loud enough to be reported.
constexpr glm::vec3 kUnknownColor{0.85f, 0.05f, 0.55f};

constexpr const char* kFamilyLabels[kFamilyCount] = {
    "Objects", "Structures", "Props", "Items", "Spawners", "Lights and zones", "Logic",
};

geometry::VertexLayout markerLayout()
{
    geometry::VertexLayout layout;
    layout.stride = kMarkerStride;
    // type codes of a declaration: 2 is a twelve byte element, 1 an eight byte one
    layout.attributes.push_back({0, 0, geometry::AttributeUsage::Position, 2, 0, 12});
    layout.attributes.push_back({0, 0, geometry::AttributeUsage::Normal, 2, 12, 12});
    layout.attributes.push_back({0, 0, geometry::AttributeUsage::TexCoord, 1, 24, 8});
    return layout;
}

geometry::Obb boxOf(const glm::vec3& lo, const glm::vec3& hi)
{
    geometry::Obb box;
    box.axes[0] = Vec3{1.0f, 0.0f, 0.0f};
    box.axes[1] = Vec3{0.0f, 1.0f, 0.0f};
    box.axes[2] = Vec3{0.0f, 0.0f, 1.0f};
    const glm::vec3 half = (hi - lo) * 0.5f;
    const glm::vec3 centre = (hi + lo) * 0.5f;
    box.halfSize = Vec3{half.x, half.y, half.z};
    box.center = Vec3{centre.x, centre.y, centre.z};
    return box;
}

} // namespace

size_t familyIndex(map::EntityFamily family)
{
    for (size_t i = 0; i < kFamilyCount; ++i) {
        if (kEntityFamilies[i] == family) {
            return i;
        }
    }
    return kFamilyCount;
}

const char* familyLabel(map::EntityFamily family)
{
    const size_t index = familyIndex(family);
    return index < kFamilyCount ? kFamilyLabels[index] : "Unknown";
}

glm::vec4 familyColor(map::EntityFamily family)
{
    const size_t index = familyIndex(family);
    const glm::vec3 colour = index < kFamilyCount ? kFamilyColors[index] : kUnknownColor;
    return glm::vec4(colour, 1.0f);
}

geometry::Mesh markerMesh(f32 radius)
{
    // the six tips of the diamond, then the eight faces between them, wound
    // so that the outward face is the front one under the clockwise winding
    // the renderer takes from the meshes of the game
    const glm::vec3 tips[6] = {{radius, 0.0f, 0.0f},  {-radius, 0.0f, 0.0f}, {0.0f, radius, 0.0f},
                               {0.0f, -radius, 0.0f}, {0.0f, 0.0f, radius},  {0.0f, 0.0f, -radius}};
    constexpr u32 kFaces[8][3] = {{2, 0, 4}, {2, 4, 1}, {2, 1, 5}, {2, 5, 0},
                                  {3, 4, 0}, {3, 1, 4}, {3, 5, 1}, {3, 0, 5}};

    geometry::Mesh mesh;
    mesh.name = "entity marker";
    mesh.space = geometry::Space::Game;
    mesh.layout = markerLayout();
    mesh.vertices.reserve(std::size(kFaces) * 3);
    mesh.indices.reserve(std::size(kFaces) * 3);
    for (const auto& face : kFaces) {
        const glm::vec3 a = tips[face[0]];
        const glm::vec3 b = tips[face[1]];
        const glm::vec3 c = tips[face[2]];
        // the face of an octahedron looks the way its middle lies, and taking
        // the normal from there rather than from the edges keeps it outward
        // whichever way round the three corners are listed
        glm::vec3 normal = a + b + c;
        const float length = glm::length(normal);
        normal = length > 0.0f ? normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
        for (const glm::vec3& corner : {a, b, c}) {
            geometry::Vertex vertex;
            vertex.position = Vec3{corner.x, corner.y, corner.z};
            vertex.normal = Vec3{normal.x, normal.y, normal.z};
            vertex.uv = Vec2{0.5f, 0.5f};
            mesh.indices.push_back(static_cast<u32>(mesh.vertices.size()));
            mesh.vertices.push_back(vertex);
        }
    }
    mesh.bounds = boxOf(glm::vec3(-radius), glm::vec3(radius));
    mesh.gameBounds = mesh.bounds;
    return mesh;
}

size_t MapMarkers::markerCount() const
{
    size_t count = 0;
    for (const MapMarkerBatch& batch : batches) {
        count += batch.markers.size();
    }
    return count;
}

MapMarkers buildMapMarkers(const map::Map& map, const MapObjects& objects)
{
    // what became of every entity of the file, so that one walk in file order
    // can build the batches: 0 nothing, 1 a model, 2 a stand-in of the editor
    std::vector<std::vector<u8>> placed(map.groups.size());
    for (size_t g = 0; g < map.groups.size(); ++g) {
        placed[g].assign(map.groups[g].entities.size(), 0);
    }
    for (const MapModel& model : objects.models) {
        for (const MapInstance& instance : model.instances) {
            if (instance.group >= placed.size() || instance.entity >= placed[instance.group].size()) {
                continue;
            }
            placed[instance.group][instance.entity] = instance.editorHelper ? 2 : 1;
        }
    }

    MapMarkers built;
    built.batches.reserve(kFamilyCount);
    const auto batchFor = [&built](map::EntityFamily family) -> MapMarkerBatch& {
        for (MapMarkerBatch& batch : built.batches) {
            if (batch.family == family) {
                return batch;
            }
        }
        MapMarkerBatch batch;
        batch.family = family;
        batch.color = familyColor(family);
        built.batches.push_back(std::move(batch));
        return built.batches.back();
    };

    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            const map::Entity& entity = group.entities[e];
            ++built.stats.entities;
            const u8 state = placed[g][e];
            if (state == 1) {
                continue;
            }
            if (!entity.hasTransform) {
                ++built.stats.placeless;
                continue;
            }
            MapMarker marker;
            marker.entityId = entity.id;
            marker.templateId = entity.templateId;
            marker.group = static_cast<u32>(g);
            marker.entity = static_cast<u32>(e);
            marker.enabled = entity.enabled;
            marker.fromHelper = state == 2;
            if (marker.fromHelper) {
                ++built.stats.fromHelper;
            } else {
                ++built.stats.modelless;
            }
            MapMarkerBatch& batch = batchFor(entity.family());
            batch.transforms.push_back(
                glm::translate(glm::mat4(1.0f), glm::vec3(entity.position.x, entity.position.y, entity.position.z)));
            batch.markers.push_back(marker);
        }
    }

    // the panels list the families in one order whatever a map happens to
    // place first
    std::sort(built.batches.begin(), built.batches.end(), [](const MapMarkerBatch& a, const MapMarkerBatch& b) {
        return familyIndex(a.family) < familyIndex(b.family);
    });
    return built;
}

Status uploadMapMarkers(MapMarkers& built, Scene& scene)
{
    for (MapMarkerBatch& batch : built.batches) {
        batch.item = -1;
    }
    if (built.batches.empty()) {
        return Status::success();
    }

    auto mesh = std::make_shared<GpuMesh>();
    if (Status status = mesh->upload(markerMesh(kMarkerRadius)); !status) {
        return status;
    }
    // the shader multiplies the colour of the material by the map, and the
    // stand-in of a missing map is mid grey, which would halve the palette
    auto white = std::make_shared<GpuTexture>();
    if (Status status = white->uploadSolid(255, 255, 255); !status) {
        return status;
    }

    for (MapMarkerBatch& batch : built.batches) {
        DrawItem item;
        item.mesh = mesh;
        item.instances = std::make_shared<GpuInstances>();
        item.material.diffuse = white;
        item.material.color = batch.color;
        item.material.unlit = true;
        item.material.doubleSided = true;
        item.hasBounds = true;
        item.visible = false; // until applyMapFilter() fills the instance buffer
        batch.item = static_cast<int>(scene.items.size());
        scene.items.push_back(std::move(item));
    }
    return Status::success();
}

} // namespace th::render
