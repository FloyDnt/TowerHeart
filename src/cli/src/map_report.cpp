#include "map_report.hpp"

#include <th/core/strings.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace th::cli {

std::string familyName(map::EntityFamily family)
{
    switch (family) {
    case map::EntityFamily::Logic: return "logic";
    case map::EntityFamily::Item: return "item";
    case map::EntityFamily::LightOrZone: return "light_zone";
    case map::EntityFamily::DestructibleProp: return "prop";
    case map::EntityFamily::Spawner: return "spawner";
    case map::EntityFamily::Object: return "object";
    case map::EntityFamily::Structure: return "structure";
    }
    return "unknown";
}

f32 resolvedScale(const map::ObjectTemplate* tpl, const map::Entity& entity)
{
    if (tpl == nullptr) {
        return 1.0f;
    }
    const f32 min = tpl->scaleMin;
    const f32 max = tpl->scaleMax;
    if (!(max > min)) {
        return 1.0f;
    }
    if (!entity.seedPresent) {
        // an entity that was never rolled stands at its stored size
        return std::clamp(1.0f, min, max);
    }
    return min + (max - min) * static_cast<f32>(entity.seed) / 255.0f;
}

f32 yawDegrees(const Quat& rotation)
{
    const f32 length = std::sqrt(rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z +
                                 rotation.w * rotation.w);
    if (length <= 0.0f) {
        return 0.0f;
    }
    const f32 x = rotation.x / length;
    const f32 y = rotation.y / length;
    const f32 z = rotation.z / length;
    const f32 w = rotation.w / length;
    // third column of the rotation matrix glm::mat4_cast(quat(w, x, y, z))
    // builds: the local +Z axis carried into world space, dropped to the
    // ground plane
    const f32 worldZx = 2.0f * (x * z + y * w);
    const f32 worldZz = 1.0f - 2.0f * (x * x + y * y);
    constexpr f32 kRadToDeg = 180.0f / 3.14159265358979323846f;
    return std::atan2(worldZx, worldZz) * kRadToDeg;
}

MapTemplateCounts computeMapTemplateCounts(const map::Map& map, const map::TemplateIndex& templates)
{
    MapTemplateCounts counts;
    counts.groups = map.groups.size();
    counts.spawnGroups = map.spawnGroups.size();
    counts.cameras = map.cameras.size();
    std::set<u8> families;
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            ++counts.entities;
            families.insert(entity.flag[1]);
            if (entity.templateId != kNoTemplateId && templates.find(entity.templateId) != nullptr) {
                ++counts.resolved;
            }
        }
    }
    counts.families = families.size();
    return counts;
}

const map::Entity* findMapEntity(const map::Map& map, u32 id)
{
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id == id) {
                return &entity;
            }
        }
    }
    return nullptr;
}

void addResolvedEntityFields(json::Value& entityJson, const map::Entity& entity, const map::Map& map,
                             const map::TemplateIndex& templates)
{
    const map::ObjectTemplate* tpl = entity.templateId != kNoTemplateId ? templates.find(entity.templateId) : nullptr;
    entityJson.set("templateName", tpl ? tpl->name : std::string());
    entityJson.set("modelChunk", tpl ? tpl->modelChunk : std::string());
    entityJson.set("family", familyName(entity.family()));
    entityJson.set("scale", resolvedScale(tpl, entity));

    if (entity.family() == map::EntityFamily::Spawner && entity.targetId != 0) {
        if (const map::Entity* target = findMapEntity(map, entity.targetId)) {
            // most targets are logic entities (sides, squads, script agents)
            // and carry their name in field 60 rather than a template; a
            // placed target falls back to its template's name
            std::string name = target->displayName;
            if (name.empty()) {
                const map::ObjectTemplate* targetTpl =
                    target->templateId != kNoTemplateId ? templates.find(target->templateId) : nullptr;
                name = targetTpl ? targetTpl->name : std::string();
            }
            if (!name.empty()) {
                entityJson.set("targetName", name);
            }
        }
    }
}

std::string csvField(const std::string& value)
{
    if (value.find_first_of(",\"\n\r") == std::string::npos) {
        return value;
    }
    std::string quoted = "\"";
    for (char c : value) {
        if (c == '"') {
            quoted += "\"\"";
        } else {
            quoted += c;
        }
    }
    quoted += "\"";
    return quoted;
}

std::string buildEntityCsv(const map::Map& map, const map::TemplateIndex& templates)
{
    std::string out = "id,template,templateName,family,group,x,y,z,yaw,scale,script,modelChunk,targetId\n";
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            const map::ObjectTemplate* tpl =
                entity.templateId != kNoTemplateId ? templates.find(entity.templateId) : nullptr;
            const bool hasTemplate = entity.templateId != kNoTemplateId;
            const bool hasTarget = entity.targetId != 0;

            out += csvField(std::to_string(entity.id));
            out += ',';
            out += csvField(hasTemplate ? std::to_string(entity.templateId) : std::string());
            out += ',';
            out += csvField(tpl ? tpl->name : std::string());
            out += ',';
            out += csvField(familyName(entity.family()));
            out += ',';
            out += csvField(group.name);
            out += ',';
            out += csvField(entity.hasTransform ? str::format("{}", entity.position.x) : std::string());
            out += ',';
            out += csvField(entity.hasTransform ? str::format("{}", entity.position.y) : std::string());
            out += ',';
            out += csvField(entity.hasTransform ? str::format("{}", entity.position.z) : std::string());
            out += ',';
            out += csvField(entity.hasTransform ? str::format("{}", yawDegrees(entity.rotation)) : std::string());
            out += ',';
            out += csvField(str::format("{}", resolvedScale(tpl, entity)));
            out += ',';
            out += csvField(entity.scriptName);
            out += ',';
            out += csvField(tpl ? tpl->modelChunk : std::string());
            out += ',';
            out += csvField(hasTarget ? std::to_string(entity.targetId) : std::string());
            out += '\n';
        }
    }
    return out;
}

} // namespace th::cli
