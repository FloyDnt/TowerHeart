#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/texture_forms.hpp>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// A slot a material class reads: its field and the use the role gives the
/// texture; a reflection reads a cube map (153,0,65,0) as well as a texture.
struct MaterialSlot
{
    u32 field = 0;
    TextureUse use = TextureUse::Colour;
    const char* role = ""; // "colour map", "normal map", "mask", "reflection mask", "reflection", "specular colour"
};

/// The slots of a material class, the colour map first; none for a class the
/// table does not know.
[[nodiscard]] std::vector<MaterialSlot> slotsOfClass(u8 shaderClass);

/// The slot of a material class a word names: its field ("30") or its role
/// ("normal map", "normal").
[[nodiscard]] Result<MaterialSlot> slotOfWord(u8 shaderClass, std::string_view word);

/// A pack no map names whose textures the slots of the other packs name: the
/// game holds System.psp, System Content1 and System Content2 whatever the map
/// (none of the 37 maps names one, 1 374 slots of other packs name their
/// textures). `relative` is the path below the game root.
[[nodiscard]] bool isSystemPack(std::string_view relative);

/// A texture a slot is set to: its chunk and its name, and the pack that holds
/// it when it is not the pack of the material (a path below the game root).
struct SlotTexture
{
    std::string chunk;
    std::string name;
    std::string pack;
    /// The class of the record of another pack as its pack holds it
    /// (loadSlotTexture() reads it); the class of an own texture is read from
    /// the pack of the material.
    std::array<u8, 4> flag{};
};

/// The material `material` of the pack with its slot `field` set to the
/// texture, the block {20 chunk, 21 name} written where the field holds a
/// block or the one byte empty list, every list above laid out again. A
/// texture of the own pack is looked up there and takes the name its record
/// carries; one of another pack takes the name given. Refused: a material the
/// pack does not hold, a field that is no slot of its class or that the record
/// does not carry, a texture of the own pack it does not hold or of a class
/// the slot does not read (a cube map outside a reflection), a texture of
/// another pack that is no system pack, since the game finds it only on a map
/// that loads that pack too, or whose class was not read.
[[nodiscard]] Result<FieldEdit> setMaterialSlot(const EditableFile& file, std::string_view material, u32 field,
                                                const SlotTexture& texture);

} // namespace th::lab
