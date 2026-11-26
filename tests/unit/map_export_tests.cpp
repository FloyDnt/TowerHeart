// The map exporter (10.6): the landscape as a mesh, the paint of its cells
// baked on the CPU, and the entities of a map as nodes over the models they
// draw. Written documents come back through gltf_reader, which knows nothing
// of the writer. The renderer is linked on purpose rather than by accident:
// the numbers this exporter has to agree with - the instance matrix, the
// triangles of the landscape, the models a map places - are the ones the
// viewport draws with, and a test that recomputed them would only check the
// exporter against itself. The [game] cases run over the installation and are
// skipped unless TH_GAME_ROOT is set; the [.sweep] one exports every map
// there is and is left out of a plain run.

#include "geometry_builders.hpp"
#include "gltf_reader.hpp"
#include "map_fixture.hpp"
#include "mini_pack.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/export/export_job.hpp>
#include <th/export/map_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/model_exporter.hpp>
#include <th/map/placement.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using namespace th::exporter;
using Catch::Approx;

namespace {

const ProgressCallback kQuiet = [](const JobProgress&) {};

/// A grid of `width` by `height` cells, every one of them ground (flags bit 1)
/// on palette tile 0 at height zero.
map::Terrain flatTerrain(u32 width, u32 height)
{
    map::Terrain terrain;
    terrain.width = width;
    terrain.height = height;
    terrain.cells.resize(static_cast<size_t>(width) * height);
    for (map::TerrainCell& cell : terrain.cells) {
        cell.flags = 0x2;
    }
    return terrain;
}

map::TerrainCell& cellAt(map::Terrain& terrain, u32 x, u32 z)
{
    return terrain.cells[static_cast<size_t>(z) * terrain.width + x];
}

/// A picture of one flat colour, `side` texels square.
image::Image flatPicture(u32 side, u8 red, u8 green, u8 blue)
{
    image::Image picture;
    picture.format = image::PixelFormat::Rgba8;
    picture.width = side;
    picture.height = side;
    image::MipLevel level;
    level.width = side;
    level.height = side;
    level.data.resize(static_cast<size_t>(side) * side * 4);
    for (size_t i = 0; i < level.data.size(); i += 4) {
        level.data[i] = red;
        level.data[i + 1] = green;
        level.data[i + 2] = blue;
        level.data[i + 3] = 255;
    }
    picture.levels.push_back(std::move(level));
    return picture;
}

/// Side of one tile of the synthetic atlas. Wide enough that a sample inside
/// a tile reads that tile alone: the inset of the shader is a fraction of the
/// tile, so a tile of a handful of texels would bleed into its neighbours and
/// no expected pixel could be written down.
constexpr u32 kTestTile = 32;

/// Colours of the sixteen tiles of the synthetic atlas, tile i being
/// (16 * i, 255 - 16 * i, i * i): sixteen colours no two of which agree on a
/// channel, so a mixed up tile index cannot pass unnoticed.
std::array<u8, 3> tileColour(u32 tile)
{
    return {static_cast<u8>(16 * tile), static_cast<u8>(255 - 16 * tile), static_cast<u8>(tile * tile)};
}

/// The 4 x 4 sheet of flat tiles, laid out the way a texture set lays it out:
/// tile i at column i % 4, row i / 4.
image::Image tileAtlas()
{
    const u32 side = kTestTile * map::kAtlasTilesPerSide;
    image::Image atlas;
    atlas.format = image::PixelFormat::Rgba8;
    atlas.width = side;
    atlas.height = side;
    image::MipLevel level;
    level.width = side;
    level.height = side;
    level.data.resize(static_cast<size_t>(side) * side * 4, 255);
    for (u32 y = 0; y < side; ++y) {
        for (u32 x = 0; x < side; ++x) {
            const u32 tile = (y / kTestTile) * map::kAtlasTilesPerSide + x / kTestTile;
            const std::array<u8, 3> colour = tileColour(tile);
            const size_t offset = (static_cast<size_t>(y) * side + x) * 4;
            level.data[offset] = colour[0];
            level.data[offset + 1] = colour[1];
            level.data[offset + 2] = colour[2];
        }
    }
    atlas.levels.push_back(std::move(level));
    return atlas;
}

f32 srgbToLinear(f32 value)
{
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

f32 linearToSrgb(f32 value)
{
    return value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
}

/// One channel of four cell colours blended bilinearly in linear light and
/// encoded back, which is the rule the bake follows.
u8 blended(f32 c00, f32 c10, f32 c01, f32 c11, f32 tx, f32 tz)
{
    const f32 low = srgbToLinear(c00 / 255.0f) * (1 - tx) + srgbToLinear(c10 / 255.0f) * tx;
    const f32 high = srgbToLinear(c01 / 255.0f) * (1 - tx) + srgbToLinear(c11 / 255.0f) * tx;
    return static_cast<u8>(linearToSrgb(low * (1 - tz) + high * tz) * 255.0f + 0.5f);
}

std::array<u8, 4> pixelOf(const image::Image& picture, u32 x, u32 y)
{
    const image::MipLevel* level = picture.level(0, 0);
    REQUIRE(level != nullptr);
    const size_t offset = (static_cast<size_t>(y) * level->width + x) * 4;
    REQUIRE(offset + 3 < level->data.size());
    return {level->data[offset], level->data[offset + 1], level->data[offset + 2], level->data[offset + 3]};
}

/// The scene of one hand written map written to a document and read back.
thtest::GltfDocument writeAndRead(const GltfScene& scene, const std::filesystem::path& directory,
                                  const std::string& stem)
{
    GltfOptions options;
    options.baseName = stem;
    const Result<GltfOutput> written = writeGltf(scene, directory / (stem + ".gltf"), options);
    REQUIRE(written);
    return thtest::readGltf(directory / (stem + ".gltf"));
}

// ---------------------------------------------------------------------------
// A whole synthetic installation: one pack carrying a model and a template
// that names it, and one map file placing that template.

Bytes u32Bytes(u32 value)
{
    ByteWriter w;
    w.u32v(value);
    return w.take();
}

Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

Bytes vec3Bytes(f32 x, f32 y, f32 z)
{
    ByteWriter w;
    w.f32v(x);
    w.f32v(y);
    w.f32v(z);
    return w.take();
}

Bytes quatBytes(const Quat& q)
{
    ByteWriter w;
    w.f32v(q.x);
    w.f32v(q.y);
    w.f32v(q.z);
    w.f32v(q.w);
    return w.take();
}

Bytes record(u8 a, u8 b, const ListBuilder& fields)
{
    ByteWriter w;
    w.u8v(a);
    w.u8v(b);
    w.u8v(70);
    w.u8v(0);
    w.bytes(fields.build());
    return w.take();
}

Bytes wrapped(const std::vector<Bytes>& records)
{
    ListBuilder inner;
    for (u32 i = 0; i < records.size(); ++i) {
        inner.add(i, records[i]);
    }
    return ListBuilder().add(1, inner.build()).build();
}

/// One entity of a synthetic map: id, template, position and rotation.
struct EntitySpec
{
    u32 id = 0;
    u32 templateId = map::kNoTemplateId;
    u8 family = 70;
    bool hasTransform = true;
    Vec3 position;
    Quat rotation;
    std::string script;
};

Bytes entityRecord(const EntitySpec& spec)
{
    ListBuilder fields;
    fields.add(10, u32Bytes(spec.id));
    fields.add(11, u32Bytes(spec.templateId));
    if (!spec.script.empty()) {
        fields.add(12, std::string_view{spec.script});
    }
    if (spec.hasTransform) {
        fields.add(20, vec3Bytes(spec.position.x, spec.position.y, spec.position.z));
        fields.add(21, quatBytes(spec.rotation));
    }
    return record(32, spec.family, fields);
}

struct GroupSpec
{
    std::string name;
    std::vector<EntitySpec> entities;
};

Bytes groupRecord(const GroupSpec& spec)
{
    std::vector<Bytes> entities;
    for (const EntitySpec& entity : spec.entities) {
        entities.push_back(entityRecord(entity));
    }
    ListBuilder fields;
    fields.add(31, std::string_view{spec.name});
    fields.add(32, wrapped(entities));
    return record(9, 0, fields);
}

/// A map file: the header at the offset the format puts it at, a terrain block
/// carrying `terrain` and the object groups over it.
Bytes mapFileOf(const map::Terrain& terrain, const std::vector<GroupSpec>& groups, u32 textureSetId = 0)
{
    Bytes grid(static_cast<size_t>(terrain.width) * terrain.height * 4, 0);
    for (size_t i = 0; i < terrain.cells.size(); ++i) {
        const map::TerrainCell& cell = terrain.cells[i];
        grid[i * 4 + 0] = static_cast<u8>(cell.rawHeight & 0xFF);
        grid[i * 4 + 1] = static_cast<u8>(((cell.rawHeight >> 8) & 0x0F) | (cell.flags << 4));
        grid[i * 4 + 2] = static_cast<u8>((cell.paletteIndex & 0x0F) | (cell.coverVariant << 4));
        grid[i * 4 + 3] = cell.sideWeights;
    }
    ListBuilder terrainBlock;
    terrainBlock.add(30, u32Bytes(terrain.width));
    terrainBlock.add(31, u32Bytes(terrain.height));
    terrainBlock.add(33, grid);
    if (terrain.hasWaterLevel) {
        terrainBlock.add(36, f32Bytes(terrain.waterLevel));
    }

    std::vector<Bytes> groupRecords;
    for (const GroupSpec& group : groups) {
        groupRecords.push_back(groupRecord(group));
    }

    ListBuilder main;
    main.add(20, terrainBlock.build());
    main.add(21, ListBuilder().add(20, wrapped(groupRecords)).build());
    main.add(22, vec3Bytes(1.0f, 2.0f, 3.0f));
    main.add(23, vec3Bytes(0.0f, 0.0f, 1.0f));
    main.add(24, vec3Bytes(0.0f, 1.0f, 0.0f));
    if (textureSetId != 0) {
        main.add(26, ListBuilder().add(19, u32Bytes(textureSetId)).build());
    }
    main.add(34, std::string_view{"TEST_MAP"});

    ByteWriter w;
    w.bytes(ByteSpan(reinterpret_cast<const u8*>("OMP\0"), 4));
    w.i32v(0x24);
    w.i32v(0);
    w.i32v(20);
    w.u8v(3);
    w.u8v(0);
    w.u8v(70);
    w.u8v(0);
    while (w.buffer().size() < 0x2B) {
        w.u8v(0);
    }
    w.bytes(ListBuilder()
                .add(20, u32Bytes(terrain.width))
                .add(21, u32Bytes(terrain.height))
                .add(30, std::string_view("Test Map"))
                .build());
    w.bytes(main.build());
    return w.take();
}

/// The pack of the synthetic installation: the records of the mini pack (a
/// skinned model with its mesh, material and picture) plus a namespace item
/// holding one template that names the model.
Bytes modelPack(u32 templateId)
{
    ListBuilder records;
    const std::vector<Bytes> assets = {th::test::skinMeshRecord(), th::test::diffuseTextureRecord(),
                                       th::test::materialRecord(th::test::diffuseMaterial()),
                                       th::test::modelRecordBytes(), th::test::clipAnimationRecord()};
    for (size_t i = 0; i < assets.size(); ++i) {
        records.add(static_cast<u32>(i), assets[i]);
    }
    ListBuilder item26;
    item26.addList(1, records);

    ListBuilder fields;
    fields.add(20, std::string_view{"[100]0\\0"});
    fields.add(21, std::string_view{"Statue"});
    fields.add(22, th::test::i32Bytes(static_cast<i32>(templateId)));
    fields.addList(31, th::test::referenceBlock("[TEST]OBJ\\0", "Model"));
    ListBuilder templates;
    templates.add(0, th::test::recordBytes({11, 70, 70, 0}, fields));
    ListBuilder templateWrapper;
    templateWrapper.addList(1, templates);
    ListBuilder space;
    space.add(20, std::string_view{"100"});
    space.addList(21, templateWrapper);

    ListBuilder top;
    top.add(container::packItem::kPackId, th::test::i32Bytes(1));
    top.add(container::packItem::kTitle, std::string_view{"Mini"});
    top.addList(container::packItem::kRecords, item26);
    top.addList(31, space);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(1);
    w.u32v(0);
    w.fixedString("Mini", container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

/// Everything a synthetic export needs: a root with one pack and one map, the
/// catalog over it and the template index of that pack.
struct MiniInstallation
{
    std::filesystem::path root;
    std::unique_ptr<project::Catalog> catalog;
    std::shared_ptr<const map::TemplateIndex> templates;
    AssetRef mapAsset;
};

MiniInstallation makeInstallation(const std::string& name, const map::Terrain& terrain,
                                  const std::vector<GroupSpec>& groups, u32 templateId)
{
    MiniInstallation out;
    out.root = scratchFolder(name);
    std::filesystem::create_directories(out.root / "Resources");
    std::filesystem::create_directories(out.root / "Maps");
    REQUIRE(file::writeAll(out.root / "Resources" / "Mini.prp", ByteSpan(modelPack(templateId))));
    const std::filesystem::path mapFile = out.root / "Maps" / "Test.omp";
    REQUIRE(file::writeAll(mapFile, ByteSpan(mapFileOf(terrain, groups))));

    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{out.root});
    REQUIRE(catalog);
    out.catalog = std::make_unique<project::Catalog>(std::move(*catalog));

    std::vector<ContentFile> packs;
    for (const ContentFile& content : ContentRoot(out.root).scan()) {
        if (content.kind == ContentKind::ResourcePack) {
            packs.push_back(content);
        }
    }
    Result<map::TemplateIndex> index = map::TemplateIndex::build(packs);
    REQUIRE(index);
    out.templates = std::make_shared<const map::TemplateIndex>(std::move(*index));
    out.mapAsset = AssetRef::makeRef(AssetKind::Map, mapFile, {}, "Test", out.root);
    return out;
}

/// The index of the whole installation shared with an export context. The
/// fixture owns it for the run, so the pointer is handed over with a deleter
/// that lets it go.
std::shared_ptr<const map::TemplateIndex> sharedIndex(const map::TemplateIndex* index)
{
    return {index, [](const map::TemplateIndex*) {}};
}

} // namespace

TEST_CASE("the height grid becomes one mesh with the winding of the records", "[map][export]")
{
    map::Terrain terrain = flatTerrain(4, 3);
    const geometry::Mesh mesh = buildTerrainMesh(terrain);

    CHECK(mesh.vertices.size() == 12);       // one per cell, no tiling
    CHECK(mesh.indices.size() == 3 * 2 * 6); // two triangles per quad
    CHECK(mesh.space == geometry::Space::Game);

    SECTION("a flat grid stands upright and is spread over the whole picture")
    {
        for (const geometry::Vertex& vertex : mesh.vertices) {
            CHECK(vertex.normal.x == Approx(0.0f).margin(1e-6));
            CHECK(vertex.normal.y == Approx(1.0f).margin(1e-6));
            CHECK(vertex.normal.z == Approx(0.0f).margin(1e-6));
        }
        CHECK(mesh.vertices.front().uv.x == Approx(0.0f));
        CHECK(mesh.vertices.front().uv.y == Approx(0.0f));
        CHECK(mesh.vertices.back().uv.x == Approx(1.0f));
        CHECK(mesh.vertices.back().uv.y == Approx(1.0f));
        // cell (x, z) sits at (x, height, z), one unit apart on both axes
        CHECK(mesh.vertices[5].position.x == Approx(1.0f));
        CHECK(mesh.vertices[5].position.z == Approx(1.0f));
    }

    SECTION("the vertices carry the stored heights, a thirty-second of a unit each")
    {
        cellAt(terrain, 2, 1).rawHeight = 64; // two units
        const geometry::Mesh raised = buildTerrainMesh(terrain);
        CHECK(raised.vertices[1 * 4 + 2].position.y == Approx(2.0f));
        // the surface leans away from the raised cell: central differences of
        // the neighbours, so the normal of cell (1, 1) points to -x
        const Vec3 normal = raised.vertices[1 * 4 + 1].normal;
        CHECK(normal.x < 0.0f);
        CHECK(normal.z == Approx(0.0f).margin(1e-6));
        CHECK(normal.y > 0.0f);
    }

    SECTION("a grid too small to hold a quad answers with nothing")
    {
        CHECK(buildTerrainMesh(flatTerrain(1, 8)).vertices.empty());
        CHECK(buildTerrainMesh(map::Terrain{}).indices.empty());
    }
}

TEST_CASE("the landscape comes back counter clockwise from the document", "[map][export]")
{
    const std::filesystem::path out = scratchFolder("th_map_export_terrain");
    GltfScene scene;
    scene.name = "terrain only";
    GltfPart part;
    part.name = "terrain";
    part.mesh = buildTerrainMesh(flatTerrain(5, 4));
    scene.parts.push_back(std::move(part));

    const thtest::GltfDocument doc = writeAndRead(scene, out, "terrain");
    INFO(doc.report());
    REQUIRE(doc.valid());
    REQUIRE(doc.meshes.size() == 1);
    const thtest::GltfPrimitive& primitive = doc.meshes[0].primitives[0];
    CHECK(primitive.indices.size() == 4 * 3 * 6);
    CHECK(primitive.hasNormals);
    CHECK(primitive.hasUvs);

    // every triangle of an upward facing surface has to wind counter
    // clockwise seen from above, which is the +y side of its own plane
    size_t upward = 0;
    for (size_t i = 0; i + 2 < primitive.indices.size(); i += 3) {
        const Vec3 a = primitive.positions[primitive.indices[i]];
        const Vec3 b = primitive.positions[primitive.indices[i + 1]];
        const Vec3 c = primitive.positions[primitive.indices[i + 2]];
        const f32 cross = (b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z);
        upward += cross > 0 ? 1 : 0;
    }
    CHECK(upward == primitive.indices.size() / 3);
}

TEST_CASE("the paint of the cells is baked the way the shader picks it", "[map][export]")
{
    TerrainPaint paint;
    paint.ready = true;
    paint.atlas = tileAtlas();

    SECTION("four cells of one tile bake that tile over the whole picture")
    {
        map::Terrain terrain = flatTerrain(2, 2);
        for (map::TerrainCell& cell : terrain.cells) {
            cell.paletteIndex = 6;
        }
        const Result<image::Image> baked = bakeTerrainAlbedo(terrain, paint, 4);
        REQUIRE(baked);
        REQUIRE(baked->width == 4);
        const std::array<u8, 3> colour = tileColour(6);
        for (u32 y = 0; y < 4; ++y) {
            for (u32 x = 0; x < 4; ++x) {
                const std::array<u8, 4> pixel = pixelOf(*baked, x, y);
                INFO("pixel " << x << ", " << y);
                CHECK(pixel[0] == colour[0]);
                CHECK(pixel[1] == colour[1]);
                CHECK(pixel[2] == colour[2]);
                CHECK(pixel[3] == 255); // the alpha of the atlas is a specular mask
            }
        }
    }

    SECTION("four cells of four tiles blend bilinearly in linear light")
    {
        map::Terrain terrain = flatTerrain(2, 2);
        cellAt(terrain, 0, 0).paletteIndex = 0;
        cellAt(terrain, 1, 0).paletteIndex = 5;
        cellAt(terrain, 0, 1).paletteIndex = 10;
        cellAt(terrain, 1, 1).paletteIndex = 15;
        // two texels a side: the sample of a pixel lands a quarter and three
        // quarters of the way between the cells
        const Result<image::Image> baked = bakeTerrainAlbedo(terrain, paint, 2);
        REQUIRE(baked);
        const std::array<u8, 3> c00 = tileColour(0);
        const std::array<u8, 3> c10 = tileColour(5);
        const std::array<u8, 3> c01 = tileColour(10);
        const std::array<u8, 3> c11 = tileColour(15);
        const f32 weights[2] = {0.25f, 0.75f};
        for (u32 y = 0; y < 2; ++y) {
            for (u32 x = 0; x < 2; ++x) {
                const std::array<u8, 4> pixel = pixelOf(*baked, x, y);
                for (size_t channel = 0; channel < 3; ++channel) {
                    INFO("pixel " << x << ", " << y << " channel " << channel);
                    CHECK(pixel[channel] ==
                          blended(c00[channel], c10[channel], c01[channel], c11[channel], weights[x], weights[y]));
                }
            }
        }
    }

    SECTION("a cliff face takes the side map its weights pick")
    {
        map::Terrain terrain = flatTerrain(2, 2);
        for (map::TerrainCell& cell : terrain.cells) {
            cell.flags = 0;          // no ground bit: a cliff face
            cell.sideWeights = 0x0C; // weight three in slot one, which is B2
            cell.paletteIndex = 3;   // the atlas plays no part here
        }
        paint.sides[1] = flatPicture(kTestTile, 200, 100, 50);
        const Result<image::Image> baked = bakeTerrainAlbedo(terrain, paint, 3);
        REQUIRE(baked);
        const std::array<u8, 4> pixel = pixelOf(*baked, 1, 1);
        CHECK(pixel[0] == 200);
        CHECK(pixel[1] == 100);
        CHECK(pixel[2] == 50);

        SECTION("a side the set does not resolve bakes the neutral grey of the renderer")
        {
            paint.sides[1] = image::Image{};
            const Result<image::Image> grey = bakeTerrainAlbedo(terrain, paint, 3);
            REQUIRE(grey);
            const std::array<u8, 4> neutral = pixelOf(*grey, 1, 1);
            const auto expected = static_cast<u8>(linearToSrgb(0.5f) * 255.0f + 0.5f);
            CHECK(neutral[0] == expected);
            CHECK(neutral[1] == expected);
            CHECK(neutral[2] == expected);
        }
    }

    SECTION("a bake nobody can make is refused rather than guessed")
    {
        const map::Terrain terrain = flatTerrain(2, 2);
        CHECK_FALSE(bakeTerrainAlbedo(terrain, paint, 0));
        TerrainPaint without;
        CHECK_FALSE(bakeTerrainAlbedo(terrain, without, 16));
        CHECK_FALSE(bakeTerrainAlbedo(flatTerrain(1, 1), paint, 16));
    }
}

TEST_CASE("the cell data and the cover mask go out as pictures", "[map][export]")
{
    map::Terrain terrain = flatTerrain(4, 4);
    cellAt(terrain, 2, 1).paletteIndex = 9;
    cellAt(terrain, 2, 1).sideWeights = 0x30;
    cellAt(terrain, 2, 1).coverVariant = 1;
    cellAt(terrain, 2, 1).flags = 0;

    const image::Image cells = terrainCellPlane(terrain);
    REQUIRE(cells.width == 4);
    REQUIRE(cells.height == 4);
    const std::array<u8, 4> pixel = pixelOf(cells, 2, 1);
    CHECK(pixel[0] == 9);    // palette index
    CHECK(pixel[1] == 0);    // flags
    CHECK(pixel[2] == 0x30); // side weights
    CHECK(pixel[3] == 1);    // cover variant
    CHECK(pixelOf(cells, 0, 0)[1] == 0x2);

    SECTION("a map without the mask of item 37 writes none")
    {
        CHECK(terrainCoverMask(terrain).empty());
    }

    SECTION("the mask is twice the grid, a set bit white")
    {
        // eight samples per byte from the low bit, 2 * width samples per row
        terrain.coverMask.assign(static_cast<size_t>(terrain.width * 2) * (terrain.height * 2) / 8, 0);
        // a grid of eight samples a side, so one byte holds one row
        terrain.coverMask[0] = 0x81; // samples (0, 0) and (7, 0)
        terrain.coverMask[1] = 0x02; // sample (1, 1)
        const image::Image mask = terrainCoverMask(terrain);
        REQUIRE(mask.width == 8);
        REQUIRE(mask.height == 8);
        CHECK(pixelOf(mask, 0, 0)[0] == 255);
        CHECK(pixelOf(mask, 7, 0)[0] == 255);
        CHECK(pixelOf(mask, 1, 0)[0] == 0);
        CHECK(pixelOf(mask, 1, 1)[0] == 255);
        CHECK(pixelOf(mask, 0, 1)[0] == 0);
    }
}

TEST_CASE("a model is written once and placed by a node per copy", "[map][export]")
{
    const std::filesystem::path out = scratchFolder("th_map_export_instances");
    GltfScene scene;
    scene.name = "two copies";
    GltfPart body;
    body.name = "body";
    body.mesh = buildTerrainMesh(flatTerrain(2, 2));
    scene.parts.push_back(std::move(body));
    GltfPart roof;
    roof.name = "roof";
    roof.mesh = buildTerrainMesh(flatTerrain(3, 2));
    scene.parts.push_back(std::move(roof));
    GltfGroup group;
    group.name = "hut";
    group.parts = {0, 1};
    scene.groups.push_back(std::move(group));

    GltfInstance layer;
    layer.name = "BASE";
    scene.instances.push_back(std::move(layer));
    for (int i = 0; i < 2; ++i) {
        GltfInstance copy;
        copy.name = i == 0 ? "first" : "second";
        copy.transform.at(3, 0) = static_cast<f32>(10 * (i + 1));
        copy.group = 0;
        copy.parent = 0;
        scene.instances.push_back(std::move(copy));
    }

    const thtest::GltfDocument doc = writeAndRead(scene, out, "instances");
    INFO(doc.report());
    REQUIRE(doc.valid());
    // one mesh of two primitives for the group, and no node for either slot
    REQUIRE(doc.meshes.size() == 1);
    CHECK(doc.meshes[0].name == "hut");
    CHECK(doc.meshes[0].primitives.size() == 2);
    CHECK(doc.nodes.size() == 4); // the root, the layer and the two copies

    const int first = doc.findNode("first");
    const int second = doc.findNode("second");
    REQUIRE(first >= 0);
    REQUIRE(second >= 0);
    CHECK(doc.nodes[static_cast<size_t>(first)].mesh == 0);
    CHECK(doc.nodes[static_cast<size_t>(second)].mesh == 0);
    CHECK(doc.nodes[static_cast<size_t>(first)].hasMatrix);
    CHECK(doc.nodes[static_cast<size_t>(first)].matrix[12] == Approx(10.0));
    CHECK(doc.nodes[static_cast<size_t>(second)].matrix[12] == Approx(20.0));

    const int layerNode = doc.findNode("BASE");
    REQUIRE(layerNode >= 0);
    CHECK(doc.nodes[static_cast<size_t>(layerNode)].mesh == -1);
    CHECK(doc.parentOf(first) == layerNode);
    CHECK(doc.parentOf(second) == layerNode);
    CHECK(doc.parentOf(layerNode) == doc.findNode("two copies"));
}

TEST_CASE("the transform of a node is the instance matrix of the renderer", "[map][export]")
{
    const float half = std::sqrt(0.5f);
    std::vector<map::Entity> entities;
    for (const Quat& rotation : {Quat{0, 0, 0, 1}, Quat{0, half, 0, half}, Quat{0.2f, -0.3f, 0.5f, 0.78f}}) {
        map::Entity entity;
        entity.hasTransform = true;
        entity.position = Vec3{12.5f, -3.25f, 40.0f};
        entity.rotation = rotation;
        entities.push_back(entity);
    }

    const std::filesystem::path out = scratchFolder("th_map_export_transform");
    GltfScene scene;
    scene.name = "placed";
    GltfPart part;
    part.name = "prop";
    part.mesh = buildTerrainMesh(flatTerrain(2, 2));
    scene.parts.push_back(std::move(part));
    GltfGroup group;
    group.name = "prop";
    group.parts = {0};
    scene.groups.push_back(std::move(group));

    const f32 scales[] = {1.0f, 2.0f, 0.75f};
    for (size_t i = 0; i < entities.size(); ++i) {
        GltfInstance instance;
        instance.name = "copy " + std::to_string(i);
        instance.transform = map::instanceMatrix(entities[i], scales[i]);
        instance.group = 0;
        scene.instances.push_back(std::move(instance));
    }

    const thtest::GltfDocument doc = writeAndRead(scene, out, "placed");
    INFO(doc.report());
    REQUIRE(doc.valid());
    for (size_t i = 0; i < entities.size(); ++i) {
        // the matrix the viewport hands the GPU, column vectors and all: the
        // document holds the same sixteen numbers in the same order, because
        // glm stores its columns the way glTF stores them
        const glm::mat4 drawn = render::instanceTransform(entities[i], scales[i]);
        const int node = doc.findNode("copy " + std::to_string(i));
        REQUIRE(node >= 0);
        const thtest::GltfNode& written = doc.nodes[static_cast<size_t>(node)];
        REQUIRE(written.hasMatrix);
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                INFO("copy " << i << " element " << row << ", " << column);
                CHECK(written.matrix[static_cast<size_t>(column * 4 + row)] ==
                      Approx(static_cast<double>(drawn[column][row])).margin(1e-6));
            }
        }
    }
}

TEST_CASE("a synthetic map goes out as its landscape and its objects", "[map][export]")
{
    constexpr u32 kTemplate = 4194404; // pack 1, index 100
    map::Terrain terrain = flatTerrain(8, 8);
    cellAt(terrain, 4, 4).rawHeight = 96;

    GroupSpec base;
    base.name = "BASE";
    EntitySpec statue;
    statue.id = 10;
    statue.templateId = kTemplate;
    statue.position = Vec3{2.0f, 0.0f, 3.0f};
    statue.script = "c_statue";
    base.entities.push_back(statue);
    statue.id = 11;
    statue.script.clear();
    statue.position = Vec3{5.0f, 1.0f, 6.0f};
    base.entities.push_back(statue);
    EntitySpec marker; // a position but no template: nothing to draw
    marker.id = 12;
    marker.family = 64;
    marker.position = Vec3{1.0f, 0.0f, 1.0f};
    marker.script = "spawn_point";
    base.entities.push_back(marker);
    EntitySpec logic; // no position at all
    logic.id = 13;
    logic.family = 0;
    logic.hasTransform = false;
    base.entities.push_back(logic);

    GroupSpec layer;
    layer.name = "CS1_ON";
    EntitySpec extra;
    extra.id = 14;
    extra.templateId = kTemplate;
    extra.position = Vec3{7.0f, 0.0f, 7.0f};
    layer.entities.push_back(extra);

    const MiniInstallation mini = makeInstallation("th_map_export_mini", terrain, {base, layer}, kTemplate);
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = mini.root;
    context.packs = &packs;
    context.catalog = mini.catalog.get();
    context.templates = mini.templates;

    const Result<map::Map> parsed = map::loadMap(mini.root / "Maps" / "Test.omp");
    REQUIRE(parsed);
    REQUIRE(parsed->entityCount() == 5);

    ExportOptions options;
    std::vector<std::string> warnings;
    const Result<MapGltfScene> built = buildMapGltfScene(*parsed, *mini.templates, context, options, warnings);
    REQUIRE(built);
    CHECK(built->counts.entities == 5);
    CHECK(built->counts.placed == 3);
    CHECK(built->counts.markers == 1);
    CHECK(built->counts.skipped == 1);
    CHECK(built->counts.models == 1);
    CHECK(built->counts.emptyNodes == 0);
    CHECK(built->counts.terrainTriangles == 7 * 7 * 2);
    // the model of the mini pack rides a skeleton and goes out posed: no
    // skin, no bone nodes, no clips
    CHECK(built->scene.skeleton.bones.empty());
    CHECK(built->scene.animations.empty());
    CHECK(built->scene.groups.size() == 1);
    // the map names no texture set, so the landscape keeps a bare material
    CHECK(built->terrainAlbedo == nullptr);
    CHECK(std::any_of(warnings.begin(), warnings.end(),
                      [](const std::string& warning) { return warning.find("terrain paint") != std::string::npos; }));

    SECTION("the whole run writes the scene, the report and the entity table")
    {
        const std::filesystem::path out = scratchFolder("th_map_export_mini_out");
        ExporterRegistry registry;
        registry.add(std::make_unique<MapExporter>());
        ExportRequest request;
        request.assets = {mini.mapAsset};
        request.options.outputDir = out;
        const Result<ExportReport> report = exportAssets(request, registry, context, kQuiet);
        REQUIRE(report);
        REQUIRE(report->totals.ok == 1);

        const std::filesystem::path directory = out / "Maps" / "map";
        const thtest::GltfDocument doc = thtest::readGltf(directory / "Test.gltf");
        INFO(doc.report());
        REQUIRE(doc.valid());
        // the landscape, the model and one node per copy under its layer
        CHECK(doc.meshes.size() == 2);
        size_t withMesh = 0;
        for (const thtest::GltfNode& node : doc.nodes) {
            withMesh += node.mesh >= 0 ? 1 : 0;
        }
        CHECK(withMesh == 4);
        CHECK(doc.findNode("terrain") >= 0);
        CHECK(doc.findNode("c_statue") >= 0);
        CHECK(doc.findNode("BASE") >= 0);
        CHECK(doc.findNode("CS1_ON") >= 0);
        CHECK(doc.findNode("spawn_point") < 0); // no empty nodes without the option

        for (const char* name : {"Test.terrain.json", "Test.entities.csv", "Test.map.json", "Test.terrain_cells.png"}) {
            INFO(name);
            CHECK(std::filesystem::exists(directory / name));
        }
        const Result<Bytes> csv = file::readAll(directory / "Test.entities.csv");
        REQUIRE(csv);
        const std::string text(asText(*csv));
        CHECK(text == buildEntityCsv(EntityReport{*parsed, *mini.templates}));

        const Result<Bytes> json = file::readAll(directory / "Test.map.json");
        REQUIRE(json);
        const Result<json::Value> report2 = json::parse(asText(*json));
        REQUIRE(report2);
        CHECK(report2->get("counts").get("placed").asInt() == 3);
        CHECK(report2->get("water").get("source").asString() == "inferred");
        CHECK(report2->get("groups").asArray().size() == 2);
    }

    SECTION("an entity that draws nothing keeps a node when it is asked for")
    {
        options.mapEmptyNodes = true;
        std::vector<std::string> more;
        const Result<MapGltfScene> nodes = buildMapGltfScene(*parsed, *mini.templates, context, options, more);
        REQUIRE(nodes);
        CHECK(nodes->counts.emptyNodes == 1);
        const std::filesystem::path out = scratchFolder("th_map_export_mini_nodes");
        const thtest::GltfDocument doc = writeAndRead(nodes->scene, out, "Test");
        INFO(doc.report());
        REQUIRE(doc.valid());
        const int spawn = doc.findNode("spawn_point");
        REQUIRE(spawn >= 0);
        CHECK(doc.nodes[static_cast<size_t>(spawn)].mesh == -1);
        CHECK(doc.nodes[static_cast<size_t>(spawn)].matrix[12] == Approx(1.0));
    }

    SECTION("the landscape carries a baked picture when a texture set answers")
    {
        // the synthetic pack holds no texture set, so the bake is checked
        // against a paint handed over directly
        TerrainPaint paint;
        paint.ready = true;
        paint.atlas = tileAtlas();
        const Result<image::Image> baked = bakeTerrainAlbedo(parsed->terrain, paint, 64);
        REQUIRE(baked);
        CHECK(baked->width == 64);
        CHECK(baked->height == 64);
    }
}

TEST_CASE("SlaveCamp goes out as a scene a reader takes", "[map][export][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const map::TemplateIndex* index = th::test::TemplateFixture::instance().index();
    if (index == nullptr) {
        SKIP(th::test::TemplateFixture::instance().failure());
    }
    const std::filesystem::path file = th::test::mapFile(root, "domain_01\\Sub 01 - Slave Camp", "SlaveCamp.omp");
    const Result<map::Map> parsed = map::loadMap(file);
    REQUIRE(parsed);

    std::unique_ptr<th::test::Installation> installation = th::test::openInstallation(root);
    REQUIRE(installation);
    ExportContext context;
    context.gameRoot = root;
    context.packs = &installation->packs;
    context.catalog = installation->catalog.get();
    context.templates = sharedIndex(index);

    ExportOptions options;
    options.mapTerrainTexture = 1024; // a full bake is checked by the sweep
    std::vector<std::string> warnings;
    const auto started = std::chrono::steady_clock::now();
    const Result<MapGltfScene> built = buildMapGltfScene(*parsed, *index, context, options, warnings);
    REQUIRE(built);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    INFO("built in " << seconds << " s");

    // the landscape as the renderer counts it: the exporter writes one mesh
    // where the viewport writes a four by four cut with repeated borders, so
    // the triangles agree and the vertices do not
    render::MapScene drawn = render::buildMapScene(*parsed);
    u64 drawnTriangles = 0;
    for (const render::TerrainTile& tile : drawn.tiles) {
        drawnTriangles += tile.mesh.indices.size() / 3;
    }
    CHECK(built->counts.terrainTriangles == drawnTriangles);
    CHECK(built->counts.terrainTriangles == 522242);
    CHECK(built->counts.terrainVertices == 512 * 512);

    // the objects as the viewport places them
    th::test::CachePacks packs(installation->packs);
    const render::MapObjects objects = render::buildMapObjects(*parsed, *index, packs, {installation->source.get()});
    CHECK(built->counts.placed == objects.stats.placed);
    CHECK(built->counts.placed == 1465);
    CHECK(built->counts.models == objects.models.size());
    CHECK(built->counts.models == 125);
    CHECK(built->counts.editorHelpers == objects.stats.editorHelpers);
    CHECK(built->counts.fromEnvironmentPack == objects.stats.fromEnvironmentPack);
    REQUIRE(built->terrainAlbedo != nullptr);

    const std::filesystem::path out = scratchFolder("th_map_export_slavecamp");
    ExporterRegistry registry;
    registry.add(std::make_unique<MapExporter>());
    ExportRequest request;
    request.assets = {AssetRef::makeRef(AssetKind::Map, file, {}, "SlaveCamp", root)};
    request.options = options;
    request.options.outputDir = out;
    const Result<ExportReport> report = exportAssets(request, registry, context, kQuiet);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 1);
    INFO("wrote " << report->totals.files << " files, " << report->totals.bytes << " bytes in "
                  << report->durationSeconds << " s");

    const std::filesystem::path directory = out / "Maps" / "domain_01" / "Sub 01 - Slave Camp" / "map";
    const thtest::GltfDocument doc = thtest::readGltf(directory / "SlaveCamp.gltf");
    INFO(doc.report());
    REQUIRE(doc.valid());
    size_t withMesh = 0;
    for (const thtest::GltfNode& node : doc.nodes) {
        withMesh += node.mesh >= 0 ? 1 : 0;
    }
    // one node per placed entity and one for the landscape
    CHECK(withMesh == objects.stats.placed + 1);
    CHECK(doc.meshes.size() == objects.models.size() + 1);
    CHECK(doc.animations.empty());
    CHECK(doc.skins.empty());

    // the gate of the camp stands where its entity does
    const map::Entity* gate = nullptr;
    for (const map::EntityGroup& group : parsed->groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.scriptName == "C_GATE") {
                gate = &entity;
            }
        }
    }
    REQUIRE(gate != nullptr);
    const int gateNode = doc.findNode("C_GATE");
    REQUIRE(gateNode >= 0);
    const thtest::GltfNode& written = doc.nodes[static_cast<size_t>(gateNode)];
    REQUIRE(written.hasMatrix);
    CHECK(written.matrix[12] == Approx(static_cast<double>(gate->position.x)));
    CHECK(written.matrix[13] == Approx(static_cast<double>(gate->position.y)));
    CHECK(written.matrix[14] == Approx(static_cast<double>(gate->position.z)));

    // the entity table is the one the map command of the command line tool
    // prints, character for character
    const Result<Bytes> csv = file::readAll(directory / "SlaveCamp.entities.csv");
    REQUIRE(csv);
    const std::string text(asText(*csv));
    CHECK(text == buildEntityCsv(EntityReport{*parsed, *index}));

    const Result<Bytes> json = file::readAll(directory / "SlaveCamp.map.json");
    REQUIRE(json);
    const Result<json::Value> parsedJson = json::parse(asText(*json));
    REQUIRE(parsedJson);
    CHECK(parsedJson->get("counts").get("placed").asInt() == 1465);
    CHECK(parsedJson->get("environment").get("resolved").asBool());
    CHECK(parsedJson->get("water").get("source").asString() == "file");
    CHECK(parsedJson->get("water").get("level").asNumber() == Approx(16.0));
}

namespace {

/// The structure pieces of `built` whose template lists states: each goes out
/// with the model of state 0 and never with the stand-in; the count of them
/// and of the ones of the throne room that have a model.
std::pair<size_t, size_t> checkStatePieces(const MapGltfScene& built, const map::Map& tower,
                                           const map::TemplateIndex& index)
{
    size_t pieces = 0;
    size_t throneRoom = 0;
    for (const MapEntityPlacement& placement : built.placements) {
        const map::Entity& entity = tower.groups[placement.group].entities[placement.entity];
        const map::ObjectTemplate* tpl = index.find(entity.templateId);
        if (tpl == nullptr || !tpl->hasStates() || entity.family() != map::EntityFamily::Structure) {
            continue;
        }
        ++pieces;
        INFO("entity " << entity.id << " " << tpl->name);
        CHECK(placement.modelChunk == map::stateModel(*tpl, 0));
        CHECK(placement.modelChunk != map::kStateStandIn);
        if (tpl->name.starts_with("ThroneRoom") && !placement.modelChunk.empty()) {
            ++throneRoom;
            CHECK(placement.kind == map::EntityPlacement::Model);
        }
    }
    return {pieces, throneRoom};
}

/// The files beside the written tower name the model each piece went out
/// with beside field 50: the throne the model of its state 0, the sitting
/// statue of the walkway, which has none in state 0, nothing; the table is the
/// one the map command prints.
void checkDrawnModels(const std::filesystem::path& folder, const map::Map& tower, const map::TemplateIndex& index)
{
    const Result<Bytes> text = file::readAll(folder / "Tower.map.json");
    REQUIRE(text);
    const Result<json::Value> scene = json::parse(asText(*text));
    REQUIRE(scene);
    std::map<i64, const json::Value*> entities;
    for (const json::Value& group : scene->get("groups").asArray()) {
        for (const json::Value& entity : group.get("entities").asArray()) {
            entities[entity.get("id").asInt()] = &entity;
        }
    }
    REQUIRE(entities.count(33'554'446) == 1); // BLOCK_025
    const json::Value& throne = *entities.at(33'554'446);
    CHECK(throne.get("modelChunk").asString() == std::string(map::kStateStandIn));
    CHECK(throne.get("drawnModel").asString() == "[OVERLORDTOWER_BROKEN_OPTIMIZED]OBJ\\140");
    CHECK(throne.get("node").asString() == "BLOCK_025");
    REQUIRE(entities.count(33'554'467) == 1); // BLOCK_092
    CHECK(entities.at(33'554'467)->get("modelChunk").asString() == std::string(map::kStateStandIn));
    CHECK(entities.at(33'554'467)->get("drawnModel").asString().empty());
    REQUIRE(entities.count(33'554'648) == 1); // VISIONBLOCK, the stand-in without states
    CHECK(entities.at(33'554'648)->get("modelChunk").asString() == std::string(map::kStateStandIn));
    CHECK(entities.at(33'554'648)->get("drawnModel").asString().empty());
    REQUIRE(entities.count(33'554'664) == 1); // Forge Walkplanes, a model of helper boxes alone
    CHECK(entities.at(33'554'664)->get("drawnModel").asString().empty());
    const Result<Bytes> csv = file::readAll(folder / "Tower.entities.csv");
    REQUIRE(csv);
    const std::set<std::string> leftOut{"[OVERLORD_TOWER]OBJ\\96", "[OVERLORD_TOWER]OBJ\\69"};
    CHECK(std::string(asText(*csv)) == buildEntityCsv(EntityReport{tower, index, nullptr, 0, false, &leftOut}));
}

} // namespace

TEST_CASE("the tower goes out with the models of its pieces in state 0", "[map][export][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const map::TemplateIndex* index = th::test::TemplateFixture::instance().index();
    REQUIRE(index != nullptr);
    const std::filesystem::path file = th::test::mapFile(root, "Tower", "Tower.omp");
    const Result<map::Map> parsed = map::loadMap(file);
    REQUIRE(parsed);
    std::unique_ptr<th::test::Installation> installation = th::test::openInstallation(root);
    REQUIRE(installation);
    ExportContext context;
    context.gameRoot = root;
    context.packs = &installation->packs;
    context.catalog = installation->catalog.get();
    context.templates = sharedIndex(index);
    ExportOptions options;
    options.mapTerrainTexture = 0;
    std::vector<std::string> warnings;
    const Result<MapGltfScene> built = buildMapGltfScene(*parsed, *index, context, options, warnings);
    REQUIRE(built);
    CHECK(built->scene.extras.get("structureState").asInt(-1) == 0);
    // the 152 pieces with states, the 16 of the throne room that have a model in 0 among them
    CHECK(checkStatePieces(*built, *parsed, *index) == std::pair<size_t, size_t>{152, 16});
    // the instances the viewport draws in state 0
    th::test::CachePacks packs(installation->packs);
    const render::MapObjects objects = render::buildMapObjects(*parsed, *index, packs, {installation->source.get()});
    CHECK(built->counts.placed == objects.stats.placed);
    CHECK(built->counts.models == objects.models.size());
    // the stand-in goes out with the helper boxes alone, where 82 pieces name
    // it, and the two models of helper boxes alone (the forge, the armory)
    ExportOptions boxes = options;
    boxes.helperBoxes = true;
    const Result<MapGltfScene> withBoxes = buildMapGltfScene(*parsed, *index, context, boxes, warnings);
    REQUIRE(withBoxes);
    CHECK(withBoxes->counts.placed == built->counts.placed + 82 + 2);

    // the written document names the state in its extras
    const std::filesystem::path out = scratchFolder("th_map_export_tower_states");
    ExporterRegistry registry;
    registry.add(std::make_unique<MapExporter>());
    ExportRequest request;
    request.assets = {AssetRef::makeRef(AssetKind::Map, file, {}, "Tower", root)};
    request.options = options;
    request.options.outputDir = out;
    const Result<ExportReport> report = exportAssets(request, registry, context, kQuiet);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 1);
    const Result<Bytes> text = file::readAll(out / "Maps" / "Tower" / "map" / "Tower.gltf");
    REQUIRE(text);
    const Result<json::Value> document = json::parse(asText(*text));
    REQUIRE(document);
    CHECK(document->get("extras").get("structureState").asInt(-1) == 0);
    const thtest::GltfDocument doc = thtest::readGltf(out / "Maps" / "Tower" / "map" / "Tower.gltf");
    INFO(doc.report());
    CHECK(doc.valid());
    CHECK(doc.findNode("BLOCK_025") >= 0);
    checkDrawnModels(out / "Maps" / "Tower" / "map", *parsed, *index);
}

TEST_CASE("the report of the tower exported with the helper boxes names the stand-in it wrote", "[map][export][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const map::TemplateIndex* index = th::test::TemplateFixture::instance().index();
    REQUIRE(index != nullptr);
    const Result<map::Map> parsed = map::loadMap(th::test::mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(parsed);
    std::unique_ptr<th::test::Installation> installation = th::test::openInstallation(root);
    REQUIRE(installation);
    ExportContext context;
    context.gameRoot = root;
    context.packs = &installation->packs;
    context.catalog = installation->catalog.get();
    context.templates = sharedIndex(index);
    ExportOptions options;
    options.mapTerrainTexture = 0;
    options.helperBoxes = true;
    std::vector<std::string> warnings;
    const Result<MapGltfScene> built = buildMapGltfScene(*parsed, *index, context, options, warnings);
    REQUIRE(built);
    // VISIONBLOCK went out with the stand-in, and its report says so (it named
    // nothing before); the report of an export without the boxes names nothing
    const json::Value scene = mapSceneToJson(*parsed, *index, *built, context);
    size_t named = 0;
    for (const json::Value& group : scene.get("groups").asArray()) {
        for (const json::Value& entity : group.get("entities").asArray()) {
            named += entity.get("drawnModel").asString() == map::kStateStandIn ? 1 : 0;
            if (entity.get("id").asInt() == 33'554'648) {
                CHECK(entity.get("drawnModel").asString() == std::string(map::kStateStandIn));
            }
        }
    }
    CHECK(named == 82); // the pieces it went out at
    // the table beside the scene, drawnModel the last column
    const std::string csv = buildEntityCsv(EntityReport{*parsed, *index, &built->stage, built->structureState, true});
    const size_t row = csv.find("\n33554648,");
    REQUIRE(row != std::string::npos);
    const std::string line = csv.substr(row + 1, csv.find('\n', row + 1) - row - 1);
    CHECK(line.ends_with("," + std::string(map::kStateStandIn)));
    const map::ObjectTemplate* vision = nullptr;
    for (const map::EntityGroup& group : parsed->groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id == 33'554'648) {
                vision = index->find(entity.templateId);
                CHECK(EntityReport{*parsed, *index}.drawnModel(entity, *vision).empty());
                CHECK(EntityReport{*parsed, *index, nullptr, 0, true}.drawnModel(entity, *vision) ==
                      std::string(map::kStateStandIn));
            }
        }
    }
    CHECK(vision != nullptr);
}

TEST_CASE("the tower goes out at the structure state and the meta ints of its tab", "[map][export][stage][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const map::TemplateIndex* index = th::test::TemplateFixture::instance().index();
    REQUIRE(index != nullptr);
    const Result<map::Map> parsed = map::loadMap(th::test::mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(parsed);
    std::unique_ptr<th::test::Installation> installation = th::test::openInstallation(root);
    REQUIRE(installation);
    ExportContext context;
    context.gameRoot = root;
    context.packs = &installation->packs;
    context.catalog = installation->catalog.get();
    context.templates = sharedIndex(index);
    ExportOptions options;
    options.mapTerrainTexture = 0;
    std::vector<std::string> warnings;
    const map::Entity* throne = findMapEntity(*parsed, 33'554'446);
    REQUIRE(throne != nullptr);
    const map::ObjectTemplate* throneTemplate = index->find(throne->templateId);
    REQUIRE(throneTemplate != nullptr);

    // the structure state the Map panel shows: the pieces no script sets go out
    // in it, the throne in state 1 with no stage
    ExportOptions fixedState = options;
    fixedState.mapStructureState = 1;
    const Result<MapGltfScene> inState = buildMapGltfScene(*parsed, *index, context, fixedState, warnings);
    REQUIRE(inState);
    CHECK(inState->scene.extras.get("structureState").asInt(-1) == 1);
    for (const MapEntityPlacement& placement : inState->placements) {
        if (parsed->groups[placement.group].entities[placement.entity].id == throne->id) {
            CHECK(placement.modelChunk == map::stateModel(*throneTemplate, 1));
        }
    }
    CHECK(buildEntityCsv(EntityReport{*parsed, *index, &inState->stage, 1}).find(map::stateModel(*throneTemplate, 1)) !=
          std::string::npos);

    // the ints a script left out without them reads: the throne bought at 3
    ExportOptions bought = options;
    bought.mapStage = {"_S03_Fixed", "CS Buyable - OnEnd CS"};
    bought.mapInts = {{"Buy_Throne", 3}};
    const Result<MapGltfScene> withInts = buildMapGltfScene(*parsed, *index, context, bought, warnings);
    REQUIRE(withInts);
    CHECK(withInts->stage.stateOf(33'554'446, -1) == 3);
    CHECK(withInts->scene.extras.get("metaInts").get("Buy_Throne").asInt() == 3);
}

TEST_CASE("the tower goes out at a stage of the story", "[map][export][stage][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const map::TemplateIndex* index = th::test::TemplateFixture::instance().index();
    REQUIRE(index != nullptr);
    const Result<map::Map> parsed = map::loadMap(th::test::mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(parsed);
    std::unique_ptr<th::test::Installation> installation = th::test::openInstallation(root);
    REQUIRE(installation);
    ExportContext context;
    context.gameRoot = root;
    context.packs = &installation->packs;
    context.catalog = installation->catalog.get();
    context.templates = sharedIndex(index);
    ExportOptions options;
    options.mapTerrainTexture = 0;
    options.mapStage = {"_S03_Fixed", "_S03_M01_Lvl1"};
    std::vector<std::string> warnings;
    const Result<MapGltfScene> built = buildMapGltfScene(*parsed, *index, context, options, warnings);
    REQUIRE(built);
    CHECK(built->scene.extras.get("structureState").asInt(-1) == 0);
    const json::Value& stage = built->scene.extras.get("stage");
    REQUIRE(stage.asArray().size() == 2);
    CHECK(stage.asArray()[1].asString() == "_S03_M01_Lvl1");
    CHECK(built->stage.pieces.size() == 50);
    // the throne goes out in state 2, the level laid over the fixed tower,
    // and the report beside the scene names that model
    const map::Entity* throne = findMapEntity(*parsed, 33'554'446);
    REQUIRE(throne != nullptr);
    const map::ObjectTemplate* throneTemplate = index->find(throne->templateId);
    REQUIRE(throneTemplate != nullptr);
    const std::string level = map::stateModel(*throneTemplate, 2);
    bool found = false;
    for (const MapEntityPlacement& placement : built->placements) {
        if (parsed->groups[placement.group].entities[placement.entity].id == throne->id) {
            CHECK(placement.modelChunk == level);
            found = true;
        }
    }
    CHECK(found);
    const std::string csv = buildEntityCsv(EntityReport{*parsed, *index, &built->stage});
    CHECK(csv.find("33554446,") != std::string::npos);
    CHECK(csv.find(level + "\n") != std::string::npos);
    CHECK(csv != buildEntityCsv(EntityReport{*parsed, *index}));

    // a script the map does not hold fails the map by its name
    options.mapStage = {"_S03_Fixed", "nowhere"};
    const Result<MapGltfScene> refused = buildMapGltfScene(*parsed, *index, context, options, warnings);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message == "the map holds no script \"nowhere\"");
}

namespace {

/// The primitives of one written document and the attributes of the tool's
/// own they carry (names starting with an underscore), counted by name, with
/// those whose accessor is not a plain float apart.
struct ToolAttributes
{
    size_t primitives = 0;
    std::map<std::string, size_t> byName; // primitives carrying the attribute
    size_t notFloat = 0;

    [[nodiscard]] size_t carrying(const std::string& name) const
    {
        const auto found = byName.find(name);
        return found == byName.end() ? 0 : found->second;
    }
};

ToolAttributes toolAttributesOf(const json::Value& document)
{
    ToolAttributes out;
    const json::Value::Array& accessors = document.get("accessors").asArray();
    for (const json::Value& mesh : document.get("meshes").asArray()) {
        for (const json::Value& primitive : mesh.get("primitives").asArray()) {
            ++out.primitives;
            for (const auto& [name, index] : primitive.get("attributes").asObject()) {
                if (!name.starts_with("_")) {
                    continue;
                }
                ++out.byName[name];
                const json::Value& accessor = accessors.at(static_cast<size_t>(index.asInt(-1)));
                const bool plainFloat = accessor.get("componentType").asInt(0) == 5126 && !accessor.has("normalized");
                out.notFloat += plainFloat ? 0 : 1;
            }
        }
    }
    return out;
}

/// The asset of the catalog with this chunk in the pack of this file name.
AssetRef assetIn(const project::Catalog& catalog, const std::string& chunk, const std::string& pack)
{
    for (const project::AssetEntry& asset : catalog.assets()) {
        const AssetRef ref = catalog.refOf(asset);
        if (asset.kind == AssetKind::Model && asset.chunk == chunk && file::toUtf8(ref.file.filename()) == pack) {
            return ref;
        }
    }
    return {};
}

/// The documents the model and map exporters write for the Slave Camp, the
/// oak, the pedestal and the waterfall, by the name of the asset.
std::map<std::string, json::Value> witnessDocuments(const std::filesystem::path& root, const map::TemplateIndex& index,
                                                    const std::filesystem::path& out)
{
    std::unique_ptr<th::test::Installation> installation = th::test::openInstallation(root);
    REQUIRE(installation);
    ExportContext context;
    context.gameRoot = root;
    context.packs = &installation->packs;
    context.catalog = installation->catalog.get();
    context.templates = sharedIndex(&index);
    ExporterRegistry registry;
    registry.add(std::make_unique<MapExporter>());
    registry.add(std::make_unique<ModelExporter>());
    ExportRequest request;
    const std::filesystem::path camp = th::test::mapFile(root, "domain_01\\Sub 01 - Slave Camp", "SlaveCamp.omp");
    request.assets = {AssetRef::makeRef(AssetKind::Map, camp, {}, "SlaveCamp", root),
                      assetIn(*installation->catalog, "[HALFLING_VEGETATION]OBJ\\0", "Env Halfling.prp"),
                      assetIn(*installation->catalog, "[SPAWNINGPIT_ROCKS]OBJ\\22", "Env Elf - Green Minion Cave.prp"),
                      assetIn(*installation->catalog, "[WATERFALL]OBJ\\0", "Waterfall.prp")};
    request.options.outputDir = out;
    request.options.modelFormat = "gltf";
    request.options.mapTerrainTexture = 0; // the landscape carries no attribute of the tool's own
    const Result<ExportReport> report = exportAssets(request, registry, context, kQuiet);
    REQUIRE(report);
    REQUIRE(report->totals.ok == 4);
    std::map<std::string, json::Value> documents;
    for (const ExportEntry& entry : report->entries) {
        for (const std::string& name : entry.files) {
            if (file::extension(file::fromUtf8(name)) == "gltf") {
                const Result<Bytes> text = file::readAll(out / file::fromUtf8(name));
                REQUIRE(text);
                Result<json::Value> parsed = json::parse(asText(*text));
                REQUIRE(parsed);
                documents[entry.asset.chunk.empty() ? "SlaveCamp" : entry.asset.chunk] = std::move(*parsed);
            }
        }
    }
    return documents;
}

} // namespace

TEST_CASE("no attribute of the tool's own goes out as an integer in the documents of the witnesses",
          "[map][model][export][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const map::TemplateIndex* index = th::test::TemplateFixture::instance().index();
    if (index == nullptr) {
        SKIP(th::test::TemplateFixture::instance().failure());
    }
    const std::filesystem::path out = scratchFolder("th_export_tool_attributes");
    const std::map<std::string, json::Value> documents = witnessDocuments(root, *index, out);
    REQUIRE(documents.size() == 4);
    for (const auto& [name, document] : documents) {
        INFO(name);
        CHECK(toolAttributesOf(document).notFloat == 0);
    }
    // the trees of the camp carry their sway weights, the vertex lit wind
    // parts their pulse weight too, and the parts whose stored alpha the
    // program does not draw with carry it apart
    const ToolAttributes camp = toolAttributesOf(documents.at("SlaveCamp"));
    CHECK(camp.primitives == 266); // 270 with the four helper boxes the export leaves out
    CHECK(camp.carrying("_WIND_FLUTTER") == 35);
    CHECK(camp.carrying("_WIND_BEND") == 35);
    CHECK(camp.carrying("_WIND_PULSE") == 9);
    CHECK(camp.carrying("_VERTEX_ALPHA") == 33);
    const ToolAttributes oak = toolAttributesOf(documents.at("[HALFLING_VEGETATION]OBJ\\0"));
    CHECK(oak.primitives == 3);
    CHECK(oak.carrying("_WIND_FLUTTER") == 3);
    CHECK(oak.carrying("_WIND_PULSE") == 1);
    CHECK(oak.carrying("_VERTEX_ALPHA") == 2);
    CHECK(toolAttributesOf(documents.at("[SPAWNINGPIT_ROCKS]OBJ\\22")).byName.empty());
    CHECK(toolAttributesOf(documents.at("[WATERFALL]OBJ\\0")).byName.empty());
    std::filesystem::remove_all(out);
}

TEST_CASE("the bake of SlaveCamp paints the cells it is meant to", "[map][export][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const map::TemplateIndex* index = th::test::TemplateFixture::instance().index();
    if (index == nullptr) {
        SKIP(th::test::TemplateFixture::instance().failure());
    }
    const Result<map::Map> parsed =
        map::loadMap(th::test::mapFile(root, "domain_01\\Sub 01 - Slave Camp", "SlaveCamp.omp"));
    REQUIRE(parsed);
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    const Result<TerrainPaint> paint = readTerrainPaint(*parsed, *index, context);
    REQUIRE(paint);
    CHECK(paint->set.name == "Terrain Textures Workcamp");
    CHECK(paint->atlas.width == 2048);

    // one texel per cell, so a texel and the class of its cell line up
    const u32 side = parsed->terrain.width;
    const Result<image::Image> baked = bakeTerrainAlbedo(parsed->terrain, *paint, side);
    REQUIRE(baked);

    // the class picture of 7.2a: the mean colour of the tile or the side map
    // each cell takes, read out of the pictures of the set. The bake has to
    // follow it, and not follow it mirrored - which is what pins down that the
    // cells are read in the order the grid stores them.
    std::array<std::array<double, 3>, 16> tileMean{};
    const Result<Bytes> atlasRgba = image::toRgba8(paint->atlas, 0, 0);
    REQUIRE(atlasRgba);
    const u32 tileSide = paint->atlas.width / map::kAtlasTilesPerSide;
    for (u32 tile = 0; tile < 16; ++tile) {
        const u32 originX = (tile % map::kAtlasTilesPerSide) * tileSide;
        const u32 originY = (tile / map::kAtlasTilesPerSide) * tileSide;
        std::array<double, 3> sum{};
        for (u32 y = 0; y < tileSide; ++y) {
            for (u32 x = 0; x < tileSide; ++x) {
                const size_t offset = (static_cast<size_t>(originY + y) * paint->atlas.width + originX + x) * 4;
                for (size_t c = 0; c < 3; ++c) {
                    sum[c] += (*atlasRgba)[offset + c];
                }
            }
        }
        for (size_t c = 0; c < 3; ++c) {
            tileMean[tile][c] = sum[c] / (static_cast<double>(tileSide) * tileSide);
        }
    }

    const auto luma = [](const std::array<double, 3>& colour) {
        return 0.2126 * colour[0] + 0.7152 * colour[1] + 0.0722 * colour[2];
    };
    std::vector<double> classPicture;
    std::vector<double> bakePicture;
    classPicture.reserve(static_cast<size_t>(side) * side);
    bakePicture.reserve(classPicture.capacity());
    std::array<double, 16> bakeSum{};
    std::array<size_t, 16> bakeCells{};
    const image::MipLevel* level = baked->level(0, 0);
    REQUIRE(level != nullptr);
    for (u32 z = 0; z < side; ++z) {
        for (u32 x = 0; x < side; ++x) {
            const map::TerrainCell& cell = parsed->terrain.at(x, z);
            if (!cell.ground()) {
                continue; // the cliff faces take a picture of their own
            }
            const size_t offset = (static_cast<size_t>(z) * level->width + x) * 4;
            const double painted =
                luma({static_cast<double>(level->data[offset]), static_cast<double>(level->data[offset + 1]),
                      static_cast<double>(level->data[offset + 2])});
            const u8 tile = cell.paletteIndex & 0x0F;
            classPicture.push_back(luma(tileMean[tile]));
            bakePicture.push_back(painted);
            bakeSum[tile] += painted;
            ++bakeCells[tile];
        }
    }
    REQUIRE(classPicture.size() > 100000);

    const auto correlation = [](const std::vector<double>& a, const std::vector<double>& b) {
        const auto count = static_cast<double>(a.size());
        double meanA = 0;
        double meanB = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            meanA += a[i] / count;
            meanB += b[i] / count;
        }
        double cov = 0;
        double varA = 0;
        double varB = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            cov += (a[i] - meanA) * (b[i] - meanB);
            varA += (a[i] - meanA) * (a[i] - meanA);
            varB += (b[i] - meanB) * (b[i] - meanB);
        }
        return varA > 0 && varB > 0 ? cov / std::sqrt(varA * varB) : 0.0;
    };

    // A texel of the bake is one point of a detailed tile rather than its
    // mean - grass and gravel are noisy pictures - so the per cell agreement
    // is moderate by nature. What it does have to do is beat the mirrored
    // reading by a wide margin, which is what says the cells are read in the
    // order the grid stores them (the same control as the render test of 7.2a,
    // where a frame against the class picture scored 0.770 and its mirror
    // 0.398).
    std::vector<double> mirrored = classPicture;
    std::reverse(mirrored.begin(), mirrored.end());
    const double straight = correlation(classPicture, bakePicture);
    const double reversed = correlation(mirrored, bakePicture);
    INFO("per cell correlation " << straight << " against " << reversed << " mirrored");
    CHECK(straight > 0.45);
    CHECK(straight > reversed + 0.25);

    // Averaged over the cells that share a palette index the noise of the
    // pictures cancels, and the tiles have to line up with the paint they are
    // meant to be.
    std::vector<double> tileLuma;
    std::vector<double> paintedLuma;
    for (u32 tile = 0; tile < 16; ++tile) {
        if (bakeCells[tile] < 500) {
            continue; // too few cells to average
        }
        tileLuma.push_back(luma(tileMean[tile]));
        paintedLuma.push_back(bakeSum[tile] / static_cast<double>(bakeCells[tile]));
    }
    REQUIRE(tileLuma.size() >= 5);
    const double perTile = correlation(tileLuma, paintedLuma);
    INFO("per tile correlation " << perTile << " over " << tileLuma.size() << " tiles");
    CHECK(perTile > 0.9);
}

TEST_CASE("every map of the installation goes out as a scene", "[.sweep][map][export][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    std::vector<AssetRef> maps;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.kind == AssetKind::Map) {
            maps.push_back(catalog->refOf(asset));
        }
    }
    REQUIRE(maps.size() == 37);

    const std::filesystem::path out = scratchFolder("th_map_export_all");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    if (const map::TemplateIndex* index = th::test::TemplateFixture::instance().index(); index != nullptr) {
        context.templates = sharedIndex(index);
    }
    ExporterRegistry registry;
    registry.add(std::make_unique<MapExporter>());
    ExportRequest request;
    request.assets = maps;
    request.options.outputDir = out;

    const Result<ExportReport> report = exportAssets(request, registry, context, kQuiet);
    REQUIRE(report);
    INFO("wrote " << report->totals.files << " files, " << report->totals.bytes << " bytes in "
                  << report->durationSeconds << " s");
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.ok == maps.size());

    size_t documents = 0;
    size_t withoutBake = 0;
    for (const ExportEntry& entry : report->entries) {
        bool bake = false;
        for (const std::string& written : entry.files) {
            if (written.size() > 5 && written.compare(written.size() - 5, 5, ".gltf") == 0) {
                const thtest::GltfDocument doc = thtest::readGltf(out / file::fromUtf8(written));
                INFO(written << ": " << doc.report());
                REQUIRE(doc.valid());
                ++documents;
            }
            bake = bake || written.find("_terrain.png") != std::string::npos;
        }
        withoutBake += bake ? 0 : 1;
    }
    CHECK(documents == maps.size());
    INFO(withoutBake << " maps went out without a baked landscape");
}
