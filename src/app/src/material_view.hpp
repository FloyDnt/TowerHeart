#pragma once

#include "texture_frame.hpp"

#include <th/core/types.hpp>
#include <th/geometry/model.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// What one line of the Material section carries.
enum class MaterialRowKind
{
    Property, // shader class, flag byte
    Scalar,   // one number of the record under its field id
    Texture   // one texture slot
};

/// One line of the Material section of the inspector.
struct MaterialRow
{
    MaterialRowKind kind = MaterialRowKind::Property;
    std::string key;   // "Shader class", "Flags", "47", "30 diffuse"
    std::string value; // "36", "0x7f", "10", "Green_Beetle_Color copy.DDS"
    std::string note;  // "missing" on a slot no reachable pack holds
    int slot = -1;     // index into Material::textures, -1 on every other row
};

/// Name of a texture slot, or empty when the field id is all that is known.
/// Only field 30 means the same thing in every shader class: field 42 is a
/// normal map on some classes and a number on others, and the normal map of
/// those others sits in field 50, so the class decides both.
[[nodiscard]] std::string_view materialSlotLabel(u32 field, u8 shaderClass);

/// A number of the record as the section prints it, without trailing zeros.
[[nodiscard]] std::string materialNumber(f32 value);

/// The whole section: the shader class, the byte of field 40 ("-" when the
/// record carries none), the numbers and the texture slots, each group in
/// field id order.
[[nodiscard]] std::vector<MaterialRow> materialRows(const geometry::Material& material);

/// Side of a slot thumbnail in the inspector, in pixels.
inline constexpr u32 kMaterialThumbnailSize = 48;

/// Box filtered copy of an opaque RGBA8 frame whose longest side is at most
/// `maxSide`; a frame that already fits comes back unchanged.
[[nodiscard]] TextureFrame scaleFrame(const TextureFrame& frame, u32 maxSide);

} // namespace th::app
