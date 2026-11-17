#include <th/core/log.hpp>
#include <th/image/loader.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_scene.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace th::render {

namespace {

constexpr const char* kLog = "map";

/// Position, normal and one texture coordinate, the layout the built-in mesh
/// shader reads. Terrain vertices are built here rather than read from a file,
/// so the stride is the tight one.
constexpr u32 kTerrainStride = 32;

/// Stops of the fallback ramp as screen colours, low ground first: grass into
/// olive, then rock and bare stone. Evenly spaced over the height range of the
/// map, so a flat map is tinted as widely as a mountainous one.
constexpr glm::vec3 kRampStops[] = {
    {0.16f, 0.21f, 0.13f}, {0.28f, 0.37f, 0.19f}, {0.44f, 0.42f, 0.26f}, {0.48f, 0.43f, 0.39f}, {0.73f, 0.72f, 0.69f}};

geometry::VertexLayout terrainLayout()
{
    geometry::VertexLayout layout;
    layout.stride = kTerrainStride;
    // type codes of a declaration: 2 is a twelve byte element, 1 an eight byte one
    layout.attributes.push_back({0, 0, geometry::AttributeUsage::Position, 2, 0, 12});
    layout.attributes.push_back({0, 0, geometry::AttributeUsage::Normal, 2, 12, 12});
    layout.attributes.push_back({0, 0, geometry::AttributeUsage::TexCoord, 1, 24, 8});
    return layout;
}

/// Axis aligned box written as the oriented box a mesh carries.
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

/// First cell of tile `index` along an axis of `cells` cells cut into `tiles`
/// tiles. The last vertex column of a tile is the first of the next one, so
/// the quads split evenly even when the count leaves a remainder (511 quads
/// over four tiles).
u32 tileStart(u32 cells, u32 index, u32 tiles)
{
    const u32 quads = cells - 1;
    return static_cast<u32>(static_cast<u64>(quads) * index / tiles);
}

glm::vec3 rampColour(float t)
{
    constexpr size_t kStops = sizeof(kRampStops) / sizeof(kRampStops[0]);
    const float scaled = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(kStops - 1);
    const auto low = static_cast<size_t>(scaled);
    const size_t high = std::min(low + 1, kStops - 1);
    return glm::mix(kRampStops[low], kRampStops[high], scaled - static_cast<float>(low));
}

u8 toByte(float value)
{
    return static_cast<u8>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

f32 srgbToLinear(f32 value)
{
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

/// A preset colour as the shader wants it: doubled in gamma space, the way
/// the game multiplied it into its textures, then decoded to linear.
glm::vec3 lightColour(const Vec3& colour)
{
    const auto channel = [](f32 v) { return srgbToLinear(std::min(v * kEnvironmentLightScale, 1.0f)); };
    return {channel(colour.x), channel(colour.y), channel(colour.z)};
}

/// A direction field of a preset, or the fallback for the empty vector a
/// record with no direction fields would yield (normalising zero is a NaN).
glm::vec3 directionOr(const Vec3& direction, const glm::vec3& fallback)
{
    const glm::vec3 d{direction.x, direction.y, direction.z};
    return glm::dot(d, d) > 1e-6f ? d : fallback;
}

/// The per cell plane the terrain shader reads with texelFetch: raw bytes of
/// the palette index, the flags, the side weights and the cover variant.
image::Image buildCellPlane(const map::Terrain& terrain)
{
    image::Image cells;
    cells.name = "terrain cells";
    cells.format = image::PixelFormat::Rgba8;
    cells.width = terrain.width;
    cells.height = terrain.height;
    image::MipLevel level;
    level.width = cells.width;
    level.height = cells.height;
    level.data.resize(static_cast<size_t>(terrain.width) * terrain.height * 4);
    for (size_t i = 0; i < terrain.cells.size(); ++i) {
        const map::TerrainCell& cell = terrain.cells[i];
        level.data[i * 4 + 0] = cell.paletteIndex;
        level.data[i * 4 + 1] = cell.flags;
        level.data[i * 4 + 2] = cell.sideWeights;
        level.data[i * 4 + 3] = cell.coverVariant;
    }
    cells.levels.push_back(std::move(level));
    return cells;
}

/// One flat, upward facing quad of water over the box x0..x1 by z0..z1.
geometry::Mesh waterQuad(std::string name, f32 y, f32 x0, f32 z0, f32 x1, f32 z1, const geometry::VertexLayout& layout)
{
    geometry::Mesh mesh;
    mesh.name = std::move(name);
    mesh.space = geometry::Space::Game;
    mesh.layout = layout;
    mesh.vertices.resize(4);
    const Vec3 up{0.0f, 1.0f, 0.0f};
    const Vec3 corners[4] = {{x0, y, z0}, {x1, y, z0}, {x0, y, z1}, {x1, y, z1}};
    for (u32 i = 0; i < 4; ++i) {
        mesh.vertices[i].position = corners[i];
        mesh.vertices[i].normal = up;
        mesh.vertices[i].uv = Vec2{0.5f, 0.5f};
    }
    mesh.indices = {0, 1, 2, 1, 3, 2};
    mesh.bounds = boxOf(glm::vec3(x0, y, z0), glm::vec3(x1, y, z1));
    mesh.gameBounds = mesh.bounds;
    return mesh;
}

/// The look of water: seen through, and seen from below as well, because the
/// camera dives under the surface as soon as it is pushed into a valley. The
/// colour, the opacity and the highlight come from the preset when it has
/// water, the stand-in of WaterLook otherwise.
void makeWater(DrawItem& item, const WaterLook& look)
{
    item.material.color = look.color;
    item.material.specularColor = look.specularColor;
    item.material.specularPower = look.specularPower;
    item.material.specularStrength = look.specularPower > 0.0f ? 1.0f : 0.0f;
    item.material.blend = true;
    item.material.doubleSided = true;
    item.hasBounds = true;
}

} // namespace

u32 MapScene::vertexCount() const
{
    u32 total = static_cast<u32>(water.vertices.size());
    for (const TerrainTile& tile : tiles) {
        total += static_cast<u32>(tile.mesh.vertices.size());
    }
    for (const WaterBasinQuad& quad : basins) {
        total += static_cast<u32>(quad.mesh.vertices.size());
    }
    return total;
}

u32 MapScene::triangleCount() const
{
    u32 total = static_cast<u32>(water.indices.size() / 3);
    for (const TerrainTile& tile : tiles) {
        total += static_cast<u32>(tile.mesh.indices.size() / 3);
    }
    for (const WaterBasinQuad& quad : basins) {
        total += static_cast<u32>(quad.mesh.indices.size() / 3);
    }
    return total;
}

PlacedBounds placedBounds(const MapScene& scene)
{
    PlacedBounds box{scene.boundsMin, scene.boundsMax};
    for (const MapModel& model : scene.objects.models) {
        const size_t count = std::min(model.instanceMin.size(), model.instanceMax.size());
        for (size_t i = 0; i < count; ++i) {
            box.min = glm::min(box.min, model.instanceMin[i]);
            box.max = glm::max(box.max, model.instanceMax[i]);
        }
    }
    for (const MapMarkerBatch& batch : scene.markers.batches) {
        for (const glm::mat4& transform : batch.transforms) {
            glm::vec3 lo, hi;
            transformBounds(transform, batch.localMin, batch.localMax, lo, hi);
            box.min = glm::min(box.min, lo);
            box.max = glm::max(box.max, hi);
        }
    }
    return box;
}

image::Image terrainPalette()
{
    image::Image ramp;
    ramp.name = "terrain height ramp";
    ramp.format = image::PixelFormat::Rgba8;
    ramp.width = kTerrainRampSteps;
    ramp.height = 1;
    image::MipLevel level;
    level.width = ramp.width;
    level.height = ramp.height;
    level.data.resize(static_cast<size_t>(kTerrainRampSteps) * 4);
    for (u32 i = 0; i < kTerrainRampSteps; ++i) {
        const glm::vec3 colour = rampColour(static_cast<float>(i) / static_cast<float>(kTerrainRampSteps - 1));
        level.data[i * 4 + 0] = toByte(colour.r);
        level.data[i * 4 + 1] = toByte(colour.g);
        level.data[i * 4 + 2] = toByte(colour.b);
        level.data[i * 4 + 3] = 255;
    }
    ramp.levels.push_back(std::move(level));
    return ramp;
}

MapScene buildMapScene(const map::Map& source)
{
    const map::Terrain& terrain = source.terrain;
    MapScene built;
    built.width = terrain.width;
    built.height = terrain.height;
    built.waterLevel = terrain.waterLevel;
    built.palette = terrainPalette();
    built.links = buildMapLinks(source);
    built.lights = buildMapLights(source);
    if (terrain.width < 2 || terrain.height < 2 ||
        terrain.cells.size() < static_cast<size_t>(terrain.width) * terrain.height) {
        log::warning(kLog, "map {} carries no usable height grid", source.mapId);
        return built;
    }

    built.terrain.cells = buildCellPlane(terrain);

    const u32 gridW = terrain.width;
    const u32 gridH = terrain.height;
    std::vector<f32> heights(static_cast<size_t>(gridW) * gridH);
    built.minHeight = std::numeric_limits<f32>::max();
    built.maxHeight = std::numeric_limits<f32>::lowest();
    for (size_t i = 0; i < heights.size(); ++i) {
        const f32 h = terrain.cells[i].height();
        heights[i] = h;
        built.minHeight = std::min(built.minHeight, h);
        built.maxHeight = std::max(built.maxHeight, h);
        if (h < terrain.waterLevel) {
            ++built.submergedCells;
        }
    }
    const f32 span = built.maxHeight > built.minHeight ? built.maxHeight - built.minHeight : 1.0f;
    const auto at = [&](u32 x, u32 z) { return heights[static_cast<size_t>(z) * gridW + x]; };

    // one texel of the ramp is half a step wide at each end, so the lowest and
    // the highest cell get their own colour instead of a blend with the wrap
    const auto rampU = [&](f32 h) {
        const f32 t = std::clamp((h - built.minHeight) / span, 0.0f, 1.0f);
        return (0.5f + t * static_cast<f32>(kTerrainRampSteps - 1)) / static_cast<f32>(kTerrainRampSteps);
    };

    // a grid with fewer quads than tiles would leave empty tiles behind; the
    // maps of the game are 512 cells square and always take the full cut
    built.tilesX = std::min(kTerrainTiles, gridW - 1);
    built.tilesZ = std::min(kTerrainTiles, gridH - 1);

    const geometry::VertexLayout layout = terrainLayout();
    built.tiles.reserve(static_cast<size_t>(built.tilesX) * built.tilesZ);
    for (u32 tz = 0; tz < built.tilesZ; ++tz) {
        for (u32 tx = 0; tx < built.tilesX; ++tx) {
            const u32 x0 = tileStart(gridW, tx, built.tilesX);
            const u32 x1 = tileStart(gridW, tx + 1, built.tilesX);
            const u32 z0 = tileStart(gridH, tz, built.tilesZ);
            const u32 z1 = tileStart(gridH, tz + 1, built.tilesZ);
            const u32 columns = x1 - x0 + 1;
            const u32 rows = z1 - z0 + 1;

            TerrainTile tile;
            tile.gridX = tx;
            tile.gridZ = tz;
            tile.cellX = x0;
            tile.cellZ = z0;
            tile.mesh.name = "terrain " + std::to_string(tx) + "," + std::to_string(tz);
            tile.mesh.space = geometry::Space::Game;
            tile.mesh.layout = layout;
            tile.mesh.vertices.resize(static_cast<size_t>(columns) * rows);
            glm::vec3 lo(std::numeric_limits<float>::max());
            glm::vec3 hi(std::numeric_limits<float>::lowest());
            for (u32 r = 0; r < rows; ++r) {
                for (u32 c = 0; c < columns; ++c) {
                    const u32 x = x0 + c;
                    const u32 z = z0 + r;
                    const f32 h = at(x, z);
                    // central differences over the whole grid, one sided at the
                    // border: the borders of two tiles are the same cells and
                    // so get the same normal
                    const u32 xl = x > 0 ? x - 1 : x;
                    const u32 xr = x + 1 < gridW ? x + 1 : x;
                    const u32 zl = z > 0 ? z - 1 : z;
                    const u32 zr = z + 1 < gridH ? z + 1 : z;
                    const f32 dx = (at(xr, z) - at(xl, z)) / static_cast<f32>(xr - xl);
                    const f32 dz = (at(x, zr) - at(x, zl)) / static_cast<f32>(zr - zl);
                    const glm::vec3 normal = glm::normalize(glm::vec3(-dx, 1.0f, -dz));

                    geometry::Vertex& v = tile.mesh.vertices[static_cast<size_t>(r) * columns + c];
                    v.position = Vec3{static_cast<f32>(x), h, static_cast<f32>(z)};
                    v.normal = Vec3{normal.x, normal.y, normal.z};
                    v.uv = Vec2{rampU(h), 0.5f};
                    lo = glm::min(lo, glm::vec3(static_cast<f32>(x), h, static_cast<f32>(z)));
                    hi = glm::max(hi, glm::vec3(static_cast<f32>(x), h, static_cast<f32>(z)));
                }
            }
            tile.mesh.indices.reserve(static_cast<size_t>(columns - 1) * (rows - 1) * 6);
            for (u32 r = 0; r + 1 < rows; ++r) {
                for (u32 c = 0; c + 1 < columns; ++c) {
                    const u32 a = r * columns + c;
                    const u32 b = a + 1;
                    const u32 d = a + columns;
                    const u32 e = d + 1;
                    // clockwise seen from above, the winding the renderer takes
                    // as front facing
                    tile.mesh.indices.insert(tile.mesh.indices.end(), {a, b, d, b, e, d});
                }
            }
            tile.boundsMin = lo;
            tile.boundsMax = hi;
            tile.mesh.bounds = boxOf(lo, hi);
            tile.mesh.gameBounds = tile.mesh.bounds;
            built.tiles.push_back(std::move(tile));
        }
    }

    built.boundsMin = glm::vec3(0.0f, built.minHeight, 0.0f);
    built.boundsMax = glm::vec3(static_cast<f32>(gridW - 1), std::max(built.maxHeight, terrain.waterLevel),
                                static_cast<f32>(gridH - 1));

    if (terrain.hasWaterLevel) {
        if (built.submergedCells > 0) {
            built.water = waterQuad("water", terrain.waterLevel, 0.0f, 0.0f, static_cast<f32>(gridW - 1),
                                    static_cast<f32>(gridH - 1), layout);
        }
    } else {
        // no level in the file: the water bodies are read out of the terrain
        // instead, one quad each, and the two ways never mix on one map
        for (const map::WaterBasin& basin : map::waterBasins(terrain)) {
            WaterBasinQuad quad;
            quad.basin = basin;
            quad.mesh = waterQuad("water basin " + std::to_string(built.basins.size()), basin.level + kWaterBasinLift,
                                  static_cast<f32>(basin.minX), static_cast<f32>(basin.minZ),
                                  static_cast<f32>(basin.maxX), static_cast<f32>(basin.maxZ), layout);
            built.basins.push_back(std::move(quad));
        }
    }
    return built;
}

ScenePointLight pointLightLook(const map::Entity& entity)
{
    ScenePointLight look;
    const Vec3 at = entity.lightPosition();
    look.position = {at.x, at.y, at.z};
    look.color = lightColour(Vec3{entity.light.red(), entity.light.green(), entity.light.blue()});
    look.attenuation = attenuationOf(entity.light.radius, entity.light.quadratic);
    return look;
}

MapEnvironment environmentLook(const map::EnvironmentPreset& preset)
{
    MapEnvironment look;
    look.ready = true;
    look.name = preset.name;
    Light& light = look.light;
    light.direction = directionOr(preset.light0Dir, Light{}.direction);
    light.color = lightColour(preset.light0Colour);
    light.intensity = 1.0f;
    light.ambient = lightColour(preset.ambient);
    light.direction2 = directionOr(preset.light1Dir, Light{}.direction2);
    light.color2 = lightColour(preset.light1Colour);
    if (preset.hasFog()) {
        look.fog.enabled = true;
        look.fog.start = preset.fogStart;
        look.fog.end = preset.fogEnd;
        // the fog is mixed in before the sRGB encode, so it is decoded once
        // here; at full fade the pixel encodes back to the stored bytes
        look.fog.color = {srgbToLinear(preset.fogColour.x), srgbToLinear(preset.fogColour.y),
                          srgbToLinear(preset.fogColour.z)};
    }
    // the clear colour goes to the frame raw (no encode happens on it), so
    // the background takes the stored gamma bytes as they are
    look.background = {preset.fogColour.x, preset.fogColour.y, preset.fogColour.z, 1.0f};
    // the sky grid the same way; a preset without one (a bare synthetic
    // record) is all black, which is no sky at all
    bool anySky = false;
    for (size_t cell = 0; cell < map::kSkyCells; ++cell) {
        const Vec3& c = preset.sky[cell];
        look.sky.colors[cell] = glm::vec3(c.x, c.y, c.z);
        anySky = anySky || c.x > 0.0f || c.y > 0.0f || c.z > 0.0f;
    }
    look.sky.enabled = anySky;
    // the water: Water Color decoded like the lights, Water Alpha as the
    // opacity, the highlight of the sun in SpecColor raised to Specular Power
    if (preset.hasWater) {
        look.water.ready = true;
        const glm::vec3 colour = lightColour(preset.waterColour);
        look.water.color = glm::vec4(colour, std::clamp(preset.waterAlpha, 0.0f, 1.0f));
        look.water.specularColor = lightColour(preset.waterSpecularColour);
        look.water.specularPower = preset.waterSpecularPower;
    }
    return look;
}

void applyEnvironmentLook(const MapEnvironment& look, const MapScene& built, Scene& scene)
{
    if (!look.ready) {
        return;
    }
    scene.light = look.light;
    scene.fog = look.fog;
    scene.background = look.background;
    scene.sky = look.sky;
    const auto paint = [&scene, &look](int item) {
        if (item >= 0 && static_cast<size_t>(item) < scene.items.size()) {
            makeWater(scene.items[static_cast<size_t>(item)], look.water);
        }
    };
    paint(built.waterItem);
    for (const WaterBasinQuad& quad : built.basins) {
        paint(quad.item);
    }
}

Status buildMapEnvironment(const map::Map& map, const map::TemplateIndex& templates, PackOpener& packs, MapScene& built)
{
    built.environment = {};
    built.environments.clear();
    // item 28 is the preset of the map itself; item 27 keeps what the editor
    // had selected and holds stray presets on a few maps, so it is the backup
    const u32 startId = map.activeEnvironmentId != 0 ? map.activeEnvironmentId : map.environmentId;
    if (startId == 0) {
        return Error("map " + map.mapId + " names no environment preset");
    }

    // a preset by id: the pack the id names first, then the packs of the
    // resource table of the map (map::packsForGlobalId)
    const auto resolve = [&](u32 id) -> Result<map::EnvironmentPreset> {
        const std::vector<std::filesystem::path> candidates = map::packsForGlobalId(map, templates, id);
        Error miss("no pack of the installation carries the environment id " + std::to_string(id));
        for (const std::filesystem::path& file : candidates) {
            Result<std::shared_ptr<const container::Pack>> pack = packs.open(file);
            if (!pack) {
                miss = pack.error();
                continue;
            }
            Result<map::EnvironmentPreset> preset = map::findEnvironmentPreset(**pack, id);
            if (preset) {
                return preset;
            }
            miss = preset.error();
        }
        return miss;
    };

    // the variants of the map, unique by preset id: the start preset, the
    // editor selection, then whatever the influencer zones of the map switch
    // to. The influencer templates are read from the resource table packs
    // directly rather than through the template index: cut-down copies of a
    // template store no preset id, and the index would hand back whichever
    // copy won.
    std::vector<std::pair<u32, EnvironmentSource>> wanted;
    const auto want = [&wanted](u32 id, EnvironmentSource source) {
        if (id == 0) {
            return;
        }
        for (const auto& [seen, from] : wanted) {
            if (seen == id) {
                return;
            }
        }
        wanted.emplace_back(id, source);
    };
    want(startId, EnvironmentSource::Start);
    want(map.environmentId, EnvironmentSource::Editor);
    // the zones of the map with their presets, through the same cache of
    // packs; every preset a zone switches to is a variant of the map
    built.zones = map::resolveEnvironmentZones(
        map, templates, [&packs](const std::filesystem::path& file) { return packs.open(file); });
    for (const MapZone& entry : built.zones) {
        want(entry.zone.environmentId, EnvironmentSource::Zone);
    }

    for (const auto& [id, source] : wanted) {
        Result<map::EnvironmentPreset> preset = resolve(id);
        if (!preset) {
            if (source == EnvironmentSource::Start) {
                return preset.error();
            }
            // an editor or zone preset that does not resolve costs the list
            // one entry, not the map its lighting
            log::warning(kLog, "environment variant {} of {}: {}", id, map.mapId, preset.error().message);
            continue;
        }
        MapEnvironmentChoice choice;
        choice.id = id;
        choice.source = source;
        choice.look = environmentLook(*preset);
        built.environments.push_back(std::move(choice));
    }
    if (built.environments.empty()) {
        return Error("environment preset " + std::to_string(startId) + " of " + map.mapId + " was not found");
    }
    built.environment = built.environments.front().look;
    return Status::success();
}

Status buildTerrainTextures(const map::Map& map, const map::TemplateIndex& templates, PackOpener& packs,
                            MapScene& built)
{
    built.terrain.ready = false;
    if (map.textureSetId == 0) {
        return Error("map " + map.mapId + " names no terrain texture set");
    }
    const u32 packId = map.textureSetId >> 22;
    const auto file = templates.packFiles().find(packId);
    if (file == templates.packFiles().end()) {
        return Error("no pack of the installation carries the texture set id " + std::to_string(packId));
    }
    Result<std::shared_ptr<const container::Pack>> pack = packs.open(file->second);
    if (!pack) {
        return pack.error();
    }
    built.terrain.pack = file->second;
    Result<map::TerrainTextureSet> set = map::parseTerrainTextureSet(**pack);
    if (!set) {
        return set.error();
    }
    built.terrain.setName = set->name;
    if (set->atlasColour.chunk.empty()) {
        // the indoor sets ("Sky Dome Only") name no atlas; the ramp stays
        return Error("texture set " + set->name + " names no colour atlas");
    }
    const image::TextureLoader loader(**pack);
    Result<image::Image> atlas = loader.load(set->atlasColour.chunk);
    if (!atlas) {
        return atlas.error();
    }
    built.terrain.atlas = std::move(*atlas);
    for (u32 side = 0; side < 4; ++side) {
        const std::string chunk = map::resolveTextureChunk(**pack, set->sideColour[side]);
        if (chunk.empty()) {
            continue;
        }
        Result<image::Image> picture = loader.load(chunk);
        if (picture) {
            built.terrain.sides[side] = std::move(*picture);
        } else {
            log::warning(kLog, "side texture {} of {}: {}", chunk, set->name, picture.error().message);
        }
    }
    built.terrain.ready = true;
    return Status::success();
}

Status uploadMapScene(MapScene& built, Scene& scene)
{
    if (built.environment.ready) {
        scene.light = built.environment.light;
        scene.fog = built.environment.fog;
        scene.background = built.environment.background;
        scene.sky = built.environment.sky;
    } else {
        scene.sky = Sky{};
    }
    // every light until applyMapFilter() narrows them to the shown groups
    scene.pointLights.clear();
    for (const MapPointLight& light : built.lights) {
        scene.pointLights.push_back(light.light);
    }
    for (TerrainTile& tile : built.tiles) {
        tile.item = -1;
    }
    for (WaterBasinQuad& quad : built.basins) {
        quad.item = -1;
    }
    built.waterItem = -1;
    if (built.tiles.empty()) {
        return Error("the map carries no terrain to draw");
    }

    auto palette = std::make_shared<GpuTexture>();
    if (Status status = palette->upload(built.palette, true); !status) {
        return status;
    }

    // the texture set path: the atlas rides the diffuse slot and the shader
    // picks the tile per cell; without it the tiles keep the height ramp
    std::shared_ptr<GpuTexture> atlas;
    std::shared_ptr<TerrainMaps> terrain;
    if (built.terrain.ready && !built.terrain.atlas.empty() && !built.terrain.cells.empty()) {
        atlas = std::make_shared<GpuTexture>();
        if (Status status = atlas->upload(built.terrain.atlas, true); !status) {
            return status;
        }
        terrain = std::make_shared<TerrainMaps>();
        terrain->tileSpan = kTerrainTileSpan;
        terrain->sideSpan = kTerrainSideSpan;
        // raw data, so no sRGB; the shader reads it with texelFetch only
        if (Status status = terrain->cells.upload(built.terrain.cells, false); !status) {
            return status;
        }
        for (size_t side = 0; side < built.terrain.sides.size(); ++side) {
            if (built.terrain.sides[side].empty()) {
                continue; // an empty slot binds the neutral grey of the renderer
            }
            if (Status status = terrain->sides[side].upload(built.terrain.sides[side], true); !status) {
                return status;
            }
        }
    }

    for (TerrainTile& tile : built.tiles) {
        auto gpu = std::make_shared<GpuMesh>();
        if (Status status = gpu->upload(tile.mesh); !status) {
            return status;
        }
        DrawItem item;
        item.mesh = std::move(gpu);
        item.material.diffuse = terrain ? atlas : palette;
        item.material.terrain = terrain;
        // a height field is closed from above and the winding is built here,
        // so the far side of it is never worth drawing
        item.material.doubleSided = false;
        item.hasBounds = true;
        item.boundsMin = tile.boundsMin;
        item.boundsMax = tile.boundsMax;
        tile.item = static_cast<int>(scene.items.size());
        scene.items.push_back(std::move(item));
    }

    if (built.hasWater()) {
        auto gpu = std::make_shared<GpuMesh>();
        if (Status status = gpu->upload(built.water); !status) {
            return status;
        }
        DrawItem item;
        item.mesh = std::move(gpu);
        makeWater(item, built.environment.water);
        item.boundsMin = glm::vec3(0.0f, built.waterLevel, 0.0f);
        item.boundsMax =
            glm::vec3(static_cast<f32>(built.width - 1), built.waterLevel, static_cast<f32>(built.height - 1));
        built.waterItem = static_cast<int>(scene.items.size());
        scene.items.push_back(std::move(item));
    }

    for (WaterBasinQuad& quad : built.basins) {
        auto gpu = std::make_shared<GpuMesh>();
        if (Status status = gpu->upload(quad.mesh); !status) {
            return status;
        }
        DrawItem item;
        item.mesh = std::move(gpu);
        makeWater(item, built.environment.water);
        const f32 y = quad.basin.level + kWaterBasinLift;
        item.boundsMin = glm::vec3(static_cast<f32>(quad.basin.minX), y, static_cast<f32>(quad.basin.minZ));
        item.boundsMax = glm::vec3(static_cast<f32>(quad.basin.maxX), y, static_cast<f32>(quad.basin.maxZ));
        quad.item = static_cast<int>(scene.items.size());
        scene.items.push_back(std::move(item));
    }
    return Status::success();
}

void numberMapPicks(MapScene& built)
{
    built.picks.clear();
    built.picks.reserve(built.objects.instanceCount() + built.markers.markerCount());
    const auto number = [&built](u32& base) {
        // the id is the place in the table plus one, so zero stays "nothing
        // was hit" whatever the map holds
        base = static_cast<u32>(built.picks.size()) + 1;
    };

    for (size_t m = 0; m < built.objects.models.size(); ++m) {
        MapModel& model = built.objects.models[m];
        number(model.pickBase);
        for (size_t i = 0; i < model.instances.size(); ++i) {
            const MapInstance& instance = model.instances[i];
            MapPick pick;
            pick.entityId = instance.entityId;
            pick.templateId = instance.templateId;
            pick.group = instance.group;
            pick.entity = instance.entity;
            pick.model = static_cast<int>(m);
            pick.instance = static_cast<u32>(i);
            built.picks.push_back(pick);
        }
    }
    for (size_t b = 0; b < built.markers.batches.size(); ++b) {
        MapMarkerBatch& batch = built.markers.batches[b];
        // the camera layer stands for no entity, so a click there answers
        // nothing rather than the entity that happens to be numbered zero
        if (batch.kind == MarkerKind::CutsceneCamera) {
            batch.pickBase = 0;
            continue;
        }
        number(batch.pickBase);
        for (size_t i = 0; i < batch.markers.size(); ++i) {
            const MapMarker& marker = batch.markers[i];
            MapPick pick;
            pick.entityId = marker.entityId;
            pick.templateId = marker.templateId;
            pick.group = marker.group;
            pick.entity = marker.entity;
            pick.markerBatch = static_cast<int>(b);
            pick.instance = static_cast<u32>(i);
            built.picks.push_back(pick);
        }
    }
    // ids no copy on the GPU carries: a selection holds such a piece, a click
    // never names it
    for (size_t u = 0; u < built.objects.undrawn.size(); ++u) {
        const MapUndrawnPiece& piece = built.objects.undrawn[u];
        MapPick pick;
        pick.entityId = piece.entityId;
        pick.templateId = piece.templateId;
        pick.group = piece.group;
        pick.entity = piece.entity;
        pick.undrawn = static_cast<int>(u);
        built.picks.push_back(pick);
    }
}

const MapPick* mapPickOf(const MapScene& built, u32 pickId)
{
    if (pickId == 0 || pickId > built.picks.size()) {
        return nullptr;
    }
    return &built.picks[pickId - 1];
}

geometry::Obb mapPickBounds(const MapScene& built, const MapPick& pick)
{
    if (pick.model >= 0 && static_cast<size_t>(pick.model) < built.objects.models.size()) {
        const MapModel& model = built.objects.models[static_cast<size_t>(pick.model)];
        if (pick.instance < model.transforms.size()) {
            return transformedObb(model.transforms[pick.instance], model.boundsMin, model.boundsMax);
        }
    }
    if (pick.markerBatch >= 0 && static_cast<size_t>(pick.markerBatch) < built.markers.batches.size()) {
        const MapMarkerBatch& batch = built.markers.batches[static_cast<size_t>(pick.markerBatch)];
        if (pick.instance < batch.transforms.size()) {
            return transformedObb(batch.transforms[pick.instance], batch.localMin, batch.localMax);
        }
    }
    if (pick.undrawn >= 0 && static_cast<size_t>(pick.undrawn) < built.objects.undrawn.size()) {
        // nothing drawn, so a box of no size at the place of the piece
        return transformedObb(built.objects.undrawn[static_cast<size_t>(pick.undrawn)].transform, glm::vec3(0.0f),
                              glm::vec3(0.0f));
    }
    return {};
}

} // namespace th::render
