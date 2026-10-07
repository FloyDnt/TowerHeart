#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>

#include <algorithm>
#include <map>
#include <optional>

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
constexpr u32 kRangeStart = 3020;
constexpr u32 kRangeEnd = 3021;
constexpr u32 kFogColour = 3022;
constexpr u32 kFogStart = 3023;
constexpr u32 kFogEnd = 3024;
constexpr u32 kAmbient = 3025;
constexpr u32 kLight0Colour = 3026;
constexpr u32 kLight0Dir = 3027; // three fields, x y z
constexpr u32 kLight1Colour = 3030;
constexpr u32 kLight1Dir = 3031;
constexpr u32 kSunColour = 3038;
constexpr u32 kGlareAdditive = 3039;
constexpr u32 kAvatarLightColour = 3042;
constexpr u32 kSky = 3050;
constexpr u32 kWaterColour = 3057;
constexpr u32 kWaterAlpha = 3058;
constexpr u32 kWaveScaleA = 3059;
constexpr u32 kWaveScaleB = 3067;
constexpr u32 kWaterSpecularColour = 3070;
constexpr u32 kWaterSpecularPower = 3071;
constexpr u32 kAvatarLightRadius = 4301;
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
    preset.rangeStart = floatField(d, fields, envField::kRangeStart, 0.0f);
    preset.rangeEnd = floatField(d, fields, envField::kRangeEnd, 0.0f);
    preset.fogColour = colourField(d, fields, envField::kFogColour);
    preset.fogStart = floatField(d, fields, envField::kFogStart, 0.0f);
    preset.fogEnd = floatField(d, fields, envField::kFogEnd, 0.0f);
    preset.ambient = colourField(d, fields, envField::kAmbient);
    preset.light0Colour = colourField(d, fields, envField::kLight0Colour);
    preset.light0Dir = vectorField(d, fields, envField::kLight0Dir);
    preset.light1Colour = colourField(d, fields, envField::kLight1Colour);
    preset.light1Dir = vectorField(d, fields, envField::kLight1Dir);
    preset.sunColour = colourField(d, fields, envField::kSunColour);
    preset.hasSun = fields.find(envField::kSunColour) != nullptr;
    preset.glareAdditive = floatField(d, fields, envField::kGlareAdditive, 0.0f);
    preset.avatarLightColour = colourField(d, fields, envField::kAvatarLightColour);
    preset.avatarLightRadius = floatField(d, fields, envField::kAvatarLightRadius, 0.0f);
    preset.waterColour = colourField(d, fields, envField::kWaterColour);
    preset.waterAlpha = floatField(d, fields, envField::kWaterAlpha, 0.0f);
    preset.hasWater = fields.find(envField::kWaterColour) != nullptr;
    preset.waterSpecularColour = colourField(d, fields, envField::kWaterSpecularColour);
    preset.waterSpecularPower = floatField(d, fields, envField::kWaterSpecularPower, 0.0f);
    preset.waveScaleA = floatField(d, fields, envField::kWaveScaleA, 1.0f);
    preset.waveScaleB = floatField(d, fields, envField::kWaveScaleB, preset.waveScaleA);
    if (const Entry* grid = fields.find(envField::kSky); grid && grid->size() >= kSkyCells * 4) {
        for (size_t cell = 0; cell < kSkyCells; ++cell) {
            const u64 at = grid->offset() + cell * 4;
            preset.sky[cell] = Vec3{static_cast<f32>(d[static_cast<size_t>(at)]) / 255.0f,
                                    static_cast<f32>(d[static_cast<size_t>(at + 1)]) / 255.0f,
                                    static_cast<f32>(d[static_cast<size_t>(at + 2)]) / 255.0f};
        }
    }
    return preset;
}

/// Calls `fn(record, globalId)` for every preset record of the pack.
template <typename Fn>
void forEachPreset(const container::Pack& pack, Fn&& fn)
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
            const Entry* gid = record.record.list.find(envField::kGlobalId);
            if (!gid || gid->size() < 4) {
                continue;
            }
            if (!fn(record, container::readU32(pack.bytes(), *gid))) {
                return;
            }
        }
    }
}

} // namespace

Result<EnvironmentPreset> findEnvironmentPreset(const container::Pack& pack, u32 id)
{
    std::optional<EnvironmentPreset> found;
    forEachPreset(pack, [&](const AssetRecord& record, u32 gid) {
        if (gid != id) {
            return true;
        }
        EnvironmentPreset preset = presetOf(pack.bytes(), record.record.list);
        preset.chunk = record.chunk;
        preset.name = record.name;
        preset.id = id;
        found = std::move(preset);
        return false;
    });
    if (found) {
        return *found;
    }
    return Error("no environment preset with the id " + std::to_string(id) + " in " + pack.header().title);
}

std::vector<EnvironmentPreset> environmentPresets(const container::Pack& pack)
{
    std::vector<EnvironmentPreset> out;
    forEachPreset(pack, [&](const AssetRecord& record, u32 gid) {
        EnvironmentPreset preset = presetOf(pack.bytes(), record.record.list);
        preset.chunk = record.chunk;
        preset.name = record.name;
        preset.id = gid;
        out.push_back(std::move(preset));
        return true;
    });
    return out;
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

std::vector<EnvironmentZone> environmentZones(const Map& map, const std::vector<EnvironmentInfluencer>& influencers)
{
    std::map<u32, const EnvironmentInfluencer*> byTemplate;
    for (const EnvironmentInfluencer& influencer : influencers) {
        byTemplate.emplace(influencer.templateId, &influencer);
    }
    std::vector<EnvironmentZone> out;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const EntityGroup& group = map.groups[g];
        for (size_t i = 0; i < group.entities.size(); ++i) {
            const Entity& entity = group.entities[i];
            const auto found = byTemplate.find(entity.templateId);
            if (found == byTemplate.end()) {
                continue;
            }
            EnvironmentZone zone;
            zone.entityId = entity.id;
            zone.group = static_cast<u32>(g);
            zone.entity = static_cast<u32>(i);
            zone.templateId = entity.templateId;
            zone.environmentId = found->second->environmentId;
            zone.templateName = found->second->name;
            zone.scriptName = entity.scriptName;
            zone.position = entity.position;
            if (entity.hasZoneRange) {
                zone.rangeStart = entity.zoneStart;
                zone.rangeEnd = entity.zoneEnd;
                zone.ownRange = true;
            }
            out.push_back(std::move(zone));
        }
    }
    return out;
}

std::vector<ResolvedZone> resolveEnvironmentZones(const Map& map, const TemplateIndex& templates,
                                                  const PackSource& packs)
{
    std::vector<EnvironmentInfluencer> influencers;
    for (const std::filesystem::path& file : packsOfResourceTable(map, templates)) {
        Result<std::shared_ptr<const container::Pack>> pack = packs(file);
        if (!pack) {
            continue;
        }
        for (EnvironmentInfluencer& influencer : environmentInfluencers(**pack)) {
            const bool seen =
                std::any_of(influencers.begin(), influencers.end(), [&influencer](const EnvironmentInfluencer& known) {
                    return known.templateId == influencer.templateId;
                });
            if (!seen && influencer.environmentId != 0) {
                influencers.push_back(std::move(influencer));
            }
        }
    }
    std::map<u32, std::optional<EnvironmentPreset>> presets;
    std::vector<ResolvedZone> out;
    for (EnvironmentZone& zone : environmentZones(map, influencers)) {
        ResolvedZone entry;
        auto found = presets.find(zone.environmentId);
        if (found == presets.end()) {
            std::optional<EnvironmentPreset> preset;
            for (const std::filesystem::path& file : packsForGlobalId(map, templates, zone.environmentId)) {
                Result<std::shared_ptr<const container::Pack>> pack = packs(file);
                if (!pack) {
                    continue;
                }
                if (Result<EnvironmentPreset> read = findEnvironmentPreset(**pack, zone.environmentId)) {
                    preset = std::move(*read);
                    break;
                }
            }
            found = presets.emplace(zone.environmentId, std::move(preset)).first;
        }
        if (found->second) {
            entry.presetName = found->second->name;
            entry.presetFound = true;
            if (!zone.ownRange) {
                zone.rangeStart = found->second->rangeStart;
                zone.rangeEnd = found->second->rangeEnd;
            }
        }
        entry.zone = std::move(zone);
        out.push_back(std::move(entry));
    }
    return out;
}

} // namespace th::map
