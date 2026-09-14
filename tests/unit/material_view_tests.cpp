// Rows of the Material section of the inspector, tested without Qt: turning a
// material record into lines is a plain function over geometry::Material, so
// the labels, the numbers and the slots that are not there are checked here
// and the widget is left with nothing but icons and a click.
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <material_view.hpp>
#include <string>
#include <vector>

using namespace th;
using app::materialNumberLabel;
using app::MaterialRow;
using app::MaterialRowKind;
using app::materialRows;
using app::materialSlotLabel;

namespace {

geometry::TextureSlot slotOf(u32 field, std::string chunk, std::string name, bool resolved = true)
{
    geometry::TextureSlot slot;
    slot.field = field;
    slot.chunk = std::move(chunk);
    slot.name = std::move(name);
    slot.resolved = resolved;
    return slot;
}

/// The row under that key, or null.
const MaterialRow* rowOf(const std::vector<MaterialRow>& rows, const std::string& key)
{
    for (const MaterialRow& row : rows) {
        if (row.key == key) {
            return &row;
        }
    }
    return nullptr;
}

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("the section names the slots of a class 36 material", "[material]")
{
    geometry::Material material;
    material.chunk = "[TEST]MAT\\0";
    material.name = "Green";
    material.shaderClass = 36;
    material.flags = 0x7f;
    material.textures = {
        slotOf(30, "[TEST]TX\\9", "Colour.dds"),        slotOf(42, "[TEST]TX\\6", "Normal.dds"),
        slotOf(43, "[REFLECTIONMAPS]TX\\9", "Ref.DDS"), slotOf(44, "[TEST]TX\\3", "Mask.dds"),
        slotOf(49, "[TEST]TX\\10", "Spec.dds"),
    };
    material.scalars = {{45, 1.0f}, {46, -1.0f}, {47, 10.0f}, {52, 2.0f}};

    const std::vector<MaterialRow> rows = materialRows(material);
    // two properties, four numbers and five slots, in that order
    REQUIRE(rows.size() == 11);
    CHECK(rows[0].key == "Shader class");
    CHECK(rows[0].value == "36 Metal");
    CHECK(rows[1].key == "Blend mode");
    CHECK(rows[1].value == "0x7f alpha test");
    CHECK(rows[2].kind == MaterialRowKind::Scalar);
    CHECK(rows[5].kind == MaterialRowKind::Scalar);
    CHECK(rows[6].kind == MaterialRowKind::Texture);

    // the numbers carry the names the schema of the class gives them
    REQUIRE(rowOf(rows, "45 fresnel min") != nullptr);
    CHECK(rowOf(rows, "45 fresnel min")->value == "1");
    CHECK(rowOf(rows, "46 specular strength")->value == "-1");
    CHECK(rowOf(rows, "47 specular power")->value == "10");
    CHECK(rowOf(rows, "52 fresnel max")->value == "2");

    // every slot of this class has an established meaning, and the row carries
    // the index the inspector opens the picture by
    const std::vector<std::string> keys{"30 diffuse map", "42 normal map", "43 reflection map", "44 mask",
                                        "49 specular color map"};
    for (size_t i = 0; i < keys.size(); ++i) {
        const MaterialRow* row = rowOf(rows, keys[i]);
        REQUIRE(row != nullptr);
        CHECK(row->kind == MaterialRowKind::Texture);
        CHECK(row->slot == static_cast<int>(i));
        CHECK(row->note.empty());
    }
    CHECK(rowOf(rows, "30 diffuse map")->value == "Colour.dds");
    CHECK(rowOf(rows, "43 reflection map")->value == "Ref.DDS");
}

TEST_CASE("the labels follow the shader class, not the field id alone", "[material]")
{
    // on class 42 the field 42 is a number and the normal map sits in 50; on
    // class 36 it is the other way round
    geometry::Material material;
    material.shaderClass = 42;
    material.textures = {slotOf(30, "[TEST]TX\\0", "Colour.dds"), slotOf(50, "[TEST]TX\\1", "Normal.dds"),
                         slotOf(51, "[TEST]TX\\2", "Unknown.dds")};
    material.scalars = {{42, 0.5f}};

    const std::vector<MaterialRow> rows = materialRows(material);
    CHECK(rowOf(rows, "Shader class")->value == "42 Wind Per Pixel Lighting");
    REQUIRE(rowOf(rows, "42 wind frequency") != nullptr); // a number on this class
    CHECK(rowOf(rows, "42 wind frequency")->kind == MaterialRowKind::Scalar);
    CHECK(rowOf(rows, "42 wind frequency")->value == "0.5");
    CHECK(rowOf(rows, "42 normal map") == nullptr);
    REQUIRE(rowOf(rows, "50 normal map") != nullptr);
    CHECK(rowOf(rows, "50 normal map")->value == "Normal.dds");
    // a slot where the class keeps a number says its id and nothing more
    REQUIRE(rowOf(rows, "51") != nullptr);
    CHECK(rowOf(rows, "51")->kind == MaterialRowKind::Texture);

    CHECK(materialSlotLabel(42, 36) == "normal map");
    CHECK(materialSlotLabel(42, 42).empty());
    CHECK(materialSlotLabel(50, 42) == "normal map");
    CHECK(materialSlotLabel(50, 36).empty());
    CHECK(materialSlotLabel(30, 8) == "diffuse map");
    CHECK(materialSlotLabel(30, 55) == "diffuse map"); // the family names the colour map of the odd class
    CHECK(materialSlotLabel(31, 36).empty());
    CHECK(materialNumberLabel(47, 36) == "specular power");
    CHECK(materialNumberLabel(47, 8).empty());
    CHECK(materialNumberLabel(42, 22) == "fill color red");
    CHECK(materialNumberLabel(41, 8) == "blend value");
}

TEST_CASE("a material without a diffuse map and a slot no pack holds", "[material]")
{
    // 30 materials of the game carry no field 30 at all, and 852 carry no
    // field 40; a dangling slot is data as well, so both are rows, not errors
    geometry::Material material;
    material.shaderClass = 22;
    material.textures = {slotOf(43, "[REFLECTIONMAPS]TX\\4", "gone.dds", false)};
    material.scalars = {{44, 8.0f}};

    const std::vector<MaterialRow> rows = materialRows(material);
    CHECK(rows[0].value == "22 Fill");
    CHECK(rows[1].key == "Blend mode");
    CHECK(rows[1].value == "-");
    CHECK(rowOf(rows, "30 diffuse map") == nullptr);
    // Fill keeps its green in field 43, so a slot there carries the bare id
    REQUIRE(rowOf(rows, "43") != nullptr);
    CHECK(rowOf(rows, "43")->note == "missing");
    CHECK(rowOf(rows, "43")->slot == 0);
    // field 44 is a number on this class, the blue of the fill
    REQUIRE(rowOf(rows, "44 fill color blue") != nullptr);
    CHECK(rowOf(rows, "44 fill color blue")->kind == MaterialRowKind::Scalar);
    CHECK(rowOf(rows, "44 fill color blue")->value == "8");

    // a slot that carries only a name falls back to it, one without a name to
    // its chunk
    geometry::Material odd;
    odd.shaderClass = 38;
    odd.textures = {slotOf(49, "", "CC_cr_Sewer_drain_norm.dds", false)};
    CHECK(rowOf(materialRows(odd), "49 specular color map")->value == "CC_cr_Sewer_drain_norm.dds");
}

TEST_CASE("a thumbnail is the top level scaled down", "[material]")
{
    app::TextureFrame frame;
    frame.width = 256;
    frame.height = 128;
    frame.pixels.assign(static_cast<size_t>(frame.width) * frame.height * 4, 0);
    // the left half is white, the right half black: a box filter keeps that
    for (u32 y = 0; y < frame.height; ++y) {
        for (u32 x = 0; x < frame.width / 2; ++x) {
            u8* at = frame.pixels.data() + (static_cast<size_t>(y) * frame.width + x) * 4;
            at[0] = at[1] = at[2] = at[3] = 255;
        }
    }
    const app::TextureFrame small = app::scaleFrame(frame, app::kMaterialThumbnailSize);
    CHECK(small.width == 48);
    CHECK(small.height == 24);
    CHECK(small.pixels.size() == 48 * 24 * 4);
    CHECK(small.pixels[0] == 255);
    CHECK(small.pixels[(23 * 48 + 47) * 4] == 0);

    // a picture that already fits is handed back as it is, and a size of one
    // never collapses to zero
    app::TextureFrame icon;
    icon.width = 7;
    icon.height = 6;
    icon.pixels.assign(7 * 6 * 4, 12);
    CHECK(app::scaleFrame(icon, app::kMaterialThumbnailSize).width == 7);
    app::TextureFrame strip;
    strip.width = 1024;
    strip.height = 1;
    strip.pixels.assign(1024 * 4, 9);
    const app::TextureFrame thin = app::scaleFrame(strip, app::kMaterialThumbnailSize);
    CHECK(thin.width == 48);
    CHECK(thin.height == 1);
    CHECK(thin.pixels[0] == 9);
}

TEST_CASE("the material of a beetle part reaches the section", "[material][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    ContentRoot content(root);
    REQUIRE(content.valid());

    std::map<std::string, std::filesystem::path> packs;
    for (const ContentFile& f : content.scan()) {
        if (f.kind == ContentKind::ResourcePack) {
            packs.emplace(f.path.filename().string(), f.path);
        }
    }
    const auto beetle = packs.find("Character Beetle.prp");
    REQUIRE(beetle != packs.end());

    // the reflection map of this material lives in another pack, so the whole
    // installation has to be reachable for the slot to resolve
    Result<project::Catalog> catalog = project::Catalog::build(content);
    REQUIRE(catalog);
    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);
    project::PackCache cache;
    const project::InstallationPacks source(index, cache);
    Result<container::Pack> pack = container::Pack::open(beetle->second);
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack, &source);
    Result<geometry::Material> material = loader.loadMaterial("[FIRE_BEETLE]MAT\\10");
    REQUIRE(material);

    CHECK(material->name == "Green");
    CHECK(material->shaderClass == 36);
    CHECK_FALSE(material->flags); // this record carries no field 40

    const std::vector<MaterialRow> rows = materialRows(*material);
    REQUIRE(rows.size() == 11);
    CHECK(rows[0].value == "36 Metal");
    CHECK(rows[1].value == "-");

    CHECK(rowOf(rows, "45 fresnel min")->value == "1");
    CHECK(rowOf(rows, "46 specular strength")->value == "-1");
    CHECK(rowOf(rows, "47 specular power")->value == "10");
    CHECK(rowOf(rows, "52 fresnel max")->value == "2");
    CHECK(rowOf(rows, "50 fade start") == nullptr); // this record leaves the fade pair out

    struct Slot
    {
        const char* key;
        const char* value;
        const char* chunk;
    };
    const std::vector<Slot> slots{
        {"30 diffuse map", "Green_Beetle_Color copy.DDS", "[FIRE_BEETLE]TX\\9"},
        {"42 normal map", "Blue_Beetle_NMAP.dds", "[FIRE_BEETLE]TX\\6"},
        {"43 reflection map", "refmap_brown.DDS", "[REFLECTIONMAPS]TX\\9"},
        {"44 mask", "Fire_Beetle_Specular_Mask_Map.dds", "[FIRE_BEETLE]TX\\3"},
        {"49 specular color map", "Green_Beetle_Specular_Color.dds", "[FIRE_BEETLE]TX\\10"},
    };
    for (const Slot& wanted : slots) {
        INFO(wanted.key);
        const MaterialRow* row = rowOf(rows, wanted.key);
        REQUIRE(row != nullptr);
        CHECK(row->kind == MaterialRowKind::Texture);
        CHECK(row->value == wanted.value);
        CHECK(row->note.empty()); // every slot of this material resolves
        REQUIRE(row->slot >= 0);
        CHECK(material->textures[static_cast<size_t>(row->slot)].chunk == wanted.chunk);
    }
}
