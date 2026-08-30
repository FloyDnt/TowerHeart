#include <th/map/environment.hpp>

namespace th::map {

using container::AssetRecord;
using container::Entry;
using container::List;

namespace {

/// Class flag of an environment preset record.
constexpr std::array<u8, 4> kPresetFlag = {131, 0, 0, 4};

/// Class flag of an Environment Influencer template.
constexpr std::array<u8, 4> kInfluencerFlag = {3, 33, 70, 0};

namespace envField {
constexpr u32 kGlobalId = 22;
/// The preset an influencer switches to sits in a nested list of its record:
/// field 50 holds { 19 -> global id of the preset }. The top level field 19
/// is the -1 marker every record of every pack ends with.
constexpr u32 kInfluencerLink = 50;
constexpr u32 kInfluencerTarget = 19;
constexpr u32 kFogColour = 3022;
constexpr u32 kFogStart = 3023;
constexpr u32 kFogEnd = 3024;
constexpr u32 kAmbient = 3025;
constexpr u32 kLight0Colour = 3026;
constexpr u32 kLight0Dir = 3027; // three fields, x y z
constexpr u32 kLight1Colour = 3030;
constexpr u32 kLight1Dir = 3031;
constexpr u32 kHorizon = 3050;
constexpr u32 kWaterColour = 3057;
constexpr u32 kWaterAlpha = 3058;
} // namespace envField

f32 floatField(ByteSpan d, const List& fields, u32 id, f32 fallback)
{
    const Entry* e = fields.find(id);
    if (!e || e->size() < 4) {
        return fallback;
    }
    return container::readF32(d, *e);
}

/// A packed colour: bytes R, G, B upward from the low address, scaled to 0..1.
Vec3 colourField(ByteSpan d, const List& fields, u32 id)
{
    const Entry* e = fields.find(id);
    if (!e || e->size() < 3) {
        return {};
    }
    const auto at = [&](u64 i) { return static_cast<f32>(d[static_cast<size_t>(e->offset() + i)]) / 255.0f; };
    return Vec3{at(0), at(1), at(2)};
}

/// Three float fields id, id+1, id+2 as one vector; a missing component is
/// zero, the dropped default.
Vec3 vectorField(ByteSpan d, const List& fields, u32 id)
{
    return Vec3{floatField(d, fields, id, 0.0f), floatField(d, fields, id + 1, 0.0f),
                floatField(d, fields, id + 2, 0.0f)};
}

EnvironmentPreset presetOf(ByteSpan d, const List& fields)
{
    EnvironmentPreset preset;
    preset.fogColour = colourField(d, fields, envField::kFogColour);
    preset.fogStart = floatField(d, fields, envField::kFogStart, 0.0f);
    preset.fogEnd = floatField(d, fields, envField::kFogEnd, 0.0f);
    preset.ambient = colourField(d, fields, envField::kAmbient);
    preset.light0Colour = colourField(d, fields, envField::kLight0Colour);
    preset.light0Dir = vectorField(d, fields, envField::kLight0Dir);
    preset.light1Colour = colourField(d, fields, envField::kLight1Colour);
    preset.light1Dir = vectorField(d, fields, envField::kLight1Dir);
    preset.waterColour = colourField(d, fields, envField::kWaterColour);
    preset.waterAlpha = floatField(d, fields, envField::kWaterAlpha, 0.0f);
    preset.hasWater = fields.find(envField::kWaterColour) != nullptr;
    if (const Entry* ramp = fields.find(envField::kHorizon); ramp && ramp->size() >= kEnvironmentHorizonSlots * 4) {
        for (size_t slot = 0; slot < kEnvironmentHorizonSlots; ++slot) {
            const u64 at = ramp->offset() + slot * 4;
            preset.horizon[slot] = Vec3{static_cast<f32>(d[static_cast<size_t>(at)]) / 255.0f,
                                        static_cast<f32>(d[static_cast<size_t>(at + 1)]) / 255.0f,
                                        static_cast<f32>(d[static_cast<size_t>(at + 2)]) / 255.0f};
        }
    }
    return preset;
}

} // namespace

Result<EnvironmentPreset> findEnvironmentPreset(const container::Pack& pack, u32 id)
{
    for (const Entry& item : pack.topList().entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kRecords ||
            item.id == container::packItem::kEditorXml) {
            continue;
        }
        for (const AssetRecord& record : pack.recordsOf(item.id)) {
            if (record.record.flag != kPresetFlag) {
                continue;
            }
            const List& fields = record.record.list;
            const Entry* gid = fields.find(envField::kGlobalId);
            if (!gid || gid->size() < 4 || container::readU32(pack.bytes(), *gid) != id) {
                continue;
            }
            EnvironmentPreset preset = presetOf(pack.bytes(), fields);
            preset.chunk = record.chunk;
            preset.name = record.name;
            preset.id = id;
            return preset;
        }
    }
    return Error("no environment preset with the id " + std::to_string(id) + " in " + pack.header().title);
}

Result<EnvironmentPreset> parseEnvironmentFile(ByteSpan data)
{
    std::optional<List> fields = container::parseList(data, Span{0, data.size()});
    if (!fields || !fields->find(envField::kFogEnd)) {
        return Error("not an environment field list");
    }
    return presetOf(data, *fields);
}

std::vector<EnvironmentInfluencer> environmentInfluencers(const container::Pack& pack)
{
    std::vector<EnvironmentInfluencer> out;
    const ByteSpan d = pack.bytes();
    for (const Entry& item : pack.topList().entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kRecords ||
            item.id == container::packItem::kEditorXml) {
            continue;
        }
        for (const AssetRecord& record : pack.recordsOf(item.id)) {
            if (record.record.flag != kInfluencerFlag) {
                continue;
            }
            const List& fields = record.record.list;
            EnvironmentInfluencer influencer;
            influencer.name = record.name;
            if (const Entry* own = fields.find(envField::kGlobalId); own && own->size() >= 4) {
                influencer.templateId = container::readU32(d, *own);
            }
            if (const Entry* link = fields.find(envField::kInfluencerLink)) {
                if (std::optional<List> nested = container::parseList(d, *link)) {
                    if (const Entry* target = nested->find(envField::kInfluencerTarget);
                        target && target->size() >= 4) {
                        const u32 id = container::readU32(d, *target);
                        if (id != 0xFFFFFFFFu) {
                            influencer.environmentId = id;
                        }
                    }
                }
            }
            if (influencer.templateId != 0) {
                out.push_back(std::move(influencer));
            }
        }
    }
    return out;
}

} // namespace th::map
