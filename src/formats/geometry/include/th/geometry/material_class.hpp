#pragma once

#include <th/core/types.hpp>
#include <th/geometry/model.hpp>

#include <array>
#include <optional>
#include <string_view>

// What the shader class of a material record selects. The first flag byte of
// a material names one of the material types of the engine, each drawn by one
// family of the vertex and pixel programs stored in the system pack; the type
// decides which field is which texture slot and what the numbers feed.
namespace th::geometry {

/// Shading model a material class selects. The names are the ones the editor
/// of the game gives the types.
enum class ShadingModel : u8
{
    Unknown,
    DefaultVertexLit,    // class 8: colour map, lit per vertex
    DefaultPerPixel,     // class 10: colour and normal map, lit per pixel
    ReflectiveVertexLit, // class 15: colour map and a cube reflection with its mask
    ReflectivePerPixel,  // class 18: the same plus a normal map and a fresnel pair
    Fill,                // class 22: one flat colour, no map
    WindVertexLit,       // class 27: foliage swayed by the wind, lit per vertex
    Unlit,               // class 32: the colour map as it is
    Metal,               // class 36: normal map, cube reflection, mask, specular colour map
    Relief,              // class 38: the same set with a height mask instead of a reflection
    Tree,                // class 40: leaf cards shaded by the crown
    WindPerPixel,        // class 42: swayed and lit per pixel through a normal map
    Lava,                // class 48: colour map warped by a distortion
    Waterfall,           // class 50: colour map scrolled along v
    Overlord             // class 54: the armour of the player, a metal with its own light
};

[[nodiscard]] const char* shadingModelName(ShadingModel model);

/// The byte of field 40. Absent on 852 records, which draw opaque.
///
/// Mode 6 is the one the light beams, the fire and the magic shields carry,
/// which is where the name comes from; whether the engine adds such a surface
/// instead of blending it stays a guess off those names, as the executable
/// holds no string for any of the four modes and no program decides it.
enum class BlendMode : u8
{
    Opaque = 0x00,
    Blend = 0x01,     // alpha blending, the alpha scaled by the blend value of field 41
    Effect = 0x06,    // the mode of light beams, fire and magic shields
    AlphaTest = 0x7f, // cut out where the alpha is below the threshold
};

[[nodiscard]] const char* blendModeName(BlendMode mode);

/// What the vertex program of a class does with the colour element of a
/// vertex (AttributeUsage::Color). Read off the byte code of every program
/// that declares a colour input: the lit colour is multiplied by the whole
/// colour on most classes, by its red alone on the wind and tree classes
/// (their green and blue are deform weights), and the Fill and unlit Default
/// programs declare no colour input at all.
enum class VertexColorUse : u8
{
    Ignored,
    Tint,      // lit colour * rgb
    LightOnly, // lit colour * red; green and blue sway the vertex in the wind
};

[[nodiscard]] const char* vertexColorUseName(VertexColorUse use);

/// What the vertex programs of a class make of one byte of the colour element,
/// which reaches a program as red, green, blue and alpha in x, y, z and w.
/// Read off the byte code of every program of the class; a byte only some
/// programs of the class read is named for what those make of it.
enum class VertexByteUse : u8
{
    Unread,
    Tint,  // one channel of the colour the lit colour is multiplied by
    Light, // the whole lit colour is multiplied by it, so it is a grey
    Alpha, // multiplied into the alpha of the pixel
    /// Amplitude of a shake of the vertex about its place on all three axes,
    /// its phase taken from the world position of the vertex.
    WindFlutter,
    /// Weight of a push along the wind on the ground plane, which grows with
    /// the height of the vertex.
    WindBend,
    /// Weight of a push away from up to five pulse points, held to the
    /// weight; the Pulse5 programs read it, the others leave it.
    WindPulse,
    /// The bitangent is scaled by 1 - 2 * byte / 255: its sign.
    BitangentSign,
};

[[nodiscard]] const char* vertexByteUseName(VertexByteUse use);

/// The use of red, green, blue and alpha, in that order.
using VertexBytes = std::array<VertexByteUse, 4>;

/// Field ids shared by every class: the colour map, the blend byte and the
/// blend value. Every other id changes meaning with the class.
namespace materialField {
inline constexpr u32 kDiffuseMap = 30;
inline constexpr u32 kDepthWriteMode = 31; // four bytes, zero whenever present
inline constexpr u32 kBlendMode = 40;      // one byte, see BlendMode
inline constexpr u32 kBlendValue = 41;     // alpha multiplier of a blended material
} // namespace materialField

/// One material class: its type, the shader family drawing it and which field
/// holds which slot or number. A field id of zero means the class has no
/// such slot or number.
struct MaterialClass
{
    u8 id = 0;
    ShadingModel model = ShadingModel::Unknown;
    std::string_view name;         // type name of the editor, "Metal"
    std::string_view vertexShader; // base name of the vertex program family, "Metal" for Metal and MetalW2
    std::string_view pixelShader;  // base name of the pixel program family
    u32 normalMapField = 0;
    u32 reflectionMapField = 0;  // a cube map of the reflection maps namespace
    u32 reflectionMaskField = 0; // plane texture scaling the reflection
    u32 maskField = 0;           // red alpha, green specular, blue reflection or relief height
    u32 specularColorMapField = 0;
    u32 specularPowerField = 0;    // exponent of the highlight
    u32 specularStrengthField = 0; // multiplier of highlight and reflection
    u32 fresnelMinField = 0;
    u32 fresnelMaxField = 0;
    /// The red of the flat colour; green and blue follow in the next two ids.
    u32 fillColorField = 0;
    /// The pixel program writes the red channel of the mask as alpha, so the
    /// blend byte reads that channel and not the alpha of the colour map.
    bool alphaFromMask = false;
    /// The program lights the surface; false on Fill and Unlit.
    bool lit = true;
    /// How the vertex program reads the colour element of a vertex.
    VertexColorUse vertexColor = VertexColorUse::Tint;
    /// The alpha of the colour element reaches the alpha of the pixel. Only
    /// the Reflective Per Pixel and Waterfall programs multiply the whole
    /// colour by the material colour (the four point light variants of the
    /// first still write the material alpha); every other class writes the
    /// alpha of the material, and the wind programs read the vertex alpha as
    /// a pulse weight (vertex lit) or as the sign of the bitangent (per pixel).
    bool vertexAlpha = false;
    /// What the programs make of each byte of the colour element. The wind
    /// and tree programs light by the red alone and move the vertex by the
    /// green and the blue; Fill and the unlit Default declare no colour.
    VertexBytes vertexBytes{VertexByteUse::Tint, VertexByteUse::Tint, VertexByteUse::Tint, VertexByteUse::Unread};

    [[nodiscard]] bool hasNormalMap() const { return normalMapField != 0; }
    [[nodiscard]] bool hasSpecular() const { return specularPowerField != 0; }
};

/// The class behind a shader class byte, or null for a byte the table does
/// not know (the single record of class 55).
[[nodiscard]] const MaterialClass* materialClass(u8 shaderClass);

/// Every class of the table, in ascending id order.
[[nodiscard]] std::span<const MaterialClass> materialClasses();

/// The way a card of the Tree class faces, as game space axes. The vertex
/// program of the class places a corner at the anchor of its card (position1)
/// plus the whole corner offset (position) turned by a rotation the engine
/// hands it every frame, which faces each card to the camera; the offset holds
/// x along the right of the card, z along its up and y along the line of
/// sight. The default is an upright card that faces +Z.
struct CardFrame
{
    Vec3 right{1.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    Vec3 back{0.0f, 0.0f, 1.0f}; // the way the card faces, towards its viewer
};

/// A corner of a card where the Tree program puts it for a camera of this
/// frame: anchor + right * offset.x + up * offset.z + back * offset.y.
[[nodiscard]] Vec3 placeCardCorner(const Vec3& anchor, const Vec3& offset, const CardFrame& frame);

/// The frame of one card of a sheet laid out with no camera to turn to: the
/// card looks away from the upright line through `middle`, level towards its
/// anchor (towards +Z, the front of the model, for an anchor on that line),
/// tipped back by `tipDegrees` towards the sky; up is the sky brought into the
/// plane of the card and right = up x back.
[[nodiscard]] CardFrame cardFrameAway(const Vec3& anchor, const Vec3& middle, f32 tipDegrees);

/// Blend mode of a material out of its field 40; Opaque when the record
/// carries none or a byte the table does not know.
[[nodiscard]] BlendMode blendModeOf(const Material& material);

/// A number of the record, or nothing when the field is left to its default.
[[nodiscard]] std::optional<f32> scalarOf(const Material& material, u32 field);

/// Alpha multiplier of a blended material: field 41, one when absent.
[[nodiscard]] f32 blendValueOf(const Material& material);

/// The slot of the given role for the class of the material, null when the
/// class has no such slot or the record leaves it empty.
[[nodiscard]] const TextureSlot* normalMapOf(const Material& material);
[[nodiscard]] const TextureSlot* reflectionMapOf(const Material& material);
[[nodiscard]] const TextureSlot* maskOf(const Material& material);
[[nodiscard]] const TextureSlot* specularColorMapOf(const Material& material);

/// Highlight of a lit material as the record states it.
struct SpecularSettings
{
    f32 power = 0.0f;    // exponent, 0.1 to 100 in the files
    f32 strength = 0.0f; // multiplier of the highlight
    bool set = false;    // the class has a highlight and the record states a power
};

[[nodiscard]] SpecularSettings specularOf(const Material& material);

/// The flat colour of a class that has one. Every component is one where the
/// record leaves its field out, which is how the files spell white: a black
/// fill writes three zeroes and a white one writes nothing.
struct FillColor
{
    f32 r = 1.0f;
    f32 g = 1.0f;
    f32 b = 1.0f;
    bool set = false; // the class carries a flat colour at all
};

[[nodiscard]] FillColor fillColorOf(const Material& material);

} // namespace th::geometry
