// What a kept map holds in the memory of the process, stage by stage: a second
// scene of the same map built and uploaded beside the first, the packs and the
// heap warm, each stage weighed by the private bytes Windows counts. A
// research case, run by name; it prints its numbers once.

#include "map_fixture.hpp"

#include <th/core/file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/scene.hpp>

#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// psapi.h uses the types windows.h declares
#include <psapi.h>
#endif

using namespace th;
using namespace th::test;

namespace {

/// The private bytes of the process now; zero where the query is missing.
u64 privateBytes()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                             sizeof(counters))) {
        return counters.PrivateUsage;
    }
#endif
    return 0;
}

/// One copy of a map as a kept tab holds it: the file, the parsed map, the
/// scene, the scripts and the draw items on the card.
struct KeptCopy
{
    std::shared_ptr<const Bytes> bytes;
    std::unique_ptr<map::Map> map;
    std::unique_ptr<render::MapScene> scene;
    std::unique_ptr<map::MapScriptIndex> scripts;
    render::Scene video;
};

/// The stages of one copy, each with the private bytes it added.
struct Stages
{
    std::vector<std::pair<std::string, i64>> added;
    u64 estimate = 0;

    void mark(const char* stage, u64& last)
    {
        const u64 now = privateBytes();
        added.emplace_back(stage, static_cast<i64>(now) - static_cast<i64>(last));
        last = now;
    }
};

/// Builds one copy of the map at `path` the way the map job and the viewport
/// do, marking each stage.
Stages buildCopy(const std::filesystem::path& path, Installation& installation, const map::TemplateIndex& templates,
                 KeptCopy& copy)
{
    Stages stages;
    u64 last = privateBytes();
    Result<Bytes> read = file::readAll(path);
    REQUIRE(read);
    copy.bytes = std::make_shared<const Bytes>(std::move(*read));
    stages.mark("the bytes of the file", last);
    Result<map::Map> parsed = map::parseMap(*copy.bytes, path);
    REQUIRE(parsed);
    copy.map = std::make_unique<map::Map>(std::move(*parsed));
    stages.mark("the parsed map", last);
    copy.scene = std::make_unique<render::MapScene>(render::buildMapScene(*copy.map));
    CachePacks opener(installation.packs);
    copy.scene->objects = render::buildMapObjects(*copy.map, templates, opener, {installation.source.get()});
    // a set or a preset that does not read keeps the defaults, as in the window
    (void)render::buildTerrainTextures(*copy.map, templates, opener, *copy.scene);
    (void)render::buildMapEnvironment(*copy.map, templates, opener, *copy.scene);
    copy.scene->markers = render::buildMapMarkers(*copy.map, copy.scene->objects);
    render::numberMapPicks(*copy.scene);
    stages.mark("the scene", last);
    copy.scripts = std::make_unique<map::MapScriptIndex>(map::MapScriptIndex::build(*copy.map));
    copy.scene->calls = map::buildScriptCalls(*copy.map, *copy.scripts);
    stages.mark("the scripts and their calls", last);
    REQUIRE(render::uploadMapScene(*copy.scene, copy.video));
    REQUIRE(render::uploadMapObjects(copy.scene->objects, copy.video));
    REQUIRE(render::uploadMapMarkers(copy.scene->markers, copy.video));
    stages.mark("the upload to the card", last);
    stages.estimate = render::privateBytesOf(*copy.scene) + copy.bytes->size();
    return stages;
}

/// The pictures of the CPU side of a scene, each once: what the card holds a
/// copy of once the scene is uploaded.
u64 pictureBytesOf(const render::MapScene& scene)
{
    std::unordered_set<const image::Image*> seen;
    u64 total = 0;
    const auto add = [&seen, &total](const image::Image* picture) {
        if (picture != nullptr && seen.insert(picture).second) {
            for (const image::MipLevel& level : picture->levels) {
                total += level.data.size();
            }
        }
    };
    add(&scene.terrain.cells);
    add(&scene.terrain.atlas);
    for (const image::Image& side : scene.terrain.sides) {
        add(&side);
    }
    for (const render::MapModel& model : scene.objects.models) {
        for (const render::MapModelPart& part : model.parts) {
            add(part.diffuse.get());
            add(part.look.normalMap.get());
            add(part.look.specularMap.get());
            add(part.look.mask.get());
        }
    }
    return total;
}

} // namespace

TEST_CASE("what a kept map holds in the memory of the process, by stage", "[.memory][render][gl][game]")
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
    REQUIRE(gl.context().makeCurrent());
    std::ostringstream out;
    const std::vector<std::pair<const char*, const char*>> maps{{"Tower", "Tower.omp"},
                                                                {"domain_01/Main Domain", "HalflingMain.omp"}};
    // every copy stays alive, as kept scenes do: a part freed goes back to
    // the pools of the heap and of the driver and is not counted twice
    std::vector<std::unique_ptr<KeptCopy>> alive;
    for (const auto& [folder, name] : maps) {
        const std::filesystem::path path = mapFile(root, folder, name);
        for (int copy = 1; copy <= 3; ++copy) {
            alive.push_back(std::make_unique<KeptCopy>());
            const Stages stages = buildCopy(path, *installation, *templates.index(), *alive.back());
            i64 total = 0;
            out << name << ", copy " << copy << ":";
            for (const auto& [stage, added] : stages.added) {
                out << " " << stage << " " << (added >> 20) << " MB;";
                total += added;
            }
            out << " in all " << (total >> 20) << " MB; the estimate " << (stages.estimate >> 20) << " MB (pictures "
                << (pictureBytesOf(*alive.back()->scene) >> 20) << "); on the card "
                << (render::videoBytesOf(alive.back()->video) >> 20) << " MB\n";
        }
    }
    // what the pictures of the CPU side give back once the scenes are on the card
    u64 last = privateBytes();
    for (const std::unique_ptr<KeptCopy>& copy : alive) {
        for (render::MapModel& model : copy->scene->objects.models) {
            for (render::MapModelPart& part : model.parts) {
                part.diffuse.reset();
                part.look = render::MaterialLook{};
            }
        }
    }
    const i64 givenBack = static_cast<i64>(last) - static_cast<i64>(privateBytes());
    out << "the pictures of the models dropped from every copy: " << (givenBack >> 20) << " MB given back\n";
    WARN(out.str());
}
