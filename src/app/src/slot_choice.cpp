#include "slot_choice.hpp"

#include <th/core/strings.hpp>
#include <th/image/loader.hpp>

#include <filesystem>

namespace th::app {

namespace {

void addChoices(const container::Pack& pack, const std::string& relative, std::vector<SlotChoice>& out)
{
    for (const container::AssetRecord& record : pack.assetRecords()) {
        const std::array<u8, 4>& flag = record.record.flag;
        if (flag != image::recordClass::kTexture && flag != image::recordClass::kReflectionMap) {
            continue;
        }
        SlotChoice choice;
        choice.texture = lab::SlotTexture{record.chunk, record.name, relative, flag};
        choice.label = str::format("{} {}", record.chunk, record.name);
        if (!relative.empty()) {
            choice.label += str::format("  ({})", std::filesystem::path(relative).filename().string());
        }
        if (flag == image::recordClass::kReflectionMap) {
            choice.label += "  cube map";
        }
        out.push_back(std::move(choice));
    }
}

} // namespace

std::vector<SlotChoice> slotChoices(const container::Pack& own,
                                    const std::vector<std::pair<std::string, const container::Pack*>>& system)
{
    std::vector<SlotChoice> out;
    addChoices(own, {}, out);
    for (const auto& [relative, pack] : system) {
        if (pack != nullptr && lab::isSystemPack(relative)) {
            addChoices(*pack, relative, out);
        }
    }
    return out;
}

std::vector<const SlotChoice*> choicesOf(const std::vector<SlotChoice>& choices, const lab::MaterialSlot& slot,
                                         std::string_view filter)
{
    std::vector<const SlotChoice*> out;
    const std::string wanted = str::toLower(filter);
    for (const SlotChoice& choice : choices) {
        const bool cube = choice.texture.flag == image::recordClass::kReflectionMap;
        if (cube && slot.use != lab::TextureUse::Reflection) {
            continue;
        }
        if (wanted.empty() || str::toLower(choice.label).find(wanted) != std::string::npos) {
            out.push_back(&choice);
        }
    }
    return out;
}

Result<MaterialSwitch> readMaterialSwitch(std::string_view settings)
{
    MaterialSwitch out;
    for (const std::string& part : str::split(settings, ',')) {
        const size_t equals = part.find('=');
        const std::string key = str::toLower(part.substr(0, equals));
        const std::string value = equals == std::string::npos ? std::string() : part.substr(equals + 1);
        if (key == "slot" && !value.empty()) {
            out.slot = value;
        } else if (key == "texture" && !value.empty()) {
            out.texture = value;
        } else if (key == "confirm" && (value == "1" || value == "yes")) {
            out.confirm = true;
        } else {
            return Error(str::format("unknown material setting: {}", part));
        }
    }
    if (out.slot.empty() || out.texture.empty()) {
        return Error("--material names a slot and a texture: slot=<field|role>,texture=<chunk|pack|chunk>");
    }
    return out;
}

const SlotChoice* choiceNamed(const std::vector<SlotChoice>& choices, std::string_view texture)
{
    const size_t bar = texture.rfind('|');
    const std::string_view chunk = bar == std::string_view::npos ? texture : texture.substr(bar + 1);
    const std::string pack = bar == std::string_view::npos ? std::string() : std::string(texture.substr(0, bar));
    for (const SlotChoice& choice : choices) {
        if (choice.texture.chunk == chunk && str::iequals(choice.texture.pack, pack)) {
            return &choice;
        }
    }
    return nullptr;
}

} // namespace th::app
