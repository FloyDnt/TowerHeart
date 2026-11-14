#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/material_class.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

geometry::Material materialOf(u8 shaderClass, std::optional<u8> flags, std::vector<u32> slots,
                              std::vector<std::pair<u32, f32>> numbers)
{
    geometry::Material material;
    material.shaderClass = shaderClass;
    material.flags = flags;
    for (const u32 field : slots) {
        geometry::TextureSlot slot;
        slot.field = field;
        slot.chunk = "[TEST]TX\\" + std::to_string(field);
        slot.resolved = true;
        material.textures.push_back(slot);
    }
    for (const auto& [field, value] : numbers) {
        material.scalars.push_back({field, value});
    }
    return material;
}

} // namespace

TEST_CASE("the class table names every shader class of the game but one", "[geometry][material]")
{
    const std::set<u8> known{8, 10, 15, 18, 22, 27, 32, 36, 38, 40, 42, 48, 50, 54};
    CHECK(geometry::materialClasses().size() == known.size());
    for (const geometry::MaterialClass& type : geometry::materialClasses()) {
        INFO(type.name);
        CHECK(known.count(type.id) == 1);
        CHECK(geometry::materialClass(type.id) == &type);
        CHECK(type.model != geometry::ShadingModel::Unknown);
        CHECK_FALSE(type.name.empty());
        CHECK_FALSE(type.vertexShader.empty());
        // a highlight without an exponent field is no highlight
        CHECK((type.specularPowerField != 0) == type.hasSpecular());
        CHECK((type.normalMapField != 0) == type.hasNormalMap());
        // the alpha rides the mask on the classes that carry one
        CHECK(type.alphaFromMask == (type.maskField != 0));
    }
    // the one record of class 55 is not in the table
    CHECK(geometry::materialClass(55) == nullptr);
    CHECK(geometry::materialClass(0) == nullptr);
    CHECK(std::string(geometry::shadingModelName(geometry::materialClass(36)->model)) == "metal");
}

TEST_CASE("the blend byte reads as one of four modes and the blend value scales the alpha", "[geometry][material]")
{
    CHECK(geometry::blendModeOf(materialOf(36, std::nullopt, {}, {})) == geometry::BlendMode::Opaque);
    CHECK(geometry::blendModeOf(materialOf(8, 0x00, {}, {})) == geometry::BlendMode::Opaque);
    CHECK(geometry::blendModeOf(materialOf(8, 0x01, {}, {})) == geometry::BlendMode::Blend);
    CHECK(geometry::blendModeOf(materialOf(8, 0x06, {}, {})) == geometry::BlendMode::Effect);
    CHECK(geometry::blendModeOf(materialOf(40, 0x7f, {}, {})) == geometry::BlendMode::AlphaTest);
    CHECK(geometry::blendModeOf(materialOf(8, 0x02, {}, {})) ==
          geometry::BlendMode::Opaque); // no such byte in the files
    CHECK(geometry::blendValueOf(materialOf(50, 0x01, {}, {{41, 0.9f}})) == Approx(0.9f));
    CHECK(geometry::blendValueOf(materialOf(50, 0x01, {}, {})) == Approx(1.0f));
    CHECK(std::string(geometry::blendModeName(geometry::BlendMode::AlphaTest)) == "alphaTest");
}

TEST_CASE("the slots of a material are found by role through its class", "[geometry][material]")
{
    // Metal: normal map in 42, reflection in 43, mask in 44, specular colour in 49
    const geometry::Material metal =
        materialOf(36, 0x7f, {30, 42, 43, 44, 49}, {{45, 0.5f}, {46, 2.0f}, {47, 16.0f}, {52, 3.0f}});
    REQUIRE(geometry::normalMapOf(metal));
    CHECK(geometry::normalMapOf(metal)->field == 42);
    CHECK(geometry::reflectionMapOf(metal)->field == 43);
    CHECK(geometry::maskOf(metal)->field == 44);
    CHECK(geometry::specularColorMapOf(metal)->field == 49);
    const geometry::SpecularSettings highlight = geometry::specularOf(metal);
    CHECK(highlight.set);
    CHECK(highlight.power == Approx(16.0f));
    CHECK(highlight.strength == Approx(2.0f));

    // a per pixel default: the normal map sits in 50 and nothing else is named
    const geometry::Material perPixel = materialOf(10, std::nullopt, {30, 50}, {});
    REQUIRE(geometry::normalMapOf(perPixel));
    CHECK(geometry::normalMapOf(perPixel)->field == 50);
    CHECK(geometry::reflectionMapOf(perPixel) == nullptr);
    CHECK(geometry::maskOf(perPixel) == nullptr);
    CHECK_FALSE(geometry::specularOf(perPixel).set);

    // the vertex lit reflective: the cube map in 42, which is a normal map on Metal
    const geometry::Material reflective = materialOf(15, std::nullopt, {30, 42, 43}, {});
    CHECK(geometry::normalMapOf(reflective) == nullptr);
    CHECK(geometry::reflectionMapOf(reflective)->field == 42);

    // Relief states a power and no strength: the highlight then rides at one
    const geometry::Material relief = materialOf(38, 0x00, {30, 42, 44, 49}, {{45, 1.0f}, {47, 8.0f}});
    CHECK(geometry::specularOf(relief).set);
    CHECK(geometry::specularOf(relief).power == Approx(8.0f));
    CHECK(geometry::specularOf(relief).strength == Approx(1.0f));
    // and a metal that leaves the power to its default states no highlight
    CHECK_FALSE(geometry::specularOf(materialOf(36, std::nullopt, {30}, {{46, 1.0f}})).set);
    CHECK_FALSE(geometry::scalarOf(relief, 46));
    CHECK(geometry::scalarOf(relief, 47) == 8.0f);
    // a class the table does not know has no roles
    const geometry::Material odd = materialOf(55, 0x00, {30}, {{50, 1.0f}});
    CHECK(geometry::normalMapOf(odd) == nullptr);
    CHECK_FALSE(geometry::specularOf(odd).set);
}

TEST_CASE("the vertex alpha reaches the pixel on Reflective Per Pixel Lighting and Waterfall alone",
          "[geometry][material]")
{
    // ReflectivePPL and Waterfall multiply the whole colour by the material
    // colour; every other program writes Material.w, and WindPPL reads the
    // vertex alpha as the sign of the bitangent
    for (const geometry::MaterialClass& type : geometry::materialClasses()) {
        INFO(static_cast<int>(type.id));
        CHECK(type.vertexAlpha == (type.id == 18 || type.id == 50));
    }
}

TEST_CASE("every class reads the four bytes of the vertex colour as its programs do", "[geometry][material]")
{
    using Use = geometry::VertexByteUse;
    for (const geometry::MaterialClass& type : geometry::materialClasses()) {
        INFO(static_cast<int>(type.id));
        // the summary the viewport draws by says what the bytes say
        const bool tint =
            type.vertexBytes[0] == Use::Tint && type.vertexBytes[1] == Use::Tint && type.vertexBytes[2] == Use::Tint;
        CHECK((type.vertexColor == geometry::VertexColorUse::Tint) == tint);
        CHECK((type.vertexColor == geometry::VertexColorUse::LightOnly) == (type.vertexBytes[0] == Use::Light));
        CHECK((type.vertexColor == geometry::VertexColorUse::Ignored) == (type.vertexBytes[0] == Use::Unread));
        CHECK(type.vertexAlpha == (type.vertexBytes[3] == Use::Alpha));
    }
    // the wind and tree programs light by the red and move the vertex by the
    // green, which shakes it, and the blue, which bends it with the wind
    for (const int id : {27, 40, 42}) {
        INFO(id);
        const geometry::VertexBytes& bytes = geometry::materialClass(static_cast<u8>(id))->vertexBytes;
        CHECK(bytes[0] == Use::Light);
        CHECK(bytes[1] == Use::WindFlutter);
        CHECK(bytes[2] == Use::WindBend);
    }
    // their alpha: the pulse weight of the vertex lit wind, the sign of the
    // bitangent of the per pixel one, nothing to the tree
    CHECK(geometry::materialClass(27)->vertexBytes[3] == Use::WindPulse);
    CHECK(geometry::materialClass(42)->vertexBytes[3] == Use::BitangentSign);
    CHECK(geometry::materialClass(40)->vertexBytes[3] == Use::Unread);
    CHECK(geometry::materialClass(22)->vertexBytes[3] == Use::Unread);
    CHECK(std::string(geometry::vertexByteUseName(Use::WindBend)) == "windBend");
}

TEST_CASE("a corner of a card is its anchor plus its offset turned to the camera", "[geometry][material]")
{
    const Vec3 anchor{1.0f, 9.0f, -2.0f};
    const Vec3 offset{0.5f, 0.25f, -0.75f}; // right, along the line of sight, up
    // a camera in front of a model looks along -Z: the x of the offset stays
    // x, its z goes up and its y towards the camera
    const Vec3 front = geometry::placeCardCorner(anchor, offset, geometry::CardFrame{});
    CHECK(front.x == Approx(1.5f));
    CHECK(front.y == Approx(8.25f));
    CHECK(front.z == Approx(-1.75f));
    // a camera on the right of the model looks along -X: its right is -Z
    geometry::CardFrame side;
    side.right = Vec3{0.0f, 0.0f, -1.0f};
    side.back = Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 turned = geometry::placeCardCorner(anchor, offset, side);
    CHECK(turned.x == Approx(1.25f));
    CHECK(turned.y == Approx(8.25f));
    CHECK(turned.z == Approx(-2.5f));
}

TEST_CASE("a card looks away from the middle line of its crown and is tipped back by the angle", "[geometry][material]")
{
    const auto dot = [](const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const auto cross = [](const Vec3& a, const Vec3& b) {
        return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const Vec3 middle{1.0f, 2.0f, 1.0f};
    struct Case
    {
        Vec3 anchor;
        Vec3 level; // the level direction the card looks along
    };
    // off the line the card looks from the line to its anchor; on it, to the
    // front of the model
    for (const Case& c : {Case{{4.0f, 6.0f, 5.0f}, {0.6f, 0.0f, 0.8f}}, Case{{1.0f, 9.0f, 1.0f}, {0.0f, 0.0f, 1.0f}}}) {
        INFO(c.anchor.x);
        const geometry::CardFrame f = geometry::cardFrameAway(c.anchor, middle, 30.0f);
        // three unit axes, square to one another, right handed
        CHECK(dot(f.right, f.right) == Approx(1.0f));
        CHECK(dot(f.up, f.up) == Approx(1.0f));
        CHECK(dot(f.back, f.back) == Approx(1.0f));
        CHECK(dot(f.right, f.up) == Approx(0.0f).margin(1e-6));
        CHECK(dot(f.right, f.back) == Approx(0.0f).margin(1e-6));
        CHECK(dot(f.up, f.back) == Approx(0.0f).margin(1e-6));
        const Vec3 handed = cross(f.right, f.up);
        CHECK(handed.x == Approx(f.back.x).margin(1e-6));
        CHECK(handed.y == Approx(f.back.y).margin(1e-6));
        CHECK(handed.z == Approx(f.back.z).margin(1e-6));
        // up rises, back stands 30 degrees above level along the direction
        CHECK(f.up.y > 0.0f);
        CHECK(std::asin(f.back.y) * 180.0 / 3.14159265358979 == Approx(30.0));
        const float level = std::cos(30.0f * 3.14159265f / 180.0f);
        CHECK(f.back.x == Approx(c.level.x * level).margin(1e-6));
        CHECK(f.back.z == Approx(c.level.z * level).margin(1e-6));
    }
}

TEST_CASE("the two classes without light say so, and Fill carries a flat colour", "[geometry][material]")
{
    CHECK_FALSE(geometry::materialClass(22)->lit);
    CHECK_FALSE(geometry::materialClass(32)->lit);
    CHECK(geometry::materialClass(8)->lit);
    CHECK(geometry::materialClass(36)->lit);

    // fields 42, 43 and 44 are FillColorR, G and B; a field the record leaves
    // out is one, so a black fill states three zeroes and a white one nothing
    const geometry::FillColor black =
        geometry::fillColorOf(materialOf(22, 0x00, {}, {{42, 0.0f}, {43, 0.0f}, {44, 0.0f}}));
    CHECK(black.set);
    CHECK(black.r == Approx(0.0f));
    CHECK(black.g == Approx(0.0f));
    CHECK(black.b == Approx(0.0f));
    const geometry::FillColor white = geometry::fillColorOf(materialOf(22, 0x00, {}, {}));
    CHECK(white.set);
    CHECK(white.r == Approx(1.0f));
    CHECK(white.g == Approx(1.0f));
    CHECK(white.b == Approx(1.0f));
    const geometry::FillColor half = geometry::fillColorOf(materialOf(22, 0x00, {}, {{43, 0.5f}}));
    CHECK(half.r == Approx(1.0f));
    CHECK(half.g == Approx(0.5f));
    CHECK(half.b == Approx(1.0f));
    // no other class carries one: 42 is the normal map of Metal
    CHECK_FALSE(geometry::fillColorOf(materialOf(36, 0x00, {30, 42}, {})).set);
    CHECK_FALSE(geometry::fillColorOf(materialOf(32, 0x00, {30}, {})).set);
    CHECK_FALSE(geometry::fillColorOf(materialOf(55, 0x00, {30}, {})).set);
}

TEST_CASE("every material of the installation fits its class: records, slots, numbers and blend bytes",
          "[geometry][material][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    ContentRoot content(root);
    REQUIRE(content.valid());

    struct ClassCount
    {
        size_t records = 0;
        std::set<u32> slots;
        std::set<u32> numbers;
        std::map<u8, size_t> blendBytes;
        size_t withoutBlendByte = 0;
        std::set<u32> cubeSlots; // slots that point at the reflection maps namespace
    };
    std::map<u8, ClassCount> classes;
    size_t total = 0;
    // The colour map of a cut out Metal, Relief or Overlord record and the
    // mask its alpha comes out of: the picture the exporter builds is that
    // pair, and the census below says whether the colour map alone would name
    // it without meeting two different pictures under one file name.
    std::map<std::string, std::set<std::string>> masksOfColour;
    size_t cutoutPairs = 0;
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        REQUIRE(pack);
        const geometry::GeometryLoader loader(*pack);
        for (const container::AssetRecord* record : loader.materials()) {
            Result<geometry::Material> material = loader.loadMaterial(record->chunk);
            REQUIRE(material);
            ClassCount& count = classes[material->shaderClass];
            ++count.records;
            ++total;
            for (const geometry::TextureSlot& slot : material->textures) {
                count.slots.insert(slot.field);
                if (slot.chunk.rfind("[REFLECTIONMAPS]", 0) == 0) {
                    count.cubeSlots.insert(slot.field);
                }
            }
            for (const geometry::MaterialScalar& scalar : material->scalars) {
                count.numbers.insert(scalar.field);
            }
            if (material->flags) {
                ++count.blendBytes[*material->flags];
            } else {
                ++count.withoutBlendByte;
            }
            // the roles resolve to slots the record carries, never to a number
            const geometry::MaterialClass* type = geometry::materialClass(material->shaderClass);
            if (type == nullptr) {
                continue;
            }
            for (const u32 field : {type->normalMapField, type->reflectionMapField, type->reflectionMaskField,
                                    type->maskField, type->specularColorMapField}) {
                if (field != 0) {
                    CHECK_FALSE(geometry::scalarOf(*material, field));
                }
            }
            for (const u32 field : {type->specularPowerField, type->specularStrengthField, type->fresnelMinField,
                                    type->fresnelMaxField}) {
                if (field != 0) {
                    CHECK(material->slot(field) == nullptr);
                }
            }
            if (type->hasSpecular()) {
                const geometry::SpecularSettings highlight = geometry::specularOf(*material);
                // a power is stated on every record of the three classes, 0.1 to 100
                CHECK(highlight.set);
                CHECK(highlight.power > 0.0f);
                CHECK(highlight.power <= 100.0f);
            }
            if (type->alphaFromMask && geometry::blendModeOf(*material) != geometry::BlendMode::Opaque) {
                const geometry::TextureSlot* colour = material->diffuse();
                const geometry::TextureSlot* mask = geometry::maskOf(*material);
                if (colour != nullptr && mask != nullptr && !colour->chunk.empty() && !mask->chunk.empty()) {
                    masksOfColour[colour->chunk].insert(mask->chunk);
                    ++cutoutPairs;
                }
            }
        }
    }
    CHECK(total == 2969);
    REQUIRE(classes.size() == 15);

    // the records per class, as the notes count them
    const std::map<u8, size_t> expected{{8, 721}, {10, 464}, {15, 122}, {18, 48},  {22, 35},
                                        {27, 56}, {32, 28},  {36, 904}, {38, 421}, {40, 57},
                                        {42, 45}, {48, 23},  {50, 20},  {54, 24},  {55, 1}};
    for (const auto& [id, records] : expected) {
        INFO("class " << static_cast<int>(id));
        REQUIRE(classes.count(id) == 1);
        CHECK(classes[id].records == records);
    }

    // the slot set of every class is exactly what the table names plus the
    // colour map, and the numbers are the rest
    const auto slotsOf = [](const geometry::MaterialClass& type) {
        std::set<u32> out{geometry::materialField::kDiffuseMap};
        for (const u32 field : {type.normalMapField, type.reflectionMapField, type.reflectionMaskField, type.maskField,
                                type.specularColorMapField}) {
            if (field != 0) {
                out.insert(field);
            }
        }
        return out;
    };
    for (const geometry::MaterialClass& type : geometry::materialClasses()) {
        INFO(type.name);
        REQUIRE(classes.count(type.id) == 1);
        const ClassCount& count = classes[type.id];
        CHECK(count.slots == slotsOf(type));
        for (const u32 field : count.slots) {
            CHECK(count.numbers.count(field) == 0);
        }
        // the cube maps sit in the reflection slot and nowhere else
        if (type.reflectionMapField != 0) {
            CHECK(count.cubeSlots.count(type.reflectionMapField) == 1);
        }
        CHECK(count.cubeSlots.count(type.normalMapField) == 0);
        CHECK(count.cubeSlots.count(type.maskField) == 0);
    }
    CHECK(classes[36].numbers == std::set<u32>{41, 45, 46, 47, 50, 51, 52});
    CHECK(classes[38].numbers == std::set<u32>{45, 47, 50, 51});
    CHECK(classes[18].numbers == std::set<u32>{51, 52});
    CHECK(classes[22].numbers == std::set<u32>{31, 41, 42, 43, 44});
    CHECK(classes[40].numbers == std::set<u32>{52, 53});
    CHECK(classes[42].numbers == std::set<u32>{42, 51});
    CHECK(classes[48].numbers == std::set<u32>{31, 41, 52, 53, 54});
    CHECK(classes[50].numbers == std::set<u32>{31, 41, 50});
    CHECK(classes[54].numbers == std::set<u32>{45, 46, 47, 48, 52});

    // the blend byte: four values over the whole game, alpha test on every
    // leaf card, a byte on no reflective or Overlord record
    std::map<u8, size_t> bytes;
    size_t without = 0;
    for (const auto& [id, count] : classes) {
        for (const auto& [value, n] : count.blendBytes) {
            bytes[value] += n;
        }
        without += count.withoutBlendByte;
    }
    CHECK(bytes == std::map<u8, size_t>{{0x00, 1263}, {0x01, 203}, {0x06, 60}, {0x7f, 591}});
    CHECK(without == 852);
    CHECK(classes[40].blendBytes[0x7f] == 57);
    CHECK(classes[18].withoutBlendByte == 48);
    CHECK(classes[54].withoutBlendByte == 24);
    CHECK(classes[50].blendBytes[0x01] == 16);
    CHECK(classes[22].blendBytes[0x00] == 30);

    // The pictures the exporter builds out of a colour map and a mask: 253
    // records name such a pair, 156 colour maps among them, and one of those
    // is read through two different masks. That one record is why the file
    // written beside a document is named after both chunks and not after the
    // colour map alone.
    CHECK(cutoutPairs == 253);
    CHECK(masksOfColour.size() == 156);
    std::map<std::string, std::set<std::string>> shared;
    for (const auto& [colour, masks] : masksOfColour) {
        if (masks.size() > 1) {
            shared.emplace(colour, masks);
        }
    }
    REQUIRE(shared.size() == 1);
    CHECK(shared.begin()->first == "[MINION_BLACK]TX\\5");
    CHECK(shared.begin()->second == std::set<std::string>{"[MINION]TX\\28", "[MINION_BLACK]TX\\6"});
}
