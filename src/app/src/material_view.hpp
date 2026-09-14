#pragma once

#include "texture_frame.hpp"

#include <th/core/types.hpp>
#include <th/geometry/model.hpp>

#include <string>
#include <vector>

namespace th::app {

/// What one line of the Material section carries.
enum class MaterialRowKind
{
    Property, // shader class, blend byte
    Scalar,   // one number of the record under its field id
    Texture   // one texture slot
};

/// One line of the Material section of the inspector.
struct MaterialRow
{
    MaterialRowKind kind = MaterialRowKind::Property;
    std::string key;   // "Shader class", "Blend mode", "47 specular power", "30 diffuse map"
    std::string value; // "36 Metal", "0x7f alpha test", "10", "Green_Beetle_Color copy.DDS"
    std::string note;  // "missing" on a slot no reachable pack holds
    int slot = -1;     // index into Material::textures, -1 on every other row
};

/// Name of a texture slot, or empty when the field id is all that is known.
/// The schema of the shader class answers: field 42 is a normal map on Metal
/// and a number on the per pixel Wind class, whose normal map sits in field 50.
[[nodiscard]] std::string materialSlotLabel(u32 field, u8 shaderClass);

/// Name of a number of the record, or empty when the schema of the class
/// leaves it unnamed.
[[nodiscard]] std::string materialNumberLabel(u32 field, u8 shaderClass);

/// A number of the record as the section prints it, without trailing zeros.
[[nodiscard]] std::string materialNumber(f32 value);

/// The whole section: the shader class with the name of its type, the blend
/// byte ("-" when the record carries none), the numbers and the texture
/// slots, each group in field id order.
[[nodiscard]] std::vector<MaterialRow> materialRows(const geometry::Material& material);

/// Side of a slot thumbnail in the inspector, in pixels.
inline constexpr u32 kMaterialThumbnailSize = 48;

/// Box filtered copy of an opaque RGBA8 frame whose longest side is at most
/// `maxSide`; a frame that already fits comes back unchanged.
[[nodiscard]] TextureFrame scaleFrame(const TextureFrame& frame, u32 maxSide);

} // namespace th::app
