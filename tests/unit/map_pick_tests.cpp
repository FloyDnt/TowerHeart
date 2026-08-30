// Picking the entities of a map: the numbering that hands every instance and
// every marker its own pick id, the bytes that id travels through, and the
// pick pass answering with the copy under the cursor. The [gl] tests skip
// themselves when the machine cannot create an OpenGL 4.5 context.

#include "map_fixture.hpp"

#include <th/map/map.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/renderer.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

render::MapInstance instanceOf(u32 entityId, u32 group, u32 entity)
{
    render::MapInstance instance;
    instance.entityId = entityId;
    instance.templateId = 100 + entityId;
    instance.group = group;
    instance.entity = entity;
    return instance;
}

render::MapMarker markerOf(u32 entityId, u32 group, u32 entity)
{
    render::MapMarker marker;
    marker.entityId = entityId;
    marker.group = group;
    marker.entity = entity;
    return marker;
}

/// Two models of two and one instances and one marker batch of two markers,
/// which is four instances and two markers to hand ids to.
render::MapScene numberedScene()
{
    render::MapScene built;
    built.objects.models.resize(2);
    render::MapModel& first = built.objects.models[0];
    first.chunk = "[A]OBJ\\1";
    first.boundsMin = glm::vec3(-1.0f, 0.0f, -1.0f);
    first.boundsMax = glm::vec3(1.0f, 4.0f, 1.0f);
    first.instances = {instanceOf(10, 0, 0), instanceOf(11, 0, 1), instanceOf(12, 1, 0)};
    first.transforms = {glm::translate(glm::mat4(1.0f), glm::vec3(0.0f)),
                        glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f)),
                        glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 5.0f))};
    render::MapModel& second = built.objects.models[1];
    second.chunk = "[B]OBJ\\2";
    second.instances = {instanceOf(20, 1, 1)};
    second.transforms = {glm::translate(glm::mat4(1.0f), glm::vec3(9.0f, 0.0f, 0.0f))};

    built.markers.batches.resize(1);
    render::MapMarkerBatch& batch = built.markers.batches[0];
    batch.family = map::EntityFamily::LightOrZone;
    batch.markers = {markerOf(30, 0, 2), markerOf(31, 2, 0)};
    batch.transforms = {glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 3.0f, 4.0f)),
                        glm::translate(glm::mat4(1.0f), glm::vec3(-2.0f, 1.0f, 0.0f))};
    return built;
}

/// Window coordinates of a world point, y downwards the way a widget reports
/// the cursor and the pick pass takes it.
glm::ivec2 projectPoint(const glm::mat4& viewProj, const glm::vec3& point, u32 width, u32 height)
{
    const glm::vec4 clip = viewProj * glm::vec4(point, 1.0f);
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    return {static_cast<int>((ndc.x * 0.5f + 0.5f) * static_cast<float>(width)),
            static_cast<int>((0.5f - ndc.y * 0.5f) * static_cast<float>(height))};
}

/// One instance of a placed model, as the [game] test below looks for it.
struct Placement
{
    size_t model = 0;
    size_t instance = 0;
    glm::vec3 position{0.0f};
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    float height = 0.0f;
};

/// The tallest instance of `objects` that stands on its own: no other
/// instance of the map within `clearance` units horizontally. Seen straight
/// from above such a copy is the only thing under the middle of the frame, so
/// what the pick pass answers there is a statement about that copy alone.
Placement tallestLoneInstance(const render::MapObjects& objects, float clearance)
{
    std::vector<glm::vec3> places;
    for (const render::MapModel& model : objects.models) {
        for (const glm::mat4& transform : model.transforms) {
            places.emplace_back(transform[3]);
        }
    }
    Placement best;
    for (size_t m = 0; m < objects.models.size(); ++m) {
        const render::MapModel& model = objects.models[m];
        const glm::vec3 span = model.boundsMax - model.boundsMin;
        // a pole or a plane says nothing about where a click landed
        if (span.y <= best.height || span.x < 2.0f || span.z < 2.0f) {
            continue;
        }
        for (size_t i = 0; i < model.transforms.size(); ++i) {
            if (model.instances[i].editorHelper) {
                continue; // a stand-in of the editor is not a thing of the world
            }
            const glm::vec3 place(model.transforms[i][3]);
            const bool alone = std::none_of(places.begin(), places.end(), [&place, clearance](const glm::vec3& other) {
                const float dx = other.x - place.x;
                const float dz = other.z - place.z;
                const float distance = dx * dx + dz * dz;
                return distance > 0.0f && distance < clearance * clearance;
            });
            if (!alone) {
                continue;
            }
            best.model = m;
            best.instance = i;
            best.position = place;
            best.height = span.y;
            render::transformBounds(model.transforms[i], model.boundsMin, model.boundsMax, best.boundsMin,
                                    best.boundsMax);
            break;
        }
    }
    return best;
}

/// Every family switched off but this one, and the stand-in models of the
/// editor with them, so only the markers of that family are left on screen.
render::MapFilter markersOfFamily(map::EntityFamily family)
{
    render::MapFilter filter;
    filter.families.fill(false);
    filter.families[render::familyIndex(family)] = true;
    filter.editorHelpers = false;
    return filter;
}

} // namespace

TEST_CASE("a pick id travels through the four bytes of the pick buffer", "[render][map]")
{
    // the buffer is RGBA8 and the id is written into it byte by byte, so the
    // whole range comes back unchanged rather than only the low three bytes
    const std::array<u32, 8> ids = {0u, 1u, 0xFFu, 0x100u, 0x1234u, 0xFFFFFFu, 0x1000000u, 0xFFFFFFFFu};
    for (const u32 id : ids) {
        INFO("id " << id);
        CHECK(render::pickIdOf(render::pickBytes(id)) == id);
    }
    CHECK(render::pickBytes(0x04030201u) == std::array<u8, 4>{1, 2, 3, 4});
    CHECK(render::pickIdOf({1, 2, 3, 4}) == 0x04030201u);
}

TEST_CASE("every instance and marker of a map gets a pick id of its own", "[render][map]")
{
    render::MapScene built = numberedScene();
    render::numberMapPicks(built);

    SECTION("the ids run from one over the models and the markers after them")
    {
        REQUIRE(built.picks.size() == 6);
        CHECK(built.objects.models[0].pickBase == 1);
        CHECK(built.objects.models[1].pickBase == 4);
        CHECK(built.markers.batches[0].pickBase == 5);
        // zero is what the pick pass answers where it hit nothing, so no copy
        // may carry it
        CHECK(render::mapPickOf(built, 0) == nullptr);
        CHECK(render::mapPickOf(built, 7) == nullptr);
    }

    SECTION("an id names the entity behind the copy it was given to")
    {
        const std::array<u32, 6> entities = {10, 11, 12, 20, 30, 31};
        for (u32 i = 0; i < entities.size(); ++i) {
            const render::MapPick* pick = render::mapPickOf(built, i + 1);
            REQUIRE(pick != nullptr);
            INFO("pick id " << i + 1);
            CHECK(pick->entityId == entities[i]);
        }
        const render::MapPick* second = render::mapPickOf(built, 2);
        REQUIRE(second != nullptr);
        CHECK(second->model == 0);
        CHECK(second->markerBatch == -1);
        CHECK(second->instance == 1);
        CHECK(second->group == 0);
        CHECK(second->entity == 1);
        CHECK(second->templateId == 111);

        const render::MapPick* marker = render::mapPickOf(built, 6);
        REQUIRE(marker != nullptr);
        CHECK(marker->model == -1);
        CHECK(marker->markerBatch == 0);
        CHECK(marker->instance == 1);
        CHECK(marker->group == 2);
    }

    SECTION("the frame of a pick wraps the copy it names, not the model at the origin")
    {
        const render::MapPick* pick = render::mapPickOf(built, 3);
        REQUIRE(pick != nullptr);
        const geometry::Obb box = render::mapPickBounds(built, *pick);
        CHECK(box.center.x == Approx(0.0f));
        CHECK(box.center.y == Approx(2.0f));
        CHECK(box.center.z == Approx(5.0f));
        CHECK(box.halfSize.x == Approx(1.0f));
        CHECK(box.halfSize.y == Approx(2.0f));

        // a marker is a diamond of its own size wherever it stands
        const render::MapPick* marker = render::mapPickOf(built, 5);
        REQUIRE(marker != nullptr);
        const geometry::Obb diamond = render::mapPickBounds(built, *marker);
        CHECK(diamond.center.x == Approx(2.0f));
        CHECK(diamond.center.y == Approx(3.0f));
        CHECK(diamond.center.z == Approx(4.0f));
        CHECK(diamond.halfSize.y == Approx(render::kMarkerRadius));
    }
}

TEST_CASE("an oriented box follows the matrix it is carried through", "[render][map]")
{
    const glm::mat4 turned = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f)) *
                             glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
    const geometry::Obb box =
        render::transformedObb(turned, glm::vec3(-1.0f, 0.0f, -3.0f), glm::vec3(1.0f, 2.0f, 3.0f));
    // the scale rides the half sizes, not the axes, so a turned box stays as
    // tight as it was instead of growing into the axis aligned box around it
    CHECK(box.halfSize.x == Approx(2.0f));
    CHECK(box.halfSize.y == Approx(2.0f));
    CHECK(box.halfSize.z == Approx(6.0f));
    CHECK(box.center.y == Approx(2.0f));
    // the local x axis turned onto -z
    CHECK(box.axes[0].x == Approx(0.0f).margin(1e-5));
    CHECK(box.axes[0].z == Approx(-1.0f));
}

TEST_CASE("a click on SlaveCamp answers with the entity under it", "[render][gl][game]")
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
    render::numberMapPicks(built);
    // every instance and every marker takes an id but the cutscene cameras,
    // which stand for no entity of the file and answer nothing
    size_t cameraMarkers = 0;
    for (const render::MapMarkerBatch& batch : built.markers.batches) {
        if (batch.kind == render::MarkerKind::CutsceneCamera) {
            cameraMarkers += batch.markers.size();
            CHECK(batch.pickBase == 0);
        }
    }
    CHECK(cameraMarkers == 19);
    CHECK(built.picks.size() == built.objects.instanceCount() + built.markers.markerCount() - cameraMarkers);

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(render::uploadMapObjects(built.objects, scene));
    REQUIRE(render::uploadMapMarkers(built.markers, scene));
    const render::MapFilter everything;
    REQUIRE(render::applyMapFilter(built, scene, everything));

    constexpr u32 kSize = 512;

    SECTION("a lone object seen from above answers with its own entity")
    {
        const Placement target = tallestLoneInstance(built.objects, 12.0f);
        REQUIRE(target.height > 0.0f);
        const render::MapModel& model = built.objects.models[target.model];
        const render::MapInstance& instance = model.instances[target.instance];
        INFO("target " << model.chunk << " entity " << instance.entityId << " at " << target.position.x << ", "
                       << target.position.y << ", " << target.position.z);

        render::Camera camera;
        camera.framePreset(render::Camera::Preset::Top, target.boundsMin, target.boundsMax);
        const Result<Bytes> frame = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(frame);
        CHECK(writeTga(renderDumpDir() / "slavecamp_pick.tga", kSize, kSize, *frame));

        const u32 id = gl.renderer().pick(scene, camera, kSize, kSize, kSize / 2, kSize / 2);
        INFO("pick id " << id << " of " << built.picks.size());
        REQUIRE(id != 0);
        const render::MapPick* picked = render::mapPickOf(built, id);
        REQUIRE(picked != nullptr);
        CHECK(picked->entityId == instance.entityId);
        CHECK(picked->model == static_cast<int>(target.model));
        CHECK(picked->instance == static_cast<u32>(target.instance));
        // and the entity the id names is the record of the file, not a copy
        REQUIRE(picked->group < loaded->groups.size());
        const map::EntityGroup& group = loaded->groups[picked->group];
        REQUIRE(picked->entity < group.entities.size());
        CHECK(group.entities[picked->entity].id == instance.entityId);

        SECTION("and keeps that id when a filter drops the instances beside it")
        {
            // the ids are handed out once and travel with the copies the
            // filter keeps, so hiding a whole family never renumbers the rest
            render::MapFilter fewer;
            const map::EntityFamily hidden =
                instance.family == map::EntityFamily::Object ? map::EntityFamily::Structure : map::EntityFamily::Object;
            fewer.families[render::familyIndex(hidden)] = false;
            const Result<render::MapFilterCounts> counts = render::applyMapFilter(built, scene, fewer);
            REQUIRE(counts);
            INFO("models left " << counts->models << " of " << built.objects.instanceCount());
            CHECK(counts->models < built.objects.instanceCount());
            CHECK(gl.renderer().pick(scene, camera, kSize, kSize, kSize / 2, kSize / 2) == id);
            REQUIRE(render::applyMapFilter(built, scene, everything));
        }
    }

    SECTION("the sky over the map answers with nothing")
    {
        render::Camera camera;
        camera.frame(built.boundsMin, built.boundsMax);
        const Result<Bytes> frame = gl.renderer().renderToImage(scene, camera, kSize, kSize, 0);
        REQUIRE(frame);
        // the top row of an oblique view is above the horizon: the frame is
        // background there, and a click on background hits nothing
        const size_t row = 4;
        for (u32 x = kSize / 4; x < 3 * kSize / 4; x += kSize / 8) {
            const size_t i = (row * kSize + x) * 4;
            INFO("pixel " << x << ", " << row);
            REQUIRE((*frame)[i] == 0);
            REQUIRE((*frame)[i + 1] == 0);
            REQUIRE((*frame)[i + 2] == 0);
            CHECK(gl.renderer().pick(scene, camera, kSize, kSize, x, static_cast<u32>(row)) == 0);
        }
    }

    SECTION("a light marker answers with the entity it stands for")
    {
        // every light of the map draws a stand-in model of the editor, so the
        // markers of that family only appear once the stand-ins are switched
        // off; with every other family off as well, nothing else is on screen
        const Result<render::MapFilterCounts> counts =
            render::applyMapFilter(built, scene, markersOfFamily(map::EntityFamily::LightOrZone));
        REQUIRE(counts);
        CHECK(counts->models == 0);
        CHECK(counts->markers == 62);

        const render::MapMarkerBatch* lights = nullptr;
        for (const render::MapMarkerBatch& batch : built.markers.batches) {
            if (batch.family == map::EntityFamily::LightOrZone) {
                lights = &batch;
            }
        }
        REQUIRE(lights != nullptr);
        // the highest of them stands clear of the landscape whatever the
        // relief under it does
        size_t highest = 0;
        for (size_t i = 1; i < lights->transforms.size(); ++i) {
            if (lights->transforms[i][3].y > lights->transforms[highest][3].y) {
                highest = i;
            }
        }
        const glm::vec3 place(lights->transforms[highest][3]);
        INFO("light " << lights->markers[highest].entityId << " at " << place.x << ", " << place.y << ", " << place.z);

        render::Camera camera;
        camera.framePreset(render::Camera::Preset::Top, place - glm::vec3(render::kMarkerRadius),
                           place + glm::vec3(render::kMarkerRadius));
        const Result<Bytes> frame = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(frame);
        CHECK(writeTga(renderDumpDir() / "slavecamp_pick_light.tga", kSize, kSize, *frame));

        const u32 id = gl.renderer().pick(scene, camera, kSize, kSize, kSize / 2, kSize / 2);
        REQUIRE(id != 0);
        const render::MapPick* picked = render::mapPickOf(built, id);
        REQUIRE(picked != nullptr);
        CHECK(picked->entityId == lights->markers[highest].entityId);
        CHECK(picked->markerBatch >= 0);
        CHECK(picked->model == -1);

        REQUIRE(render::applyMapFilter(built, scene, everything));
    }

    SECTION("the landscape hides what stands behind it and answers with nothing")
    {
        // the terrain carries no pick id, but it is drawn into the pick pass
        // all the same: a click on a hillside must not reach what stands behind it
        const Placement target = tallestLoneInstance(built.objects, 12.0f);
        REQUIRE(target.height > 0.0f);
        render::Camera camera;
        camera.framePreset(render::Camera::Preset::Top, target.boundsMin, target.boundsMax);
        const glm::mat4 viewProj = camera.projection(1.0f) * camera.view();
        // a point of the ground well outside the box of the object
        const glm::vec3 ground(target.position.x + 8.0f, built.minHeight, target.position.z + 8.0f);
        const glm::ivec2 point = projectPoint(viewProj, ground, kSize, kSize);
        if (point.x >= 0 && point.y >= 0 && point.x < static_cast<int>(kSize) && point.y < static_cast<int>(kSize)) {
            INFO("ground at " << point.x << ", " << point.y);
            CHECK(gl.renderer().pick(scene, camera, kSize, kSize, static_cast<u32>(point.x),
                                     static_cast<u32>(point.y)) == 0);
        }
    }
}
