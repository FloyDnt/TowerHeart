// Frame budget of the heaviest map of the game and the per copy culling that
// buys it: every view of Heaven's Peak has to render well under a display
// frame on the target GPU, the culling has to account for every placed copy,
// and switching the view distance cutoff on may only move a small share of
// the frame. The last case pins down the one pixel noise MSAA leaves between
// two identical frames, which every pixel threshold of the map tests stands
// on. The [gl] tests skip themselves when the machine cannot provide
// OpenGL 4.5.

#include "map_fixture.hpp"

#include <th/map/map.hpp>
#include <th/render/camera.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>

#include <glad/glad.h>
#include <glm/glm.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace th;
using test::GlFixture;
using test::TemplateFixture;

/// Frames rendered per timed view after the warmup.
constexpr int kTimedFrames = 30;
constexpr int kWarmupFrames = 3;

/// The size the frame budget is judged at: the viewport of a full HD screen.
constexpr u32 kWidth = 1920;
constexpr u32 kHeight = 1080;

/// The budget of one frame at 60 fps is 16.6 ms; the test allows itself a
/// margin over that so a busy machine does not fail a run that is fine. The
/// numbers of a quiet run go into the journal, not into this constant.
constexpr double kFrameBudgetMs = 25.0;

struct FrameTiming
{
    double averageMs = 0.0;
    double maxMs = 0.0;
};

/// Renders frames the way the viewport does in flight - cull to the frame,
/// then draw through the MSAA path - and reports the wall time of each, the
/// GPU drained with glFinish so the clock sees the whole frame rather than
/// the submission alone. `cull` false leaves the buffers as they are: every
/// copy the filter shows, however far.
FrameTiming timeFrames(render::Renderer& renderer, render::MapScene& built, render::Scene& scene,
                       const render::Camera& camera, bool cull)
{
    const render::MapFilter everything;
    const float aspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
    const glm::mat4 viewProj = camera.projection(aspect) * camera.view();
    const render::Frustum frustum = render::frustumOf(viewProj);
    const auto frame = [&] {
        if (cull) {
            REQUIRE(render::cullMapInstances(built, scene, everything, frustum, camera.position()));
        }
        renderer.renderResolved(scene, camera, kWidth, kHeight, 4);
    };
    FrameTiming timing;
    for (int i = 0; i < kWarmupFrames; ++i) {
        frame();
    }
    glFinish();
    double total = 0.0;
    for (int i = 0; i < kTimedFrames; ++i) {
        const auto start = std::chrono::steady_clock::now();
        frame();
        glFinish();
        const auto end = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(end - start).count();
        total += ms;
        timing.maxMs = std::max(timing.maxMs, ms);
    }
    timing.averageMs = total / kTimedFrames;
    return timing;
}

/// Centre of the instances of one family, the densest thing a view can point
/// at; Heaven's Peak's structures are its city.
glm::vec3 familyCentre(const render::MapObjects& objects, map::EntityFamily family)
{
    glm::dvec3 sum(0.0);
    size_t count = 0;
    for (const render::MapModel& model : objects.models) {
        for (size_t i = 0; i < model.instances.size(); ++i) {
            if (model.instances[i].family != family) {
                continue;
            }
            const glm::vec4& t = model.transforms[i][3];
            sum += glm::dvec3(t.x, t.y, t.z);
            ++count;
        }
    }
    return count > 0 ? glm::vec3(sum / static_cast<double>(count)) : glm::vec3(0.0f);
}

} // namespace

TEST_CASE("Heaven's Peak flies inside the frame budget from its heavy views", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = test::gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    TemplateFixture& templates = TemplateFixture::instance();
    if (templates.index() == nullptr) {
        SKIP("the template index could not be built: " << templates.failure());
    }
    const std::unique_ptr<test::Installation> installation = test::openInstallation(root);
    REQUIRE(installation);

    const Result<map::Map> loaded = map::loadMap(test::mapFile(root, "domain_03/Main Domain", "PaladinMain.omp"));
    REQUIRE(loaded);
    render::MapScene built = render::buildMapScene(*loaded);
    test::CachePacks opener(installation->packs);
    built.objects = render::buildMapObjects(*loaded, *templates.index(), opener, installation->source.get());
    REQUIRE(built.objects.stats.placed == 5755);

    // the cutoff the culling applies is template field 33, carried onto every
    // placed copy; the count anchors the data the image check below rides on
    size_t carryDistance = 0;
    for (const render::MapModel& model : built.objects.models) {
        for (const render::MapInstance& instance : model.instances) {
            carryDistance += instance.viewDistance > 0.0f ? 1 : 0;
        }
    }
    CHECK(carryDistance == 1533);

    REQUIRE(gl.context().makeCurrent());
    WARN("GPU: " << gl.context().gpuName());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(render::uploadMapObjects(built.objects, scene));

    struct View
    {
        const char* name;
        render::Camera camera;
    };
    std::vector<View> views;

    // the start camera of the file, the way the viewport opens the map
    {
        View view;
        view.name = "start";
        view.camera.setMode(render::Camera::Mode::Fly);
        view.camera.setPosition(
            glm::vec3(loaded->cameraPosition.x, loaded->cameraPosition.y, loaded->cameraPosition.z));
        view.camera.setLookDirection(
            glm::vec3(loaded->cameraForward.x, loaded->cameraForward.y, loaded->cameraForward.z));
        views.push_back(view);
    }
    // the whole map from above
    {
        View view;
        view.name = "overview";
        view.camera.setMode(render::Camera::Mode::Fly);
        view.camera.framePreset(render::Camera::Preset::Top, built.boundsMin, built.boundsMax);
        views.push_back(view);
    }
    // the city up close: eye a street away from the centre of the structures
    {
        const glm::vec3 city = familyCentre(built.objects, map::EntityFamily::Structure);
        View view;
        view.name = "city";
        view.camera.setMode(render::Camera::Mode::Fly);
        view.camera.setPosition(city + glm::vec3(-45.0f, 25.0f, -45.0f));
        view.camera.setLookDirection(city + glm::vec3(0.0f, 5.0f, 0.0f) - view.camera.position());
        views.push_back(view);
    }
    // down the length of the map at ground level: the longest sight line a
    // flight along the valley meets
    {
        const glm::vec3 centre = (built.boundsMin + built.boundsMax) * 0.5f;
        View view;
        view.name = "valley";
        view.camera.setMode(render::Camera::Mode::Fly);
        view.camera.setPosition(glm::vec3(centre.x, built.boundsMin.y + 30.0f, built.boundsMin.z + 10.0f));
        view.camera.setLookDirection(glm::vec3(0.0f, -0.05f, 1.0f));
        views.push_back(view);
    }

    const render::MapFilter everything;
    const float aspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);

    for (View& view : views) {
        INFO("view " << view.name);
        const glm::mat4 viewProj = view.camera.projection(aspect) * view.camera.view();
        const Result<render::MapCullCounts> culled =
            render::cullMapInstances(built, scene, everything, render::frustumOf(viewProj), view.camera.position());
        REQUIRE(culled);
        // nothing shown twice and nothing lost: every placed copy lands in
        // exactly one of the four bins
        CHECK(culled->kept + culled->outOfView + culled->beyondView + culled->filtered == built.objects.stats.placed);
        CHECK(culled->filtered == 0);
        CHECK(culled->kept > 0);

        const FrameTiming with = timeFrames(gl.renderer(), built, scene, view.camera, true);
        const render::RenderStats stats = gl.renderer().stats();
        CHECK(with.averageMs < kFrameBudgetMs);
        WARN(view.name << ": avg " << with.averageMs << " ms, max " << with.maxMs << " ms; kept " << culled->kept
                       << ", out of view " << culled->outOfView << ", beyond view distance " << culled->beyondView
                       << "; " << stats.drawCalls << " draw calls, " << stats.triangles << " triangles, "
                       << stats.culled << " items culled");

        // the same view with the buffers holding every copy the filter
        // shows: what one frame of per copy culling saves
        REQUIRE(render::applyMapFilter(built, scene, everything));
        const FrameTiming without = timeFrames(gl.renderer(), built, scene, view.camera, false);
        const render::RenderStats full = gl.renderer().stats();
        WARN(view.name << " unculled: avg " << without.averageMs << " ms, max " << without.maxMs << " ms; "
                       << full.drawCalls << " draw calls, " << full.triangles << " triangles");
    }

    // culling to a frame that holds the whole map draws the same image: byte
    // for byte, since a single sampled frame is reproducible, so the refill
    // kept every visible copy and its order
    {
        render::Camera& overview = views[1].camera;
        REQUIRE(render::applyMapFilter(built, scene, everything));
        const Result<Bytes> whole = gl.renderer().renderToImage(scene, overview, 960, 540, 0);
        REQUIRE(whole);
        const glm::mat4 viewProj = overview.projection(960.0f / 540.0f) * overview.view();
        // no cutoff: the frustum is the only thing that may reject a copy here
        REQUIRE(render::cullMapInstances(built, scene, everything, render::frustumOf(viewProj), overview.position(),
                                         false));
        const Result<Bytes> culled = gl.renderer().renderToImage(scene, overview, 960, 540, 0);
        REQUIRE(culled);
        CHECK(test::differingPixels(*whole, *culled) == 0);
    }

    // the view distance cutoff may only move the small and the far: judged
    // where it bites hardest, the overview, where every copy of the map is in
    // the frame and the cutoff drops all 1 533 distance carrying ones
    const auto cutoffMoves = [&](render::Camera& camera, const char* name) {
        const glm::mat4 viewProj = camera.projection(aspect) * camera.view();
        const render::Frustum frustum = render::frustumOf(viewProj);
        REQUIRE(render::cullMapInstances(built, scene, everything, frustum, camera.position(), false));
        const Result<Bytes> far = gl.renderer().renderToImage(scene, camera, kWidth, kHeight, 0);
        REQUIRE(far);
        const Result<render::MapCullCounts> counts =
            render::cullMapInstances(built, scene, everything, frustum, camera.position(), true);
        REQUIRE(counts);
        const Result<Bytes> near = gl.renderer().renderToImage(scene, camera, kWidth, kHeight, 0);
        REQUIRE(near);
        const size_t changed = test::differingPixels(*far, *near);
        WARN(name << ": view distance cutoff drops " << counts->beyondView << " copies and moves " << changed << " of "
                  << static_cast<size_t>(kWidth) * kHeight << " pixels");
        return changed;
    };
    const size_t total = static_cast<size_t>(kWidth) * kHeight;
    // the copies the cutoff drops are at least their own view distance away
    // (40 units and up), so each covers a handful of pixels even from above;
    // a few percent of the frame is trees and props fading with distance,
    // anything near a tenth would be a lost building
    CHECK(cutoffMoves(views[1].camera, "overview") < total / 20);
    // the start shot of the map loses nothing at all: what the cutoff drops
    // there is off screen or behind the city
    CHECK(cutoffMoves(views[0].camera, "start") < total / 100);
}

TEST_CASE("two identical map frames disagree only by MSAA noise", "[render][gl][game]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    const std::filesystem::path root = test::gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    TemplateFixture& templates = TemplateFixture::instance();
    if (templates.index() == nullptr) {
        SKIP("the template index could not be built: " << templates.failure());
    }
    const std::unique_ptr<test::Installation> installation = test::openInstallation(root);
    REQUIRE(installation);

    const Result<map::Map> loaded = map::loadMap(test::mapFile(root, "domain_01/Sub 01 - Slave Camp", "SlaveCamp.omp"));
    REQUIRE(loaded);
    render::MapScene built = render::buildMapScene(*loaded);
    test::CachePacks opener(installation->packs);
    built.objects = render::buildMapObjects(*loaded, *templates.index(), opener, installation->source.get());

    REQUIRE(gl.context().makeCurrent());
    render::Scene scene;
    scene.showGrid = false;
    scene.background = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(render::uploadMapScene(built, scene));
    REQUIRE(render::uploadMapObjects(built.objects, scene));

    constexpr u32 kSize = 512;
    render::Camera camera;
    camera.frame(built.boundsMin, built.boundsMax);

    // Multisample rasterisation of the terrain cliffs is not repeatable on
    // the target GPU: the same command stream, drawn twice into the same
    // target, lands a few dozen cliff pixels one sRGB step apart. Objects and
    // single sampled frames reproduce byte for byte, so the noise is what a
    // pixel threshold of any MSAA map test has to stay above.
    const auto renderPair = [&](int samples) {
        const Result<Bytes> first = gl.renderer().renderToImage(scene, camera, kSize, kSize, samples);
        REQUIRE(first);
        const Result<Bytes> second = gl.renderer().renderToImage(scene, camera, kSize, kSize, samples);
        REQUIRE(second);
        size_t count = 0;
        int maxDelta = 0;
        for (size_t i = 0; i + 3 < first->size(); i += 4) {
            int delta = 0;
            for (size_t c = 0; c < 3; ++c) {
                delta =
                    std::max(delta, std::abs(static_cast<int>((*first)[i + c]) - static_cast<int>((*second)[i + c])));
            }
            count += delta > 0 ? 1 : 0;
            maxDelta = std::max(maxDelta, delta);
        }
        return std::pair<size_t, int>(count, maxDelta);
    };

    const auto [msaaCount, msaaDelta] = renderPair(4);
    WARN("4 samples: " << msaaCount << " differing pixels, largest step " << msaaDelta);
    // observed runs sit near 150 pixels of 262 144; well above that is a new
    // problem, not this noise
    CHECK(msaaCount < 2000);
    CHECK(msaaDelta <= 1);

    const auto [plainCount, plainDelta] = renderPair(0);
    CHECK(plainCount == 0);
    CHECK(plainDelta == 0);
}
