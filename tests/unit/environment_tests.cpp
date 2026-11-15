// The environment presets of the maps: the (131,0,0,4) record parser, the
// conversion into Scene lighting, and two offscreen frames that show a day
// map lit warm and a cave map lit dark. The field ids follow the property
// table of the game executable (Fog Color / Start / End, Light Ambient,
// Light 0 and 1 Color and DX/DY/DZ); colours store their bytes R, G, B
// upward from the low address.

#include "gl_fixture.hpp"
#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/renderer.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

map::EnvironmentPreset syntheticPreset()
{
    map::EnvironmentPreset preset;
    preset.name = "synthetic";
    preset.fogColour = {55.0f / 255.0f, 116.0f / 255.0f, 121.0f / 255.0f};
    preset.fogStart = 10.0f;
    preset.fogEnd = 35.0f;
    preset.ambient = {13.0f / 255.0f, 15.0f / 255.0f, 19.0f / 255.0f};
    preset.light0Colour = {120.0f / 255.0f, 78.0f / 255.0f, 56.0f / 255.0f};
    preset.light0Dir = {-0.58f, -0.671f, -0.462f};
    preset.light1Colour = {51.0f / 255.0f, 43.0f / 255.0f, 55.0f / 255.0f};
    preset.light1Dir = {0.653f, -0.384f, 0.653f};
    // the sky grid: the fog along the horizon band, a blue zenith, one
    // brighter cell in the middle
    for (size_t row = 0; row < map::kSkyRows; ++row) {
        for (size_t column = 0; column < map::kSkyColumns; ++column) {
            const f32 t = static_cast<f32>(row) / 4.0f;
            preset.sky[row * map::kSkyColumns + column] = {(55.0f + (65.0f - 55.0f) * t) / 255.0f,
                                                           (116.0f + (89.0f - 116.0f) * t) / 255.0f,
                                                           (121.0f + (200.0f - 121.0f) * t) / 255.0f};
        }
    }
    preset.sky[2 * map::kSkyColumns + 3] = {60.0f / 255.0f, 130.0f / 255.0f, 160.0f / 255.0f};
    preset.hasWater = true;
    preset.waterColour = {50.0f / 255.0f, 74.0f / 255.0f, 86.0f / 255.0f};
    preset.waterAlpha = 0.7f;
    preset.waterSpecularColour = {245.0f / 255.0f, 196.0f / 255.0f, 118.0f / 255.0f};
    preset.waterSpecularPower = 48.0f;
    return preset;
}

/// The radii and the preset name of the zone of entity `id` as a line, for
/// the checks against the census of the Mellow Hills.
std::string zoneText(const std::vector<render::MapZone>& zones, u32 id)
{
    const render::MapZone* zone = render::findZone(zones, id);
    if (zone == nullptr) {
        return "no zone";
    }
    return zone->presetName + " " + std::to_string(static_cast<int>(zone->zone.rangeStart)) + ".." +
           std::to_string(static_cast<int>(zone->zone.rangeEnd)) + (zone->zone.ownRange ? " own" : " preset");
}

f32 srgbToLinear(f32 v)
{
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

/// Means of the colour channels over the rows y0..y1 of a square RGBA8 frame.
/// renderToImage hands the frame bottom row first, so the near ground of a
/// level camera sits in the low rows.
glm::dvec3 frameMean(const Bytes& frame, u32 size, u32 y0, u32 y1)
{
    glm::dvec3 sum(0.0);
    size_t count = 0;
    for (u32 y = y0; y < y1; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const size_t i = (static_cast<size_t>(y) * size + x) * 4;
            sum += glm::dvec3(frame[i], frame[i + 1], frame[i + 2]);
            ++count;
        }
    }
    return count != 0 ? sum / static_cast<f64>(count) : sum;
}

f64 luminance(const glm::dvec3& mean)
{
    return 0.2126 * mean.r + 0.7152 * mean.g + 0.0722 * mean.b;
}

/// Three frames of one map, same camera, same geometry: lit by its
/// environment preset, lit by the preset with the fog held back (the light
/// alone), and lit by the default light of the renderer.
struct EnvironmentFrames
{
    Bytes preset;
    Bytes lightOnly;
    Bytes fallback;
    std::string presetName;
    glm::vec4 background{0.0f};
};

EnvironmentFrames renderThree(GlFixture& gl, const std::filesystem::path& file, const map::TemplateIndex& templates,
                              u32 size)
{
    EnvironmentFrames out;
    const Result<map::Map> loaded = map::loadMap(file);
    REQUIRE(loaded);
    render::MapScene built = render::buildMapScene(*loaded);
    project::PackCache cache;
    CachePacks opener(cache);
    // the texture set may fail (an indoor set without an atlas keeps the
    // ramp); the environment must not, it is what this test is about
    (void)render::buildTerrainTextures(*loaded, templates, opener, built);
    REQUIRE(render::buildMapEnvironment(*loaded, templates, opener, built));
    REQUIRE(built.environment.ready);
    out.presetName = built.environment.name;
    out.background = built.environment.background;

    render::Camera camera;
    camera.setMode(render::Camera::Mode::Fly);
    camera.setPosition(glm::vec3(loaded->cameraPosition.x, loaded->cameraPosition.y, loaded->cameraPosition.z));
    camera.setLookDirection(glm::vec3(loaded->cameraForward.x, loaded->cameraForward.y, loaded->cameraForward.z));
    camera.setClip(0.5f, 4000.0f);

    REQUIRE(gl.context().makeCurrent());
    const render::MapEnvironment environment = built.environment;
    render::MapEnvironment lightOnly = environment;
    lightOnly.fog = render::Fog{};
    for (int pass = 0; pass < 3; ++pass) {
        render::Scene scene;
        scene.showGrid = false;
        built.environment = pass == 0 ? environment : (pass == 1 ? lightOnly : render::MapEnvironment{});
        REQUIRE(render::uploadMapScene(built, scene));
        // the preset alone is measured: the point lights of a map are a layer
        // of their own, and a cave carries hundreds of them
        scene.pointLights.clear();
        const Result<Bytes> frame = gl.renderer().renderToImage(scene, camera, size, size, 0);
        REQUIRE(frame);
        (pass == 0 ? out.preset : pass == 1 ? out.lightOnly : out.fallback) = *frame;
    }
    return out;
}

} // namespace

TEST_CASE("an environment preset turns into scene lighting", "[render][map]")
{
    const map::EnvironmentPreset preset = syntheticPreset();
    const render::MapEnvironment look = render::environmentLook(preset);
    CHECK(look.ready);
    CHECK(look.name == "synthetic");

    // a colour is doubled in gamma space and then decoded: 120/255 doubles to
    // 240/255 and lands at its linear value, and the near black ambient stays
    // near black instead of the tenfold jump a plain decode-then-scale gives
    CHECK(look.light.color.r == Approx(srgbToLinear(240.0f / 255.0f)));
    CHECK(look.light.color.g == Approx(srgbToLinear(156.0f / 255.0f)));
    CHECK(look.light.color.b == Approx(srgbToLinear(112.0f / 255.0f)));
    CHECK(look.light.ambient.r == Approx(srgbToLinear(26.0f / 255.0f)));
    CHECK(look.light.color2.b == Approx(srgbToLinear(110.0f / 255.0f)));
    CHECK(look.light.direction.x == Approx(-0.58f));
    CHECK(look.light.direction2.y == Approx(-0.384f));
    CHECK(look.light.intensity == 1.0f);

    // the fog band rides as stored; its colour is decoded so the shader mix
    // encodes back to the stored bytes at full fade, and the background takes
    // the raw bytes because nothing encodes a clear colour
    CHECK(look.fog.enabled);
    CHECK(look.fog.start == 10.0f);
    CHECK(look.fog.end == 35.0f);
    CHECK(look.fog.color.b == Approx(srgbToLinear(121.0f / 255.0f)));
    CHECK(look.background.r == Approx(55.0f / 255.0f));
    CHECK(look.background.b == Approx(121.0f / 255.0f));

    // the sky grid goes to the scene as stored, row by row; the water takes
    // the colour decoded like the lights, the alpha as the opacity and the
    // highlight of the preset
    CHECK(look.sky.enabled);
    CHECK(look.sky.at(0, 0).r == Approx(55.0f / 255.0f));
    CHECK(look.sky.at(4, 7).b == Approx(200.0f / 255.0f));
    CHECK(look.sky.at(2, 3).g == Approx(130.0f / 255.0f));
    CHECK(look.water.ready);
    CHECK(look.water.color.r == Approx(srgbToLinear(100.0f / 255.0f)));
    CHECK(look.water.color.a == Approx(0.7f));
    CHECK(look.water.specularColor.r == Approx(srgbToLinear(1.0f)));
    CHECK(look.water.specularColor.b == Approx(srgbToLinear(236.0f / 255.0f)));
    CHECK(look.water.specularPower == 48.0f);

    // no fog band, no fog; a preset without direction fields keeps the
    // default directions instead of a NaN from normalising zero, a black
    // grid is no sky and a preset without water keeps the stand-in water
    map::EnvironmentPreset bare;
    const render::MapEnvironment dark = render::environmentLook(bare);
    CHECK_FALSE(dark.fog.enabled);
    CHECK(dark.light.direction.y < 0.0f);
    CHECK(dark.light.direction2.y < 0.0f);
    CHECK(dark.light.color.r == 0.0f);
    CHECK_FALSE(dark.sky.enabled);
    CHECK_FALSE(dark.water.ready);
    CHECK(dark.water.color.a == Approx(0.55f));
}

TEST_CASE("the look of a map does not stay with the document after it", "[render][map]")
{
    // the scene of the viewport carries the look of a map into the next
    // document unless the upload of that document starts it over
    render::Scene scene;
    const render::MapScene built;
    render::applyEnvironmentLook(render::environmentLook(syntheticPreset()), built, scene);
    REQUIRE(scene.sky.enabled);
    REQUIRE(scene.fog.enabled);
    const glm::vec4 clear(0.2f, 0.3f, 0.4f, 1.0f);
    scene.resetLook(clear);
    CHECK_FALSE(scene.sky.enabled);
    CHECK_FALSE(scene.fog.enabled);
    CHECK(scene.light.color2 == glm::vec3(0.0f));
    CHECK(scene.light.intensity == render::Light{}.intensity);
    CHECK(scene.light.ambient == render::Light{}.ambient);
    CHECK(scene.background == clear);
}

TEST_CASE("the environment presets of the installation parse", "[map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();

    // the two references of the Mellow Hills: item 27 keeps the editor's
    // selection, item 28 the preset of the map itself
    const Result<map::Map> hills = map::loadMap(mapFile(root, "domain_01/Main Domain", "HalflingMain.omp"));
    REQUIRE(hills);
    CHECK(hills->environmentId == 0x0440008d);
    CHECK(hills->environmentName == "Halfling Harvest Gold");
    CHECK(hills->activeEnvironmentId == 0x04400007);
    CHECK(hills->activeEnvironmentName == "Halfling Surface");

    const Result<container::Pack> halfling = container::Pack::open(root / "Resources" / "Env Halfling.prp");
    REQUIRE(halfling);
    const Result<map::EnvironmentPreset> surface = map::findEnvironmentPreset(*halfling, 0x04400007);
    REQUIRE(surface);
    CHECK(surface->name == "Halfling Surface");
    CHECK(surface->fogColour.x == Approx(190.0f / 255.0f)); // a pale haze, R G B upward
    CHECK(surface->fogColour.y == Approx(209.0f / 255.0f));
    CHECK(surface->fogColour.z == Approx(243.0f / 255.0f));
    CHECK(surface->fogStart == 20.0f);
    CHECK(surface->fogEnd == 120.0f);
    CHECK(surface->ambient.x == Approx(13.0f / 255.0f));
    CHECK(surface->light0Colour.x == Approx(120.0f / 255.0f)); // a warm orange sun
    CHECK(surface->light0Colour.y == Approx(78.0f / 255.0f));
    CHECK(surface->light0Colour.z == Approx(56.0f / 255.0f));
    CHECK(surface->light0Dir.x == Approx(-0.579975f));
    CHECK(surface->light0Dir.y == Approx(-0.670972f));
    CHECK(surface->light0Dir.z == Approx(-0.46198f));
    CHECK(surface->hasWater);
    CHECK(surface->waterAlpha == 1.0f);
    // the tail of the record: the zone radii of the preset, the sun, the
    // avatar light and the water highlight, and the wave scale pair, which
    // is stored twice and equal
    CHECK(surface->rangeStart == 50.0f);
    CHECK(surface->rangeEnd == 80.0f);
    CHECK(surface->hasSun);
    CHECK(surface->sunColour.x == Approx(79.0f / 255.0f));
    CHECK(surface->glareAdditive == 1.0f);
    CHECK(surface->avatarLightColour.x == Approx(36.0f / 255.0f));
    CHECK(surface->avatarLightRadius == 10.0f);
    CHECK(surface->waterSpecularColour.x == Approx(245.0f / 255.0f));
    CHECK(surface->waterSpecularColour.y == Approx(196.0f / 255.0f));
    CHECK(surface->waterSpecularPower == 48.0f);
    CHECK(surface->waveScaleA == 1.5f);
    CHECK(surface->waveScaleB == 1.5f);

    // the system defaults: the horizon band of the day sky is its own fog
    // colour and its zenith a deep blue; the sun is grey, the water dark
    // green with a warm highlight
    const Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    const Result<map::EnvironmentPreset> day = map::findEnvironmentPreset(*system, 0x0000001f);
    REQUIRE(day);
    CHECK(day->name == "Default Day");
    CHECK(day->fogColour.x == Approx(164.0f / 255.0f));
    CHECK(day->ambient.x == Approx(9.0f / 255.0f));
    CHECK(day->light0Colour.x == Approx(81.0f / 255.0f));
    CHECK(day->sunColour.x == Approx(68.0f / 255.0f));
    CHECK(day->glareAdditive == Approx(0.7f));
    CHECK(day->waterColour.y == Approx(56.0f / 255.0f));
    CHECK(day->waterSpecularColour.x == Approx(248.0f / 255.0f));
    CHECK(day->waterSpecularPower == 64.0f);
    // a wave scale of 1 is the one value the record drops its copy for
    CHECK(day->waveScaleA == 1.0f);
    CHECK(day->waveScaleB == 1.0f);
    // the brightest column of the day sky (column 5 of the middle bands) sits
    // at the azimuth of the xz part of light 0, the convention the grid is
    // drawn with
    CHECK(day->skyColour(2, 5).x == Approx(211.0f / 255.0f));
    CHECK(day->skyColour(2, 0).x == Approx(85.0f / 255.0f));
    const f32 dayAzimuth =
        std::fmod(std::atan2(day->light0Dir.z, day->light0Dir.x) * 180.0f / 3.14159265f + 360.0f, 360.0f);
    CHECK(std::round(dayAzimuth / 45.0f) == 5.0f);
    CHECK(day->skyColour(0, 0).x == Approx(164.0f / 255.0f));
    CHECK(day->skyColour(0, 0).y == Approx(179.0f / 255.0f));
    CHECK(day->skyColour(4, 7).x == Approx(65.0f / 255.0f));
    CHECK(day->skyColour(4, 7).z == Approx(148.0f / 255.0f));

    // the water cave: no ambient field stored, so it reads as the dropped
    // default of zero, and the fog band closes at 35 units
    const Result<container::Pack> cave = container::Pack::open(root / "Resources" / "Env Paladin - Water Cave.prp");
    REQUIRE(cave);
    const Result<map::EnvironmentPreset> blue = map::findEnvironmentPreset(*cave, 0x13800050);
    REQUIRE(blue);
    CHECK(blue->name == "Blue cave_07");
    CHECK(blue->fogColour.x == Approx(55.0f / 255.0f));
    CHECK(blue->fogColour.z == Approx(121.0f / 255.0f));
    CHECK(blue->fogStart == 10.0f);
    CHECK(blue->fogEnd == 35.0f);
    CHECK(blue->ambient.x == 0.0f);
    CHECK(blue->light0Colour.x == Approx(13.0f / 255.0f));
    CHECK(blue->light0Dir.x == Approx(0.39538f));
    CHECK(blue->light0Dir.y == Approx(-0.854628f));
    CHECK_FALSE(blue->hasWater);
    CHECK(blue->waveScaleA == Approx(2.2f));
    CHECK(blue->waveScaleB == Approx(2.2f));
    // a cave sky is one colour: every cell of the grid is the fog
    for (size_t row = 0; row < map::kSkyRows; ++row) {
        for (size_t column = 0; column < map::kSkyColumns; ++column) {
            CHECK(blue->skyColour(row, column).x == Approx(blue->fogColour.x));
            CHECK(blue->skyColour(row, column).z == Approx(blue->fogColour.z));
        }
    }

    // the stray .env beside the BlueCave map is the same field list bare, an
    // export of the very record above
    const Result<Bytes> envFile =
        file::readAll(root / "Maps" / "domain_03" / "Sub 01 - Blue Cave" / "Env_Bluecave.env");
    REQUIRE(envFile);
    const Result<map::EnvironmentPreset> bare = map::parseEnvironmentFile(*envFile);
    REQUIRE(bare);
    CHECK(bare->fogColour.x == Approx(blue->fogColour.x));
    CHECK(bare->fogStart == blue->fogStart);
    CHECK(bare->fogEnd == blue->fogEnd);
    CHECK(bare->light0Dir.x == Approx(blue->light0Dir.x));
    CHECK(bare->light1Dir.z == Approx(blue->light1Dir.z));
}

TEST_CASE("a map lists its environment variants", "[render][map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    TemplateFixture& templates = TemplateFixture::instance();
    if (templates.index() == nullptr) {
        SKIP("the template index could not be built: " << templates.failure());
    }
    project::PackCache cache;
    CachePacks opener(cache);

    // the influencer templates of the halfling environment pack: each names
    // the preset its zone switches to
    const Result<container::Pack> halfling = container::Pack::open(root / "Resources" / "Env Halfling.prp");
    REQUIRE(halfling);
    const std::vector<map::EnvironmentInfluencer> influencers = map::environmentInfluencers(*halfling);
    CHECK(influencers.size() == 7);
    const auto find = [&influencers](const std::string& name) -> const map::EnvironmentInfluencer* {
        for (const map::EnvironmentInfluencer& influencer : influencers) {
            if (influencer.name == name) {
                return &influencer;
            }
        }
        return nullptr;
    };
    const map::EnvironmentInfluencer* harvest = find("Env Halfling Harvest");
    REQUIRE(harvest != nullptr);
    CHECK(harvest->environmentId == 0x0440008d); // Halfling Harvest Gold
    const map::EnvironmentInfluencer* surface = find("Env Halfling Surface");
    REQUIRE(surface != nullptr);
    CHECK(surface->environmentId == 0x04400007);

    // the Mellow Hills: the start preset first, the editor pick second, then
    // what the zones of the map switch to
    const Result<map::Map> hills = map::loadMap(mapFile(root, "domain_01/Main Domain", "HalflingMain.omp"));
    REQUIRE(hills);
    render::MapScene built;
    REQUIRE(render::buildMapEnvironment(*hills, *templates.index(), opener, built));
    REQUIRE(!built.environments.empty());
    std::string listing;
    for (const render::MapEnvironmentChoice& choice : built.environments) {
        listing += choice.look.name + "; ";
    }
    INFO("variants: " << listing);
    REQUIRE(built.environments.size() == 7);
    CHECK(built.environments[0].source == render::EnvironmentSource::Start);
    CHECK(built.environments[0].look.name == "Halfling Surface");
    CHECK(built.environments[0].id == 0x04400007);
    CHECK(built.environments[1].source == render::EnvironmentSource::Editor);
    CHECK(built.environments[1].look.name == "Halfling Harvest Gold");
    CHECK(built.environments[2].source == render::EnvironmentSource::Zone);
    CHECK(built.environments[2].look.name == "Halfling Surface Red");
    CHECK(built.environments[3].look.name == "Halfling Surface Castle Spree");
    CHECK(built.environments[4].look.name == "Halfling Workcamp Ext");
    CHECK(built.environments[5].look.name == "Halfling Elf Entrance");
    // the story variant a WARRIOR_PRESENT layer zone switches to, checked by
    // id: 0x044000c0 in the halfling environment pack
    CHECK(built.environments[6].id == 0x044000c0);
    CHECK(built.environment.name == "Halfling Surface"); // the start one is active

    // a map of one preset offers exactly that one
    render::MapScene camp;
    const Result<map::Map> slave = map::loadMap(mapFile(root, "domain_01/Sub 01 - Slave Camp", "SlaveCamp.omp"));
    REQUIRE(slave);
    REQUIRE(render::buildMapEnvironment(*slave, *templates.index(), opener, camp));
    CHECK(camp.environments.size() == 1);
    CHECK(camp.environments[0].look.name == "Environment Halfling - WorkCamp");
}

TEST_CASE("every map resolves an environment preset", "[map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    TemplateFixture& templates = TemplateFixture::instance();
    if (templates.index() == nullptr) {
        SKIP("the template index could not be built: " << templates.failure());
    }
    project::PackCache cache;
    CachePacks opener(cache);

    size_t maps = 0;
    size_t presets = 0;
    size_t fogged = 0;
    std::string misses;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        ++maps;
        const Result<map::Map> loaded = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(loaded);
        CHECK(loaded->activeEnvironmentId != 0);
        render::MapScene built;
        if (Status status = render::buildMapEnvironment(*loaded, *templates.index(), opener, built); !status) {
            misses += f.path.filename().string() + ": " + status.error().message + "; ";
            continue;
        }
        ++presets;
        const render::Light& light = built.environment.light;
        // the sun of every preset of the game points down and is stored unit
        // length; the parser must hand both through
        CHECK(light.direction.y < 0.0f);
        CHECK(glm::length(light.direction) == Approx(1.0f).margin(0.01));
        if (built.environment.fog.enabled) {
            ++fogged;
        }
    }
    INFO("unresolved: " << misses);
    CHECK(maps == 37);
    CHECK(presets == 37); // every map of the installation lights up
    CHECK(fogged == 37);  // and every preset carries a usable fog band
}

TEST_CASE("a day map lights warm and a cave map lights dark", "[render][gl][game]")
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

    constexpr u32 kSize = 384;
    const EnvironmentFrames hills =
        renderThree(gl, mapFile(root, "domain_01/Main Domain", "HalflingMain.omp"), *templates.index(), kSize);
    CHECK(hills.presetName == "Halfling Surface");
    const EnvironmentFrames cave =
        renderThree(gl, mapFile(root, "domain_03/Sub 01 - Blue Cave", "BlueCave.omp"), *templates.index(), kSize);
    CHECK(cave.presetName == "Blue cave_07");
    CHECK(writeTga(renderDumpDir() / "env_hills_preset.tga", kSize, kSize, hills.preset));
    CHECK(writeTga(renderDumpDir() / "env_hills_default.tga", kSize, kSize, hills.fallback));
    CHECK(writeTga(renderDumpDir() / "env_cave_preset.tga", kSize, kSize, cave.preset));
    CHECK(writeTga(renderDumpDir() / "env_cave_default.tga", kSize, kSize, cave.fallback));

    const glm::dvec3 hillsLit = frameMean(hills.lightOnly, kSize, 0, kSize);
    const glm::dvec3 hillsDefault = frameMean(hills.fallback, kSize, 0, kSize);
    const glm::dvec3 hillsFogged = frameMean(hills.preset, kSize, 0, kSize);
    const glm::dvec3 caveLit = frameMean(cave.lightOnly, kSize, 0, kSize);
    const glm::dvec3 caveDefault = frameMean(cave.fallback, kSize, 0, kSize);
    INFO("hills lit " << hillsLit.r << " " << hillsLit.g << " " << hillsLit.b << ", fogged " << hillsFogged.r << " "
                      << hillsFogged.g << " " << hillsFogged.b << ", default " << hillsDefault.r << " "
                      << hillsDefault.g << " " << hillsDefault.b);
    INFO("cave lit " << caveLit.r << " " << caveLit.g << " " << caveLit.b << ", default " << caveDefault.r << " "
                     << caveDefault.g << " " << caveDefault.b);

    // the light alone, fog held back. The Mellow Hills sun is a strong orange
    // (120, 78, 56 doubled), so the red to blue balance of the frame has to
    // move up against the near white default light; an unchanged light holds
    // the ratio at 1.0, the measured shift is ~1.9
    const f64 hillsWarmth = (hillsLit.r / hillsLit.b) / (hillsDefault.r / hillsDefault.b);
    CHECK(hillsWarmth > 1.4);

    // the cave lights with near black colours (13, 16, 21 and 2, 2, 2 with no
    // ambient at all) where the default light is near white: cave darkness is
    // the light, not just the fog. Measured drop is ~5x; and the day map has
    // to stay clearly brighter than the cave under the same rule
    CHECK(luminance(caveLit) < 0.5 * luminance(caveDefault));
    CHECK(luminance(hillsLit) > 2.0 * luminance(caveLit));

    // the fog itself: the authored shot keeps its ground inside the fog band,
    // so the fogged frame moves a large share of its pixels against the
    // unfogged one; and from far enough away the fade has to saturate - the
    // orthographic top view stands 2000 units up, past every fog end of the
    // game, so its whole frame is the fog colour, pixel for pixel
    const size_t total = static_cast<size_t>(kSize) * kSize;
    const size_t moved = differingPixels(hills.preset, hills.lightOnly);
    INFO("pixels the fog moves in the authored shot: " << moved << " of " << total);
    CHECK(moved > total / 2);

    const Result<map::Map> hillsFile = map::loadMap(mapFile(root, "domain_01/Main Domain", "HalflingMain.omp"));
    REQUIRE(hillsFile);
    render::MapScene farAway = render::buildMapScene(*hillsFile);
    project::PackCache cache;
    CachePacks opener(cache);
    REQUIRE(render::buildMapEnvironment(*hillsFile, *templates.index(), opener, farAway));
    render::Scene scene;
    scene.showGrid = false;
    REQUIRE(render::uploadMapScene(farAway, scene));
    render::Camera top;
    top.setProjectionMode(render::Camera::Projection::Orthographic);
    top.framePreset(render::Camera::Preset::Top, farAway.boundsMin, farAway.boundsMax);
    top.setOrthoHeight(static_cast<f32>(hillsFile->terrain.width - 1));
    top.setDistance(2000.0f);
    top.setClip(1.0f, 4000.0f);
    const Result<Bytes> saturated = gl.renderer().renderToImage(scene, top, kSize, kSize, 0);
    REQUIRE(saturated);
    size_t atFog = 0;
    for (size_t i = 0; i + 3 < saturated->size(); i += 4) {
        const bool close =
            std::abs(static_cast<int>((*saturated)[i]) - static_cast<int>(hills.background.r * 255.0f + 0.5f)) <= 1 &&
            std::abs(static_cast<int>((*saturated)[i + 1]) - static_cast<int>(hills.background.g * 255.0f + 0.5f)) <=
                1 &&
            std::abs(static_cast<int>((*saturated)[i + 2]) - static_cast<int>(hills.background.b * 255.0f + 0.5f)) <= 1;
        atFog += close ? 1 : 0;
    }
    INFO("saturated pixels of the far top view: " << atFog << " of " << total);
    CHECK(atFog == total);
}

TEST_CASE("the environment zones of the Mellow Hills carry their radii", "[render][map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    TemplateFixture& templates = TemplateFixture::instance();
    if (templates.index() == nullptr) {
        SKIP("the template index could not be built: " << templates.failure());
    }
    project::PackCache cache;
    CachePacks opener(cache);
    const Result<map::Map> hills = map::loadMap(mapFile(root, "domain_01/Main Domain", "HalflingMain.omp"));
    REQUIRE(hills);
    render::MapScene built;
    REQUIRE(render::buildMapEnvironment(*hills, *templates.index(), opener, built));

    // sixteen zones: ten in BASE and six of the WARRIOR_PRESENT layer. Seven
    // store radii of their own (fields 63 and 64), the nine others take the
    // Range Start / Range End of their preset, 40..60 on every halfling
    // surface preset
    REQUIRE(built.zones.size() == 16);
    CHECK(hills->zoneEntityCount() == 16);
    size_t own = 0;
    size_t fromPreset = 0;
    size_t warriorZones = 0;
    for (const render::MapZone& entry : built.zones) {
        INFO(entry.zone.entityId << " " << entry.zone.templateName);
        CHECK(entry.presetFound);
        CHECK(entry.zone.rangeEnd >= entry.zone.rangeStart);
        own += entry.zone.ownRange ? 1 : 0;
        if (!entry.zone.ownRange) {
            ++fromPreset;
            CHECK(entry.zone.rangeStart == 40.0f);
            CHECK(entry.zone.rangeEnd == 60.0f);
        }
        if (hills->groups[entry.zone.group].name == "WARRIOR_PRESENT") {
            ++warriorZones;
            CHECK(entry.zone.environmentId == 0x044000c0); // the story variant, by id
            CHECK(entry.zone.ownRange);
            CHECK(entry.zone.rangeStart == 50.0f);
            CHECK(entry.zone.rangeEnd == 80.0f);
        }
    }
    CHECK(own == 7);
    CHECK(fromPreset == 9);
    CHECK(warriorZones == 6);
    CHECK(zoneText(built.zones, 33555476) == "Halfling Harvest Gold 40..60 preset");
    CHECK(zoneText(built.zones, 33555560) == "Halfling Elf Entrance 10..30 own");
    CHECK(zoneText(built.zones, 33555303) == "Halfling Surface Castle Spree 40..60 preset");
    CHECK(zoneText(built.zones, 1) == "no zone");

    // the layer: a cross and two rings per zone, the story zones following
    // the switch of their group, every zone following the zones switch
    render::MapFilter filter;
    filter.resizeGroups(hills->groups.size());
    constexpr size_t kLinesPerZone = 2 + 2 * render::kZoneSegments;
    const render::LineBatch all = render::zoneLines(built.zones, filter);
    CHECK(all.points.size() == 2 * kLinesPerZone * 16);
    CHECK(render::shownZones(built.zones, filter) == 16);
    for (size_t i = 0; i < hills->groups.size(); ++i) {
        if (hills->groups[i].name == "WARRIOR_PRESENT") {
            filter.groups[i] = false;
        }
    }
    CHECK(render::shownZones(built.zones, filter) == 10);
    filter.zones = false;
    CHECK(render::shownZones(built.zones, filter) == 0);
    CHECK(render::zoneLines(built.zones, filter).points.empty());
    const render::LineBatch picked = render::selectionZone(built.zones, 33555560, glm::vec4(1.0f));
    CHECK(picked.points.size() == 2 * kLinesPerZone);
    CHECK_FALSE(picked.depthTest);
    CHECK(render::selectionZone(built.zones, 1, glm::vec4(1.0f)).points.empty());

    // a map without zones lists none and draws nothing
    render::MapScene camp;
    const Result<map::Map> slave = map::loadMap(mapFile(root, "domain_01/Sub 01 - Slave Camp", "SlaveCamp.omp"));
    REQUIRE(slave);
    REQUIRE(render::buildMapEnvironment(*slave, *templates.index(), opener, camp));
    CHECK(camp.zones.empty());
    CHECK(slave->zoneEntityCount() == 0);
}

namespace {

/// Counters over every preset record of a set of packs: the shapes the
/// census of the research bench found.
struct PresetCensus
{
    size_t presets = 0;
    size_t skyAtFog = 0;      // row 0 of the grid equal to the fog colour
    size_t withFog = 0;       // records storing a fog colour
    size_t withSun = 0;       // records storing 3038
    size_t waveScaleOne = 0;  // records with a wave scale of 1
    size_t radiusTen = 0;     // avatar light radius of 10
    size_t specular = 0;      // records with a specular power
    size_t rangeOrdered = 0;  // range end at or past range start
    size_t brightColumns = 0; // grids with one column brighter than the rest in the middle bands
    size_t columnAtLight = 0; // ...lying at the azimuth of light 0
};

void census(const map::EnvironmentPreset& preset, PresetCensus& out)
{
    ++out.presets;
    const bool fog = preset.fogColour.x > 0.0f || preset.fogColour.y > 0.0f || preset.fogColour.z > 0.0f;
    out.withFog += fog ? 1 : 0;
    bool horizonIsFog = fog;
    for (size_t column = 0; column < map::kSkyColumns && horizonIsFog; ++column) {
        const Vec3& c = preset.skyColour(0, column);
        horizonIsFog = std::abs(c.x - preset.fogColour.x) < 1e-6f && std::abs(c.y - preset.fogColour.y) < 1e-6f &&
                       std::abs(c.z - preset.fogColour.z) < 1e-6f;
    }
    out.skyAtFog += horizonIsFog ? 1 : 0;
    out.withSun += preset.hasSun ? 1 : 0;
    out.waveScaleOne += preset.waveScaleA == 1.0f ? 1 : 0;
    out.radiusTen += preset.avatarLightRadius == 10.0f ? 1 : 0;
    out.specular += preset.waterSpecularPower > 0.0f ? 1 : 0;
    out.rangeOrdered += preset.rangeEnd >= preset.rangeStart ? 1 : 0;
    // the brightest column of the three middle bands against the azimuth of
    // the xz part of light 0, columns centred on multiples of 45 degrees
    f32 luminance[map::kSkyColumns] = {};
    for (size_t row = 1; row < 4; ++row) {
        for (size_t column = 0; column < map::kSkyColumns; ++column) {
            const Vec3& c = preset.skyColour(row, column);
            luminance[column] += 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
        }
    }
    size_t best = 0;
    f32 second = -1.0f;
    f32 lowest = luminance[0];
    for (size_t column = 0; column < map::kSkyColumns; ++column) {
        if (luminance[column] > luminance[best]) {
            best = column;
        }
        lowest = std::min(lowest, luminance[column]);
    }
    for (size_t column = 0; column < map::kSkyColumns; ++column) {
        if (column != best) {
            second = std::max(second, luminance[column]);
        }
    }
    const bool distinct = luminance[best] - second >= 30.0f / 255.0f && luminance[best] - lowest >= 60.0f / 255.0f &&
                          (preset.light0Dir.x != 0.0f || preset.light0Dir.z != 0.0f);
    if (distinct) {
        ++out.brightColumns;
        f32 degrees = std::atan2(preset.light0Dir.z, preset.light0Dir.x) * 180.0f / 3.14159265f;
        degrees = std::fmod(degrees + 22.5f + 360.0f, 360.0f);
        out.columnAtLight += static_cast<size_t>(degrees / 45.0f) % map::kSkyColumns == best ? 1 : 0;
    }
}

} // namespace

TEST_CASE("the environment presets of the environment packs share the shapes of the census", "[map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    // the packs that carry presets outside the cutscene and character packs:
    // the environment packs and the system pack hold 197 of the 210 records
    PresetCensus out;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        const std::string name = f.path.filename().string();
        if (name.rfind("Env ", 0) != 0 && name != "System.psp" && name.rfind("Exp - MP Env", 0) != 0) {
            continue;
        }
        const Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(name);
        REQUIRE(pack);
        for (const map::EnvironmentPreset& preset : map::environmentPresets(*pack)) {
            INFO(preset.name);
            census(preset, out);
            // the wave scale copy is equal to the scale wherever the record
            // stores it, and the stand-in for a dropped one is the scale
            CHECK(preset.waveScaleB == preset.waveScaleA);
            // Specular Power (1.0-64.0) and the radii as the labels say
            CHECK((preset.waterSpecularPower == 0.0f ||
                   (preset.waterSpecularPower >= 1.0f && preset.waterSpecularPower <= 64.0f)));
            CHECK(preset.rangeEnd >= 15.0f);
            CHECK(preset.rangeEnd <= 200.0f);
            CHECK((preset.avatarLightRadius == 0.0f ||
                   (preset.avatarLightRadius >= 1.0f && preset.avatarLightRadius <= 30.0f)));
        }
    }
    INFO("presets " << out.presets << ", horizon band at the fog " << out.skyAtFog << " of " << out.withFog
                    << ", with a sun " << out.withSun << ", wave scale 1 " << out.waveScaleOne << ", radius 10 "
                    << out.radiusTen << ", specular " << out.specular << ", bright columns " << out.brightColumns
                    << " of which at light 0 " << out.columnAtLight);
    CHECK(out.presets == 197);
    // two records store a range start past the end (Elf - Green Minion Cave
    // 120..70, Sewers-Waterserpent 30..25)
    CHECK(out.rangeOrdered == 195);
    CHECK(out.withFog == 161);
    CHECK(out.skyAtFog == 89);
    CHECK(out.withSun == 97);
    CHECK(out.waveScaleOne == 114);
    CHECK(out.radiusTen == 164);
    CHECK(out.specular == 98);
    // the convention of the grid: the bright column sits at the azimuth of
    // light 0 on all but two of the presets that have one
    CHECK(out.brightColumns == 36);
    CHECK(out.columnAtLight == 34);
}

TEST_CASE("every preset record of the installation reads", "[.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    PresetCensus out;
    size_t packsWithPresets = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        const Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);
        const std::vector<map::EnvironmentPreset> presets = map::environmentPresets(*pack);
        packsWithPresets += presets.empty() ? 0 : 1;
        for (const map::EnvironmentPreset& preset : presets) {
            census(preset, out);
            CHECK(preset.waveScaleB == preset.waveScaleA);
        }
    }
    INFO("presets " << out.presets << " in " << packsWithPresets << " packs, horizon band at the fog " << out.skyAtFog
                    << " of " << out.withFog << ", bright columns " << out.brightColumns << " of which at light 0 "
                    << out.columnAtLight);
    CHECK(out.presets == 210);
    CHECK(packsWithPresets == 35);
    CHECK(out.withFog == 172);
    CHECK(out.skyAtFog == 95);
    CHECK(out.brightColumns == 36);
    CHECK(out.columnAtLight == 34);
}
