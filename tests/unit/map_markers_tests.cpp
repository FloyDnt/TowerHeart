// Markers for the entities of a map that draw no model of their own, the
// palette they are coloured with, and the filter that switches families,
// editor stand-ins and object groups on and off. The [gl] tests skip
// themselves when the machine cannot create an OpenGL 4.5 context.

#include "map_fixture.hpp"
#include "outliner_tree.hpp"
#include "test_env.hpp"

#include <th/map/map.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_links.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/renderer.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

map::Entity entityOf(map::EntityFamily family, u32 templateId, bool placed)
{
    map::Entity entity;
    entity.flag[1] = static_cast<u8>(family);
    entity.templateId = templateId;
    entity.hasTransform = placed;
    entity.position = Vec3{1.0f, 2.0f, 3.0f};
    return entity;
}

/// Markers of one family in `built`, zero when it holds no batch for it. The
/// layer batches carry no family and are skipped by the kind.
size_t markersOf(const render::MapMarkers& built, map::EntityFamily family)
{
    for (const render::MapMarkerBatch& batch : built.batches) {
        if (batch.kind == render::MarkerKind::Family && batch.family == family) {
            return batch.markers.size();
        }
    }
    return 0;
}

/// Markers of one layer, zero when the map carries none.
size_t layerMarkersOf(const render::MapMarkers& built, render::MarkerKind kind)
{
    for (const render::MapMarkerBatch& batch : built.batches) {
        if (batch.kind == kind) {
            return batch.markers.size();
        }
    }
    return 0;
}

/// The same over the markers standing in for an editor model.
size_t helperMarkersOf(const render::MapMarkers& built, map::EntityFamily family)
{
    size_t count = 0;
    for (const render::MapMarkerBatch& batch : built.batches) {
        if (batch.kind != render::MarkerKind::Family || batch.family != family) {
            continue;
        }
        for (const render::MapMarker& marker : batch.markers) {
            count += marker.fromHelper ? 1 : 0;
        }
    }
    return count;
}

/// Pixels of a frame wearing `colour`, which the shader encoded to sRGB on
/// its way out. Multisampled edges blend into what is behind them, so this
/// counts the body of a marker rather than its outline.
size_t pixelsColored(const Bytes& frame, const glm::vec4& colour)
{
    const auto encode = [](float linear) {
        const float value = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        return static_cast<int>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    const int want[3] = {encode(colour.r), encode(colour.g), encode(colour.b)};
    constexpr int kTolerance = 12;
    size_t count = 0;
    for (size_t i = 0; i + 3 < frame.size(); i += 4) {
        bool same = true;
        for (int c = 0; c < 3; ++c) {
            same = same && std::abs(static_cast<int>(frame[i + static_cast<size_t>(c)]) - want[c]) <= kTolerance;
        }
        count += same ? 1 : 0;
    }
    return count;
}

/// Every family switched off but this one.
render::MapFilter onlyFamily(map::EntityFamily family)
{
    render::MapFilter filter;
    filter.families.fill(false);
    filter.families[render::familyIndex(family)] = true;
    return filter;
}

} // namespace

TEST_CASE("an entity becomes a model, a marker or nothing at all", "[render][map]")
{
    map::ObjectTemplate drawable;
    drawable.modelChunk = "[PROPS]OBJ\\3";
    map::ObjectTemplate bare; // a light or a trigger whose template names no model

    SECTION("a family that names a model and finds it is drawn as one")
    {
        for (const map::EntityFamily family : render::kEntityFamilies) {
            INFO("family " << static_cast<unsigned>(family));
            const map::Entity entity = entityOf(family, 12, true);
            CHECK(render::placementOf(entity, &drawable, true) == render::EntityPlacement::Model);
        }
    }

    SECTION("everything that leaves the model open becomes a marker")
    {
        const map::Entity entity = entityOf(map::EntityFamily::LightOrZone, 12, true);
        // no template id at all: the spawn point of the Overlord on every map
        CHECK(render::placementOf(entityOf(map::EntityFamily::Spawner, render::kNoTemplateId, true), nullptr, false) ==
              render::EntityPlacement::Marker);
        // a dead id: the template was taken out of the packs
        CHECK(render::placementOf(entity, nullptr, false) == render::EntityPlacement::Marker);
        // a template that names no drawable record
        CHECK(render::placementOf(entity, &bare, true) == render::EntityPlacement::Marker);
        // a record no pack of the installation holds
        CHECK(render::placementOf(entity, &drawable, false) == render::EntityPlacement::Marker);
    }

    SECTION("an entity without a position is skipped whatever it names")
    {
        for (const map::EntityFamily family : render::kEntityFamilies) {
            INFO("family " << static_cast<unsigned>(family));
            CHECK(render::placementOf(entityOf(family, 12, false), &drawable, true) ==
                  render::EntityPlacement::Skipped);
            CHECK(render::placementOf(entityOf(family, render::kNoTemplateId, false), nullptr, false) ==
                  render::EntityPlacement::Skipped);
        }
    }
}

TEST_CASE("the stand-in models of the map editor are told by their namespace", "[render][map]")
{
    CHECK(render::isEditorHelperModel("[MAPEDITOR]OBJ\\10"));   // the waypoint sign
    CHECK(render::isEditorHelperModel("[MAPEDITOR]OBJ\\0"));    // the point light
    CHECK(render::isEditorHelperModel("[WNBLOCKERS]OBJ\\2"));   // a navigation blocker box
    CHECK(!render::isEditorHelperModel("[SHADOWGATE]OBJ\\52")); // a minion gate, a real one
    CHECK(!render::isEditorHelperModel("[PUSHABLE_OBJECTS]OBJ\\30"));
    CHECK(!render::isEditorHelperModel(""));
    // the namespace has to be the one the chunk opens with
    CHECK(!render::isEditorHelperModel("[PROPS_MAPEDITOR]OBJ\\1"));
}

TEST_CASE("every family has its own label and colour", "[render][map]")
{
    std::vector<glm::vec4> seen;
    for (const map::EntityFamily family : render::kEntityFamilies) {
        const size_t index = render::familyIndex(family);
        INFO("family " << static_cast<unsigned>(family) << " " << render::familyLabel(family));
        REQUIRE(index < render::kFamilyCount);
        CHECK(render::kEntityFamilies[index] == family);
        CHECK(std::string(render::familyLabel(family)) != "Unknown");
        const glm::vec4 color = render::familyColor(family);
        CHECK(color.a == Approx(1.0f));
        for (const glm::vec4& other : seen) {
            CHECK(glm::length(glm::vec3(color - other)) > 0.2f);
        }
        seen.push_back(color);
    }

    SECTION("a family byte no map of the game carries is still answered")
    {
        const auto unknown = static_cast<map::EntityFamily>(186);
        CHECK(render::familyIndex(unknown) == render::kFamilyCount);
        CHECK(std::string(render::familyLabel(unknown)) == "Unknown");
        CHECK(render::familyColor(unknown).a == Approx(1.0f));
    }
}

TEST_CASE("the marker body is a diamond around the origin", "[render][map]")
{
    const geometry::Mesh mesh = render::markerMesh(2.0f);
    CHECK(mesh.indices.size() == 24); // eight faces
    CHECK(mesh.vertices.size() == 24);
    CHECK(mesh.space == geometry::Space::Game);

    glm::vec3 lo(1e9f);
    glm::vec3 hi(-1e9f);
    for (const geometry::Vertex& vertex : mesh.vertices) {
        const glm::vec3 position(vertex.position.x, vertex.position.y, vertex.position.z);
        lo = glm::min(lo, position);
        hi = glm::max(hi, position);
        // every vertex is a tip of the diamond, so it sits on one axis
        CHECK(glm::length(position) == Approx(2.0f));
    }
    CHECK(lo.x == Approx(-2.0f));
    CHECK(lo.y == Approx(-2.0f));
    CHECK(lo.z == Approx(-2.0f));
    CHECK(hi.x == Approx(2.0f));
    CHECK(hi.y == Approx(2.0f));
    CHECK(hi.z == Approx(2.0f));

    // the faces look away from the centre and are wound clockwise seen from
    // outside, the winding the renderer takes as front facing, so back face
    // culling would keep the front of the diamond and drop its far side
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        glm::vec3 corner[3];
        glm::vec3 centre(0.0f);
        for (size_t k = 0; k < 3; ++k) {
            const geometry::Vertex& vertex = mesh.vertices[mesh.indices[i + k]];
            corner[k] = glm::vec3(vertex.position.x, vertex.position.y, vertex.position.z);
            centre += corner[k] / 3.0f;
        }
        const Vec3 stored = mesh.vertices[mesh.indices[i]].normal;
        const glm::vec3 normal(stored.x, stored.y, stored.z);
        INFO("face " << i / 3);
        CHECK(glm::dot(normal, centre) > 0.0f);
        CHECK(glm::dot(glm::cross(corner[1] - corner[0], corner[2] - corner[0]), centre) < 0.0f);
    }
}

TEST_CASE("the filter answers for families, groups and the editor stand-ins", "[render][map]")
{
    render::MapFilter filter;
    CHECK(filter.editorHelpers);
    for (const map::EntityFamily family : render::kEntityFamilies) {
        CHECK(filter.showsFamily(family));
    }
    // a filter that was never told about a map lets every group through
    CHECK(filter.showsGroup(0));
    CHECK(filter.showsGroup(4000));

    filter.resizeGroups(3);
    CHECK(filter.groups.size() == 3);
    filter.groups[1] = false;
    CHECK(filter.showsGroup(0));
    CHECK(!filter.showsGroup(1));
    CHECK(filter.showsGroup(2));
    // a group index past the end is not something to hide either
    CHECK(filter.showsGroup(9));

    filter.families[render::familyIndex(map::EntityFamily::Logic)] = false;
    CHECK(!filter.showsFamily(map::EntityFamily::Logic));
    CHECK(filter.showsFamily(map::EntityFamily::Object));
    // a family byte the format never showed stays visible
    CHECK(filter.showsFamily(static_cast<map::EntityFamily>(186)));

    CHECK(filter.shows(map::EntityFamily::Object, 0));
    CHECK(!filter.shows(map::EntityFamily::Object, 1));
    CHECK(!filter.shows(map::EntityFamily::Logic, 0));
}

TEST_CASE("the entities a map does not place become markers of their family", "[render][map]")
{
    map::Map file;
    file.groups.resize(2);
    file.groups[0].name = "BASE";
    file.groups[1].name = "CS1_ON";
    // one of every family, all of them standing somewhere
    for (const map::EntityFamily family : render::kEntityFamilies) {
        file.groups[0].entities.push_back(entityOf(family, 10, true));
    }
    // and two the file gives no place at all, the way its logic records are
    file.groups[1].entities.push_back(entityOf(map::EntityFamily::Logic, render::kNoTemplateId, false));
    file.groups[1].entities.push_back(entityOf(map::EntityFamily::Spawner, render::kNoTemplateId, false));

    // what a placement pass made of them: a real model for the structure, a
    // stand-in of the editor for the light
    render::MapObjects objects;
    render::MapModel model;
    render::MapInstance structure;
    structure.group = 0;
    structure.entity = static_cast<u32>(render::familyIndex(map::EntityFamily::Structure));
    structure.family = map::EntityFamily::Structure;
    render::MapInstance light = structure;
    light.entity = static_cast<u32>(render::familyIndex(map::EntityFamily::LightOrZone));
    light.family = map::EntityFamily::LightOrZone;
    light.editorHelper = true;
    model.instances = {structure, light};
    model.transforms.resize(2, glm::mat4(1.0f));
    objects.models.push_back(std::move(model));

    const render::MapMarkers built = render::buildMapMarkers(file, objects);
    CHECK(built.stats.entities == render::kFamilyCount + 2);
    // the five families no instance covered, plus the light that gave up its
    // stand-in
    CHECK(built.stats.modelless == render::kFamilyCount - 2);
    CHECK(built.stats.fromHelper == 1);
    CHECK(built.stats.placeless == 2);
    CHECK(built.markerCount() == render::kFamilyCount - 1);
    CHECK(markersOf(built, map::EntityFamily::Structure) == 0);
    CHECK(markersOf(built, map::EntityFamily::LightOrZone) == 1);
    CHECK(helperMarkersOf(built, map::EntityFamily::LightOrZone) == 1);
    CHECK(markersOf(built, map::EntityFamily::Logic) == 1);
    CHECK(helperMarkersOf(built, map::EntityFamily::Logic) == 0);

    SECTION("the batches come in the order the panels list the families")
    {
        for (size_t i = 1; i < built.batches.size(); ++i) {
            CHECK(render::familyIndex(built.batches[i - 1].family) < render::familyIndex(built.batches[i].family));
        }
        for (const render::MapMarkerBatch& batch : built.batches) {
            CHECK(batch.kind == render::MarkerKind::Family);
            CHECK(batch.transforms.size() == batch.markers.size());
            CHECK(batch.color == render::familyColor(batch.family));
        }
    }

    SECTION("a map with no layer data grows no layer batches")
    {
        CHECK(built.stats.spawnPoints == 0);
        CHECK(built.stats.cameras == 0);
        CHECK(layerMarkersOf(built, render::MarkerKind::SpawnPoint) == 0);
        CHECK(layerMarkersOf(built, render::MarkerKind::CutsceneCamera) == 0);
    }

    SECTION("a marker stands where its entity does")
    {
        REQUIRE(!built.batches.empty());
        const glm::mat4& transform = built.batches.front().transforms.front();
        CHECK(transform[3][0] == Approx(1.0f));
        CHECK(transform[3][1] == Approx(2.0f));
        CHECK(transform[3][2] == Approx(3.0f));
    }
}

TEST_CASE("the spawn points and the cameras of a map become layer batches", "[render][map]")
{
    map::Map file;
    file.groups.resize(1);
    file.groups[0].name = "BASE";
    file.groups[0].entities.push_back(entityOf(map::EntityFamily::Object, 10, true));

    map::SpawnGroup spawn;
    spawn.id = 7;
    spawn.name = "A_SPWN_BACKUP";
    spawn.points.push_back({11, 0, 0, Vec3{10.0f, 1.0f, 20.0f}});
    spawn.points.push_back({12, 0, 0, Vec3{30.0f, 2.0f, 40.0f}});
    file.spawnGroups.push_back(spawn);
    file.spawnGroups.push_back({8, "EMPTY", {}, {}}); // a group nothing places

    map::MapCamera camera;
    camera.id = 21;
    camera.name = "C_CAM_TROLL1";
    camera.position = Vec3{100.0f, 20.0f, 50.0f};
    camera.forward = Vec3{0.0f, 0.0f, 1.0f};
    camera.up = Vec3{0.0f, 1.0f, 0.0f};
    camera.hasTransform = true;
    file.cameras.push_back(camera);
    map::MapCamera placeless;
    placeless.id = 22;
    placeless.name = "C_CAM_NOWHERE";
    file.cameras.push_back(placeless); // hasTransform stays false

    const render::MapMarkers built = render::buildMapMarkers(file, render::MapObjects());
    CHECK(built.stats.spawnPoints == 2);
    CHECK(built.stats.cameras == 1); // the camera that stands nowhere draws nothing
    REQUIRE(built.batches.size() == 3);
    // the layers come after the families, spawn points first
    CHECK(built.batches[0].kind == render::MarkerKind::Family);
    CHECK(built.batches[1].kind == render::MarkerKind::SpawnPoint);
    CHECK(built.batches[2].kind == render::MarkerKind::CutsceneCamera);
    CHECK(built.batches[1].color == render::spawnPointColor());
    CHECK(built.batches[2].color == render::cameraColor());
    // a camera marker reaches along the way it looks, so its box is not the
    // cube of a diamond
    CHECK(built.batches[1].localMax.z == Approx(render::kMarkerRadius));
    CHECK(built.batches[2].localMax.z == Approx(render::kMarkerRadius * render::kCameraNeedle));

    const render::MapMarker& point = built.batches[1].markers[1];
    CHECK(point.entityId == 12);
    CHECK(point.layer == 0); // both points belong to the first spawn group
    CHECK(built.batches[1].transforms[1][3][0] == Approx(30.0f));
    CHECK(built.batches[2].markers[0].layer == 0);
    CHECK(built.batches[2].markers[0].entityId == 0); // a camera is no entity
}

TEST_CASE("the point lights of a map become a layer batch where they shine from", "[render][map]")
{
    map::Map file;
    file.groups.resize(2);
    file.groups[0].name = "BASE";
    file.groups[1].name = "NIGHT";
    map::Entity lantern = entityOf(map::EntityFamily::LightOrZone, 20, true);
    lantern.id = 41;
    lantern.flag[0] = map::kPointLightClass;
    lantern.position = Vec3{10.0f, 5.0f, 20.0f};
    lantern.hasLight = true;
    lantern.light.offset = Vec3{0.0f, 2.0f, 0.0f};
    lantern.light.color = 0x0080FF;
    lantern.light.radius = 7.0f;
    file.groups[0].entities.push_back(lantern);
    file.groups[0].entities.push_back(entityOf(map::EntityFamily::Object, 10, true));
    map::Entity nowhere = lantern; // a light without a place draws nothing
    nowhere.id = 42;
    nowhere.hasTransform = false;
    file.groups[1].entities.push_back(nowhere);
    map::Entity second = lantern;
    second.id = 43;
    file.groups[1].entities.push_back(second);

    const render::MapMarkers built = render::buildMapMarkers(file, render::MapObjects());
    CHECK(built.stats.lights == 2);
    REQUIRE_FALSE(built.batches.empty());
    const render::MapMarkerBatch& lights = built.batches.back();
    CHECK(lights.kind == render::MarkerKind::PointLight);
    CHECK(lights.color == render::pointLightColor());
    REQUIRE(lights.markers.size() == 2);
    CHECK(lights.markers[0].entityId == 41);
    CHECK(lights.markers[0].group == 0);
    CHECK(lights.markers[1].entityId == 43);
    CHECK(lights.markers[1].group == 1);
    // the marker floats where the light shines from, the offset included
    CHECK(lights.transforms[0][3][1] == Approx(7.0f));
    CHECK(lights.transforms[0][3][0] == Approx(10.0f));

    // the scene side: one light per placed entity, in the colour of the block
    const render::MapScene scene = render::buildMapScene(file);
    REQUIRE(scene.lights.size() == 2);
    CHECK(scene.lights[1].group == 1);
    CHECK(scene.lights[0].light.position.y == Approx(7.0f));
    CHECK(scene.lights[0].light.color.r == Approx(1.0f));

    render::MapFilter filter;
    CHECK(filter.showsKind(render::MarkerKind::PointLight));
    filter.lights = false;
    CHECK_FALSE(filter.showsKind(render::MarkerKind::PointLight));
    CHECK(filter.showsKind(render::MarkerKind::CutsceneCamera));
}

TEST_CASE("an entity hidden by id leaves the view, and the lines that touch it with it", "[render][map]")
{
    render::MapFilter filter;
    CHECK(filter.showsEntity(7));
    filter.hiddenEntities = {3, 7, 12};
    CHECK_FALSE(filter.showsEntity(7));
    CHECK_FALSE(filter.showsEntity(12));
    CHECK(filter.showsEntity(8));
    // zero stands for no entity (a camera marker), which no id hides
    CHECK(filter.showsEntity(0));

    render::MapLinks links;
    render::MapLink from;
    from.fromId = 7;
    from.toId = 8;
    render::MapLink to;
    to.fromId = 9;
    to.toId = 3;
    render::MapLink free;
    free.fromId = 9;
    free.toId = 8;
    links.links = {from, to, free};
    CHECK(render::shownLinks(links, filter) == 1);
    filter.hiddenEntities.clear();
    CHECK(render::shownLinks(links, filter) == 3);
}

TEST_CASE("the cameras of a cutscene body are framed and the one stood in is left out", "[render][map]")
{
    map::Map file;
    file.groups.resize(1);
    file.groups[0].name = "BASE";
    for (u32 i = 0; i < 3; ++i) {
        map::MapCamera camera;
        camera.id = 20 + i;
        camera.name = "C_CAM_" + std::to_string(i);
        camera.position = Vec3{static_cast<f32>(10 * i), 5.0f, 0.0f};
        camera.forward = Vec3{0.0f, 0.0f, 1.0f};
        camera.up = Vec3{0.0f, 1.0f, 0.0f};
        camera.hasTransform = true;
        file.cameras.push_back(camera);
    }
    map::MapCamera placeless;
    placeless.id = 99;
    file.cameras.push_back(placeless); // no vectors: nothing to frame

    // twelve edges of a box plus the needle along the way it looks
    const render::LineBatch one = render::cutsceneCameraLines(file, {21}, glm::vec4(1.0f));
    CHECK(one.points.size() == 24 + 2);
    CHECK_FALSE(one.depthTest);
    CHECK(one.points.back().x == Approx(10.0f));
    CHECK(one.points.back().z == Approx(render::kMarkerRadius * render::kCameraNeedle));

    // an id the map does not carry, and a camera standing nowhere, are left
    // out rather than framed at the origin
    CHECK(render::cutsceneCameraLines(file, {12345}, glm::vec4(1.0f)).points.empty());
    CHECK(render::cutsceneCameraLines(file, {99}, glm::vec4(1.0f)).points.empty());
    CHECK(render::cutsceneCameraLines(file, {20, 21, 22}, glm::vec4(1.0f)).points.size() == 3 * 26);

    // the marker of the camera the viewport stands in is filtered out by its
    // place in the cameras of the file, which is what MapMarker::layer holds
    render::MapMarkers built = render::buildMapMarkers(file, render::MapObjects());
    REQUIRE(built.batches.size() == 1);
    CHECK(built.batches[0].kind == render::MarkerKind::CutsceneCamera);
    CHECK(built.batches[0].markers.size() == 3);
    render::MapFilter filter;
    CHECK(filter.hiddenCamera == -1);
    size_t shown = 0;
    filter.hiddenCamera = 1;
    for (const render::MapMarker& marker : built.batches[0].markers) {
        shown += marker.layer == static_cast<u32>(filter.hiddenCamera) ? 0 : 1;
    }
    CHECK(shown == 2);
}

TEST_CASE("a camera marker points the way its camera looks", "[render][map]")
{
    const glm::mat4 straight =
        render::cameraMarkerTransform(Vec3{5.0f, 6.0f, 7.0f}, Vec3{0.0f, 0.0f, 1.0f}, Vec3{0.0f, 1.0f, 0.0f});
    CHECK(straight[3][0] == Approx(5.0f));
    CHECK(straight[3][2] == Approx(7.0f));
    CHECK(straight[2][2] == Approx(1.0f)); // local +Z is the forward vector
    CHECK(straight[1][1] == Approx(1.0f));

    const Vec3 forward{-0.375f, -0.311f, 0.873f};
    const glm::mat4 turned = render::cameraMarkerTransform(Vec3{}, forward, Vec3{-0.123f, 0.950f, 0.286f});
    const glm::vec3 ahead(turned[2]);
    CHECK(glm::length(ahead) == Approx(1.0f));
    // the basis is orthonormal and right handed, so the marker keeps its
    // winding whichever way the camera looks
    CHECK(glm::dot(glm::vec3(turned[0]), ahead) == Approx(0.0f).margin(1e-5));
    CHECK(glm::dot(glm::vec3(turned[0]), glm::vec3(turned[1])) == Approx(0.0f).margin(1e-5));
    CHECK(glm::length(glm::vec3(turned[0])) == Approx(1.0f));
    CHECK(glm::determinant(glm::mat3(turned)) == Approx(1.0f));
    const glm::vec3 unit = glm::normalize(glm::vec3(forward.x, forward.y, forward.z));
    CHECK(glm::dot(ahead, unit) == Approx(1.0f));

    // a forward vector of no length, or one lying on the up vector, leaves
    // the marker unturned rather than building a degenerate basis
    const glm::mat4 none = render::cameraMarkerTransform(Vec3{1.0f, 2.0f, 3.0f}, Vec3{}, Vec3{0.0f, 1.0f, 0.0f});
    CHECK(none == glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f)));
    const glm::mat4 upward = render::cameraMarkerTransform(Vec3{}, Vec3{0.0f, 1.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f});
    CHECK(glm::determinant(glm::mat3(upward)) == Approx(1.0f));
    CHECK(glm::vec3(upward[2]) == glm::vec3(0.0f, 1.0f, 0.0f));
}

TEST_CASE("SlaveCamp marks what it cannot draw and filters what it can", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRootOrSkip();
    TemplateFixture& templates = TemplateFixture::instance();
    if (templates.index() == nullptr) {
        SKIP("the template index could not be built: " << templates.failure());
    }
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);

    const Result<map::Map> loaded = map::loadMap(mapFile(root, "domain_01/Sub 01 - Slave Camp", "SlaveCamp.omp"));
    REQUIRE(loaded);
    render::MapScene built = render::buildMapScene(*loaded);
    CachePacks opener(installation->packs);
    built.objects = render::buildMapObjects(*loaded, *templates.index(), opener, {installation->source.get()});
    built.markers = render::buildMapMarkers(*loaded, built.objects);

    const render::MapMarkerStats& stats = built.markers.stats;
    INFO("entities " << stats.entities << ", modelless " << stats.modelless << ", from stand-ins " << stats.fromHelper
                     << ", placeless " << stats.placeless);
    CHECK(stats.entities == 1505);
    // of the forty entities the placement pass skipped, thirty-nine are logic
    // records - sides, squads and script agents, which carry no position at
    // all - and one is a spawner that names no template
    CHECK(stats.placeless == 39);
    CHECK(stats.modelless == 1);
    CHECK(markersOf(built.markers, map::EntityFamily::Spawner) == 1);
    CHECK(markersOf(built.markers, map::EntityFamily::Logic) == 0);
    // and the entities the editor draws its own stand-ins for: every light of
    // the map, and the waypoints, triggers, fog and sound markers and
    // navigation blockers among its objects
    CHECK(built.objects.stats.editorHelpers == 207);
    CHECK(stats.fromHelper == 207);
    CHECK(helperMarkersOf(built.markers, map::EntityFamily::LightOrZone) == 62);
    CHECK(helperMarkersOf(built.markers, map::EntityFamily::Object) == 145);
    // three family batches plus the three layers of the file: the spawn
    // points of its four spawn groups, its nineteen cutscene cameras and its
    // sixty two point lights
    CHECK(built.markers.batches.size() == 6);
    CHECK(layerMarkersOf(built.markers, render::MarkerKind::SpawnPoint) == 3);
    CHECK(layerMarkersOf(built.markers, render::MarkerKind::CutsceneCamera) == 19);
    CHECK(layerMarkersOf(built.markers, render::MarkerKind::PointLight) == 62);
    CHECK(built.markers.stats.spawnPoints == 3);
    CHECK(built.markers.stats.cameras == 19);
    CHECK(built.markers.stats.lights == 62);
    CHECK(built.lights.size() == 62);

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    const size_t terrainItems = scene.items.size();
    REQUIRE(render::uploadMapObjects(built.objects, scene));
    REQUIRE(render::uploadMapMarkers(built.markers, scene));
    CHECK(scene.items.size() - terrainItems == built.objects.batchCount() + built.markers.batches.size());

    render::MapFilter everything;
    const Result<render::MapFilterCounts> shown = render::applyMapFilter(built, scene, everything);
    REQUIRE(shown);
    INFO("models " << shown->models << ", markers " << shown->markers << ", batches " << shown->batches);
    CHECK(shown->models == 1465);
    CHECK(shown->markers == 1);
    CHECK(shown->entities == 1505);
    CHECK(shown->skipped == 39);
    CHECK(shown->spawnPoints == 3);
    CHECK(shown->cameras == 19);
    CHECK(shown->lights == 62);
    CHECK(scene.pointLights.size() == 62);
    // the 265 batches of the objects (no helper boxes), the one marker batch
    // with something while the stand-ins are drawn, and the three layers
    CHECK(shown->batches == 269);

    constexpr u32 kSize = 512;
    render::Camera camera;
    camera.frame(glm::vec3(150.0f, 10.0f, 150.0f), glm::vec3(300.0f, 40.0f, 300.0f));
    const Result<Bytes> withHelpers = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(withHelpers);
    CHECK(writeTga(renderDumpDir() / "slavecamp_helpers.tga", kSize, kSize, *withHelpers));
    const render::RenderStats whole = gl.renderer().stats();
    INFO("whole map: draw calls " << whole.drawCalls << ", instance draws " << whole.instances);

    SECTION("switching the editor stand-ins off turns them into markers")
    {
        render::MapFilter plain;
        plain.editorHelpers = false;
        const Result<render::MapFilterCounts> counts = render::applyMapFilter(built, scene, plain);
        REQUIRE(counts);
        INFO("models " << counts->models << ", markers " << counts->markers << ", batches " << counts->batches);
        CHECK(counts->models == 1465 - 207);
        CHECK(counts->markers == 208);
        // the thirteen batches of the stand-in models go quiet, all three
        // family marker batches light up, and the three layers stay as they were
        CHECK(counts->batches == 265 - 13 + 3 + 3);

        const Result<Bytes> marked = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(marked);
        CHECK(writeTga(renderDumpDir() / "slavecamp_markers.tga", kSize, kSize, *marked));
        const size_t changed = differingPixels(*withHelpers, *marked);
        INFO("the markers changed " << changed << " of " << nonBackground(*marked) << " covered pixels");
        CHECK(changed > static_cast<size_t>(kSize) * kSize / 500);
    }

    SECTION("the layers are drawn and each switch takes its own off")
    {
        // a marker of a layer is the only thing in the frame wearing its
        // colour, and counting those pixels says whether it was drawn without
        // asking two frames to agree pixel for pixel
        glm::vec3 low(std::numeric_limits<float>::max());
        glm::vec3 high(std::numeric_limits<float>::lowest());
        for (const map::SpawnGroup& group : loaded->spawnGroups) {
            for (const map::SpawnPoint& point : group.points) {
                const glm::vec3 place(point.position.x, point.position.y, point.position.z);
                low = glm::min(low, place - 6.0f);
                high = glm::max(high, place + 6.0f);
            }
        }
        REQUIRE(low.x < high.x);
        render::Camera above;
        above.framePreset(render::Camera::Preset::Top, low, high);

        // the stand-in models of the editor stand at the spawn points too
        render::MapFilter layers;
        layers.editorHelpers = false;
        REQUIRE(render::applyMapFilter(built, scene, layers));
        const Result<Bytes> withLayers = gl.renderer().renderToImage(scene, above, kSize, kSize, 4);
        REQUIRE(withLayers);
        CHECK(writeTga(renderDumpDir() / "slavecamp_layers.tga", kSize, kSize, *withLayers));
        const size_t spawnPixels = pixelsColored(*withLayers, render::spawnPointColor());
        const size_t cameraPixels = pixelsColored(*withLayers, render::cameraColor());
        INFO("spawn pixels " << spawnPixels << ", camera pixels " << cameraPixels);
        CHECK(spawnPixels > 60);
        CHECK(cameraPixels > 60);

        render::MapFilter noSpawns = layers;
        noSpawns.spawnGroups = false;
        const Result<render::MapFilterCounts> without = render::applyMapFilter(built, scene, noSpawns);
        REQUIRE(without);
        CHECK(without->spawnPoints == 0);
        CHECK(without->cameras == 19);
        CHECK(without->markers == 208); // a spawn point keeps the marker of its family
        const Result<Bytes> hidden = gl.renderer().renderToImage(scene, above, kSize, kSize, 4);
        REQUIRE(hidden);
        CHECK(writeTga(renderDumpDir() / "slavecamp_no_spawns.tga", kSize, kSize, *hidden));
        CHECK(pixelsColored(*hidden, render::spawnPointColor()) == 0);
        CHECK(pixelsColored(*hidden, render::cameraColor()) == cameraPixels);

        render::MapFilter noLayers = noSpawns;
        noLayers.cameras = false;
        const Result<render::MapFilterCounts> bare = render::applyMapFilter(built, scene, noLayers);
        REQUIRE(bare);
        CHECK(bare->cameras == 0);
        CHECK(bare->lights == 62);
        // the two layer batches release their buffers and go quiet, the
        // light layer stays
        CHECK(bare->batches == 265 - 13 + 3 + 1);
        const Result<Bytes> plain = gl.renderer().renderToImage(scene, above, kSize, kSize, 4);
        REQUIRE(plain);
        CHECK(pixelsColored(*plain, render::cameraColor()) == 0);

        // the light switch takes its markers off and its lights out of the
        // shading of the terrain
        render::MapFilter noLights = noLayers;
        noLights.lights = false;
        const Result<render::MapFilterCounts> dark = render::applyMapFilter(built, scene, noLights);
        REQUIRE(dark);
        CHECK(dark->lights == 0);
        CHECK(dark->batches == 265 - 13 + 3);
        CHECK(scene.pointLights.empty());

        REQUIRE(render::applyMapFilter(built, scene, everything));
    }

    SECTION("a filter of one family leaves only the batches that family touches")
    {
        const Result<render::MapFilterCounts> counts =
            render::applyMapFilter(built, scene, onlyFamily(map::EntityFamily::Structure));
        REQUIRE(counts);
        INFO("models " << counts->models << ", batches " << counts->batches);
        CHECK(counts->models == 117); // every structure of the map is placed
        CHECK(counts->markers == 0);  // and none of them is missing a model
        // the layers answer to their own switches, not to the family ones
        CHECK(counts->spawnPoints == 3);
        CHECK(counts->cameras == 19);
        CHECK(counts->lights == 62);
        CHECK(counts->batches == 89 + 3);

        const Result<Bytes> structures = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(structures);
        CHECK(writeTga(renderDumpDir() / "slavecamp_structures.tga", kSize, kSize, *structures));
        const render::RenderStats& drawn = gl.renderer().stats();
        INFO("draw calls " << drawn.drawCalls << ", instance draws " << drawn.instances);
        // the terrain tiles keep their own draw calls short of the ones the
        // frustum rejects, and every part of a model draws every copy of it,
        // so 89 batches of 117 structures cost 387 instance draws, and the
        // three layers add their 22 markers and 62 lights
        CHECK(drawn.drawCalls == terrainItems + counts->batches - drawn.culled);
        CHECK(drawn.drawCalls < whole.drawCalls);
        CHECK(drawn.instances == 387 + 22 + 62);
        CHECK(drawn.instances < whole.instances);
        // a twentieth of the frame until the foliage was cut out: the leaves of
        // the hidden families now let the ground behind them through, and that
        // ground is what the structures-only frame shows there anyway
        CHECK(differingPixels(*withHelpers, *structures) > static_cast<size_t>(kSize) * kSize / 25);
    }

    SECTION("a group nobody asked for takes its entities with it")
    {
        render::MapFilter groups;
        groups.resizeGroups(loaded->groups.size());
        CHECK(groups.groups.size() == 43);
        for (size_t g = 1; g < groups.groups.size(); ++g) {
            groups.groups[g] = false; // BASE alone
        }
        const Result<render::MapFilterCounts> counts = render::applyMapFilter(built, scene, groups);
        REQUIRE(counts);
        // BASE holds 1 325 of the 1 505 entities of the file; the other six
        // groups that hold anything are states the scripts switch on
        INFO("models " << counts->models << ", markers " << counts->markers);
        CHECK(counts->models + counts->markers < 1466);
        CHECK(counts->models > 1200);

        render::MapFilter none;
        none.spawnGroups = false;
        none.cameras = false;
        none.resizeGroups(loaded->groups.size());
        std::fill(none.groups.begin(), none.groups.end(), false);
        const Result<render::MapFilterCounts> empty = render::applyMapFilter(built, scene, none);
        REQUIRE(empty);
        CHECK(empty->models == 0);
        CHECK(empty->markers == 0);
        CHECK(empty->spawnPoints == 0);
        CHECK(empty->cameras == 0);
        CHECK(empty->batches == 0);
        const Result<Bytes> bare = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(bare);
        CHECK(differingPixels(*withHelpers, *bare) > static_cast<size_t>(kSize) * kSize / 20);
    }
}

namespace {

/// The rows of the Spawn groups section of the Outliner, by name.
std::map<std::string, const app::OutlinerRow*> spawnRowsOf(const app::OutlinerTree& tree)
{
    std::map<std::string, const app::OutlinerRow*> rows;
    for (const app::OutlinerRow& top : tree.rows) {
        if (top.kind == app::OutlinerKind::Section && top.section == app::OutlinerSection::SpawnGroups) {
            for (const app::OutlinerRow& row : top.children) {
                rows[row.name] = &row;
            }
        }
    }
    return rows;
}

/// The ids of the entities whose field 70 names `link`, sorted.
std::vector<u32> linkedTo(const map::Map& file, u32 link)
{
    std::vector<u32> linked;
    for (const map::EntityGroup& group : file.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.linkId == link) {
                linked.push_back(entity.id);
            }
        }
    }
    std::sort(linked.begin(), linked.end());
    return linked;
}

/// The id of the entity the first pick of `entityId` names, the way the
/// application finds the current entity of a selection; zero for none.
u32 entityOfFirstPick(const render::MapScene& built, const map::Map& file, u32 entityId)
{
    const auto pick = std::find_if(built.picks.begin(), built.picks.end(),
                                   [entityId](const render::MapPick& each) { return each.entityId == entityId; });
    return pick == built.picks.end() ? 0 : file.groups[pick->group].entities[pick->entity].id;
}

} // namespace

TEST_CASE("the spawn group rows of the Slave Camp select the points of their groups", "[render][map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    TemplateFixture& templates = TemplateFixture::instance();
    if (templates.index() == nullptr) {
        SKIP("the template index could not be built: " << templates.failure());
    }
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const Result<map::Map> loaded = map::loadMap(mapFile(root, "domain_01/Sub 01 - Slave Camp", "SlaveCamp.omp"));
    REQUIRE(loaded);

    // the row of A_SPWN_BACKUP holds the entities of its three points, those
    // whose field 70 names the group, which is what the Inspector reads
    const app::OutlinerTree tree = app::buildOutlinerTree(*loaded, {}, {});
    std::map<std::string, const app::OutlinerRow*> spawnRows = spawnRowsOf(tree);
    REQUIRE(spawnRows.size() == 4);
    const app::OutlinerRow* backup = spawnRows["A_SPWN_BACKUP"];
    REQUIRE(backup != nullptr);
    CHECK(backup->id == 33554741u);
    const std::vector<u32> points{33554592, 33555197, 33555189};
    CHECK(app::outlinerSelectionOf(*backup) == points);
    CHECK(linkedTo(*loaded, backup->id) == std::vector<u32>{33554592, 33555189, 33555197});
    // the other three groups have no point on this map: a click selects nothing
    CHECK(app::outlinerSelectionOf(*spawnRows["SLAVE_1"]).empty());
    CHECK(app::outlinerSelectionOf(*spawnRows["SLAVE_2"]).empty());
    CHECK(app::outlinerSelectionOf(*spawnRows["HALFLING_THROWER"]).empty());

    // what the application selects for them: all three pass the filter with
    // 33554592 as the current one, and each pick names its own entity
    const render::ShownSelection shown = render::shownSelection(*loaded, render::MapFilter{}, points);
    CHECK(shown.ids == points);
    CHECK(shown.current == 33554592u);
    render::MapScene built = render::buildMapScene(*loaded);
    CachePacks opener(installation->packs);
    built.objects = render::buildMapObjects(*loaded, *templates.index(), opener, {installation->source.get()});
    built.markers = render::buildMapMarkers(*loaded, built.objects);
    render::numberMapPicks(built);
    for (const u32 id : points) {
        CHECK(entityOfFirstPick(built, *loaded, id) == id);
    }

    // the sacks the run read: the click on A_SPWN_BACKUP opened BASE and
    // scrolled the tree to the row of its first point, BASE 1225, and the next
    // clicks at the old places of A_SPWN_BACKUP and SLAVE_2 met the rows 12
    // and 14 below it, two of the Sacks - Stack of BASE
    const std::optional<app::OutlinerPlace> first = tree.placeOf(33554592);
    REQUIRE(first);
    CHECK(first->group == 0);
    CHECK(first->child == 1225);
    CHECK(tree.rows[0].children[first->child + 12].id == 33555099u);
    CHECK(tree.rows[0].children[first->child + 14].id == 33555155u);
}

TEST_CASE("the eye of a view stands in the mark of a camera until it is out of it", "[render][map]")
{
    // C_CAM_TROLL5 of the Slave Camp, as the Inspector reads it
    const Vec3 place{251.54f, 16.80f, 247.29f};
    const Vec3 forward{-0.82f, 0.41f, 0.40f};
    const glm::mat4 mark = render::cameraMarkerTransform(place, forward, Vec3{0.37f, 0.91f, -0.18f});
    const render::MarkerBox box = render::cameraMarkerBox();
    const glm::vec3 at(place.x, place.y, place.z);
    render::Camera view;
    view.setMode(render::Camera::Mode::Fly);
    view.setClip(0.05f, 4000.0f);
    view.setFov(50.0f);
    const float aspect = 3.2f;
    const float margin = view.nearReach(aspect);
    CHECK(margin ==
          Approx(0.05f * std::sqrt(1.0f + std::pow(std::tan(glm::radians(25.0f)), 2.0f) * (1.0f + aspect * aspect))));

    // at the place of the camera: in, and so for the mark of a camera turned any way
    CHECK(render::eyeInsideMark(at, mark, box, margin));
    for (const Vec3& way : {Vec3{0, 0, 1}, Vec3{1, 0, 0}, Vec3{0, -1, 0.01f}, Vec3{-0.3f, 0.2f, -0.9f}}) {
        CHECK(render::eyeInsideMark(at, render::cameraMarkerTransform(place, way, Vec3{0, 1, 0}), box, margin));
    }
    // a step that stays inside the mark: along the needle, aside, up
    CHECK(render::eyeInsideMark(at + glm::vec3(mark[2]) * 3.5f, mark, box, margin));
    CHECK(render::eyeInsideMark(at + glm::vec3(mark[0]) * 0.75f, mark, box, margin));
    CHECK(render::eyeInsideMark(at + glm::vec3(mark[1]) * 0.75f, mark, box, margin));

    // walking aside in quarter units: the fifth step is the first one out, a
    // radius and the reach of the near plane away from the needle
    glm::vec3 eye = at;
    int steps = 0;
    while (render::eyeInsideMark(eye, mark, box, margin) && steps < 40) {
        eye += glm::vec3(mark[0]) * 0.25f;
        ++steps;
    }
    CHECK(steps == 5);
    // there no corner of the near plane lies in the mark, the view looking any way
    const glm::mat4 back = glm::inverse(mark);
    const float halfHeight = 0.05f * std::tan(glm::radians(25.0f));
    for (const glm::vec3 look : {glm::vec3(-1, 0, 0), glm::vec3(0, 0, 1), glm::vec3(0.6f, -0.3f, -0.74f)}) {
        view.setPosition(eye);
        view.setLookDirection(look);
        const glm::vec3 ahead = view.forward();
        const glm::vec3 side = glm::normalize(glm::cross(ahead, glm::vec3(0, 1, 0)));
        const glm::vec3 above = glm::cross(side, ahead);
        for (const float sx : {-1.0f, 1.0f}) {
            for (const float sy : {-1.0f, 1.0f}) {
                const glm::vec3 corner =
                    eye + ahead * 0.05f + side * (sx * halfHeight * aspect) + above * (sy * halfHeight);
                const glm::vec3 local(back * glm::vec4(corner, 1.0f));
                CHECK_FALSE(
                    (glm::all(glm::greaterThanEqual(local, box.min)) && glm::all(glm::lessThanEqual(local, box.max))));
            }
        }
    }
}
