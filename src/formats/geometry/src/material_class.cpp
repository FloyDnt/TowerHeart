#include <th/geometry/material_class.hpp>

#include <array>
#include <cmath>
#include <numbers>

namespace th::geometry {

namespace {

// The bytes of the colour element as the programs read them (the vertex
// programs of each family, the pixel programs where the alpha goes on).
using Use = VertexByteUse;
constexpr VertexBytes kTintAndAlpha{Use::Tint, Use::Tint, Use::Tint, Use::Alpha};
constexpr VertexBytes kNoColour{Use::Unread, Use::Unread, Use::Unread, Use::Unread};
// WindVL and WindVL_PL4 leave the alpha, the two Pulse5 programs read it
constexpr VertexBytes kWindVertexLit{Use::Light, Use::WindFlutter, Use::WindBend, Use::WindPulse};
// all four WindPPL programs; the two Pulse5 ones push by the green as well
constexpr VertexBytes kWindPerPixel{Use::Light, Use::WindFlutter, Use::WindBend, Use::BitangentSign};
constexpr VertexBytes kTree{Use::Light, Use::WindFlutter, Use::WindBend, Use::Unread};

// The table below is what the texture names of every slot, the sampler
// names of the pixel programs and the value ranges of the numbers say about
// each class; the type names are those of the editor of the game. One record
// a class, laid out by hand, so the formatter leaves it alone.
// clang-format off
constexpr std::array<MaterialClass, 14> kClasses{{
    {8, ShadingModel::DefaultVertexLit, "Default Vertex Lighting", "DefaultVL", "DefaultVL"},
    {10, ShadingModel::DefaultPerPixel, "Default Per Pixel Lighting", "DefaultPPL", "DefaultPPL", 50},
    {15, ShadingModel::ReflectiveVertexLit, "Reflective Vertex Lighting", "ReflectiveVL", "ReflectiveVL", 0, 42, 43},
    {18, ShadingModel::ReflectivePerPixel, "Reflective Per Pixel Lighting", "ReflectivePPL", "ReflectivePPL", 50, 42,
     43, 0, 0, 0, 0, 51, 52, 0, false, true, VertexColorUse::Tint, true, kTintAndAlpha},
    {22, ShadingModel::Fill, "Fill", "Default", "Fill", 0, 0, 0, 0, 0, 0, 0, 0, 0, 42, false, false,
     VertexColorUse::Ignored, false, kNoColour},
    {27, ShadingModel::WindVertexLit, "Wind Vertex Lighting", "WindVL", "DefaultVL", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
     false, true, VertexColorUse::LightOnly, false, kWindVertexLit},
    {32, ShadingModel::Unlit, "Default", "Default", "Default", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, false, false,
     VertexColorUse::Ignored, false, kNoColour},
    {36, ShadingModel::Metal, "Metal", "Metal", "Metal", 42, 43, 0, 44, 49, 47, 46, 45, 52, 0, true},
    {38, ShadingModel::Relief, "Relief", "Relief", "Relief", 42, 0, 0, 44, 49, 47, 0, 0, 0, 0, true},
    {40, ShadingModel::Tree, "Tree", "Tree", "Tree", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, false, true,
     VertexColorUse::LightOnly, false, kTree},
    {42, ShadingModel::WindPerPixel, "Wind Per Pixel Lighting", "WindPPL", "DefaultPPL", 50, 0, 0, 0, 0, 0, 0, 0, 0, 0,
     false, true, VertexColorUse::LightOnly, false, kWindPerPixel},
    {48, ShadingModel::Lava, "Lava", "Lava", "Lava"},
    {50, ShadingModel::Waterfall, "Waterfall", "Waterfall", "Waterfall", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, false, true,
     VertexColorUse::Tint, true, kTintAndAlpha},
    {54, ShadingModel::Overlord, "Overlord", "Overlord", "Overlord", 42, 43, 0, 44, 0, 47, 46, 45, 52, 0, true},
}};
// clang-format on

const TextureSlot* slotOfRole(const Material& material, u32 MaterialClass::* field)
{
    const MaterialClass* type = materialClass(material.shaderClass);
    if (type == nullptr || type->*field == 0) {
        return nullptr;
    }
    return material.slot(type->*field);
}

} // namespace

const char* shadingModelName(ShadingModel model)
{
    switch (model) {
    case ShadingModel::Unknown: return "unknown";
    case ShadingModel::DefaultVertexLit: return "defaultVertexLit";
    case ShadingModel::DefaultPerPixel: return "defaultPerPixel";
    case ShadingModel::ReflectiveVertexLit: return "reflectiveVertexLit";
    case ShadingModel::ReflectivePerPixel: return "reflectivePerPixel";
    case ShadingModel::Fill: return "fill";
    case ShadingModel::WindVertexLit: return "windVertexLit";
    case ShadingModel::Unlit: return "unlit";
    case ShadingModel::Metal: return "metal";
    case ShadingModel::Relief: return "relief";
    case ShadingModel::Tree: return "tree";
    case ShadingModel::WindPerPixel: return "windPerPixel";
    case ShadingModel::Lava: return "lava";
    case ShadingModel::Waterfall: return "waterfall";
    case ShadingModel::Overlord: return "overlord";
    }
    return "?";
}

const char* blendModeName(BlendMode mode)
{
    switch (mode) {
    case BlendMode::Opaque: return "opaque";
    case BlendMode::Blend: return "blend";
    case BlendMode::Effect: return "effect";
    case BlendMode::AlphaTest: return "alphaTest";
    }
    return "?";
}

const char* vertexColorUseName(VertexColorUse use)
{
    switch (use) {
    case VertexColorUse::Ignored: return "ignored";
    case VertexColorUse::Tint: return "tint";
    case VertexColorUse::LightOnly: return "lightOnly";
    }
    return "?";
}

const char* vertexByteUseName(VertexByteUse use)
{
    switch (use) {
    case VertexByteUse::Unread: return "unread";
    case VertexByteUse::Tint: return "tint";
    case VertexByteUse::Light: return "light";
    case VertexByteUse::Alpha: return "alpha";
    case VertexByteUse::WindFlutter: return "windFlutter";
    case VertexByteUse::WindBend: return "windBend";
    case VertexByteUse::WindPulse: return "windPulse";
    case VertexByteUse::BitangentSign: return "bitangentSign";
    }
    return "?";
}

const MaterialClass* materialClass(u8 shaderClass)
{
    for (const MaterialClass& type : kClasses) {
        if (type.id == shaderClass) {
            return &type;
        }
    }
    return nullptr;
}

std::span<const MaterialClass> materialClasses()
{
    return kClasses;
}

Vec3 placeCardCorner(const Vec3& anchor, const Vec3& offset, const CardFrame& frame)
{
    return Vec3{anchor.x + frame.right.x * offset.x + frame.up.x * offset.z + frame.back.x * offset.y,
                anchor.y + frame.right.y * offset.x + frame.up.y * offset.z + frame.back.y * offset.y,
                anchor.z + frame.right.z * offset.x + frame.up.z * offset.z + frame.back.z * offset.y};
}

CardFrame cardFrameAway(const Vec3& anchor, const Vec3& middle, f32 tipDegrees)
{
    // the level direction from the line to the anchor; an anchor on the line
    // (every sheet of one card) looks to the front
    f32 x = anchor.x - middle.x;
    f32 z = anchor.z - middle.z;
    const f32 reach = std::sqrt(x * x + z * z);
    if (reach > 1e-6f) {
        x /= reach;
        z /= reach;
    } else {
        x = 0.0f;
        z = 1.0f;
    }
    const f32 tip = tipDegrees * std::numbers::pi_v<f32> / 180.0f;
    const f32 c = std::cos(tip);
    const f32 s = std::sin(tip);
    CardFrame frame;
    frame.back = Vec3{x * c, s, z * c};
    // the sky less its share along back, which leaves a unit vector
    frame.up = Vec3{-x * s, c, -z * s};
    // up x back, which with a level direction (x, 0, z) is (z, 0, -x)
    frame.right = Vec3{z, 0.0f, -x};
    return frame;
}

BlendMode blendModeOf(const Material& material)
{
    if (!material.flags) {
        return BlendMode::Opaque;
    }
    switch (*material.flags) {
    case static_cast<u8>(BlendMode::Blend): return BlendMode::Blend;
    case static_cast<u8>(BlendMode::Effect): return BlendMode::Effect;
    case static_cast<u8>(BlendMode::AlphaTest): return BlendMode::AlphaTest;
    default: return BlendMode::Opaque;
    }
}

std::optional<f32> scalarOf(const Material& material, u32 field)
{
    for (const MaterialScalar& scalar : material.scalars) {
        if (scalar.field == field) {
            return scalar.value;
        }
    }
    return std::nullopt;
}

f32 blendValueOf(const Material& material)
{
    return scalarOf(material, materialField::kBlendValue).value_or(1.0f);
}

const TextureSlot* normalMapOf(const Material& material)
{
    return slotOfRole(material, &MaterialClass::normalMapField);
}

const TextureSlot* reflectionMapOf(const Material& material)
{
    return slotOfRole(material, &MaterialClass::reflectionMapField);
}

const TextureSlot* maskOf(const Material& material)
{
    return slotOfRole(material, &MaterialClass::maskField);
}

const TextureSlot* specularColorMapOf(const Material& material)
{
    return slotOfRole(material, &MaterialClass::specularColorMapField);
}

SpecularSettings specularOf(const Material& material)
{
    SpecularSettings out;
    const MaterialClass* type = materialClass(material.shaderClass);
    if (type == nullptr || !type->hasSpecular()) {
        return out;
    }
    const std::optional<f32> power = scalarOf(material, type->specularPowerField);
    if (!power) {
        return out;
    }
    out.power = *power;
    // Relief states no strength of its own; the highlight then rides at one
    out.strength = type->specularStrengthField ? scalarOf(material, type->specularStrengthField).value_or(1.0f) : 1.0f;
    out.set = true;
    return out;
}

FillColor fillColorOf(const Material& material)
{
    FillColor out;
    const MaterialClass* type = materialClass(material.shaderClass);
    if (type == nullptr || type->fillColorField == 0) {
        return out;
    }
    const u32 first = type->fillColorField;
    out.r = scalarOf(material, first).value_or(1.0f);
    out.g = scalarOf(material, first + 1).value_or(1.0f);
    out.b = scalarOf(material, first + 2).value_or(1.0f);
    out.set = true;
    return out;
}

} // namespace th::geometry
