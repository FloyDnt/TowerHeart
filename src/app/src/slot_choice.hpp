#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/lab/slot_edit.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// A texture a slot of a material can name: one of the pack of the material,
/// or of a system pack (lab::isSystemPack()), with its class.
struct SlotChoice
{
    lab::SlotTexture texture; // `pack` empty for a texture of the pack of the material
    std::string label;        // "[FIRE_BEETLE]TX\2 Fire_Beetle_Specular_Color_Map.dds", "... (System.psp)"
};

/// The textures and cube maps of `own` (the pack of the material, as its
/// session holds it) and of each system pack, named by its path below the
/// game root beside it, in the order the packs list them.
[[nodiscard]] std::vector<SlotChoice>
slotChoices(const container::Pack& own, const std::vector<std::pair<std::string, const container::Pack*>>& system);

/// The choices a slot can take: textures, and cube maps where the slot is a
/// reflection; the label holds `filter` (case aside) when one is given.
[[nodiscard]] std::vector<const SlotChoice*> choicesOf(const std::vector<SlotChoice>& choices,
                                                       const lab::MaterialSlot& slot, std::string_view filter);

/// What the --material switch asks: the slot by its field or role, the texture
/// by its chunk or "<pack below the game root>|<chunk>", and whether the step
/// goes without the question. "slot=<field|role>,texture=<...>,confirm=1".
struct MaterialSwitch
{
    std::string slot;
    std::string texture;
    bool confirm = false;
};

[[nodiscard]] Result<MaterialSwitch> readMaterialSwitch(std::string_view settings);

/// The choice the switch names among `choices`.
[[nodiscard]] const SlotChoice* choiceNamed(const std::vector<SlotChoice>& choices, std::string_view texture);

} // namespace th::app
