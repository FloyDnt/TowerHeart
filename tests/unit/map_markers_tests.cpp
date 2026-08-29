// Markers for the entities of a map that draw no model of their own, the
// palette they are coloured with, and the filter that switches families,
// editor stand-ins and object groups on and off. The [gl] tests skip
// themselves when the machine cannot create an OpenGL 4.5 context.

#include "map_fixture.hpp"

#include <th/map/map.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/renderer.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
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

/// Markers of one family in `built`, zero when it holds no batch for it.
size_t markersOf(const render::MapMarkers& built, map::EntityFamily family)
{
    for (const render::MapMarkerBatch& batch : built.batches) {
        if (batch.family == family) {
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
        if (batch.family != family) {
            continue;
        }
        for (const render::MapMarker& marker : batch.markers) {
            count += marker.fromHelper ? 1 : 0;
        }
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
            CHECK(batch.transforms.size() == batch.markers.size());
            CHECK(batch.color == render::familyColor(batch.family));
        }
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

TEST_CASE("SlaveCamp marks what it cannot draw and filters what it can", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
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
    built.objects = render::buildMapObjects(*loaded, *templates.index(), opener, installation->source.get());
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
    CHECK(built.markers.batches.size() == 3);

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
    // the 269 batches of the objects plus the one marker batch that holds
    // something while the stand-ins are drawn
    CHECK(shown->batches == 270);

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
        // the thirteen batches of the stand-in models go quiet and all three
        // marker batches light up
        CHECK(counts->batches == 269 - 13 + 3);

        const Result<Bytes> marked = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(marked);
        CHECK(writeTga(renderDumpDir() / "slavecamp_markers.tga", kSize, kSize, *marked));
        const size_t changed = differingPixels(*withHelpers, *marked);
        INFO("the markers changed " << changed << " of " << nonBackground(*marked) << " covered pixels");
        CHECK(changed > static_cast<size_t>(kSize) * kSize / 500);
    }

    SECTION("a filter of one family leaves only the batches that family touches")
    {
        const Result<render::MapFilterCounts> counts =
            render::applyMapFilter(built, scene, onlyFamily(map::EntityFamily::Structure));
        REQUIRE(counts);
        INFO("models " << counts->models << ", batches " << counts->batches);
        CHECK(counts->models == 117); // every structure of the map is placed
        CHECK(counts->markers == 0);  // and none of them is missing a model
        CHECK(counts->batches == 91);

        const Result<Bytes> structures = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(structures);
        CHECK(writeTga(renderDumpDir() / "slavecamp_structures.tga", kSize, kSize, *structures));
        const render::RenderStats& drawn = gl.renderer().stats();
        INFO("draw calls " << drawn.drawCalls << ", instance draws " << drawn.instances);
        // the terrain tiles keep their own draw calls, and every part of a
        // model draws every copy of it, so 91 batches of 117 structures cost
        // 398 instance draws
        CHECK(drawn.drawCalls == terrainItems + counts->batches);
        CHECK(drawn.drawCalls < whole.drawCalls);
        CHECK(drawn.instances == 398);
        CHECK(drawn.instances < whole.instances);
        CHECK(differingPixels(*withHelpers, *structures) > static_cast<size_t>(kSize) * kSize / 20);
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
        none.resizeGroups(loaded->groups.size());
        std::fill(none.groups.begin(), none.groups.end(), false);
        const Result<render::MapFilterCounts> empty = render::applyMapFilter(built, scene, none);
        REQUIRE(empty);
        CHECK(empty->models == 0);
        CHECK(empty->markers == 0);
        CHECK(empty->batches == 0);
        const Result<Bytes> bare = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(bare);
        CHECK(differingPixels(*withHelpers, *bare) > static_cast<size_t>(kSize) * kSize / 20);
    }
}
