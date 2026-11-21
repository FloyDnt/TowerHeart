#include <th/container/list.hpp>
#include <th/container/writer.hpp>
#include <th/core/strings.hpp>
#include <th/geometry/material_class.hpp>
#include <th/image/loader.hpp>
#include <th/lab/address.hpp>
#include <th/lab/slot_edit.hpp>

#include <algorithm>
#include <filesystem>

namespace th::lab {

namespace {

constexpr u32 kChunkField = 20;
constexpr u32 kNameField = 21;

bool isMaterial(const std::array<u8, 4>& flag)
{
    return flag[1] == 6 && flag[2] == 65 && flag[3] == 0;
}

/// The texture of the slot read as stored: "[A]TX\1 a.dds", or "empty".
std::string slotText(ByteSpan file, const container::Entry& field)
{
    const std::optional<container::List> block =
        field.size() > 4 ? container::parseList(file, field) : std::optional<container::List>();
    const container::Entry* chunk = block ? block->find(kChunkField) : nullptr;
    const container::Entry* name = block ? block->find(kNameField) : nullptr;
    if (chunk == nullptr && name == nullptr) {
        return "empty";
    }
    const std::string named = name ? container::readLengthString(file, *name) : std::string();
    return chunk ? str::format("{} {}", container::readLengthString(file, *chunk), named) : named;
}

/// The class a slot reads: a texture, or a cube map in a reflection.
std::optional<std::string> classRefusal(const MaterialSlot& slot, const SlotTexture& texture)
{
    const bool cube = texture.flag == image::recordClass::kReflectionMap;
    if (texture.flag == image::recordClass::kTexture || (cube && slot.use == TextureUse::Reflection)) {
        return std::nullopt;
    }
    return str::format("{} is of the class ({},{},{},{}): the {} slot reads a texture (61,0,65,0){}", texture.chunk,
                       static_cast<int>(texture.flag[0]), static_cast<int>(texture.flag[1]),
                       static_cast<int>(texture.flag[2]), static_cast<int>(texture.flag[3]), slot.role,
                       slot.use == TextureUse::Reflection ? " or a cube map (153,0,65,0)" : "");
}

/// The texture as the slot will name it: an own texture looked up and named
/// by its record, a texture of a system pack as given.
Result<SlotTexture> slotTarget(const EditableFile& file, const MaterialSlot& slot, const SlotTexture& texture)
{
    if (!texture.pack.empty()) {
        if (!isSystemPack(texture.pack)) {
            return Error(str::format("{} of {} is found by the game only on a map that loads {} too: a slot names a "
                                     "texture of its own pack or of System.psp, System Content1 or System Content2",
                                     texture.chunk, texture.pack, texture.pack));
        }
        if (texture.name.empty()) {
            return Error(str::format("the slot names {} of {} by its chunk and its name; the name is missing",
                                     texture.chunk, texture.pack));
        }
        if (std::optional<std::string> refusal = classRefusal(slot, texture)) {
            return Error(*refusal);
        }
        return texture;
    }
    const std::optional<container::AssetRecord> record = recordByChunk(file.bytes(), file.tops.front(), texture.chunk);
    if (!record) {
        return Error(str::format("no record of the pack carries the chunk {}", texture.chunk));
    }
    SlotTexture own{record->chunk, record->name, {}, record->record.flag};
    if (std::optional<std::string> refusal = classRefusal(slot, own)) {
        return Error(*refusal);
    }
    return own;
}

Result<Bytes> slotBlock(const EditableFile& file, const container::AssetRecord& material, const SlotTexture& texture)
{
    const container::Entry* ownChunk = material.record.list.find(kChunkField);
    const container::Entry* ownName = material.record.list.find(kNameField);
    if (ownChunk == nullptr || ownName == nullptr) {
        return Error(str::format("the material {} carries no chunk and name to lay the block out by", material.chunk));
    }
    const FieldCodec codec{FieldType::String, false, false};
    const auto stored = [&](const container::Entry& entry) {
        return file.bytes().subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
    };
    Result<Bytes> chunk = encodeValue(codec, stored(*ownChunk), EditValue{texture.chunk, false});
    Result<Bytes> name =
        chunk ? encodeValue(codec, stored(*ownName), EditValue{texture.name, false}) : Result<Bytes>(chunk.error());
    if (!name) {
        return name.error();
    }
    const std::array<container::NewListEntry, 2> entries{container::NewListEntry{kChunkField, *chunk},
                                                         container::NewListEntry{kNameField, *name}};
    return container::buildList(entries);
}

} // namespace

std::vector<MaterialSlot> slotsOfClass(u8 shaderClass)
{
    const geometry::MaterialClass* cls = geometry::materialClass(shaderClass);
    if (cls == nullptr) {
        return {};
    }
    std::vector<MaterialSlot> out{{geometry::materialField::kDiffuseMap, TextureUse::Colour, "colour map"}};
    const auto add = [&](u32 field, TextureUse use, const char* role) {
        if (field != 0) {
            out.push_back(MaterialSlot{field, use, role});
        }
    };
    add(cls->normalMapField, TextureUse::Normal, "normal map");
    add(cls->maskField, TextureUse::Mask, "mask");
    add(cls->specularColorMapField, TextureUse::Specular, "specular colour");
    add(cls->reflectionMapField, TextureUse::Reflection, "reflection");
    add(cls->reflectionMaskField, TextureUse::Mask, "reflection mask");
    return out;
}

Result<MaterialSlot> slotOfWord(u8 shaderClass, std::string_view word)
{
    const std::string wanted = str::toLower(word);
    std::string known;
    for (const MaterialSlot& slot : slotsOfClass(shaderClass)) {
        const std::string role = slot.role;
        const std::string first = role.substr(0, role.find(' '));
        if (wanted == std::to_string(slot.field) || wanted == role || (wanted == first && role != "reflection mask")) {
            return slot;
        }
        known += str::format("{}{} ({})", known.empty() ? "" : ", ", slot.field, slot.role);
    }
    return Error(str::format("{} is no slot of a material of class {}: its slots are {}", word,
                             static_cast<int>(shaderClass), known.empty() ? std::string("none known") : known));
}

bool isSystemPack(std::string_view relative)
{
    const std::string name = str::toLower(std::filesystem::path(std::string(relative)).filename().string());
    return name == "system.psp" || name == "system content1.prp" || name == "system content2.prp";
}

Result<FieldEdit> setMaterialSlot(const EditableFile& file, std::string_view material, u32 field,
                                  const SlotTexture& texture)
{
    if (file.kind != container::FileKind::ResourcePack || file.tops.empty()) {
        return Error("a slot is set in a material of a pack; this file is no pack");
    }
    const std::optional<container::AssetRecord> record = recordByChunk(file.bytes(), file.tops.front(), material);
    if (!record || !isMaterial(record->record.flag)) {
        return Error(record ? str::format("{} is no material: its class is {}", material, record->record.flagText())
                            : str::format("no record of the pack carries the chunk {}", material));
    }
    Result<MaterialSlot> slot = slotOfWord(record->record.flag[0], std::to_string(field));
    Result<SlotTexture> target = slot ? slotTarget(file, *slot, texture) : Result<SlotTexture>(slot.error());
    const container::Entry* stored = record->record.list.find(field);
    if (target && stored == nullptr) {
        return Error(str::format("the material {} carries no field {}, the {} slot", record->name, field, slot->role));
    }
    Result<Bytes> block = target ? slotBlock(file, *record, *target) : Result<Bytes>(target.error());
    Result<RecordPlace> place =
        block ? findRecord(file, record->span, Scope::Pack) : Result<RecordPlace>(block.error());
    Result<FieldPlace> at =
        place ? placeInRecord(file, *place, std::to_string(field)) : Result<FieldPlace>(place.error());
    Result<container::EntryReplacement> written =
        at ? replaceAt(file, *at, *block) : Result<container::EntryReplacement>(at.error());
    if (!written) {
        return written.error();
    }
    FieldEdit out;
    out.oldValue = slotText(file.bytes(), *stored);
    out.newValue = str::format("{} {}", target->chunk, target->name);
    out.oldSize = file.size();
    out.newSize = written->bytes.size();
    out.file = std::move(written->bytes);
    out.lists = std::move(written->lists);
    return out;
}

} // namespace th::lab
