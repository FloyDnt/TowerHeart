#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/loader.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

using test::MaterialOptions;
using test::MaterialScalarSpec;
using test::MaterialSlotSpec;

/// The layout of shader class 36: a diffuse map, a normal map, a reflection
/// map that lives in another pack, a specular mask and a specular colour map,
/// plus the numbers that go with them.
MaterialOptions characterMaterial()
{
    MaterialOptions options;
    options.slots = {
        {geometry::materialSlot::kDiffuse, "[]TX\\0", "Beetle_Colour.dds", false},
        {geometry::materialSlot::kNormalMap, "[TEST]TX\\1", "Beetle_Normal.dds", false},
        {geometry::materialSlot::kReflectionMap, "[REFLECTIONMAPS]TX\\9", "refmap_brown.DDS", false},
        {geometry::materialSlot::kSpecularMask, "[]TX\\2", "Beetle_Mask.dds", false},
        {geometry::materialSlot::kSpecularColor, "[]TX\\3", "Beetle_Spec.dds", false},
    };
    options.scalars = {{45, 1.0f}, {46, -1.0f}, {47, 12.0f}, {52, 5.0f}};
    return options;
}

Bytes packWith(const MaterialOptions& material)
{
    return test::packOf({test::textureRecord("[TEST]TX\\0", "Beetle_Colour.dds"),
                         test::textureRecord("[TEST]TX\\1", "Beetle_Normal.dds"),
                         test::textureRecord("[TEST]TX\\2", "Beetle_Mask.dds"),
                         test::textureRecord("[TEST]TX\\3", "Beetle_Spec.dds"), test::materialRecord(material)},
                        "Material Test");
}

Result<geometry::Material> load(const MaterialOptions& options)
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(options));
    REQUIRE(pack);
    return geometry::GeometryLoader(*pack).loadMaterial(options.chunk);
}

} // namespace

TEST_CASE("GeometryLoader reads every field of a synthetic material", "[geometry]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(characterMaterial()));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    REQUIRE(loader.materials().size() == 1);

    Result<geometry::Material> result = loader.loadMaterial("[TEST]MAT\\0");
    REQUIRE(result);
    const geometry::Material& material = *result;

    CHECK(material.chunk == "[TEST]MAT\\0");
    CHECK(material.name == "Synthetic Material");
    CHECK(material.shaderClass == 36); // the first byte of the record flag
    REQUIRE(material.flags);
    CHECK(*material.flags == 0x7f); // field 40 as read, bits unnamed

    REQUIRE(material.textures.size() == 5);
    const geometry::TextureSlot* diffuse = material.diffuse();
    REQUIRE(diffuse);
    CHECK(diffuse->field == geometry::materialSlot::kDiffuse);
    CHECK(diffuse->chunk == "[TEST]TX\\0"); // "[]TX\0" borrows the namespace of the material
    CHECK(diffuse->name == "Beetle_Colour.dds");
    CHECK(diffuse->resolved);

    const geometry::TextureSlot* normal = material.slot(geometry::materialSlot::kNormalMap);
    REQUIRE(normal);
    CHECK(normal->chunk == "[TEST]TX\\1");
    CHECK(normal->resolved);

    // the reflection maps of the game sit in a pack of their own
    const geometry::TextureSlot* reflection = material.slot(geometry::materialSlot::kReflectionMap);
    REQUIRE(reflection);
    CHECK(reflection->chunk == "[REFLECTIONMAPS]TX\\9");
    CHECK_FALSE(reflection->resolved);

    CHECK(material.slot(geometry::materialSlot::kSpecularMask));
    CHECK(material.slot(geometry::materialSlot::kSpecularColor));
    CHECK(material.slot(geometry::materialSlot::kSecondMap) == nullptr);

    REQUIRE(material.scalars.size() == 4);
    CHECK(material.scalars[0].field == 45);
    CHECK(material.scalars[0].value == Approx(1.0f));
    CHECK(material.scalars[1].value == Approx(-1.0f));
    CHECK(material.scalars[2].field == 47);
    CHECK(material.scalars[2].value == Approx(12.0f));
    CHECK(material.scalars[3].field == 52);
    CHECK(material.scalars[3].value == Approx(5.0f));
}

TEST_CASE("GeometryLoader reads the material shapes the other shader classes use", "[geometry]")
{
    SECTION("field 50 holds the normal map and field 42 a number")
    {
        MaterialOptions options;
        options.shaderClass = 42;
        options.slots = {
            {geometry::materialSlot::kDiffuse, "[]TX\\0", "Pine_Colour.dds", false},
            {geometry::materialSlot::kSecondMap, "[]TX\\1", "Pine_Normal.dds", false},
        };
        options.scalars = {{42, 1.0f}, {51, 1.0f}};

        Result<geometry::Material> result = load(options);
        REQUIRE(result);
        CHECK(result->shaderClass == 42);
        REQUIRE(result->textures.size() == 2);
        const geometry::TextureSlot* second = result->slot(geometry::materialSlot::kSecondMap);
        REQUIRE(second);
        CHECK(second->name == "Pine_Normal.dds");
        CHECK(second->resolved);
        // the same id that names a normal map on class 36 is a number here
        CHECK(result->slot(geometry::materialSlot::kNormalMap) == nullptr);
        REQUIRE(result->scalars.size() == 2);
        CHECK(result->scalars[0].field == 42);
    }

    SECTION("an unused slot holds the one byte empty list")
    {
        MaterialOptions options;
        options.slots = {{geometry::materialSlot::kDiffuse, "[]TX\\0", "Colour.dds", false}};
        options.emptySlots = {geometry::materialSlot::kReflectionMap, geometry::materialSlot::kSpecularColor};

        Result<geometry::Material> result = load(options);
        REQUIRE(result);
        CHECK(result->textures.size() == 1);
        CHECK(result->slot(geometry::materialSlot::kReflectionMap) == nullptr);
    }

    SECTION("a material without field 40 keeps no flags")
    {
        MaterialOptions options;
        options.hasFlags = false;
        options.slots = {{geometry::materialSlot::kDiffuse, "[]TX\\0", "Colour.dds", false}};

        Result<geometry::Material> result = load(options);
        REQUIRE(result);
        CHECK_FALSE(result->flags);
    }

    SECTION("a slot may store only the name")
    {
        MaterialOptions options;
        options.slots = {{geometry::materialSlot::kSpecularColor, "", "Sewer_drain_norm.dds", true}};

        Result<geometry::Material> result = load(options);
        REQUIRE(result);
        REQUIRE(result->textures.size() == 1);
        CHECK(result->textures[0].chunk.empty());
        CHECK(result->textures[0].name == "Sewer_drain_norm.dds");
        CHECK_FALSE(result->textures[0].resolved);
    }

    SECTION("a slot of another pack stays unresolved")
    {
        MaterialOptions options;
        options.slots = {{geometry::materialSlot::kDiffuse, "[OTHER]TX\\7", "Shared.dds", false}};

        Result<geometry::Material> result = load(options); // not a parse error
        REQUIRE(result);
        REQUIRE(result->diffuse());
        CHECK(result->diffuse()->chunk == "[OTHER]TX\\7");
        CHECK_FALSE(result->diffuse()->resolved);
    }
}

TEST_CASE("GeometryLoader rejects broken materials without crashing", "[geometry]")
{
    SECTION("a one byte field claims entries it has no room for")
    {
        MaterialOptions options;
        options.slots = {{geometry::materialSlot::kDiffuse, "[]TX\\0", "Colour.dds", false}};
        options.emptySlots = {geometry::materialSlot::kReflectionMap};
        options.emptyByte = 3;

        Result<geometry::Material> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("one byte list of 3 entries") != std::string::npos);
    }

    SECTION("a slot is neither a number nor a reference block")
    {
        MaterialOptions options;
        options.slots = {{geometry::materialSlot::kDiffuse, "[]TX\\0", "Colour.dds", false}};

        // a field of raw bytes that no list header can describe
        ListBuilder record;
        record.add(20, options.chunk);
        record.add(21, options.name);
        record.add(geometry::materialSlot::kDiffuse, Bytes{0x7f, 0x11, 0x22, 0x33, 0x44, 0x55});
        record.add(19, test::i32Bytes(-1));
        const Bytes broken = test::recordBytes({36, 6, 65, 0}, record);

        Result<container::Pack> pack = container::Pack::fromMemory(test::packOf({broken}, "Material Test"));
        REQUIRE(pack);
        Result<geometry::Material> result = geometry::GeometryLoader(*pack).loadMaterial(options.chunk);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("neither a number nor a texture slot") != std::string::npos);
    }

    SECTION("a slot points at a record that is not a texture")
    {
        MaterialOptions options;
        options.slots = {{geometry::materialSlot::kDiffuse, "[TEST]MAT\\0", "Itself.dds", false}};

        Result<geometry::Material> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("points at a") != std::string::npos);
    }
}

TEST_CASE("GeometryLoader reports a chunk that is not a material", "[geometry]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(characterMaterial()));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);

    CHECK_FALSE(loader.loadMaterial("[TEST]MAT\\9"));
    Result<geometry::Material> texture = loader.loadMaterial("[TEST]TX\\0");
    REQUIRE_FALSE(texture);
    CHECK(texture.error().message.find("not a material record") != std::string::npos);
}

// ------------------------------------------------------------ the whole game

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("every material of the installation parses", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    size_t materials = 0;
    size_t withFlags = 0;
    size_t scalars = 0;
    size_t slots = 0;
    size_t resolved = 0;  // the slot names a texture of the same pack
    size_t crossPack = 0; // the record lives in a pack loaded separately
    size_t nameless = 0;  // the block carries a name but no chunk
    size_t diffuse = 0;
    size_t diffuseResolved = 0;
    size_t diffuseCrossPack = 0;
    size_t diffuseCutout = 0; // of the ones that resolve in their own pack
    size_t cubeMaps = 0;
    std::map<u8, size_t> shaderClasses;
    std::map<u32, size_t> slotFields;
    std::map<u8, size_t> flagValues;

    // meshes name a material as well; the chunk resolves in the same pack or
    // names a material of another one
    size_t meshMaterials = 0;
    size_t meshResolved = 0;
    size_t meshCrossPack = 0;

    const ContentRoot content(root);
    REQUIRE(content.valid());
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);

        const geometry::GeometryLoader loader(*pack);
        const image::TextureLoader pictures(*pack);
        for (const container::AssetRecord* record : loader.materials()) {
            INFO(record->chunk);
            Result<geometry::Material> result = loader.loadMaterial(record->chunk);
            REQUIRE(result);
            const geometry::Material& material = *result;

            ++materials;
            ++shaderClasses[material.shaderClass];
            scalars += material.scalars.size();
            slots += material.textures.size();
            if (material.flags) {
                ++withFlags;
                ++flagValues[*material.flags];
            }

            for (const geometry::TextureSlot& slot : material.textures) {
                ++slotFields[slot.field];
                if (slot.chunk.empty()) {
                    ++nameless;
                } else if (slot.resolved) {
                    ++resolved;
                    const container::AssetRecord* target = pack->findRecord(slot.chunk);
                    REQUIRE(target);
                    CHECK(geometry::recordClass::isTexture(target->record.flag));
                    cubeMaps += target->record.flag == geometry::recordClass::kCubeMap ? 1 : 0;
                } else {
                    ++crossPack;
                }
            }

            if (const geometry::TextureSlot* slot = material.diffuse()) {
                ++diffuse;
                (slot->resolved ? diffuseResolved : diffuseCrossPack) += 1;
                if (slot->resolved) {
                    // no field of the record says "cut this map out"; the alpha
                    // of the map itself is what the renderer reads (7.11)
                    Result<image::Image> picture = pictures.load(slot->chunk);
                    REQUIRE(picture);
                    if (picture->cutoutAlpha) {
                        ++diffuseCutout;
                    }
                }
            }
        }

        for (const container::AssetRecord* record : loader.meshes()) {
            INFO(record->chunk);
            Result<geometry::Mesh> mesh = loader.loadMesh(record->chunk);
            REQUIRE(mesh);
            if (mesh->materialChunk.empty()) {
                continue;
            }
            ++meshMaterials;
            const container::AssetRecord* target = pack->findRecord(mesh->materialChunk);
            if (!target) {
                ++meshCrossPack;
                continue;
            }
            ++meshResolved;
            CHECK(geometry::recordClass::isMaterial(target->record.flag));
        }
    }

    CHECK(materials == 2969);

    // the first flag byte, kept as read; which shading model each class picks
    // is not established
    const std::map<u8, size_t> expectedClasses{{8, 721}, {10, 464}, {15, 122}, {18, 48},  {22, 35},
                                               {27, 56}, {32, 28},  {36, 904}, {38, 421}, {40, 57},
                                               {42, 45}, {48, 23},  {50, 20},  {54, 24},  {55, 1}};
    CHECK(shaderClasses == expectedClasses);

    // field 40 is one byte and takes only four values across the installation
    CHECK(withFlags == 2117);
    const std::map<u8, size_t> expectedFlags{{0x00, 1263}, {0x01, 203}, {0x06, 60}, {0x7f, 591}};
    CHECK(flagValues == expectedFlags);

    CHECK(scalars == 4890);

    // texture slots by field id: 30 is the diffuse map in every class, the
    // meaning of the others depends on the class
    CHECK(slots == 8661);
    const std::map<u32, size_t> expectedSlots{{30, 2939}, {42, 1515}, {43, 982}, {44, 1349}, {49, 1320}, {50, 556}};
    CHECK(slotFields == expectedSlots);

    CHECK(resolved == 7031);
    CHECK(crossPack == 1629);
    CHECK(nameless == 1);
    CHECK(resolved + crossPack + nameless == slots);
    CHECK(cubeMaps == 30); // field 43 also names (153,0,65,0) records

    // every diffuse slot that is filled in names a texture record
    CHECK(diffuse == 2939);
    CHECK(diffuseResolved == 2753);
    CHECK(diffuseCrossPack == 186);
    CHECK(diffuseResolved + diffuseCrossPack == diffuse);

    // and the share of them whose alpha reads as a coverage mask: leaves,
    // grass, branches, fences, chains, wicker, cave drawings
    CHECK(diffuseCutout == 449);

    // the material a mesh names itself, "[]MAT\n" substituted
    CHECK(meshMaterials == 13700);
    CHECK(meshResolved == 10902);
    CHECK(meshCrossPack == 2798);
    CHECK(meshResolved + meshCrossPack == meshMaterials);
}
