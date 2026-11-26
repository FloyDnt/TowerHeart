#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/map_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/model_exporter.hpp>
#include <th/image/loader.hpp>
#include <th/image/png.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace th::exporter {

namespace {

/// The two ways a scene goes out, spelled the way ExportOptions::modelFormat
/// takes them.
bool sceneFormatOf(std::string_view name, bool& binary)
{
    if (name == "gltf") {
        binary = false;
    } else if (name == "glb") {
        binary = true;
    } else {
        return false;
    }
    return true;
}

/// Keeps a sample of the atlas off its neighbouring tiles: four texels of a
/// 512 texel tile, the inset the shader uses for the same reason.
constexpr f32 kTileInset = 4.0f / 512.0f;

/// What an empty side slot bakes: the neutral grey the renderer binds where a
/// texture set names a side map no pack of the installation holds.
constexpr f32 kNeutralGrey = 0.5f;

/// Rows of the bake between two progress reports.
constexpr u32 kBakeReportRows = 64;

f32 srgbToLinear(f32 value)
{
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

f32 linearToSrgb(f32 value)
{
    const f32 clamped = std::clamp(value, 0.0f, 1.0f);
    return clamped <= 0.0031308f ? clamped * 12.92f : 1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f;
}

/// Every byte of an sRGB channel decoded once: a bake reads millions of
/// texels and each of them would otherwise cost a pow.
const std::array<f32, 256>& srgbTable()
{
    static const std::array<f32, 256> table = [] {
        std::array<f32, 256> values{};
        for (size_t i = 0; i < values.size(); ++i) {
            values[i] = srgbToLinear(static_cast<f32>(i) / 255.0f);
        }
        return values;
    }();
    return table;
}

using Rgb = std::array<f32, 3>;

/// One decoded picture with bilinear lookup in linear light. The base level
/// alone: the bake has no derivatives to pick a mip with, and one level is
/// what the pictures of a texture set are authored as.
class Sampler
{
public:
    [[nodiscard]] Status open(const image::Image& picture)
    {
        const image::MipLevel* level = picture.level(0, 0);
        if (level == nullptr || level->width == 0 || level->height == 0) {
            return Error("the picture holds no base level");
        }
        Result<Bytes> rgba = image::toRgba8(picture, 0, 0);
        if (!rgba) {
            return rgba.error();
        }
        m_rgba = std::move(*rgba);
        m_width = level->width;
        m_height = level->height;
        m_ready = m_rgba.size() >= static_cast<size_t>(m_width) * m_height * 4;
        return m_ready ? Status::success() : Status(Error("the picture holds too few texels"));
    }

    [[nodiscard]] bool ready() const { return m_ready; }

    /// The texel at (x, y), the coordinates wrapped into the picture.
    [[nodiscard]] Rgb texel(i64 x, i64 y) const
    {
        const auto wrap = [](i64 value, u32 size) {
            const auto span = static_cast<i64>(size);
            i64 wrapped = value % span;
            if (wrapped < 0) {
                wrapped += span;
            }
            return static_cast<size_t>(wrapped);
        };
        const size_t offset = (wrap(y, m_height) * m_width + wrap(x, m_width)) * 4;
        const std::array<f32, 256>& table = srgbTable();
        return Rgb{table[m_rgba[offset]], table[m_rgba[offset + 1]], table[m_rgba[offset + 2]]};
    }

    /// Bilinear lookup at texture coordinates, which may run outside [0, 1]:
    /// a side texture repeats over a cliff face.
    [[nodiscard]] Rgb sample(f32 u, f32 v) const
    {
        const f32 x = u * static_cast<f32>(m_width) - 0.5f;
        const f32 y = v * static_cast<f32>(m_height) - 0.5f;
        const f32 fx = std::floor(x);
        const f32 fy = std::floor(y);
        const f32 tx = x - fx;
        const f32 ty = y - fy;
        const auto ix = static_cast<i64>(fx);
        const auto iy = static_cast<i64>(fy);
        const Rgb c00 = texel(ix, iy);
        const Rgb c10 = texel(ix + 1, iy);
        const Rgb c01 = texel(ix, iy + 1);
        const Rgb c11 = texel(ix + 1, iy + 1);
        Rgb out{};
        for (size_t k = 0; k < out.size(); ++k) {
            const f32 low = c00[k] + (c10[k] - c00[k]) * tx;
            const f32 high = c01[k] + (c11[k] - c01[k]) * tx;
            out[k] = low + (high - low) * ty;
        }
        return out;
    }

private:
    Bytes m_rgba;
    u32 m_width = 0;
    u32 m_height = 0;
    bool m_ready = false;
};

/// The paint of one cell at one point of the surface, the branch of the
/// terrain shader written out: ground takes its atlas tile, a cliff face the
/// side map of its largest weight.
Rgb cellColour(const map::TerrainCell& cell, f32 worldX, f32 worldY, f32 worldZ, const Vec3& normal,
               const Sampler& atlas, const std::array<Sampler, 4>& sides)
{
    if (cell.ground()) {
        const u32 tile = cell.paletteIndex & 0x0F;
        const auto inner = [](f32 world) {
            const f32 repeated = world / map::kTerrainTileSpan;
            f32 fraction = repeated - std::floor(repeated);
            return std::clamp(fraction, kTileInset, 1.0f - kTileInset);
        };
        const f32 u = (static_cast<f32>(tile % map::kAtlasTilesPerSide) + inner(worldX)) /
                      static_cast<f32>(map::kAtlasTilesPerSide);
        const f32 v = (static_cast<f32>(tile / map::kAtlasTilesPerSide) + inner(worldZ)) /
                      static_cast<f32>(map::kAtlasTilesPerSide);
        return atlas.sample(u, v);
    }
    const Sampler& side = sides[cell.sideIndex()];
    if (!side.ready()) {
        return Rgb{kNeutralGrey, kNeutralGrey, kNeutralGrey};
    }
    // laid along the face - the horizontal tangent of the normal - and down
    // the world height
    const f32 length = std::sqrt(normal.x * normal.x + normal.z * normal.z);
    const f32 tangentX = length > 1e-4f ? -normal.z / length : 1.0f;
    const f32 tangentZ = length > 1e-4f ? normal.x / length : 0.0f;
    const f32 u = (worldX * tangentX + worldZ * tangentZ) / map::kTerrainSideSpan;
    const f32 v = -worldY / map::kTerrainSideSpan;
    return side.sample(u, v);
}

/// Tells the four cells around a point apart by the paint they take: where
/// they agree, one sample answers for all four, which is most of a map.
u32 paintKey(const map::TerrainCell& cell)
{
    return cell.ground() ? 0x100u | (cell.paletteIndex & 0x0Fu) : 0x200u | cell.sideIndex();
}

/// Normal of one cell: the central differences of its neighbours, one sided
/// at the border of the grid. The same rule buildTerrainMesh() writes into
/// the vertices.
Vec3 cellNormal(const map::Terrain& terrain, u32 x, u32 z)
{
    const u32 xl = x > 0 ? x - 1 : x;
    const u32 xr = x + 1 < terrain.width ? x + 1 : x;
    const u32 zl = z > 0 ? z - 1 : z;
    const u32 zr = z + 1 < terrain.height ? z + 1 : z;
    const f32 dx = (terrain.at(xr, z).height() - terrain.at(xl, z).height()) / static_cast<f32>(xr - xl);
    const f32 dz = (terrain.at(x, zr).height() - terrain.at(x, zl).height()) / static_cast<f32>(zr - zl);
    const f32 length = std::sqrt(dx * dx + 1.0f + dz * dz);
    return Vec3{-dx / length, 1.0f / length, -dz / length};
}

/// The name a node of a placed entity takes: what the map calls the entity,
/// falling back to what it draws. Names repeat on a map - thirty copies of
/// one fence - which glTF allows.
std::string entityNodeName(const map::Entity& entity, const map::ObjectTemplate* tpl)
{
    if (!entity.scriptName.empty()) {
        return entity.scriptName;
    }
    if (!entity.displayName.empty()) {
        return entity.displayName;
    }
    if (tpl != nullptr && !tpl->name.empty()) {
        return tpl->name;
    }
    if (tpl != nullptr && !tpl->modelChunk.empty()) {
        return tpl->modelChunk;
    }
    return "entity " + std::to_string(entity.id);
}

const char* placementName(map::EntityPlacement placement)
{
    switch (placement) {
    case map::EntityPlacement::Model: return "model";
    case map::EntityPlacement::Marker: return "marker";
    case map::EntityPlacement::Skipped: break;
    }
    return "skipped";
}

json::Value vec3Json(const Vec3& value)
{
    return json::Value(json::Value::Array{value.x, value.y, value.z});
}

/// One model read once and the group of slots it became. A record is read on
/// the first entity that names it and remembered by its chunk, misses
/// included: a map names the same missing record hundreds of times.
struct ModelEntry
{
    int group = -1;       // index into GltfScene::groups, -1 for a record that did not become one
    bool missing = false; // no pack of the installation holds it, as against a record that would not read
    bool fromEnvironmentPack = false;
    u64 triangles = 0;
};

/// Merges the scene of one model into the scene of the map: its pictures
/// (shared by chunk with every other model of the map), its materials and its
/// slots, the slots gathered into one group so that a copy of the model is a
/// single node.
int mergeModel(GltfScene& into, GltfScene model, const std::string& groupName,
               std::unordered_map<std::string, int>& textureOfChunk, u64& triangles)
{
    std::vector<int> textureIndex(model.textures.size(), -1);
    for (size_t i = 0; i < model.textures.size(); ++i) {
        GltfTexture& texture = model.textures[i];
        if (!texture.chunk.empty()) {
            const auto known = textureOfChunk.find(texture.chunk);
            if (known != textureOfChunk.end()) {
                textureIndex[i] = known->second;
                continue;
            }
        }
        into.textures.push_back(std::move(texture));
        textureIndex[i] = static_cast<int>(into.textures.size()) - 1;
        if (!into.textures.back().chunk.empty()) {
            textureOfChunk.emplace(into.textures.back().chunk, textureIndex[i]);
        }
    }

    const auto moved = [&textureIndex](int slot) {
        return slot >= 0 && static_cast<size_t>(slot) < textureIndex.size() ? textureIndex[static_cast<size_t>(slot)]
                                                                            : -1;
    };
    const int materialBase = static_cast<int>(into.materials.size());
    for (GltfMaterial& material : model.materials) {
        material.baseColorTexture = moved(material.baseColorTexture);
        material.normalTexture = moved(material.normalTexture);
        into.materials.push_back(std::move(material));
    }

    GltfGroup group;
    group.name = groupName;
    for (GltfPart& part : model.parts) {
        if (part.mesh.vertices.empty() || part.mesh.indices.size() < 3) {
            continue; // a slot no pack holds; the model warns about it already
        }
        if (part.material >= 0) {
            part.material += materialBase;
        }
        triangles += part.mesh.indices.size() / 3;
        group.parts.push_back(static_cast<int>(into.parts.size()));
        into.parts.push_back(std::move(part));
    }
    if (group.parts.empty()) {
        return -1;
    }
    into.groups.push_back(std::move(group));
    return static_cast<int>(into.groups.size()) - 1;
}

/// The models of one map export, each read once by its chunk.
struct ModelReader
{
    const map::TemplateIndex& templates;
    const ExportContext& context;
    // the pack the map names through main list item 27 holds the copy of a
    // model the map itself loaded, which wins over the first pack by path
    std::filesystem::path environmentPack;
    std::unordered_map<std::string, ModelEntry> models;
    std::unordered_map<std::string, int> textureOfChunk;
    bool helperBoxes = false; // ExportOptions::helperBoxes
};

/// One model read into the scene of `built`, or why it could not be.
ModelEntry readModelEntry(ModelReader& reader, const std::string& chunk, MapGltfScene& built,
                          std::vector<std::string>& warnings)
{
    ModelEntry entry;
    bool fromEnvironment = false;
    const std::filesystem::path* holder =
        map::modelPackFor(reader.templates, reader.environmentPack, chunk, &fromEnvironment);
    if (holder == nullptr) {
        entry.missing = true;
        warnings.push_back("no pack of the installation holds the model " + chunk);
        return entry;
    }
    const Result<std::shared_ptr<const container::Pack>> pack = reader.context.openPack(*holder);
    Result<GltfScene> read =
        pack ? buildGltfScene(**pack, chunk, reader.context, warnings, ClipSelection::None, SkinPose::Rest)
             : Result<GltfScene>(pack.error());
    if (!read) {
        warnings.push_back(chunk + ": " + read.error().message);
        return entry;
    }
    if (!reader.helperBoxes) {
        leaveOutHelperBoxes(*read);
    }
    entry.fromEnvironmentPack = fromEnvironment;
    entry.group = mergeModel(built.scene, std::move(*read), chunk, reader.textureOfChunk, entry.triangles);
    if (entry.group < 0) {
        warnings.push_back("no geometry in the model " + chunk);
    } else {
        ++built.counts.models;
        built.counts.modelTriangles += entry.triangles;
    }
    return entry;
}

/// The model `chunk` names, read the first time an entity names it; null for
/// no chunk. Counted per entity, the way the viewport counts them: one missing
/// record costs every copy that names it.
const ModelEntry* modelEntry(ModelReader& reader, const std::string& chunk, MapGltfScene& built,
                             std::vector<std::string>& warnings)
{
    if (chunk.empty()) {
        return nullptr;
    }
    auto known = reader.models.find(chunk);
    if (known == reader.models.end()) {
        known = reader.models.emplace(chunk, readModelEntry(reader, chunk, built, warnings)).first;
    }
    const ModelEntry& model = known->second;
    if (model.group < 0 && model.missing) {
        ++built.counts.modelMissing;
    } else if (model.group < 0) {
        ++built.counts.modelFailed;
    }
    return &model;
}

} // namespace

geometry::Mesh buildTerrainMesh(const map::Terrain& terrain)
{
    geometry::Mesh mesh;
    mesh.name = "terrain";
    mesh.space = geometry::Space::Game;
    const u32 width = terrain.width;
    const u32 height = terrain.height;
    if (width < 2 || height < 2 || terrain.cells.size() < static_cast<size_t>(width) * height) {
        return mesh;
    }

    mesh.vertices.resize(static_cast<size_t>(width) * height);
    for (u32 z = 0; z < height; ++z) {
        for (u32 x = 0; x < width; ++x) {
            geometry::Vertex& vertex = mesh.vertices[static_cast<size_t>(z) * width + x];
            vertex.position = Vec3{static_cast<f32>(x), terrain.at(x, z).height(), static_cast<f32>(z)};
            vertex.normal = cellNormal(terrain, x, z);
            vertex.uv = Vec2{static_cast<f32>(x) / static_cast<f32>(width - 1),
                             static_cast<f32>(z) / static_cast<f32>(height - 1)};
        }
    }
    mesh.indices.reserve(static_cast<size_t>(width - 1) * (height - 1) * 6);
    for (u32 z = 0; z + 1 < height; ++z) {
        for (u32 x = 0; x + 1 < width; ++x) {
            const u32 a = z * width + x;
            const u32 b = a + 1;
            const u32 c = a + width;
            const u32 d = c + 1;
            // clockwise seen from above, the winding of the records
            mesh.indices.insert(mesh.indices.end(), {a, b, c, b, d, c});
        }
    }
    return mesh;
}

image::Image terrainCellPlane(const map::Terrain& terrain)
{
    image::Image cells;
    cells.name = "terrain cells";
    cells.format = image::PixelFormat::Rgba8;
    cells.width = terrain.width;
    cells.height = terrain.height;
    if (terrain.cells.size() < static_cast<size_t>(terrain.width) * terrain.height) {
        return cells;
    }
    image::MipLevel level;
    level.width = cells.width;
    level.height = cells.height;
    level.data.resize(static_cast<size_t>(terrain.width) * terrain.height * 4);
    for (size_t i = 0; i < static_cast<size_t>(terrain.width) * terrain.height; ++i) {
        const map::TerrainCell& cell = terrain.cells[i];
        level.data[i * 4 + 0] = cell.paletteIndex;
        level.data[i * 4 + 1] = cell.flags;
        level.data[i * 4 + 2] = cell.sideWeights;
        level.data[i * 4 + 3] = cell.coverVariant;
    }
    cells.levels.push_back(std::move(level));
    return cells;
}

image::Image terrainCoverMask(const map::Terrain& terrain)
{
    image::Image mask;
    mask.name = "terrain cover mask";
    mask.format = image::PixelFormat::Rgba8;
    if (terrain.coverMask.empty() || terrain.width == 0 || terrain.height == 0) {
        return mask;
    }
    mask.width = terrain.width * 2;
    mask.height = terrain.height * 2;
    image::MipLevel level;
    level.width = mask.width;
    level.height = mask.height;
    level.data.resize(static_cast<size_t>(mask.width) * mask.height * 4);
    for (u32 z = 0; z < mask.height; ++z) {
        for (u32 x = 0; x < mask.width; ++x) {
            const u8 value = terrain.coverBit(x, z) ? 255 : 0;
            const size_t offset = (static_cast<size_t>(z) * mask.width + x) * 4;
            level.data[offset + 0] = value;
            level.data[offset + 1] = value;
            level.data[offset + 2] = value;
            level.data[offset + 3] = 255;
        }
    }
    mask.levels.push_back(std::move(level));
    return mask;
}

Result<TerrainPaint> readTerrainPaint(const map::Map& map, const map::TemplateIndex& templates,
                                      const ExportContext& context)
{
    TerrainPaint paint;
    if (map.textureSetId == 0) {
        return Error("map " + map.mapId + " names no terrain texture set");
    }
    // the record sits in the pack the high bits of the id name, the route the
    // renderer takes for the same record
    const u32 packId = map.textureSetId >> 22;
    const auto file = templates.packFiles().find(packId);
    if (file == templates.packFiles().end()) {
        return Error("no pack of the installation carries the texture set id " + std::to_string(packId));
    }
    const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(file->second);
    if (!pack) {
        return pack.error();
    }
    Result<map::TerrainTextureSet> set = map::parseTerrainTextureSet(**pack);
    if (!set) {
        return set.error();
    }
    paint.set = std::move(*set);
    paint.pack = file::toUtf8(file->second.filename());
    if (paint.set.atlasColour.chunk.empty()) {
        // the indoor sets ("Sky Dome Only") name no atlas
        return Error("texture set " + paint.set.name + " names no colour atlas");
    }
    const image::TextureLoader loader(**pack);
    Result<image::Image> atlas = loader.load(paint.set.atlasColour.chunk);
    if (!atlas) {
        return atlas.error();
    }
    paint.atlas = std::move(*atlas);
    for (u32 side = 0; side < 4; ++side) {
        const std::string chunk = map::resolveTextureChunk(**pack, paint.set.sideColour[side]);
        if (chunk.empty()) {
            continue;
        }
        Result<image::Image> picture = loader.load(chunk);
        if (!picture) {
            continue; // an unreadable side bakes the neutral grey
        }
        paint.sideChunks[side] = chunk;
        paint.sides[side] = std::move(*picture);
    }
    paint.ready = true;
    return paint;
}

Result<image::Image> bakeTerrainAlbedo(const map::Terrain& terrain, const TerrainPaint& paint, u32 size,
                                       const ProgressCallback& progress, const CancelToken* cancel)
{
    if (size == 0) {
        return Error("the bake was asked for no texels");
    }
    if (!paint.ready) {
        return Error("the texture set of the map holds no atlas to bake");
    }
    if (terrain.width < 2 || terrain.height < 2 ||
        terrain.cells.size() < static_cast<size_t>(terrain.width) * terrain.height) {
        return Error("the map carries no usable height grid");
    }
    Sampler atlas;
    if (const Status status = atlas.open(paint.atlas); !status) {
        return status.error();
    }
    std::array<Sampler, 4> sides;
    for (size_t i = 0; i < sides.size(); ++i) {
        if (!paint.sides[i].empty()) {
            (void)sides[i].open(paint.sides[i]);
        }
    }

    // the normals of the grid once: every pixel of the bake reads four of
    // them, and a 4096 square picture reads sixty seven million texels
    std::vector<Vec3> normals(static_cast<size_t>(terrain.width) * terrain.height);
    for (u32 z = 0; z < terrain.height; ++z) {
        for (u32 x = 0; x < terrain.width; ++x) {
            normals[static_cast<size_t>(z) * terrain.width + x] = cellNormal(terrain, x, z);
        }
    }

    image::Image baked;
    baked.name = "terrain albedo";
    baked.format = image::PixelFormat::Rgba8;
    baked.width = size;
    baked.height = size;
    image::MipLevel level;
    level.width = size;
    level.height = size;
    level.data.resize(static_cast<size_t>(size) * size * 4);

    const f32 spanX = static_cast<f32>(terrain.width - 1);
    const f32 spanZ = static_cast<f32>(terrain.height - 1);
    const auto texels = static_cast<f32>(size);
    for (u32 row = 0; row < size; ++row) {
        if (cancel != nullptr && cancel->cancelled()) {
            return Error(kCancelledMessage);
        }
        if (progress && row % kBakeReportRows == 0) {
            progress({static_cast<f32>(row) / texels, "baking the terrain"});
        }
        const f32 worldZ = (static_cast<f32>(row) + 0.5f) / texels * spanZ;
        const auto cellZ = std::min(static_cast<u32>(worldZ), terrain.height - 2);
        const f32 tz = std::clamp(worldZ - static_cast<f32>(cellZ), 0.0f, 1.0f);
        for (u32 column = 0; column < size; ++column) {
            const f32 worldX = (static_cast<f32>(column) + 0.5f) / texels * spanX;
            const auto cellX = std::min(static_cast<u32>(worldX), terrain.width - 2);
            const f32 tx = std::clamp(worldX - static_cast<f32>(cellX), 0.0f, 1.0f);

            const map::TerrainCell* cells[4] = {&terrain.at(cellX, cellZ), &terrain.at(cellX + 1, cellZ),
                                                &terrain.at(cellX, cellZ + 1), &terrain.at(cellX + 1, cellZ + 1)};
            const f32 heights[4] = {cells[0]->height(), cells[1]->height(), cells[2]->height(), cells[3]->height()};
            const f32 worldY =
                (heights[0] * (1 - tx) + heights[1] * tx) * (1 - tz) + (heights[2] * (1 - tx) + heights[3] * tx) * tz;
            const Vec3* corner[4] = {&normals[static_cast<size_t>(cellZ) * terrain.width + cellX],
                                     &normals[static_cast<size_t>(cellZ) * terrain.width + cellX + 1],
                                     &normals[static_cast<size_t>(cellZ + 1) * terrain.width + cellX],
                                     &normals[static_cast<size_t>(cellZ + 1) * terrain.width + cellX + 1]};
            Vec3 normal;
            for (size_t k = 0; k < 4; ++k) {
                const f32 weight = ((k % 2 == 0) ? 1 - tx : tx) * ((k < 2) ? 1 - tz : tz);
                normal.x += weight * corner[k]->x;
                normal.y += weight * corner[k]->y;
                normal.z += weight * corner[k]->z;
            }

            Rgb colour{};
            const u32 key = paintKey(*cells[0]);
            const bool uniform = key == paintKey(*cells[1]) && key == paintKey(*cells[2]) && key == paintKey(*cells[3]);
            if (uniform) {
                colour = cellColour(*cells[0], worldX, worldY, worldZ, normal, atlas, sides);
            } else {
                for (size_t k = 0; k < 4; ++k) {
                    const f32 weight = ((k % 2 == 0) ? 1 - tx : tx) * ((k < 2) ? 1 - tz : tz);
                    if (weight <= 0) {
                        continue;
                    }
                    const Rgb part = cellColour(*cells[k], worldX, worldY, worldZ, normal, atlas, sides);
                    for (size_t c = 0; c < colour.size(); ++c) {
                        colour[c] += weight * part[c];
                    }
                }
            }

            const size_t offset = (static_cast<size_t>(row) * size + column) * 4;
            for (size_t c = 0; c < colour.size(); ++c) {
                level.data[offset + c] = static_cast<u8>(linearToSrgb(colour[c]) * 255.0f + 0.5f);
            }
            // the alpha of the atlas is a specular mask, not coverage, so the
            // bake is opaque throughout
            level.data[offset + 3] = 255;
        }
    }
    baked.levels.push_back(std::move(level));
    return baked;
}

namespace {

/// The entity CSV beside a scene, its pieces at the stage the scene went out at.
std::string csvOf(const map::Map& map, const map::TemplateIndex& templates, const MapGltfScene& built)
{
    return buildEntityCsv(
        EntityReport{map, templates, &built.stage, built.structureState, built.helperBoxes, &built.leftOut});
}

/// The node of the layer the entities of a group hang under, made with the
/// first of them that goes out.
int layerNode(GltfScene& scene, int& groupNode, const std::string& name)
{
    if (groupNode < 0) {
        GltfInstance layer;
        layer.name = name;
        groupNode = static_cast<int>(scene.instances.size());
        scene.instances.push_back(std::move(layer));
    }
    return groupNode;
}

/// The model an entity goes out with: the one the report names (drawnModel,
/// the stand-in with the helper boxes kept); empty without a template.
std::string exportedModel(const EntityReport& report, const map::Entity& entity, const map::ObjectTemplate* tpl)
{
    return tpl != nullptr ? report.drawnModel(entity, *tpl) : std::string();
}

/// The entity report of a scene: the stage, the structure state and the
/// helper boxes it goes out with, the models of helper boxes alone it leaves out.
EntityReport reportOf(const MapGltfScene& built, const map::Map& map, const map::TemplateIndex& templates)
{
    return EntityReport{map, templates, &built.stage, built.structureState, built.helperBoxes, &built.leftOut};
}

/// The reader of the models of `map`, its environment pack named.
ModelReader readerOf(const map::Map& map, const map::TemplateIndex& templates, const ExportContext& context,
                     bool helperBoxes)
{
    ModelReader reader{templates, context, {}, {}, {}, helperBoxes};
    if (const auto found = templates.packFiles().find(map.environmentPackId()); found != templates.packFiles().end()) {
        reader.environmentPack = found->second;
    }
    return reader;
}

/// The models of helper boxes alone the entities of `map` are drawn with,
/// left out of the scene while the helper boxes are hidden (helperBoxModels,
/// the meshes of other packs through the chunk index of the context).
void leaveOutHelperBoxModels(const ModelReader& reader, const map::Map& map, MapGltfScene& built)
{
    if (reader.helperBoxes) {
        return;
    }
    project::PackCache own;
    project::PackCache& packs = reader.context.packs != nullptr ? *reader.context.packs : own;
    std::unique_ptr<project::InstallationPacks> source;
    if (const project::ChunkIndex* index = reader.context.chunkIndex(); index != nullptr) {
        source = std::make_unique<project::InstallationPacks>(*index, packs);
    }
    const PackOpen open = [&reader](const std::filesystem::path& file) { return reader.context.openPack(file); };
    built.leftOut = helperBoxModels(reportOf(built, map, reader.templates), open, source.get());
}

/// The structure state and the states ExportOptions::mapStage gives the
/// pieces, both named in the extras of the scene; a script the map lacks, or
/// one that is no stage, fails the map.
Status applyStage(const map::Map& map, const ExportOptions& options, MapGltfScene& built)
{
    built.structureState = options.mapStructureState;
    built.helperBoxes = options.helperBoxes;
    built.scene.extras.set("structureState", built.structureState);
    if (options.mapStage.empty()) {
        return Status::success();
    }
    Result<map::StageStates> stage = map::stageStates(map, options.mapStage, options.mapInts);
    if (!stage) {
        return Status(stage.error());
    }
    built.stage = std::move(*stage);
    json::Value scripts = json::Value::array();
    for (const std::string& script : built.stage.scripts) {
        scripts.push(script);
    }
    built.scene.extras.set("stage", std::move(scripts));
    if (!options.mapInts.empty()) {
        json::Value ints = json::Value::object();
        for (const auto& [name, value] : options.mapInts) {
            ints.set(name, value);
        }
        built.scene.extras.set("metaInts", std::move(ints));
    }
    return Status::success();
}

} // namespace

Result<MapGltfScene> buildMapGltfScene(const map::Map& map, const map::TemplateIndex& templates,
                                       const ExportContext& context, const ExportOptions& options,
                                       std::vector<std::string>& warnings, const ProgressCallback& progress,
                                       const CancelToken* cancel)
{
    MapGltfScene built;
    built.scene.name = map.displayName.empty() ? map.mapId : map.displayName;
    built.scene.extras = json::Value::object();
    if (Status staged = applyStage(map, options, built); !staged) {
        return staged.error();
    }

    // the landscape first: one mesh, its own material, and the albedo baked
    // with the arithmetic of the terrain shader
    if (progress) {
        progress({0.05f, "the landscape"});
    }
    geometry::Mesh terrain = buildTerrainMesh(map.terrain);
    if (terrain.vertices.empty()) {
        warnings.push_back("the map carries no usable height grid, so the scene holds no landscape");
    } else {
        Result<TerrainPaint> paint = readTerrainPaint(map, templates, context);
        if (paint) {
            built.paint = std::move(*paint);
        } else {
            warnings.push_back("no terrain paint: " + paint.error().message);
        }
        GltfMaterial material;
        material.name = built.paint.ready ? built.paint.set.name : "terrain";
        if (material.name.empty()) {
            material.name = "terrain";
        }
        // a height field is closed from above and the winding says so
        material.doubleSided = false;
        if (options.mapTerrainTexture > 0 && built.paint.ready) {
            Result<image::Image> albedo =
                bakeTerrainAlbedo(map.terrain, built.paint, options.mapTerrainTexture, progress, cancel);
            if (albedo) {
                built.terrainAlbedo = std::make_shared<const image::Image>(std::move(*albedo));
                GltfTexture texture;
                texture.name = "terrain";
                texture.image = built.terrainAlbedo;
                // built for this document rather than read from a record, so
                // a picture of an earlier run with another size is replaced
                texture.derived = true;
                built.scene.textures.push_back(std::move(texture));
                material.baseColorTexture = static_cast<int>(built.scene.textures.size()) - 1;
            } else if (albedo.error().message == kCancelledMessage) {
                return albedo.error();
            } else {
                warnings.push_back("no terrain picture: " + albedo.error().message);
            }
        } else if (options.mapTerrainTexture > 0 && !built.paint.ready) {
            warnings.push_back("the landscape goes out without a colour map");
        }
        built.scene.materials.push_back(std::move(material));
        GltfPart part;
        part.name = "terrain";
        part.material = static_cast<int>(built.scene.materials.size()) - 1;
        built.counts.terrainVertices = terrain.vertices.size();
        built.counts.terrainTriangles = terrain.indices.size() / 3;
        part.mesh = std::move(terrain);
        built.scene.parts.push_back(std::move(part));
    }
    if (cancel != nullptr && cancel->cancelled()) {
        return Error(kCancelledMessage);
    }

    ModelReader reader = readerOf(map, templates, context, options.helperBoxes);
    leaveOutHelperBoxModels(reader, map, built);

    size_t total = 0;
    for (const map::EntityGroup& group : map.groups) {
        total += group.entities.size();
    }
    size_t done = 0;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        // one node per group of the file, so that the layers of the map stay
        // apart in a viewer the way the panels of the application keep them
        int groupNode = -1;
        for (size_t e = 0; e < group.entities.size(); ++e) {
            if (cancel != nullptr && cancel->cancelled()) {
                return Error(kCancelledMessage);
            }
            ++done;
            if (progress && (done % 256 == 0 || done == total)) {
                progress({0.35f + 0.45f * static_cast<f32>(done) / static_cast<f32>(std::max<size_t>(total, 1)),
                          "the objects"});
            }
            const map::Entity& entity = group.entities[e];
            ++built.counts.entities;
            MapEntityPlacement placement;
            placement.group = static_cast<u32>(g);
            placement.entity = static_cast<u32>(e);

            const map::ObjectTemplate* tpl =
                entity.templateId != map::kNoTemplateId ? templates.find(entity.templateId) : nullptr;
            // a structure piece goes out with the model of the state the stage
            // gives it, else of the exported state
            const std::string chunk = exportedModel(reportOf(built, map, templates), entity, tpl);
            if (entity.templateId == map::kNoTemplateId) {
                ++built.counts.noTemplateId;
            } else if (tpl == nullptr) {
                ++built.counts.unresolvedTemplate;
            } else if (chunk.empty()) {
                ++built.counts.templateWithoutModel;
            }
            if (tpl != nullptr) {
                placement.modelChunk = chunk;
                placement.scale = map::instanceScale(*tpl, entity);
                placement.editorHelper = map::isEditorHelperModel(chunk);
            }
            if (!entity.hasTransform) {
                placement.kind = map::EntityPlacement::Skipped;
                ++built.counts.skipped;
                built.placements.push_back(std::move(placement));
                continue;
            }

            const ModelEntry* model = modelEntry(reader, chunk, built, warnings);
            const int modelGroup = model != nullptr ? model->group : -1;
            placement.kind = map::placementOf(entity, tpl, modelGroup >= 0);
            if (placement.kind == map::EntityPlacement::Model) {
                GltfInstance instance;
                instance.name = entityNodeName(entity, tpl);
                instance.transform = map::instanceMatrix(entity, placement.scale);
                instance.group = modelGroup;
                instance.parent = layerNode(built.scene, groupNode, group.name);
                placement.node = instance.name;
                built.scene.instances.push_back(std::move(instance));
                ++built.counts.placed;
                built.counts.editorHelpers += placement.editorHelper ? 1 : 0;
                built.counts.instanceTriangles += model->triangles;
                built.counts.fromEnvironmentPack += model->fromEnvironmentPack ? 1 : 0;
            } else {
                ++built.counts.markers;
                if (options.mapEmptyNodes) {
                    GltfInstance marker;
                    marker.name = entityNodeName(entity, tpl);
                    marker.transform = map::instanceMatrix(entity, placement.scale);
                    marker.parent = layerNode(built.scene, groupNode, group.name);
                    placement.node = marker.name;
                    built.scene.instances.push_back(std::move(marker));
                    ++built.counts.emptyNodes;
                }
            }
            built.placements.push_back(std::move(placement));
        }
    }
    return built;
}

json::Value terrainToJson(const map::Terrain& terrain, const TerrainPaint& paint, u32 bakeSize,
                          const std::string& albedo, const std::string& cells, const std::string& cover)
{
    json::Value grid = json::Value::object();
    grid.set("width", terrain.width);
    grid.set("height", terrain.height);
    grid.set("cellSize", 1.0f);
    grid.set("heightStep", 1.0f / 32.0f);

    json::Value cellsJson = json::Value::object();
    cellsJson.set("file", cells);
    cellsJson.set("channels", json::Value(json::Value::Array{"paletteIndex", "flags", "sideWeights", "coverVariant"}));
    cellsJson.set("layout", "one texel per cell, row major from z = 0, raw byte values");
    cellsJson.set("groundFlag", 2);

    json::Value paintJson = json::Value::object();
    paintJson.set("tileSpan", map::kTerrainTileSpan);
    paintJson.set("sideSpan", map::kTerrainSideSpan);
    paintJson.set("tileInset", kTileInset);
    paintJson.set("atlasTilesPerSide", map::kAtlasTilesPerSide);
    paintJson.set("rule", "a cell whose flags carry bit 1 takes the atlas tile of its palette index, repeating "
                          "every tileSpan units over the world x and z; a cell without the bit is a cliff face and "
                          "takes the side map of its largest 2 bit weight, laid along the horizontal tangent of the "
                          "surface normal and down the world height every sideSpan units; the four cells around a "
                          "point are blended bilinearly, in linear light");

    json::Value set = json::Value::object();
    if (paint.ready) {
        set.set("name", paint.set.name);
        set.set("chunk", paint.set.chunk);
        set.set("pack", paint.pack);
        json::Value atlas = json::Value::object();
        atlas.set("chunk", paint.set.atlasColour.chunk);
        atlas.set("file", paint.set.atlasColour.name);
        atlas.set("width", paint.atlas.width);
        atlas.set("height", paint.atlas.height);
        set.set("atlas", std::move(atlas));
        json::Value sides = json::Value::array();
        for (size_t i = 0; i < paint.sides.size(); ++i) {
            json::Value side = json::Value::object();
            side.set("slot", "B" + std::to_string(i + 1));
            side.set("chunk", paint.sideChunks[i]);
            side.set("file", paint.set.sideColour[i].name);
            side.set("resolved", !paint.sides[i].empty());
            sides.push(std::move(side));
        }
        set.set("sides", std::move(sides));
        json::Value palette = json::Value::array();
        for (size_t i = 0; i < paint.set.entries.size(); ++i) {
            const map::TerrainPaletteEntry& entry = paint.set.entries[i];
            json::Value row = json::Value::object();
            row.set("row", i);
            row.set("name", entry.name);
            row.set("tile", entry.tile);
            row.set("cover", entry.hasCover);
            palette.push(std::move(row));
        }
        set.set("palette", std::move(palette));
        set.set("soil", paint.set.soil.name);
        set.set("minimap", paint.set.minimap);
    }

    json::Value bake = json::Value::object();
    bake.set("size", bakeSize);
    bake.set("file", albedo);
    bake.set("note", bakeSize > 0 ? "the paint of the cells baked into one picture: glTF holds no per cell atlas "
                                    "with side weights, so the material of the landscape carries this instead. The "
                                    "cell data above is what the paint was built from and what a material of your "
                                    "own would read"
                                  : "no bake: the material of the landscape carries no colour map, and the cell "
                                    "data above is everything the paint would be built from");

    json::Value out = json::Value::object();
    out.set("grid", std::move(grid));
    out.set("cells", std::move(cellsJson));
    if (!cover.empty()) {
        json::Value mask = json::Value::object();
        mask.set("file", cover);
        mask.set("width", terrain.width * 2);
        mask.set("height", terrain.height * 2);
        mask.set("note", "item 37 of the terrain block, one bit per sample and four samples per cell. Not a "
                         "visibility mask and not applied to the geometry: it is empty on a map that draws in full "
                         "and covers the meadows of another while avoiding its village and roads. The reading that "
                         "holds is vegetation cover, which is a hypothesis");
        out.set("coverMask", std::move(mask));
    }
    out.set("textureSet", std::move(set));
    out.set("paint", std::move(paintJson));
    out.set("bake", std::move(bake));
    return out;
}

json::Value mapSceneToJson(const map::Map& map, const map::TemplateIndex& templates, const MapGltfScene& built,
                           const ExportContext& context)
{
    json::Value out = json::Value::object();
    out.set("file", file::toUtf8(map.path.filename()));
    out.set("mapId", map.mapId);
    out.set("displayName", map.displayName);

    json::Value grid = json::Value::object();
    grid.set("width", map.terrain.width);
    grid.set("height", map.terrain.height);
    f32 lowest = 0;
    f32 highest = 0;
    if (!map.terrain.cells.empty()) {
        lowest = std::numeric_limits<f32>::max();
        highest = std::numeric_limits<f32>::lowest();
        for (const map::TerrainCell& cell : map.terrain.cells) {
            lowest = std::min(lowest, cell.height());
            highest = std::max(highest, cell.height());
        }
    }
    grid.set("minHeight", lowest);
    grid.set("maxHeight", highest);
    out.set("grid", std::move(grid));

    json::Value counts = json::Value::object();
    counts.set("entities", built.counts.entities);
    counts.set("placed", built.counts.placed);
    counts.set("markers", built.counts.markers);
    counts.set("skipped", built.counts.skipped);
    counts.set("emptyNodes", built.counts.emptyNodes);
    counts.set("models", built.counts.models);
    counts.set("noTemplateId", built.counts.noTemplateId);
    counts.set("unresolvedTemplate", built.counts.unresolvedTemplate);
    counts.set("templateWithoutModel", built.counts.templateWithoutModel);
    counts.set("modelMissing", built.counts.modelMissing);
    counts.set("modelFailed", built.counts.modelFailed);
    counts.set("editorHelpers", built.counts.editorHelpers);
    counts.set("fromEnvironmentPack", built.counts.fromEnvironmentPack);
    counts.set("terrainVertices", built.counts.terrainVertices);
    counts.set("terrainTriangles", built.counts.terrainTriangles);
    counts.set("modelTriangles", built.counts.modelTriangles);
    counts.set("instanceTriangles", built.counts.instanceTriangles);
    out.set("counts", std::move(counts));

    // the lighting of the map as the preset record stores it. The scene
    // carries no lights: a document has no place for the fog and the doubled
    // gamma the fixed pipeline of the game shaded with
    json::Value environment = json::Value::object();
    const u32 startId = map.activeEnvironmentId != 0 ? map.activeEnvironmentId : map.environmentId;
    environment.set("id", startId);
    environment.set("name", map.activeEnvironmentName.empty() ? map.environmentName : map.activeEnvironmentName);
    environment.set("editorId", map.environmentId);
    bool resolved = false;
    for (const std::filesystem::path& file : map::packsForGlobalId(map, templates, startId)) {
        const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(file);
        if (!pack) {
            continue;
        }
        Result<map::EnvironmentPreset> preset = map::findEnvironmentPreset(**pack, startId);
        if (!preset) {
            continue;
        }
        resolved = true;
        environment.set("record", preset->name);
        json::Value light0 = json::Value::object();
        light0.set("colour", vec3Json(preset->light0Colour));
        light0.set("direction", vec3Json(preset->light0Dir));
        json::Value light1 = json::Value::object();
        light1.set("colour", vec3Json(preset->light1Colour));
        light1.set("direction", vec3Json(preset->light1Dir));
        environment.set("light0", std::move(light0));
        environment.set("light1", std::move(light1));
        environment.set("ambient", vec3Json(preset->ambient));
        json::Value fog = json::Value::object();
        fog.set("enabled", preset->hasFog());
        fog.set("colour", vec3Json(preset->fogColour));
        fog.set("start", preset->fogStart);
        fog.set("end", preset->fogEnd);
        environment.set("fog", std::move(fog));
        environment.set("note", "colour channels as the record stores them, 0..1. Two directional lights, an "
                                "ambient and a linear fog over the distance from the eye: what the game lights a "
                                "map with, and none of it is written into the scene");
        break;
    }
    environment.set("resolved", resolved);
    out.set("environment", std::move(environment));

    json::Value water = json::Value::object();
    if (map.terrain.hasWaterLevel) {
        water.set("source", "file");
        water.set("level", map.terrain.waterLevel);
        u64 submerged = 0;
        for (const map::TerrainCell& cell : map.terrain.cells) {
            submerged += cell.height() < map.terrain.waterLevel ? 1 : 0;
        }
        water.set("submergedCells", submerged);
        water.set("note", "field 36 of the terrain block, a level over the whole grid. No surface is written into "
                          "the scene");
    } else {
        water.set("source", "inferred");
        json::Value basins = json::Value::array();
        for (const map::WaterBasin& basin : map::waterBasins(map.terrain)) {
            json::Value entry = json::Value::object();
            entry.set("level", basin.level);
            entry.set("cells", basin.cells);
            entry.set("bankShare", basin.bankShare);
            entry.set("drainedCells", basin.drainedCells);
            entry.set("min", json::Value(json::Value::Array{basin.minX, basin.minZ}));
            entry.set("max", json::Value(json::Value::Array{basin.maxX, basin.maxZ}));
            basins.push(std::move(entry));
        }
        water.set("basins", std::move(basins));
        water.set("note", "INFERENCE, not a fact of the format: this map carries no water level (field 36 is "
                          "absent and the height is stored nowhere in the file), so the flat, bank painted bed of "
                          "a pond that does not drain off the grid is taken for its surface. Nothing of it is "
                          "written into the scene");
    }
    out.set("water", std::move(water));

    json::Value camera = json::Value::object();
    camera.set("position", vec3Json(map.cameraPosition));
    camera.set("forward", vec3Json(map.cameraForward));
    camera.set("up", vec3Json(map.cameraUp));
    out.set("startCamera", std::move(camera));

    json::Value cameras = json::Value::array();
    for (const map::MapCamera& entry : map.cameras) {
        json::Value item = json::Value::object();
        item.set("id", entry.id);
        item.set("name", entry.name);
        if (entry.hasTransform) {
            item.set("position", vec3Json(entry.position));
            item.set("forward", vec3Json(entry.forward));
            item.set("up", vec3Json(entry.up));
        }
        cameras.push(std::move(item));
    }
    out.set("cameras", std::move(cameras));

    json::Value spawnGroups = json::Value::array();
    for (const map::SpawnGroup& group : map.spawnGroups) {
        json::Value item = json::Value::object();
        item.set("id", group.id);
        item.set("name", group.name);
        json::Value units = json::Value::array();
        for (const map::SpawnUnit& unit : group.units) {
            units.push(unit.name);
        }
        item.set("units", std::move(units));
        json::Value points = json::Value::array();
        for (const map::SpawnPoint& point : group.points) {
            json::Value at = json::Value::object();
            at.set("entityId", point.entityId);
            at.set("position", vec3Json(point.position));
            points.push(std::move(at));
        }
        item.set("points", std::move(points));
        spawnGroups.push(std::move(item));
    }
    out.set("spawnGroups", std::move(spawnGroups));

    json::Value groups = json::Value::array();
    size_t flat = 0;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        json::Value item = json::Value::object();
        item.set("name", group.name);
        item.set("entityCount", group.entities.size());
        json::Value entities = json::Value::array();
        for (const map::Entity& entity : group.entities) {
            json::Value value = json::Value::object();
            value.set("id", entity.id);
            value.set("templateId", entity.templateId);
            value.set("class", json::Value(json::Value::Array{entity.flag[0], entity.flag[1]}));
            value.set("name", entity.displayName);
            if (entity.hasTransform) {
                value.set("position", vec3Json(entity.position));
                value.set("rotation", json::Value(json::Value::Array{entity.rotation.x, entity.rotation.y,
                                                                     entity.rotation.z, entity.rotation.w}));
            }
            value.set("seed", entity.seed);
            value.set("target", entity.targetId);
            value.set("link", entity.linkId);
            value.set("script", entity.scriptName);
            addResolvedEntityFields(value, entity, reportOf(built, map, templates));
            if (flat < built.placements.size()) {
                const MapEntityPlacement& placement = built.placements[flat];
                value.set("placement", placementName(placement.kind));
                value.set("node", placement.node);
                if (placement.editorHelper) {
                    value.set("editorHelper", true);
                }
            }
            ++flat;
            entities.push(std::move(value));
        }
        item.set("entities", std::move(entities));
        groups.push(std::move(item));
    }
    out.set("groups", std::move(groups));

    json::Value resources = json::Value::array();
    for (const map::ResourceRef& resource : map.resources) {
        json::Value item = json::Value::object();
        item.set("packId", resource.packId);
        item.set("name", resource.name);
        item.set("file", resource.file);
        resources.push(std::move(item));
    }
    out.set("resources", std::move(resources));

    json::Value warnings = json::Value::array();
    for (const std::string& warning : map.warnings) {
        warnings.push(warning);
    }
    out.set("warnings", std::move(warnings));
    return out;
}

bool MapExporter::accepts(AssetKind kind) const
{
    return kind == AssetKind::Map;
}

Result<ExportOutput> MapExporter::run(const AssetRef& asset, const ExportTarget& target, const ExportOptions& options,
                                      const ExportContext& context, const ProgressCallback& progress,
                                      const CancelToken& cancel)
{
    GltfOptions writerOptions;
    if (!sceneFormatOf(str::toLower(options.modelFormat), writerOptions.binary)) {
        return Error("unknown model format: " + options.modelFormat);
    }
    writerOptions.embedTextures = options.embedTextures;
    writerOptions.overwrite = options.overwrite;
    writerOptions.baseName = target.baseName;

    progress({0.01f, "reading the map"});
    const Result<map::Map> loaded = map::loadMap(context.resolve(asset));
    if (!loaded) {
        return loaded.error();
    }
    const Result<std::shared_ptr<const map::TemplateIndex>> templates = context.templateIndex();
    if (!templates) {
        return templates.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }

    ExportOutput output;
    const Result<MapGltfScene> built =
        buildMapGltfScene(*loaded, **templates, context, options, output.warnings, progress, &cancel);
    if (!built) {
        return built.error();
    }

    progress({0.85f, "writing the scene"});
    const Result<GltfOutput> written =
        writeGltf(built->scene, target.file(writerOptions.binary ? "glb" : "gltf"), writerOptions);
    if (!written) {
        return written.error();
    }
    output.written = written->files;
    output.bytes = written->bytes;
    output.warnings.insert(output.warnings.end(), written->warnings.begin(), written->warnings.end());

    const auto write = [&](const std::filesystem::path& file, ByteSpan data) -> Status {
        if (!options.overwrite && std::filesystem::exists(file)) {
            output.warnings.push_back("kept the file already there: " + file::toUtf8(file));
            return Status::success();
        }
        if (!file.parent_path().empty()) {
            if (const Status status = file::ensureDirectory(file.parent_path()); !status) {
                return status;
            }
        }
        if (const Status status = file::writeAll(file, data); !status) {
            return status;
        }
        output.written.push_back(file);
        output.bytes += data.size();
        return Status::success();
    };
    const auto writeText = [&](const std::filesystem::path& file, const std::string& text) {
        return write(file, asBytes(text));
    };
    // a build without the PNG writer says so once and names no file it did
    // not write; the scene itself still goes out
    const bool pictures = image::pngWriterAvailable();
    const auto writePicture = [&](const std::filesystem::path& file, const image::Image& picture) -> Status {
        if (picture.empty() || !pictures) {
            return Status::success();
        }
        const image::MipLevel* level = picture.level(0, 0);
        const Result<Bytes> rgba = image::toRgba8(picture, 0, 0);
        if (level == nullptr || !rgba) {
            return Error("the picture holds no base level");
        }
        const Result<Bytes> png = image::encodePng(level->width, level->height, ByteSpan(*rgba));
        if (!png) {
            return png.error();
        }
        return write(file, ByteSpan(*png));
    };

    progress({0.92f, "writing the report"});
    const std::filesystem::path cellsFile = target.file("terrain_cells.png");
    const std::filesystem::path coverFile = target.file("terrain_cover.png");
    const image::Image cells = terrainCellPlane(loaded->terrain);
    if (const Status status = writePicture(cellsFile, cells); !status) {
        output.warnings.push_back("no cell data: " + status.error().message);
    }
    const image::Image cover = terrainCoverMask(loaded->terrain);
    if (const Status status = writePicture(coverFile, cover); !status) {
        output.warnings.push_back("no cover mask: " + status.error().message);
    }

    // named the way the writer names a picture of its own: the stem of the
    // document and the name of the texture
    const std::string albedoFile =
        built->terrainAlbedo ? file::safeFileName(target.baseName + "_terrain") + ".png" : std::string();
    const json::Value terrain =
        terrainToJson(loaded->terrain, built->paint, built->terrainAlbedo ? options.mapTerrainTexture : 0, albedoFile,
                      cells.empty() || !pictures ? std::string() : file::toUtf8(cellsFile.filename()),
                      cover.empty() || !pictures ? std::string() : file::toUtf8(coverFile.filename()));
    if (const Status status = writeText(target.file("terrain.json"), json::stringify(terrain, true)); !status) {
        return status.error();
    }
    if (const Status status = writeText(target.file("entities.csv"), csvOf(*loaded, **templates, *built)); !status) {
        return status.error();
    }
    const json::Value report = mapSceneToJson(*loaded, **templates, *built, context);
    if (const Status status = writeText(target.file("map.json"), json::stringify(report, true)); !status) {
        return status.error();
    }
    return output;
}

} // namespace th::exporter
