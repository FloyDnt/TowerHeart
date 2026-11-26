// Placing the entities of a map as instanced models: the instance matrix and
// the seed scale on their own, then two maps of the game resolved against the
// template index and rendered offscreen. The [gl] tests skip themselves when
// the machine cannot create an OpenGL 4.5 context.

#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/geometry/model.hpp>
#include <th/map/map.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/renderer.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

/// Rotation of a quaternion in row-vector form, [row][column], the
/// composition the bone records of the game use. Written out here rather than
/// taken from glm, so the instance matrix is checked against the convention
/// and not against itself.
struct RowRotation
{
    float m[3][3];
};

RowRotation rowRotation(const Quat& q)
{
    RowRotation r{};
    r.m[0][0] = 1 - 2 * (q.y * q.y + q.z * q.z);
    r.m[0][1] = 2 * (q.x * q.y + q.z * q.w);
    r.m[0][2] = 2 * (q.x * q.z - q.y * q.w);
    r.m[1][0] = 2 * (q.x * q.y - q.z * q.w);
    r.m[1][1] = 1 - 2 * (q.x * q.x + q.z * q.z);
    r.m[1][2] = 2 * (q.y * q.z + q.x * q.w);
    r.m[2][0] = 2 * (q.x * q.z + q.y * q.w);
    r.m[2][1] = 2 * (q.y * q.z - q.x * q.w);
    r.m[2][2] = 1 - 2 * (q.x * q.x + q.y * q.y);
    return r;
}

map::Entity entityAt(const Vec3& position, const Quat& rotation)
{
    map::Entity entity;
    entity.hasTransform = true;
    entity.position = position;
    entity.rotation = rotation;
    return entity;
}

/// Entities of the two families that carry the world geometry of a map: the
/// objects and the structures. The plan of phase 7 counts those.
size_t worldEntities(const map::Map& map)
{
    size_t count = 0;
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.family() == map::EntityFamily::Object || entity.family() == map::EntityFamily::Structure) {
                ++count;
            }
        }
    }
    return count;
}

/// The same, counted over the instances that were actually placed.
size_t placedWorldEntities(const map::Map& map, const render::MapObjects& objects)
{
    size_t count = 0;
    for (const render::MapModel& model : objects.models) {
        for (const render::MapInstance& instance : model.instances) {
            const map::Entity& entity = map.groups[instance.group].entities[instance.entity];
            if (entity.family() == map::EntityFamily::Object || entity.family() == map::EntityFamily::Structure) {
                ++count;
            }
        }
    }
    return count;
}

/// How well the copies of one model line up end to end: over every pair of
/// copies standing within reach of each other, the average of |cos| between
/// the line joining them and the long axis of the model, turned by the
/// rotation of the entity. A run of fence panels scores near one; a model
/// whose copies are scattered scores around the 0.64 of random angles.
///
/// This is what pins down how the rotation quaternion of an entity is read:
/// the other reading (the conjugate) turns every copy the opposite way. Pass
/// `conjugate` to score that reading instead.
struct RunAlignment
{
    size_t pairs = 0;
    double alongAxis = 0.0;
};

RunAlignment runAlignment(const map::Map& map, const render::MapModel& model, bool conjugate)
{
    const glm::vec3 span = model.boundsMax - model.boundsMin;
    const glm::vec4 axis = span.x > span.z ? glm::vec4(1.0f, 0.0f, 0.0f, 0.0f) : glm::vec4(0.0f, 0.0f, 1.0f, 0.0f);
    const float reach = std::max(span.x, span.z) * 1.4f;
    RunAlignment out;
    for (size_t a = 0; a < model.instances.size(); ++a) {
        map::Entity first = map.groups[model.instances[a].group].entities[model.instances[a].entity];
        if (conjugate) {
            first.rotation.x = -first.rotation.x;
            first.rotation.y = -first.rotation.y;
            first.rotation.z = -first.rotation.z;
        }
        const glm::vec3 turned(render::instanceTransform(first, 1.0f) * axis);
        const glm::vec2 flat(turned.x, turned.z);
        if (glm::length(flat) < 1e-4f) {
            continue;
        }
        const glm::vec2 direction = glm::normalize(flat);
        for (size_t b = a + 1; b < model.instances.size(); ++b) {
            const map::Entity& second = map.groups[model.instances[b].group].entities[model.instances[b].entity];
            const glm::vec2 offset(second.position.x - first.position.x, second.position.z - first.position.z);
            const float distance = glm::length(offset);
            if (distance < 0.5f || distance > reach) {
                continue;
            }
            out.alongAxis += std::abs(glm::dot(direction, offset / distance));
            ++out.pairs;
        }
    }
    if (out.pairs > 0) {
        out.alongAxis /= static_cast<double>(out.pairs);
    }
    return out;
}

const render::MapModel* modelNamed(const render::MapObjects& objects, const std::string& name)
{
    for (const render::MapModel& model : objects.models) {
        if (model.name == name) {
            return &model;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("the instance matrix of an entity is its position, rotation and scale", "[render][map]")
{
    // a quarter turn about the up axis, the rotation the structures of the
    // game are placed with
    const float half = std::sqrt(0.5f);
    const Quat quarter{0.0f, half, 0.0f, half};
    const Vec3 position{12.0f, 3.5f, -7.25f};
    const map::Entity entity = entityAt(position, quarter);

    const glm::mat4 matrix = render::instanceTransform(entity, 2.0f);

    // T * R * S written out by hand. The rotation of the file is the
    // row-vector one, and its transpose is the column-vector matrix, so
    // element (row, column) of the result is element (column, row) of the
    // hand written one - which in glm, where a matrix is indexed
    // [column][row], is the same index pair
    const RowRotation rotation = rowRotation(quarter);
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            INFO("element " << row << ", " << column);
            CHECK(matrix[column][row] == Approx(rotation.m[column][row] * 2.0f).margin(1e-6));
        }
        CHECK(matrix[column][3] == Approx(0.0f).margin(1e-6));
    }
    CHECK(matrix[3][0] == Approx(position.x));
    CHECK(matrix[3][1] == Approx(position.y));
    CHECK(matrix[3][2] == Approx(position.z));
    CHECK(matrix[3][3] == Approx(1.0f));

    // and what that does to a point: a quarter turn about the up axis takes
    // the +x arm of the model onto -z, twice as long, and puts it at the
    // position of the entity
    const glm::vec3 arm(matrix * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    CHECK(arm.x == Approx(position.x).margin(1e-5));
    CHECK(arm.y == Approx(position.y).margin(1e-5));
    CHECK(arm.z == Approx(position.z - 2.0f).margin(1e-5));

    SECTION("an entity without a rotation is placed upright")
    {
        const map::Entity plain = entityAt(position, Quat{0.0f, 0.0f, 0.0f, 1.0f});
        const glm::mat4 identity = render::instanceTransform(plain, 1.0f);
        const glm::vec3 moved(identity * glm::vec4(1.0f, 2.0f, 3.0f, 1.0f));
        CHECK(moved.x == Approx(position.x + 1.0f));
        CHECK(moved.y == Approx(position.y + 2.0f));
        CHECK(moved.z == Approx(position.z + 3.0f));
    }

    SECTION("a quaternion of the wrong length is normalised before it rotates")
    {
        map::Entity scaled = entityAt(position, Quat{0.0f, half * 4.0f, 0.0f, half * 4.0f});
        const glm::mat4 matrix4 = render::instanceTransform(scaled, 1.0f);
        const glm::vec3 moved(matrix4 * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
        CHECK(moved.z == Approx(position.z - 1.0f).margin(1e-5));
    }
}

TEST_CASE("the scale of an instance comes out of the template range and the seed", "[render][map]")
{
    map::ObjectTemplate tpl;
    tpl.scaleMin = 0.9f;
    tpl.scaleMax = 1.1f;

    map::Entity entity;
    entity.seedPresent = true;
    entity.seed = 0;
    CHECK(render::instanceScale(tpl, entity) == Approx(0.9f));
    entity.seed = 255;
    CHECK(render::instanceScale(tpl, entity) == Approx(1.1f));
    entity.seed = 128;
    CHECK(render::instanceScale(tpl, entity) == Approx(0.9f + 0.2f * 128.0f / 255.0f));

    SECTION("a template without a range leaves the model at its own size")
    {
        map::ObjectTemplate plain;
        entity.seed = 200;
        CHECK(render::instanceScale(plain, entity) == Approx(1.0f));
    }

    SECTION("an entity that carries no seed stands at its stored size")
    {
        map::Entity unseeded;
        CHECK(render::instanceScale(tpl, unseeded) == Approx(1.0f));

        // ... clamped into the range when the range does not hold one
        map::ObjectTemplate large;
        large.scaleMin = 1.5f;
        large.scaleMax = 2.5f;
        CHECK(render::instanceScale(large, unseeded) == Approx(1.5f));
    }
}

TEST_CASE("the objects of SlaveCamp become instanced batches on the landscape", "[render][gl][game]")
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

    const render::MapObjectStats& stats = built.objects.stats;
    INFO("entities " << stats.entities << ", placed " << stats.placed << ", models " << built.objects.models.size()
                     << ", batches " << built.objects.batchCount());
    CHECK(stats.entities == 1505);
    CHECK(stats.noTemplateId == 40);
    CHECK(stats.unresolvedTemplate == 0);
    CHECK(stats.templateWithoutModel == 0);
    CHECK(stats.modelMissing == 0);
    CHECK(stats.placed == 1465);
    CHECK(built.objects.instanceCount() == 1465);
    CHECK(built.objects.models.size() == 125);
    CHECK(stats.fromEnvironmentPack == 571);
    // the ranges of the game are a tenth of a unit wide around one
    CHECK(stats.scaleRanges == 571);
    CHECK(stats.minScale >= 0.4f);
    CHECK(stats.maxScale <= 3.5f);

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    const size_t terrainItems = scene.items.size();
    REQUIRE(render::uploadMapObjects(built.objects, scene));
    CHECK(scene.items.size() - terrainItems == built.objects.batchCount());

    // the camp itself, seen from the south east the way the start camera of
    // the map looks at it
    constexpr u32 kSize = 512;
    render::Camera camera;
    camera.frame(glm::vec3(150.0f, 10.0f, 150.0f), glm::vec3(300.0f, 40.0f, 300.0f));
    const Result<Bytes> withObjects = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(withObjects);
    CHECK(writeTga(renderDumpDir() / "slavecamp_objects.tga", kSize, kSize, *withObjects));
    const render::RenderStats drawn = gl.renderer().stats();
    INFO("draw calls " << drawn.drawCalls << ", instances " << drawn.instances << ", culled " << drawn.culled);
    CHECK(drawn.instances > 0);
    CHECK(drawn.drawCalls <= terrainItems + built.objects.batchCount() + 1);

    for (size_t i = terrainItems; i < scene.items.size(); ++i) {
        scene.items[i].visible = false;
    }
    const Result<Bytes> bare = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(bare);

    // the frame is not empty and the objects are what changed it
    const size_t covered = nonBackground(*withObjects);
    const size_t changed = differingPixels(*withObjects, *bare);
    INFO("covered " << covered << " pixels, objects changed " << changed);
    CHECK(covered > static_cast<size_t>(kSize) * kSize / 2);
    CHECK(changed > static_cast<size_t>(kSize) * kSize / 20);
}

TEST_CASE("Heaven's Peak places its world entities as models", "[render][gl][game]")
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

    const Result<map::Map> loaded = map::loadMap(mapFile(root, "domain_03/Main Domain", "PaladinMain.omp"));
    REQUIRE(loaded);
    CHECK(loaded->displayName == "Heaven's Peak");
    render::MapScene built = render::buildMapScene(*loaded);
    CachePacks opener(installation->packs);
    built.objects = render::buildMapObjects(*loaded, *templates.index(), opener, {installation->source.get()});

    const render::MapObjectStats& stats = built.objects.stats;
    INFO("entities " << stats.entities << ", placed " << stats.placed << ", models " << built.objects.models.size());
    CHECK(stats.entities == 5866);
    // the plan of the phase asks for 4 819 models on this map: that is the
    // count of the two families that carry the world geometry, objects and
    // structures. Seventeen of them name templates the packs no longer hold
    CHECK(worldEntities(*loaded) == 4819);
    CHECK(placedWorldEntities(*loaded, built.objects) == 4802);
    // every other family that names a model is placed as well, so the map
    // shows more than the plan counted
    CHECK(stats.placed == 5755);
    CHECK(stats.noTemplateId == 82);
    CHECK(stats.unresolvedTemplate == 29);
    CHECK(built.objects.models.size() == 318);
    CHECK(stats.fromEnvironmentPack == 1426);

    // the fences of the city stand in runs, panel after panel along their own
    // long axis. That is what pins the reading of the rotation quaternion
    // down: the conjugate turns every copy the other way and the runs fall
    // apart, while the wall pieces, which are placed at multiples of ninety
    // degrees, read the same either way and say nothing
    const render::MapModel* fence = modelNamed(built.objects, "Fence");
    REQUIRE(fence != nullptr);
    CHECK(fence->instances.size() == 31);
    const RunAlignment own = runAlignment(*loaded, *fence, false);
    const RunAlignment conjugate = runAlignment(*loaded, *fence, true);
    INFO("fence runs: " << own.pairs << " pairs, " << own.alongAxis << " along the axis, " << conjugate.alongAxis
                        << " for the conjugate");
    CHECK(own.pairs == 20);
    CHECK(own.alongAxis > 0.95);
    CHECK(own.alongAxis - conjugate.alongAxis > 0.3);

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    const size_t terrainItems = scene.items.size();
    REQUIRE(render::uploadMapObjects(built.objects, scene));
    CHECK(scene.items.size() - terrainItems == built.objects.batchCount());

    constexpr u32 kSize = 512;
    render::Camera camera;
    camera.frame(built.boundsMin, built.boundsMax);
    const Result<Bytes> whole = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(whole);
    CHECK(writeTga(renderDumpDir() / "heavenspeak_objects.tga", kSize, kSize, *whole));
    const render::RenderStats far = gl.renderer().stats();
    INFO("whole map: draw calls " << far.drawCalls << ", instance draws " << far.instances << ", culled " << far.culled
                                  << ", triangles " << far.triangles);
    CHECK(far.instances > 0);
    // a map of half a million terrain triangles seen whole is a flat diamond
    // in the frame; what matters is that the objects are on it
    for (size_t i = terrainItems; i < scene.items.size(); ++i) {
        scene.items[i].visible = false;
    }
    const Result<Bytes> bare = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(bare);
    for (size_t i = terrainItems; i < scene.items.size(); ++i) {
        scene.items[i].visible = true;
    }
    const size_t changed = differingPixels(*whole, *bare);
    INFO("objects changed " << changed << " of " << nonBackground(*whole) << " covered pixels");
    CHECK(nonBackground(*whole) > static_cast<size_t>(kSize) * kSize / 10);
    CHECK(changed > static_cast<size_t>(kSize) * kSize / 40);

    SECTION("standing where the map puts its camera, most batches fall outside the frame")
    {
        // the start camera of the map file, turned into the orbit the viewport
        // uses: it looks down a street of the city, so everything the rest of
        // the map holds is behind or beside the frame
        const glm::vec3 eye(loaded->cameraPosition.x, loaded->cameraPosition.y, loaded->cameraPosition.z);
        glm::vec3 ahead(loaded->cameraForward.x, loaded->cameraForward.y, loaded->cameraForward.z);
        ahead = glm::normalize(ahead);
        constexpr float kReach = 60.0f;
        camera.setTarget(eye + ahead * kReach);
        camera.setDistance(kReach);
        camera.setAngles(std::atan2(-ahead.x, -ahead.z), std::asin(-ahead.y));
        camera.setClip(0.5f, 2000.0f);
        const Result<Bytes> street = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
        REQUIRE(street);
        CHECK(writeTga(renderDumpDir() / "heavenspeak_street.tga", kSize, kSize, *street));
        const render::RenderStats near = gl.renderer().stats();
        INFO("street: draw calls " << near.drawCalls << ", instance draws " << near.instances << ", culled "
                                   << near.culled);
        CHECK(near.culled > 0);
        CHECK(near.drawCalls < far.drawCalls);
        CHECK(nonBackground(*street) > static_cast<size_t>(kSize) * kSize / 4);
    }
}

TEST_CASE("the foliage of the Mellow Hills is cut out where its maps are clear", "[render][gl][game]")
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

    const Result<map::Map> loaded = map::loadMap(mapFile(root, "domain_01/Main Domain", "HalflingMain.omp"));
    REQUIRE(loaded);
    render::MapScene built = render::buildMapScene(*loaded);
    CachePacks opener(installation->packs);
    built.objects = render::buildMapObjects(*loaded, *templates.index(), opener, {installation->source.get()});

    // how far the rule reaches on the map with the most foliage of the game
    size_t cutoutParts = 0;
    size_t cutoutModels = 0;
    size_t cutoutInstances = 0;
    size_t parts = 0;
    for (const render::MapModel& model : built.objects.models) {
        size_t here = 0;
        for (const render::MapModelPart& part : model.parts) {
            ++parts;
            if (part.look.cutout) {
                ++here;
            }
        }
        cutoutParts += here;
        if (here > 0) {
            ++cutoutModels;
            cutoutInstances += model.instances.size();
        }
    }
    INFO("models " << built.objects.models.size() << ", parts " << parts << ", instances "
                   << built.objects.instanceCount());
    INFO("cut out: models " << cutoutModels << ", parts " << cutoutParts << ", instances " << cutoutInstances);
    CHECK(cutoutModels > 0);
    CHECK(cutoutParts < parts);

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(render::uploadMapObjects(built.objects, scene));

    // the bush of the halfling set: leaf cards standing in front of each
    // other, which is what the cutout is for. The crowns of the oaks are not
    // made of cards at all - their leaves ride the flat *_PARTICLE sheet of
    // the model, which is a sprite sheet and not geometry
    const render::MapModel* bush = modelNamed(built.objects, "bush_halfling");
    REQUIRE(bush != nullptr);
    REQUIRE(!bush->transforms.empty());
    u32 leafTriangles = 0;
    for (const render::MapModelPart& part : bush->parts) {
        if (part.look.cutout && part.boundsMax.y - part.boundsMin.y > 1.0f) {
            leafTriangles += part.triangleCount;
        }
    }
    INFO("bush " << bush->chunk << ", " << leafTriangles << " leaf triangles over " << bush->transforms.size()
                 << " copies");
    CHECK(leafTriangles > 0);

    // the view the map opens with: the camera of the file, looking down on the
    // village and the wood around it
    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    const glm::vec3 eye(loaded->cameraPosition.x, loaded->cameraPosition.y, loaded->cameraPosition.z);
    camera.setPosition(eye);
    camera.setLookDirection(glm::vec3(loaded->cameraForward.x, loaded->cameraForward.y, loaded->cameraForward.z));
    camera.setClip(0.5f, 2000.0f);
    INFO("file camera at " << eye.x << ", " << eye.y << ", " << eye.z);

    constexpr u32 kSize = 512;
    const Result<Bytes> cutout = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(cutout);
    CHECK(writeTga(renderDumpDir() / "mellowhills_foliage_cutout.tga", kSize, kSize, *cutout));

    std::vector<bool> cutParts(scene.items.size(), false);
    for (size_t i = 0; i < scene.items.size(); ++i) {
        cutParts[i] = scene.items[i].material.alphaTest;
        scene.items[i].material.alphaTest = false;
    }
    const Result<Bytes> blanket = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(blanket);
    CHECK(writeTga(renderDumpDir() / "mellowhills_foliage_blanket.tga", kSize, kSize, *blanket));

    // Without the cutout the clear part of a leaf card is drawn like any other
    // texel: it blends away to almost nothing, and what it leaves behind is a
    // faint dark veil over the whole quad plus a stamp in the depth buffer
    // that rejects whatever should show through it. The frame is foliage in
    // front of houses, beams and more foliage, so the change reaches a good
    // part of it.
    const size_t frame = static_cast<size_t>(kSize) * kSize;
    const size_t changed = differingPixels(*cutout, *blanket);
    INFO("pixels the cutout changes: " << changed << " of " << frame);
    CHECK(changed > frame / 20);

    // and the foliage alone, over the background of the tests: what the plants
    // cover is their own shape once the cutout is on and the whole of their
    // quads without it, which is the "cloak" the clear texels draw
    for (size_t i = 0; i < scene.items.size(); ++i) {
        scene.items[i].visible = cutParts[i];
        scene.items[i].material.alphaTest = cutParts[i];
    }
    const Result<Bytes> shapes = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(shapes);
    CHECK(writeTga(renderDumpDir() / "mellowhills_foliage_shapes.tga", kSize, kSize, *shapes));
    for (render::DrawItem& item : scene.items) {
        item.material.alphaTest = false;
    }
    const Result<Bytes> quads = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(quads);
    CHECK(writeTga(renderDumpDir() / "mellowhills_foliage_quads.tga", kSize, kSize, *quads));
    const size_t leafPixels = nonBackground(*shapes);
    const size_t quadPixels = nonBackground(*quads);
    INFO("foliage alone covers " << leafPixels << " pixels cut out and " << quadPixels << " as whole quads");
    CHECK(leafPixels < quadPixels);
}

TEST_CASE("the oaks of the Mellow Hills wear their crowns on the map", "[render][gl][game]")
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

    const Result<map::Map> loaded = map::loadMap(mapFile(root, "domain_01/Main Domain", "HalflingMain.omp"));
    REQUIRE(loaded);
    render::MapScene built = render::buildMapScene(*loaded);
    CachePacks opener(installation->packs);
    built.objects = render::buildMapObjects(*loaded, *templates.index(), opener, {installation->source.get()});

    // the sprite sheets among the placed models: the leaves of the oaks and
    // the other trees of the set
    size_t sheetModels = 0;
    size_t sheetCopies = 0;
    for (const render::MapModel& model : built.objects.models) {
        const bool sheet = std::any_of(model.parts.begin(), model.parts.end(), [](const render::MapModelPart& part) {
            return part.mesh && part.mesh->isSpriteSheet();
        });
        sheetModels += sheet ? 1 : 0;
        sheetCopies += sheet ? model.transforms.size() : 0;
    }
    INFO("models with a sprite sheet " << sheetModels << ", copies " << sheetCopies);
    CHECK(sheetModels >= 5);
    CHECK(sheetCopies > 100);

    const render::MapModel* oak = modelNamed(built.objects, "D0_Oak_A_Yellow");
    REQUIRE(oak != nullptr);
    REQUIRE_FALSE(oak->transforms.empty());
    const render::MapModelPart* leaves = nullptr;
    for (const render::MapModelPart& part : oak->parts) {
        if (part.mesh && part.mesh->isSpriteSheet()) {
            leaves = &part;
        }
    }
    REQUIRE(leaves != nullptr);
    CHECK(leaves->mesh->spriteAnchors.size() == 804);

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(render::uploadMapObjects(built.objects, scene));
    REQUIRE(leaves->item >= 0);
    render::DrawItem& crown = scene.items[static_cast<size_t>(leaves->item)];
    CHECK(crown.spriteSheet);
    REQUIRE(crown.instances);
    CHECK(crown.instances->count() == oak->transforms.size());

    // the first oak of the map, framed on its own: the crown against the
    // landscape, then the flat sheet the record stores
    render::Camera camera;
    camera.frame(oak->instanceMin[0], oak->instanceMax[0]);
    constexpr u32 kSize = 512;
    const Result<Bytes> withCrown = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(withCrown);
    CHECK(writeTga(renderDumpDir() / "mellowhills_oak_crown.tga", kSize, kSize, *withCrown));
    crown.spriteSheet = false;
    const Result<Bytes> asStored = gl.renderer().renderToImage(scene, camera, kSize, kSize, 4);
    REQUIRE(asStored);
    CHECK(writeTga(renderDumpDir() / "mellowhills_oak_sheet.tga", kSize, kSize, *asStored));
    const size_t changed = differingPixels(*withCrown, *asStored);
    INFO("pixels the crown changes: " << changed << " of " << kSize * kSize);
    // the crown of the framed oak fills a good part of the frame
    CHECK(changed > static_cast<size_t>(kSize) * kSize / 15);
}

TEST_CASE("the models of SlaveCamp go up the same in slices as in one call", "[render][gl][game]")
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
    render::numberMapPicks(built);
    REQUIRE(gl.context().makeCurrent());

    constexpr u32 kSize = 512;
    render::Camera camera;
    camera.frame(glm::vec3(150.0f, 10.0f, 150.0f), glm::vec3(300.0f, 40.0f, 300.0f));

    // everything in one call, the way the tests and the thumbnails upload
    render::Scene whole;
    whole.showGrid = false;
    whole.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, whole));
    REQUIRE(render::uploadMapObjects(built.objects, whole));
    const Result<Bytes> atOnce = gl.renderer().renderToImage(whole, camera, kSize, kSize, 0);
    REQUIRE(atOnce);

    // one model per call, the way the viewport spreads the work over its paints
    render::Scene sliced;
    sliced.showGrid = false;
    sliced.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, sliced));
    render::MapObjectUploader uploader;
    size_t calls = 0;
    size_t left = built.objects.models.size();
    while (left > 0) {
        const Result<size_t> remaining = uploader.uploadSome(built.objects, sliced, 0.0);
        REQUIRE(remaining);
        REQUIRE(*remaining < left);
        left = *remaining;
        ++calls;
    }
    CHECK(uploader.uploaded() == built.objects.models.size());
    CHECK(calls == built.objects.models.size());
    CHECK(sliced.items.size() == whole.items.size());
    // every part knows its item again, in the same place as after the one call
    size_t numbered = 0;
    for (const render::MapModel& model : built.objects.models) {
        for (const render::MapModelPart& part : model.parts) {
            numbered += part.item >= 0 ? 1 : 0;
        }
    }
    CHECK(numbered == built.objects.batchCount());
    const Result<Bytes> inSlices = gl.renderer().renderToImage(sliced, camera, kSize, kSize, 0);
    REQUIRE(inSlices);
    CHECK(differingPixels(*atOnce, *inSlices) == 0);

    // starting over drops the item numbers before any model goes up again
    uploader.reset();
    render::Scene again;
    const Result<size_t> first = uploader.uploadSome(built.objects, again, 0.0);
    REQUIRE(first);
    CHECK(*first == built.objects.models.size() - 1);
    numbered = 0;
    for (const render::MapModel& model : built.objects.models) {
        for (const render::MapModelPart& part : model.parts) {
            numbered += part.item >= 0 ? 1 : 0;
        }
    }
    CHECK(numbered == built.objects.models.front().parts.size());
}

namespace {

/// The opener of a map job: the pack cache, every pack stamped as it is handed out.
class StampingPacks final : public render::PackOpener
{
public:
    StampingPacks(project::PackCache& cache, project::SourceStamps& stamps) : m_cache(cache), m_stamps(stamps) {}

    [[nodiscard]] Result<std::shared_ptr<const container::Pack>> open(const std::filesystem::path& file) override
    {
        return m_cache.open(file, &m_stamps);
    }

private:
    project::PackCache& m_cache;
    project::SourceStamps& m_stamps;
};

} // namespace

TEST_CASE("research: the packs of the record of a map it drew no picture of", "[research][.sweep]")
{
    // what the job of a map stamps (the objects, the terrain textures, the
    // lighting, the meshes of other packs) against what it drew pictures of
    const std::filesystem::path root = gameRootOrSkip();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const map::TemplateIndex& index = *TemplateFixture::instance().index();
    size_t maps = 0;
    size_t withUndrawn = 0;
    size_t undrawn = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        REQUIRE(m);
        project::SourceStamps stamps;
        StampingPacks opener(installation->packs, stamps);
        const project::InstallationPacks source(*installation->chunks, installation->packs, &stamps);
        render::MapScene scene = render::buildMapScene(*m);
        render::MapObjectOptions options;
        options.source = &source;
        scene.objects = render::buildMapObjects(*m, index, opener, options);
        (void)render::buildTerrainTextures(*m, index, opener, scene);
        (void)render::buildMapEnvironment(*m, index, opener, scene);
        std::set<std::string> drawn;
        for (const std::filesystem::path& file : scene.objects.pictureFiles) {
            drawn.insert(file::toUtf8(file.lexically_normal()));
        }
        if (!scene.terrain.pack.empty()) {
            drawn.insert(file::toUtf8(scene.terrain.pack.lexically_normal()));
        }
        size_t own = 0;
        for (const project::SourceStamp& stamp : stamps.take()) {
            own += drawn.count(stamp.path) == 0 ? 1 : 0;
        }
        ++maps;
        withUndrawn += own != 0 ? 1 : 0;
        undrawn += own;
        WARN(file::toUtf8(f.relative) << ": " << own << " packs of its record drew no picture");
    }
    CHECK(maps == 37);
    WARN("maps whose record holds a pack they drew no picture of: " << withUndrawn << ", packs " << undrawn);
}
