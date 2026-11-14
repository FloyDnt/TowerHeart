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

/// The layers take hues the families leave free: a spawn point is teal, a
/// cutscene camera pale yellow, a point light warm white.
constexpr glm::vec3 kSpawnColor{0.04f, 0.68f, 0.66f};
constexpr glm::vec3 kCameraColor{0.95f, 0.88f, 0.20f};
constexpr glm::vec3 kLightColor{1.0f, 0.93f, 0.72f};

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

/// What became of every entity of the file, so that one walk in file order can
/// build the batches: 0 nothing, 1 a model, or no marker either (a piece whose
/// state shown has no model), 2 a stand-in of the editor.
std::vector<std::vector<u8>> placedEntities(const map::Map& map, const MapObjects& objects)
{
    std::vector<std::vector<u8>> placed(map.groups.size());
    for (size_t g = 0; g < map.groups.size(); ++g) {
        placed[g].assign(map.groups[g].entities.size(), 0);
    }
    const auto mark = [&placed](u32 group, u32 entity, u8 what) {
        if (group < placed.size() && entity < placed[group].size()) {
            placed[group][entity] = what;
        }
    };
    for (const MapModel& model : objects.models) {
        for (const MapInstance& instance : model.instances) {
            mark(instance.group, instance.entity, instance.editorHelper ? 2 : 1);
        }
    }
    for (const MapUndrawnPiece& piece : objects.undrawn) {
        mark(piece.group, piece.entity, 1);
    }
    return placed;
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

glm::vec4 spawnPointColor()
{
    return glm::vec4(kSpawnColor, 1.0f);
}

glm::vec4 cameraColor()
{
    return glm::vec4(kCameraColor, 1.0f);
}

glm::vec4 pointLightColor()
{
    return glm::vec4(kLightColor, 1.0f);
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

geometry::Mesh cameraMarkerMesh(f32 radius)
{
    geometry::Mesh mesh = markerMesh(radius);
    mesh.name = "camera marker";
    // a four sided spike from the waist of the diamond to the point the
    // camera looks at, so the direction reads from any side
    const f32 tip = radius * kCameraNeedle;
    const f32 side = radius * 0.35f;
    const glm::vec3 corners[4] = {{side, 0.0f, 0.0f}, {0.0f, side, 0.0f}, {-side, 0.0f, 0.0f}, {0.0f, -side, 0.0f}};
    const glm::vec3 point{0.0f, 0.0f, tip};
    for (u32 i = 0; i < 4; ++i) {
        const glm::vec3 a = corners[i];
        const glm::vec3 b = corners[(i + 1) % 4];
        glm::vec3 normal = a + b + point;
        const f32 length = glm::length(normal);
        normal = length > 0.0f ? normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
        for (const glm::vec3& corner : {a, b, point}) {
            geometry::Vertex vertex;
            vertex.position = Vec3{corner.x, corner.y, corner.z};
            vertex.normal = Vec3{normal.x, normal.y, normal.z};
            vertex.uv = Vec2{0.5f, 0.5f};
            mesh.indices.push_back(static_cast<u32>(mesh.vertices.size()));
            mesh.vertices.push_back(vertex);
        }
    }
    mesh.bounds = boxOf(glm::vec3(-radius, -radius, -radius), glm::vec3(radius, radius, tip));
    mesh.gameBounds = mesh.bounds;
    return mesh;
}

MarkerBox cameraMarkerBox()
{
    return MarkerBox{glm::vec3(-kMarkerRadius), glm::vec3(kMarkerRadius, kMarkerRadius, kMarkerRadius * kCameraNeedle)};
}

bool eyeInsideMark(const glm::vec3& eye, const glm::mat4& transform, const MarkerBox& box, f32 margin)
{
    const glm::vec3 local(glm::inverse(transform) * glm::vec4(eye, 1.0f));
    const glm::vec3 low = box.min - glm::vec3(margin);
    const glm::vec3 high = box.max + glm::vec3(margin);
    return glm::all(glm::greaterThanEqual(local, low)) && glm::all(glm::lessThanEqual(local, high));
}

glm::mat4 cameraMarkerTransform(const Vec3& position, const Vec3& forward, const Vec3& up)
{
    const glm::vec3 origin(position.x, position.y, position.z);
    glm::vec3 ahead(forward.x, forward.y, forward.z);
    glm::vec3 above(up.x, up.y, up.z);
    if (glm::length(ahead) <= 0.0f) {
        return glm::translate(glm::mat4(1.0f), origin);
    }
    ahead = glm::normalize(ahead);
    if (glm::length(above) <= 0.0f) {
        above = glm::vec3(0.0f, 1.0f, 0.0f);
    }
    // right = up x forward keeps the basis right handed, so the marker faces
    // wind the way the renderer expects whichever way a camera looks
    glm::vec3 right = glm::cross(glm::normalize(above), ahead);
    if (glm::length(right) <= 1e-4f) {
        right = glm::cross(glm::vec3(0.0f, 0.0f, 1.0f), ahead);
    }
    if (glm::length(right) <= 1e-4f) {
        return glm::translate(glm::mat4(1.0f), origin);
    }
    right = glm::normalize(right);
    const glm::vec3 fixedUp = glm::cross(ahead, right);
    glm::mat4 matrix(1.0f);
    matrix[0] = glm::vec4(right, 0.0f);
    matrix[1] = glm::vec4(fixedUp, 0.0f);
    matrix[2] = glm::vec4(ahead, 0.0f);
    matrix[3] = glm::vec4(origin, 1.0f);
    return matrix;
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
    const std::vector<std::vector<u8>> placed = placedEntities(map, objects);
    MapMarkers built;
    built.batches.reserve(kFamilyCount + 2);
    const glm::vec3 diamondMin(-kMarkerRadius);
    const glm::vec3 diamondMax(kMarkerRadius);
    const auto batchFor = [&](map::EntityFamily family) -> MapMarkerBatch& {
        for (MapMarkerBatch& batch : built.batches) {
            if (batch.kind == MarkerKind::Family && batch.family == family) {
                return batch;
            }
        }
        MapMarkerBatch batch;
        batch.family = family;
        batch.color = familyColor(family);
        batch.localMin = diamondMin;
        batch.localMax = diamondMax;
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

    // the two layers come after the families, in that order, so a panel can
    // walk the batches and know what it is looking at from the kind alone
    MapMarkerBatch spawns;
    spawns.kind = MarkerKind::SpawnPoint;
    spawns.color = spawnPointColor();
    spawns.localMin = diamondMin;
    spawns.localMax = diamondMax;
    for (size_t s = 0; s < map.spawnGroups.size(); ++s) {
        const map::SpawnGroup& group = map.spawnGroups[s];
        for (const map::SpawnPoint& point : group.points) {
            MapMarker marker;
            marker.entityId = point.entityId;
            marker.group = point.group;
            marker.entity = point.entity;
            marker.layer = static_cast<u32>(s);
            spawns.transforms.push_back(
                glm::translate(glm::mat4(1.0f), glm::vec3(point.position.x, point.position.y, point.position.z)));
            spawns.markers.push_back(marker);
        }
    }
    built.stats.spawnPoints = spawns.markers.size();
    if (!spawns.markers.empty()) {
        built.batches.push_back(std::move(spawns));
    }

    MapMarkerBatch cameras;
    cameras.kind = MarkerKind::CutsceneCamera;
    cameras.color = cameraColor();
    cameras.localMin = cameraMarkerBox().min;
    cameras.localMax = cameraMarkerBox().max;
    for (size_t c = 0; c < map.cameras.size(); ++c) {
        const map::MapCamera& camera = map.cameras[c];
        if (!camera.hasTransform) {
            continue; // a few cameras of the game stand nowhere
        }
        MapMarker marker;
        marker.layer = static_cast<u32>(c);
        cameras.transforms.push_back(cameraMarkerTransform(camera.position, camera.forward, camera.up));
        cameras.markers.push_back(marker);
    }
    built.stats.cameras = cameras.markers.size();
    if (!cameras.markers.empty()) {
        built.batches.push_back(std::move(cameras));
    }

    // a light is an entity, usually one that draws the stand-in model of the
    // editor; its marker floats where the light shines from, offset and all
    MapMarkerBatch lights;
    lights.kind = MarkerKind::PointLight;
    lights.color = pointLightColor();
    lights.localMin = diamondMin;
    lights.localMax = diamondMax;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            const map::Entity& entity = group.entities[e];
            if (!entity.hasLight || !entity.hasTransform) {
                continue;
            }
            MapMarker marker;
            marker.entityId = entity.id;
            marker.templateId = entity.templateId;
            marker.group = static_cast<u32>(g);
            marker.entity = static_cast<u32>(e);
            const Vec3 at = entity.lightPosition();
            lights.transforms.push_back(glm::translate(glm::mat4(1.0f), glm::vec3(at.x, at.y, at.z)));
            lights.markers.push_back(marker);
        }
    }
    built.stats.lights = lights.markers.size();
    if (!lights.markers.empty()) {
        built.batches.push_back(std::move(lights));
    }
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

    auto diamond = std::make_shared<GpuMesh>();
    if (Status status = diamond->upload(markerMesh(kMarkerRadius)); !status) {
        return status;
    }
    std::shared_ptr<GpuMesh> camera;
    for (const MapMarkerBatch& batch : built.batches) {
        if (batch.kind != MarkerKind::CutsceneCamera) {
            continue;
        }
        camera = std::make_shared<GpuMesh>();
        if (Status status = camera->upload(cameraMarkerMesh(kMarkerRadius)); !status) {
            return status;
        }
        break;
    }
    // the shader multiplies the colour of the material by the map, and the
    // stand-in of a missing map is mid grey, which would halve the palette
    auto white = std::make_shared<GpuTexture>();
    if (Status status = white->uploadSolid(255, 255, 255); !status) {
        return status;
    }

    for (MapMarkerBatch& batch : built.batches) {
        DrawItem item;
        item.mesh = batch.kind == MarkerKind::CutsceneCamera ? camera : diamond;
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

LineBatch cutsceneCameraLines(const map::Map& map, const std::vector<u32>& cameraIds, const glm::vec4& color)
{
    LineBatch batch;
    batch.depthTest = false;
    for (const u32 id : cameraIds) {
        for (const map::MapCamera& camera : map.cameras) {
            if (camera.id != id || !camera.hasTransform) {
                continue;
            }
            const glm::vec3 position(camera.position.x, camera.position.y, camera.position.z);
            // a frame a little wider than the marker, so the marker stays
            // readable inside it
            const float half = kMarkerRadius * 1.5f;
            const LineBatch box = makeBox(position - glm::vec3(half), position + glm::vec3(half), color);
            batch.append(box);
            const glm::vec3 forward(camera.forward.x, camera.forward.y, camera.forward.z);
            if (glm::length(forward) > 1e-4f) {
                batch.addLine(position, position + glm::normalize(forward) * (kMarkerRadius * kCameraNeedle), color);
            }
            break;
        }
    }
    return batch;
}

} // namespace th::render
