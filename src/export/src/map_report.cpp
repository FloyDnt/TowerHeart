#include <th/core/strings.hpp>
#include <th/export/map_report.hpp>
#include <th/geometry/loader.hpp>

#include <cmath>
#include <map>
#include <set>

namespace th::exporter {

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
    return tpl != nullptr ? map::instanceScale(*tpl, entity) : 1.0f;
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
    // third column of the column-vector rotation matrix of the quaternion:
    // the local +Z axis carried into world space, dropped to the ground plane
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
            counts.lights += entity.hasLight ? 1 : 0;
            counts.zones += entity.flag == map::kEnvironmentZoneClass ? 1 : 0;
            families.insert(entity.flag[1]);
            if (entity.templateId != map::kNoTemplateId && templates.find(entity.templateId) != nullptr) {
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

std::string EntityReport::drawnModel(const map::Entity& entity, const map::ObjectTemplate& tpl) const
{
    const map::StageStates none;
    const std::optional<int> shown = (stage != nullptr ? *stage : none).shownState(entity, structureState);
    const std::string standIn = helperBoxes ? map::standInModel(tpl, shown) : std::string();
    if (!standIn.empty()) {
        return standIn;
    }
    std::string drawn = map::drawnModel(tpl, shown);
    return !helperBoxes && leftOut != nullptr && leftOut->count(drawn) != 0 ? std::string() : drawn;
}

namespace {

/// The models of one map read once each, for helperBoxModels: one loader per
/// pack, which keeps its pack alive beside it.
class AloneModels
{
public:
    AloneModels(const EntityReport& report, const PackOpen& open, const geometry::PackSource* source)
        : m_templates(report.templates), m_open(open), m_source(source)
    {
        const auto found = report.templates.packFiles().find(report.map.environmentPackId());
        m_environment = found != report.templates.packFiles().end() ? found->second : std::filesystem::path();
    }

    /// Whether `chunk` holds helper boxes alone; false for a model no pack
    /// holds or that does not read.
    bool alone(const std::string& chunk)
    {
        const std::filesystem::path* holder = map::modelPackFor(m_templates, m_environment, chunk);
        const geometry::GeometryLoader* loader = holder != nullptr ? loaderOf(*holder) : nullptr;
        if (loader == nullptr) {
            return false;
        }
        const Result<geometry::Model> model = loader->loadModel(chunk);
        return model && geometry::helperBoxesAlone(*model);
    }

private:
    struct Opened
    {
        std::shared_ptr<const container::Pack> pack;
        std::unique_ptr<geometry::GeometryLoader> loader;
    };

    const geometry::GeometryLoader* loaderOf(const std::filesystem::path& file)
    {
        auto opened = m_opened.find(file);
        if (opened == m_opened.end()) {
            Opened entry;
            if (Result<std::shared_ptr<const container::Pack>> pack = m_open(file); pack && *pack) {
                entry.pack = *pack;
                entry.loader = std::make_unique<geometry::GeometryLoader>(*entry.pack, m_source);
            }
            opened = m_opened.emplace(file, std::move(entry)).first;
        }
        return opened->second.loader.get();
    }

    const map::TemplateIndex& m_templates;
    const PackOpen& m_open;
    const geometry::PackSource* m_source;
    std::filesystem::path m_environment;
    std::map<std::filesystem::path, Opened> m_opened;
};

} // namespace

std::set<std::string> helperBoxModels(const EntityReport& report, const PackOpen& open,
                                      const geometry::PackSource* source)
{
    EntityReport drawn = report;
    drawn.helperBoxes = false;
    drawn.leftOut = nullptr;
    AloneModels models(drawn, open, source);
    std::set<std::string> seen;
    std::set<std::string> out;
    for (const map::EntityGroup& group : report.map.groups) {
        for (const map::Entity& entity : group.entities) {
            const map::ObjectTemplate* tpl =
                entity.templateId != map::kNoTemplateId ? report.templates.find(entity.templateId) : nullptr;
            const std::string chunk = tpl != nullptr ? drawn.drawnModel(entity, *tpl) : std::string();
            if (!chunk.empty() && seen.insert(chunk).second && models.alone(chunk)) {
                out.insert(chunk);
            }
        }
    }
    return out;
}

void addResolvedEntityFields(json::Value& entityJson, const map::Entity& entity, const EntityReport& report)
{
    const map::Map& map = report.map;
    const map::TemplateIndex& templates = report.templates;
    const map::ObjectTemplate* tpl =
        entity.templateId != map::kNoTemplateId ? templates.find(entity.templateId) : nullptr;
    entityJson.set("templateName", tpl ? tpl->name : std::string());
    entityJson.set("modelChunk", tpl ? tpl->modelChunk : std::string());
    entityJson.set("drawnModel", tpl ? report.drawnModel(entity, *tpl) : std::string());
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
                    target->templateId != map::kNoTemplateId ? templates.find(target->templateId) : nullptr;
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

std::string buildEntityCsv(const EntityReport& report)
{
    const map::Map& map = report.map;
    const map::TemplateIndex& templates = report.templates;
    std::string out = "id,template,templateName,family,group,x,y,z,yaw,scale,script,modelChunk,targetId,drawnModel\n";
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            const map::ObjectTemplate* tpl =
                entity.templateId != map::kNoTemplateId ? templates.find(entity.templateId) : nullptr;
            const bool hasTemplate = entity.templateId != map::kNoTemplateId;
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
            out += ',';
            out += csvField(tpl ? report.drawnModel(entity, *tpl) : std::string());
            out += '\n';
        }
    }
    return out;
}

json::Value scriptCallsJson(const map::Map& map, const map::MapScriptCalls& calls)
{
    const auto vec3 = [](const Vec3& v) {
        json::Value out = json::Value::array();
        out.push(static_cast<double>(v.x));
        out.push(static_cast<double>(v.y));
        out.push(static_cast<double>(v.z));
        return out;
    };
    json::Value counts = json::Value::object();
    counts.set("arrows", calls.arrows.size());
    for (const map::CallFamily family :
         {map::CallFamily::Teleport, map::CallFamily::Move, map::CallFamily::Spawn, map::CallFamily::Waypoint}) {
        counts.set(std::string(map::callFamilyName(family)), calls.arrowsOf(family));
    }
    counts.set("placelessEnds", calls.placelessEnds);
    counts.set("dynamicEnds", calls.dynamicEnds);
    counts.set("deadNames", calls.deadNames);
    counts.set("unanchored", calls.unanchored);
    counts.set("selfArrows", calls.selfArrows);

    json::Value census = json::Value::array();
    for (const map::CallCensusRow& row : map::callCensus(calls)) {
        json::Value item = json::Value::object();
        item.set("function", row.function);
        item.set("family", std::string(map::callFamilyName(row.shape.family)));
        item.set("who", row.shape.who);
        item.set("where", row.shape.where);
        item.set("calls", row.calls);
        item.set("openEnded", row.openEnded);
        json::Value arity = json::Value::object();
        for (const auto& [count, n] : row.arity) {
            arity.set(std::to_string(count), n);
        }
        item.set("arity", std::move(arity));
        json::Value positions = json::Value::array();
        for (const std::map<map::CallEndKind, size_t>& position : row.positions) {
            json::Value kinds = json::Value::object();
            for (const auto& [kind, n] : position) {
                kinds.set(std::string(map::callEndKindName(kind)), n);
            }
            positions.push(std::move(kinds));
        }
        item.set("positions", std::move(positions));
        census.push(std::move(item));
    }

    json::Value arrows = json::Value::array();
    for (const map::ScriptArrow& arrow : calls.arrows) {
        const map::ScriptCall& call = calls.calls[arrow.call];
        json::Value item = json::Value::object();
        item.set("family", std::string(map::callFamilyName(arrow.family)));
        item.set("script", call.script < map.scripts.size() ? map.scripts[call.script].name : std::string());
        item.set("function", call.site.function);
        item.set("call", script::callText(call.site));
        item.set("fromId", arrow.fromId);
        item.set("toId", arrow.toId);
        item.set("fromAnchor", arrow.fromAnchor);
        item.set("from", vec3(arrow.from));
        item.set("to", vec3(arrow.to));
        arrows.push(std::move(item));
    }

    json::Value out = json::Value::object();
    out.set("sites", calls.calls.size());
    out.set("scripts", calls.scriptsWithCalls);
    out.set("notGlobal", calls.notGlobal);
    out.set("entityHooks", calls.entityHooks);
    out.set("hookedEntities", calls.hookedEntities);
    out.set("anchoredScripts", calls.anchoredScripts);
    out.set("counts", std::move(counts));
    out.set("census", std::move(census));
    out.set("arrows", std::move(arrows));
    return out;
}

} // namespace th::exporter
