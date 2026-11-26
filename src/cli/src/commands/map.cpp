#include "commands.hpp"

#include <th/core/content_root.hpp>
#include <th/core/fence.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/text_exporter.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

namespace th::cli {

namespace {

const char* lightEffectName(map::LightEffect effect)
{
    switch (effect) {
    case map::LightEffect::Flicker: return "flicker";
    case map::LightEffect::Fade: return "fade";
    case map::LightEffect::None: break;
    }
    return "none";
}

/// The light block of an entity: colour bytes as stored, radius, falloff,
/// offset and the effect.
json::Value pointLightJson(const map::PointLight& light)
{
    json::Value out = json::Value::object();
    out.set("color",
            json::Value(json::Value::Array{light.color & 0xFF, (light.color >> 8) & 0xFF, (light.color >> 16) & 0xFF}));
    out.set("radius", static_cast<double>(light.radius));
    out.set("falloff", light.quadratic ? "quadratic" : "linear");
    out.set("offset", vec3(light.offset));
    out.set("effect", lightEffectName(light.effect));
    out.set("effectSpeed", static_cast<double>(light.effectSpeed));
    out.set("effectValue", static_cast<double>(light.effectValue));
    return out;
}

std::string pointLightText(const map::PointLight& light)
{
    return str::format("light rgb({}, {}, {}) radius {} {} +{} {}", light.color & 0xFF, (light.color >> 8) & 0xFF,
                       (light.color >> 16) & 0xFF, light.radius, light.quadratic ? "quadratic" : "linear",
                       light.offset.y, lightEffectName(light.effect));
}

/// What the sections of `thcli map` share: the options, the loaded map and
/// what --calls and --root add to it.
struct MapRun
{
    const Args& args;
    const std::filesystem::path& path;
    const map::Map& m;
    std::optional<map::MapScriptCalls> calls;
    std::map<u8, size_t> families;
    std::unique_ptr<map::TemplateIndex> templates;
    std::vector<map::ResolvedZone> zones;
    std::map<u32, std::string> zoneTails;  // entity id -> the tail of its line
    std::optional<json::Value> written;    // the CSV of --csv, as the document lists it
    std::optional<map::StageStates> stage; // --stage: the states its scripts give the pieces
    /// --save-slot, --ints: what GetMetaInt reads, for the scripts that are no
    /// stage without them.
    map::MetaInts ints;
    /// The scripts a stage can be made of, in the order a stage is laid in.
    std::vector<map::ScriptStates> stageScripts;
    /// The models of helper boxes alone the entities are drawn with, which the
    /// view and an export leave out (exporter::helperBoxModels).
    std::set<std::string> leftOut;

    /// What the entity report reads; needs the templates of --root.
    [[nodiscard]] exporter::EntityReport report() const
    {
        return exporter::EntityReport{m,     *templates, stage ? &*stage : nullptr, exporter::kExportedState,
                                      false, &leftOut};
    }
};

/// The number of entities of every family (the second class byte) over all groups.
std::map<u8, size_t> familyCounts(const map::Map& m)
{
    std::map<u8, size_t> families;
    for (const map::EntityGroup& g : m.groups) {
        for (const map::Entity& e : g.entities) {
            ++families[e.flag[1]];
        }
    }
    return families;
}

/// Builds the template index of the installation --root names; the exit code
/// when it cannot, nothing when it is built.
std::optional<int> loadTemplates(MapRun& run)
{
    ContentRoot root{file::fromUtf8(run.args.get("root"))};
    if (!root.valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + run.args.get("root"));
    }
    std::vector<ContentFile> packs;
    for (const ContentFile& cf : root.scan()) {
        if (cf.kind == ContentKind::ResourcePack) {
            packs.push_back(cf);
        }
    }
    const std::optional<std::filesystem::path> cacheFile = file::indexFile("th_cli", "templates.bin");
    Result<map::TemplateIndex> built =
        cacheFile ? map::TemplateIndex::buildCached(packs, *cacheFile) : map::TemplateIndex::build(packs);
    if (!built) {
        return fail(built.error().message);
    }
    run.templates = std::make_unique<map::TemplateIndex>(std::move(*built));
    // the models of helper boxes alone, each read from the pack that holds it
    project::PackCache packCache;
    run.leftOut = exporter::helperBoxModels(
        run.report(), [&packCache](const std::filesystem::path& file) { return packCache.open(file); }, nullptr);
    return std::nullopt;
}

/// Resolves the environment zones of the map and the tails of their entity lines.
void resolveZones(MapRun& run)
{
    project::PackCache packCache;
    run.zones = map::resolveEnvironmentZones(
        run.m, *run.templates, [&packCache](const std::filesystem::path& file) { return packCache.open(file); });
    for (const map::ResolvedZone& z : run.zones) {
        run.zoneTails.emplace(
            z.zone.entityId,
            str::format("zone {} range {}..{}{}",
                        z.presetFound ? z.presetName : "preset " + std::to_string(z.zone.environmentId),
                        z.zone.rangeStart, z.zone.rangeEnd, z.zone.ownRange ? "" : " (preset)"));
    }
}

/// Writes the entity CSV --csv names and prints the line about it unless --json
/// is given; the exit code when the file cannot be written, nothing otherwise.
std::optional<int> writeEntityCsv(MapRun& run)
{
    const std::filesystem::path out = file::fromUtf8(run.args.get("csv"));
    if (const Status status = file::writeText(out, exporter::buildEntityCsv(run.report())); !status) {
        return fail(status.error().message);
    }
    json::Value item = writtenFile(out);
    item.set("entities", run.m.entityCount());
    run.written = json::Value::array();
    run.written->push(std::move(item));
    if (!run.args.has("json")) {
        line("wrote      : {} entities  ->  {}", run.m.entityCount(), file::toUtf8(out));
    }
    return std::nullopt;
}

/// The resource table of the map as a JSON array.
json::Value resourcesJson(const map::Map& m)
{
    json::Value resources = json::Value::array();
    for (const map::ResourceRef& r : m.resources) {
        json::Value item = json::Value::object();
        item.set("packId", r.packId);
        item.set("name", r.name);
        item.set("file", r.file);
        resources.push(std::move(item));
    }
    return resources;
}

/// The scripts of the map with their sizes as a JSON array.
json::Value scriptsJson(const map::Map& m)
{
    json::Value scripts = json::Value::array();
    for (const map::ScriptEntry& s : m.scripts) {
        json::Value item = json::Value::object();
        item.set("name", s.name);
        item.set("sourceLength", s.source.size());
        item.set("bytecodeBytes", s.bytecode.size());
        scripts.push(std::move(item));
    }
    return scripts;
}

/// One event of a cutscene track as a JSON object; the fields it leaves empty are omitted.
json::Value cutsceneEventJson(const map::CutsceneEvent& ev)
{
    json::Value event = json::Value::object();
    event.set("class", static_cast<unsigned>(ev.recordClass));
    if (ev.hasTime) {
        event.set("time", static_cast<double>(ev.time));
    }
    event.set("name", ev.name);
    if (ev.cameraId != 0) {
        event.set("camera", ev.cameraId);
    }
    if (!ev.actor.empty()) {
        event.set("actor", ev.actor);
    }
    if (!ev.subject.empty()) {
        event.set("subject", ev.subject);
    }
    if (!ev.chunk.empty()) {
        event.set("chunk", ev.chunk);
    }
    if (ev.duration != 0.0f) {
        event.set("duration", static_cast<double>(ev.duration));
    }
    if (ev.recordClass == map::cutsceneEvent::kScript) {
        event.set("sourceLength", ev.script.source.size());
        event.set("bytecodeBytes", ev.script.bytecode.size());
    }
    return event;
}

/// One track of a cutscene body with its events as a JSON object.
json::Value cutsceneTrackJson(const map::CutsceneTrack& track)
{
    json::Value trackJson = json::Value::object();
    trackJson.set("title", track.title);
    trackJson.set("description", track.description);
    trackJson.set("hooks", track.hooks.size());
    json::Value events = json::Value::array();
    for (const map::CutsceneEvent& ev : track.events) {
        events.push(cutsceneEventJson(ev));
    }
    trackJson.set("events", std::move(events));
    return trackJson;
}

/// The cutscene bodies of the map with their tracks as a JSON array.
json::Value cutsceneBodiesJson(const map::Map& m)
{
    json::Value bodies = json::Value::array();
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        json::Value item = json::Value::object();
        item.set("id", body.id);
        item.set("name", body.name);
        item.set("hooks", body.hooks.size());
        item.set("camera", body.cameraId);
        item.set("center", body.centerEntity);
        json::Value tracks = json::Value::array();
        for (const map::CutsceneTrack& track : body.tracks) {
            tracks.push(cutsceneTrackJson(track));
        }
        item.set("tracks", std::move(tracks));
        bodies.push(std::move(item));
    }
    return bodies;
}

/// The states a structure or prop template lists: per state its number, the model
/// link of its entry and the model the piece shows in it (empty for none).
json::Value templateStatesJson(const map::ObjectTemplate& tpl)
{
    json::Value states = json::Value::array();
    for (size_t n = 0; n < tpl.states.size(); ++n) {
        json::Value state = json::Value::object();
        state.set("state", n);
        state.set("chunk", tpl.states[n].chunk);
        state.set("name", tpl.states[n].name);
        state.set("model", map::stateModel(tpl, static_cast<int>(n)));
        states.push(std::move(state));
    }
    return states;
}

/// One entity as a JSON object, with the resolved template fields under --root.
json::Value entityJson(const MapRun& run, const map::Entity& e)
{
    json::Value entity = json::Value::object();
    entity.set("id", e.id);
    entity.set("templateId", e.templateId);
    entity.set("class", json::Value(json::Value::Array{e.flag[0], e.flag[1]}));
    entity.set("name", e.displayName);
    entity.set("position", vec3(e.position));
    entity.set("rotation", vec4(e.rotation.x, e.rotation.y, e.rotation.z, e.rotation.w));
    entity.set("seed", e.seed);
    entity.set("target", e.targetId);
    entity.set("link", e.linkId);
    entity.set("script", e.scriptName);
    if (e.hasLight) {
        entity.set("light", pointLightJson(e.light));
    }
    if (e.hasZoneRange) {
        entity.set("zoneRange",
                   json::Value(json::Value::Array{static_cast<double>(e.zoneStart), static_cast<double>(e.zoneEnd)}));
    }
    if (const map::PieceState* piece = run.stage ? run.stage->find(e.id) : nullptr) {
        json::Value stage = json::Value::object();
        stage.set("state", piece->state);
        stage.set("script", run.stage->scripts[piece->script]);
        entity.set("stage", std::move(stage));
    }
    if (run.templates) {
        exporter::addResolvedEntityFields(entity, e, run.report());
        const map::ObjectTemplate* tpl =
            e.templateId != map::kNoTemplateId ? run.templates->find(e.templateId) : nullptr;
        if (tpl != nullptr && map::listsStates(*tpl)) {
            entity.set("states", templateStatesJson(*tpl));
        }
    }
    return entity;
}

/// The entity groups as a JSON array; their entities are listed under --entities.
json::Value groupsJson(const MapRun& run)
{
    const bool withEntities = run.args.has("entities");
    json::Value groups = json::Value::array();
    for (const map::EntityGroup& g : run.m.groups) {
        json::Value group = json::Value::object();
        group.set("name", g.name);
        group.set("entityCount", g.entities.size());
        if (withEntities) {
            json::Value entities = json::Value::array();
            for (const map::Entity& e : g.entities) {
                entities.push(entityJson(run, e));
            }
            group.set("entities", std::move(entities));
        }
        groups.push(std::move(group));
    }
    return groups;
}

/// The entity count of every family as a JSON object keyed by the family number.
json::Value familiesJson(const std::map<u8, size_t>& families)
{
    json::Value out = json::Value::object();
    for (const auto& [family, count] : families) {
        out.set(std::to_string(static_cast<int>(family)), count);
    }
    return out;
}

/// The warnings of the map loader as a JSON array.
json::Value warningsJson(const map::Map& m)
{
    json::Value warnings = json::Value::array();
    for (const std::string& w : m.warnings) {
        warnings.push(w);
    }
    return warnings;
}

/// The counts of the map against the template index as a JSON object.
json::Value templateCountsJson(const map::Map& m, const map::TemplateIndex& templates)
{
    const exporter::MapTemplateCounts c = exporter::computeMapTemplateCounts(m, templates);
    json::Value counts = json::Value::object();
    counts.set("entities", c.entities);
    counts.set("resolved", c.resolved);
    counts.set("families", c.families);
    counts.set("groups", c.groups);
    counts.set("spawnGroups", c.spawnGroups);
    counts.set("cameras", c.cameras);
    counts.set("lights", c.lights);
    counts.set("zones", c.zones);
    return counts;
}

/// The resolved environment zones of the map (with --root) as a JSON array.
json::Value zonesJson(const MapRun& run)
{
    json::Value out = json::Value::array();
    for (const map::ResolvedZone& z : run.zones) {
        json::Value item = json::Value::object();
        item.set("entity", z.zone.entityId);
        item.set("group", run.m.groups[z.zone.group].name);
        item.set("template", z.zone.templateId);
        item.set("templateName", z.zone.templateName);
        item.set("script", z.zone.scriptName);
        item.set("preset", z.zone.environmentId);
        item.set("presetName", z.presetName);
        item.set("position", vec3(z.zone.position));
        item.set("rangeStart", static_cast<double>(z.zone.rangeStart));
        item.set("rangeEnd", static_cast<double>(z.zone.rangeEnd));
        item.set("ownRange", z.zone.ownRange);
        out.push(std::move(item));
    }
    return out;
}

/// The meta ints by name, as an object.
json::Value metaIntsJson(const map::MetaInts& ints)
{
    json::Value out = json::Value::object();
    for (const auto& [name, value] : ints) {
        out.set(name, value);
    }
    return out;
}

/// The stage of --stage: its scripts, how many entities it sets, the sites
/// that read their piece or number at run time, the piece names the map
/// lacks, the meta ints it was laid with, the sites a test those ints leave
/// open may pass by and the ints its scripts read that were not given.
json::Value stageJson(const map::StageStates& stage)
{
    json::Value out = json::Value::object();
    json::Value scripts = json::Value::array();
    for (const std::string& script : stage.scripts) {
        scripts.push(script);
    }
    out.set("scripts", std::move(scripts));
    out.set("pieces", stage.pieces.size());
    json::Value unfolded = json::Value::array();
    for (const map::UnfoldedSite& site : stage.unfolded) {
        json::Value item = json::Value::object();
        item.set("script", site.script);
        item.set("line", site.line);
        item.set("call", site.call);
        unfolded.push(std::move(item));
    }
    out.set("unfolded", std::move(unfolded));
    json::Value missing = json::Value::array();
    for (const std::string& name : stage.missing) {
        missing.push(name);
    }
    out.set("missing", std::move(missing));
    out.set("ints", metaIntsJson(stage.ints));
    json::Value undecided = json::Value::array();
    for (const map::UnfoldedSite& site : stage.undecided) {
        json::Value item = json::Value::object();
        item.set("script", site.script);
        item.set("line", site.line);
        item.set("call", site.call);
        undecided.push(std::move(item));
    }
    out.set("undecided", std::move(undecided));
    json::Value missingInts = json::Value::array();
    for (const std::string& name : stage.missingInts) {
        missingInts.push(name);
    }
    out.set("missingInts", std::move(missingInts));
    return out;
}

/// The scripts of item 25 a stage can be made of, in the order a stage is
/// laid in (map::stageScripts), which is the order --stage takes them in:
/// the pieces each sets, its SetState sites and how many of those read their
/// piece or number at run time.
json::Value stageScriptsJson(const std::vector<map::ScriptStates>& scripts)
{
    json::Value out = json::Value::array();
    for (const map::ScriptStates& script : scripts) {
        json::Value item = json::Value::object();
        item.set("name", script.name);
        item.set("pieces", script.pieces.size());
        item.set("sites", script.sites);
        item.set("unfolded", script.unfolded);
        item.set("byInts", script.byInts);
        item.set("undecided", script.undecided);
        out.push(std::move(item));
    }
    return out;
}

/// Prints the block of the scripts a stage can be made of.
void printStageScripts(const MapRun& run)
{
    if (run.stageScripts.empty()) {
        line("stage scripts: none");
        return;
    }
    line("stage scripts: {}, in the order a stage is laid in (more pieces first, then by name)",
         run.stageScripts.size());
    for (const map::ScriptStates& script : run.stageScripts) {
        line("  {}: pieces {}, sites {}, read at run time {}{}", script.name, script.pieces.size(), script.sites,
             script.unfolded,
             script.byInts ? str::format(", read with the ints, {} undecided", script.undecided) : std::string());
    }
}

/// Names one after the other, a comma between two.
std::string namesText(const std::vector<std::string>& names)
{
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : ", ") + name;
    }
    return out;
}

/// Prints the line of --stage.
void printStage(const MapRun& run)
{
    if (!run.stage) {
        return;
    }
    const map::StageStates& stage = *run.stage;
    std::string names;
    for (const std::string& script : stage.scripts) {
        names += (names.empty() ? "" : ", ") + script;
    }
    line("stage      : {}: {} entities set, {} sites read at run time, {} piece names the map lacks", names,
         stage.pieces.size(), stage.unfolded.size(), stage.missing.size());
    if (!stage.ints.empty() || !stage.missingInts.empty()) {
        line("meta ints  : {}; {} sites a test they leave open may pass by; not given: {}",
             stage.ints.empty() ? std::string("none") : map::metaIntsText(stage.ints), stage.undecided.size(),
             stage.missingInts.empty() ? std::string("none") : namesText(stage.missingInts));
    }
}

/// The map states of item 35 with their layers as a JSON array.
json::Value statesJson(const map::Map& m)
{
    json::Value out = json::Value::array();
    for (const map::MapState& state : m.states) {
        json::Value item = json::Value::object();
        item.set("name", state.name);
        json::Value layers = json::Value::array();
        for (const map::MapStateLayer& layer : state.layers) {
            json::Value row = json::Value::object();
            row.set("group", layer.group);
            row.set("value", layer.value);
            row.set("order", layer.order);
            layers.push(std::move(row));
        }
        item.set("layers", std::move(layers));
        out.push(std::move(item));
    }
    return out;
}

/// The start state of item 31 as a JSON object.
json::Value startStateJson(const map::Map& m)
{
    json::Value startState = json::Value::object();
    startState.set("present", m.startState.present);
    startState.set("name", m.startState.name);
    startState.set("music", m.startState.music);
    startState.set("hooks", m.startState.hooks.size());
    return startState;
}

/// The terrain block of the map as a JSON object.
json::Value terrainJson(const map::Map& m)
{
    json::Value terrain = json::Value::object();
    terrain.set("width", m.terrain.width);
    terrain.set("height", m.terrain.height);
    terrain.set("waterLevel", m.terrain.waterLevel);
    terrain.set("indoorSet", m.terrain.indoorSet);
    terrain.set("outdoorSet", m.terrain.outdoorSet);
    return terrain;
}

/// The start camera of the map as a JSON object.
json::Value cameraJson(const map::Map& m)
{
    json::Value camera = json::Value::object();
    camera.set("position", vec3(m.cameraPosition));
    camera.set("forward", vec3(m.cameraForward));
    camera.set("up", vec3(m.cameraUp));
    return camera;
}

/// The texture set of the map as a JSON object.
json::Value textureSetJson(const map::Map& m)
{
    json::Value textureSet = json::Value::object();
    textureSet.set("id", m.textureSetId);
    textureSet.set("name", m.textureSetName);
    return textureSet;
}

/// The environment of the map as a JSON object.
json::Value environmentJson(const map::Map& m)
{
    json::Value environment = json::Value::object();
    environment.set("id", m.environmentId);
    environment.set("name", m.environmentName);
    environment.set("packId", m.environmentPackId());
    return environment;
}

/// The document `thcli map --json` prints.
json::Value mapJson(const MapRun& run)
{
    const map::Map& m = run.m;
    json::Value out = json::Value::object();
    out.set("file", file::toUtf8(run.path));
    out.set("displayName", m.displayName);
    out.set("mapId", m.mapId);
    out.set("width", m.width);
    out.set("height", m.height);
    out.set("terrain", terrainJson(m));
    out.set("camera", cameraJson(m));
    out.set("textureSet", textureSetJson(m));
    out.set("environment", environmentJson(m));
    out.set("resources", resourcesJson(m));
    out.set("scripts", scriptsJson(m));
    out.set("cutsceneBodies", cutsceneBodiesJson(m));
    out.set("groups", groupsJson(run));
    out.set("families", familiesJson(run.families));
    // the map states of item 35 and the start state of item 31
    out.set("states", statesJson(m));
    out.set("startState", startStateJson(m));
    out.set("stageScripts", stageScriptsJson(run.stageScripts));
    if (!run.ints.empty()) {
        out.set("metaInts", metaIntsJson(run.ints));
    }
    out.set("warnings", warningsJson(m));
    if (run.templates) {
        out.set("counts", templateCountsJson(m, *run.templates));
        // the zones of the map, resolved with --root
        out.set("zones", zonesJson(run));
    }
    if (run.calls) {
        out.set("calls", exporter::scriptCallsJson(m, *run.calls));
    }
    if (run.written) {
        out.set("written", *run.written);
    }
    if (run.stage) {
        out.set("stage", stageJson(*run.stage));
    }
    return out;
}

/// Prints the head lines of the text report: name, size, sets, camera, texture set, environment.
void printMapHead(const MapRun& run)
{
    const map::Map& m = run.m;
    line("map        : {}  ({})", m.displayName.empty() ? file::toUtf8(run.path.stem()) : m.displayName, m.mapId);
    line("size       : {} x {}  terrain {} x {}  water level {}", m.width, m.height, m.terrain.width, m.terrain.height,
         m.terrain.waterLevel);
    line("sets       : indoor '{}'  outdoor '{}'", m.terrain.indoorSet, m.terrain.outdoorSet);
    line("camera     : pos ({}, {}, {})  forward ({}, {}, {})", m.cameraPosition.x, m.cameraPosition.y,
         m.cameraPosition.z, m.cameraForward.x, m.cameraForward.y, m.cameraForward.z);
    line("texture set: {} (id {})", m.textureSetName, m.textureSetId);
    line("environment: {} (id {}, pack {})", m.environmentName, m.environmentId, m.environmentPackId());
}

/// Prints the resource table and the scripts of the map.
void printResourcesAndScripts(const map::Map& m)
{
    line("resources  : {}", m.resources.size());
    for (const map::ResourceRef& r : m.resources) {
        line("  {}  {}  {}", r.packId, r.name, r.file);
    }
    line("scripts    : {}", m.scripts.size());
    for (const map::ScriptEntry& s : m.scripts) {
        line("  {}  source {} chars, bytecode {} bytes", s.name, s.source.size(), s.bytecode.size());
    }
}

/// Prints the cutscene totals and one line per cutscene body.
void printCutscenes(const map::Map& m)
{
    size_t tracks = 0;
    size_t events = 0;
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        tracks += body.tracks.size();
        events += body.eventCount();
    }
    line("cutscenes  : {} bodies, {} tracks, {} events; {} scenes and rails, {} cameras, {} spawn groups",
         m.cutsceneBodies.size(), tracks, events, m.cutscenes.size(), m.cameras.size(), m.spawnGroups.size());
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        line("  {}  {} tracks, {} events, {} hooks{}", body.name, body.tracks.size(), body.eventCount(),
             body.hooks.size(), body.centerEntity.empty() ? "" : ", centre " + body.centerEntity);
    }
}

/// Prints the line of one entity of the --entities listing.
void printEntityLine(const MapRun& run, const map::Entity& e)
{
    const auto zone = run.zoneTails.find(e.id);
    const map::PieceState* piece = run.stage ? run.stage->find(e.id) : nullptr;
    line("    id {} tpl {} class ({},{}) {} pos ({}, {}, {}) {}{}{}{}", e.id, e.templateId,
         static_cast<unsigned>(e.flag[0]), static_cast<unsigned>(e.flag[1]), e.displayName, e.position.x, e.position.y,
         e.position.z, e.scriptName, e.hasLight ? " " + pointLightText(e.light) : std::string(),
         zone != run.zoneTails.end() ? " " + zone->second : std::string(),
         piece != nullptr ? str::format(" state {} by {}", piece->state, run.stage->scripts[piece->script])
                          : std::string());
}

/// Prints the groups with their sizes and, under --entities, their entities.
void printGroups(const MapRun& run)
{
    line("groups     : {}  entities {}", run.m.groups.size(), run.m.entityCount());
    for (const map::EntityGroup& g : run.m.groups) {
        line("  {}  ({})", g.name, g.entities.size());
        for (const map::Entity& e : g.entities) {
            if (run.args.has("entities")) {
                printEntityLine(run, e);
            }
        }
    }
}

/// Prints the count and the radius range of the point lights.
void printLights(const map::Map& m)
{
    // the point lights of the map, every group: the block every entity
    // of class (4,33,70,0) carries
    size_t lights = 0;
    f32 radiusMin = 0.0f;
    f32 radiusMax = 0.0f;
    for (const map::EntityGroup& g : m.groups) {
        for (const map::Entity& e : g.entities) {
            if (!e.hasLight) {
                continue;
            }
            radiusMin = lights == 0 ? e.light.radius : std::min(radiusMin, e.light.radius);
            radiusMax = lights == 0 ? e.light.radius : std::max(radiusMax, e.light.radius);
            ++lights;
        }
    }
    if (lights == 0) {
        line("lights     : none");
    } else {
        line("lights     : {} point lights, radius {}..{}", lights, radiusMin, radiusMax);
    }
}

/// Prints the summary of the resolved environment zones and one line per zone.
void printResolvedZones(const MapRun& run, size_t zoneEntities)
{
    const std::vector<map::ResolvedZone>& zones = run.zones;
    size_t own = 0;
    size_t found = 0;
    std::set<u32> presets;
    f32 radiusMin = 0.0f;
    f32 radiusMax = 0.0f;
    for (const map::ResolvedZone& z : zones) {
        own += z.zone.ownRange ? 1 : 0;
        found += z.presetFound ? 1 : 0;
        presets.insert(z.zone.environmentId);
        radiusMin = &z == &zones.front() ? z.zone.rangeEnd : std::min(radiusMin, z.zone.rangeEnd);
        radiusMax = &z == &zones.front() ? z.zone.rangeEnd : std::max(radiusMax, z.zone.rangeEnd);
    }
    line("zones      : {} environment zones ({} of {} entities with a template of the resource table), {} "
         "presets ({} found); {} with radii of their own, {} take the Range Start/End of their preset; outer "
         "radius {}..{}",
         zones.size(), zones.size(), zoneEntities, presets.size(), found, own, zones.size() - own, radiusMin,
         radiusMax);
    for (const map::ResolvedZone& z : zones) {
        line("  {}  {}  {}  {} -> {}  range {}..{}{}", z.zone.entityId, run.m.groups[z.zone.group].name,
             z.zone.scriptName.empty() ? "-" : z.zone.scriptName, z.zone.templateName,
             z.presetFound ? z.presetName : "preset " + std::to_string(z.zone.environmentId) + " (not found)",
             z.zone.rangeStart, z.zone.rangeEnd, z.zone.ownRange ? "" : " (preset)");
    }
}

/// Prints the environment zones section.
void printZones(const MapRun& run)
{
    // the environment zones: entities of class (0,33,70,0); their presets
    // and the radii of the ones that store none need --root
    const size_t zoneEntities = run.m.zoneEntityCount();
    if (zoneEntities == 0) {
        line("zones      : none");
    } else if (!run.templates) {
        line("zones      : {} environment zones (--root names their presets and radii)", zoneEntities);
    } else {
        printResolvedZones(run, zoneEntities);
    }
}

/// Prints one map state with the counts of its layer values.
void printStateLine(const map::MapState& state)
{
    size_t on = 0;
    size_t off = 0;
    size_t other = 0;
    for (const map::MapStateLayer& layer : state.layers) {
        on += layer.value == 1 ? 1 : 0;
        off += layer.value == 0 ? 1 : 0;
        other += layer.value != 1 && layer.value != 0 && layer.value != -1 ? 1 : 0;
    }
    line("  {}  {} layers: {} on, {} off, {} as they are{}", state.name, state.layers.size(), on, off,
         state.layers.size() - on - off - other,
         other != 0 ? str::format(", {} in a state of their own", other) : std::string());
}

/// Prints the states section.
void printStates(const map::Map& m)
{
    // the map states of item 35 and the start state of item 31
    if (m.states.empty()) {
        line("states     : none{}", m.startState.present ? ", start " + m.startState.name : std::string());
    } else {
        line("states     : {} map states, start {}{}", m.states.size(),
             m.startState.present ? m.startState.name : std::string("(none)"),
             m.startState.music.empty() ? std::string() : ", music " + m.startState.music);
        for (const map::MapState& state : m.states) {
            printStateLine(state);
        }
    }
}

/// The argument counts of a census row: `count:calls` pairs, then the open-ended calls.
std::string censusArityText(const map::CallCensusRow& row)
{
    std::string arity;
    for (const auto& [count, n] : row.arity) {
        arity += str::format("{}{}:{}", arity.empty() ? "" : " ", count, n);
    }
    if (row.openEnded != 0) {
        arity += str::format(" open {}", row.openEnded);
    }
    return arity;
}

/// The kinds of the argument ends of a census row, position by position.
std::string censusPositionsText(const map::CallCensusRow& row)
{
    std::string positions;
    for (size_t i = 0; i < row.positions.size(); ++i) {
        positions += str::format("{}{}: ", i == 0 ? "" : " | ", i + 1);
        bool first = true;
        for (const auto& [kind, n] : row.positions[i]) {
            positions += str::format("{}{} {}", first ? "" : ", ", map::callEndKindName(kind), n);
            first = false;
        }
    }
    return positions;
}

/// The entity an arrow end names, the way the scripts know it.
std::string arrowEndLabel(const map::Map& m, u32 id)
{
    const map::Entity* e = exporter::findMapEntity(m, id);
    const std::string name = e == nullptr ? std::string() : !e->scriptName.empty() ? e->scriptName : e->displayName;
    return name.empty() ? std::to_string(id) : str::format("{} ({})", name, id);
}

/// Prints the arrows the spatial calls draw, one line each.
void printArrows(const map::Map& m, const map::MapScriptCalls& calls)
{
    line("arrows     : {}", calls.arrows.size());
    for (const map::ScriptArrow& arrow : calls.arrows) {
        const map::ScriptCall& call = calls.calls[arrow.call];
        line("  {} {}: {}  {}{} -> {}", pad(std::string(map::callFamilyName(arrow.family)), 8),
             m.scripts[call.script].name, script::callText(call.site), arrowEndLabel(m, arrow.fromId),
             arrow.fromAnchor ? " (hangs here)" : "", arrowEndLabel(m, arrow.toId));
    }
}

/// Prints the --calls sections: the call totals, the hooks, the census of the called functions and the arrows.
void printCalls(const map::Map& m, const map::MapScriptCalls& calls)
{
    const std::vector<map::CallCensusRow> census = map::callCensus(calls);
    line("calls      : {} call sites in {} scripts, {} functions, {} through a field or a local; {} arrows "
         "({} teleport, {} move, {} spawn, {} waypoint); ends without position {}, dynamic {}, dead names {}, "
         "calls hanging on nothing placed {}, self arrows {}",
         calls.calls.size(), calls.scriptsWithCalls, census.size() - (calls.notGlobal != 0 ? 1 : 0), calls.notGlobal,
         calls.arrows.size(), calls.arrowsOf(map::CallFamily::Teleport), calls.arrowsOf(map::CallFamily::Move),
         calls.arrowsOf(map::CallFamily::Spawn), calls.arrowsOf(map::CallFamily::Waypoint), calls.placelessEnds,
         calls.dynamicEnds, calls.deadNames, calls.unanchored, calls.selfArrows);
    line("hooks      : {} script hooks on {} entities; {} of {} scripts hang on a placed entity", calls.entityHooks,
         calls.hookedEntities, calls.anchoredScripts, m.scripts.size());
    for (const map::CallCensusRow& row : census) {
        line("  {} {}  args {}  {}", pad(row.function.empty() ? "<not a global>" : row.function, 28),
             pad(std::to_string(row.calls), 5), censusArityText(row), censusPositionsText(row));
    }
    printArrows(m, calls);
}

/// Prints the tail of the text report: the families, the template summary under --root and the warnings.
void printMapTail(const MapRun& run)
{
    line("families   :");
    for (const auto& [family, count] : run.families) {
        line("  kind {}: {}", static_cast<int>(family), count);
    }
    if (run.templates) {
        const exporter::MapTemplateCounts c = exporter::computeMapTemplateCounts(run.m, *run.templates);
        line("summary    : entities: {}, resolved: {}, families: {}, groups: {}, spawn groups: {}, cameras: {}",
             c.entities, c.resolved, c.families, c.groups, c.spawnGroups, c.cameras);
    }
    for (const std::string& w : run.m.warnings) {
        line("warning    : {}", w);
    }
}

/// Prints the text report of `thcli map`.
void printMapText(const MapRun& run)
{
    printMapHead(run);
    printResourcesAndScripts(run.m);
    printCutscenes(run.m);
    printGroups(run);
    printLights(run.m);
    printZones(run);
    printStates(run.m);
    printStageScripts(run);
    printStage(run);
    if (run.calls) {
        printCalls(run.m, *run.calls);
    }
    printMapTail(run);
}

constexpr Argument kMapArguments[] = {
    {.name = "file.omp", .kind = Kind::File, .meaning = "the map file"},
};
constexpr Option kEntities{.name = "entities",
                           .meaning = "list entities: every entity of every group with its template and place"};
constexpr Option kCalls{.name = "calls",
                        .meaning = "the calls of the scripts of item 25 and the arrows of the spatial ones"};
constexpr std::string_view kRootMeaning =
    "game root: resolves the template ids of the entities to names and models, the zones to presets";
constexpr Option kStage{.name = "stage",
                        .kind = Kind::Text,
                        .placeholder = "<script>[,<script>]",
                        .meaning = "a stage of the story: the scripts of item 25 named, in order, give the pieces "
                                   "they set the states the entities, the JSON and the CSV draw them in "
                                   "(drawnModel); a script the map does not hold, or one that sets a piece to "
                                   "several numbers, is refused by its name"};
constexpr Option kInts{.name = "ints",
                       .kind = Kind::Text,
                       .placeholder = "<name>=<n>[,<name>=<n>]",
                       .meaning =
                           "meta ints GetMetaInt reads, over those of --save-slot (GetMetaBool reads the int of its "
                           "name, 0 false): a script that sets a piece to several numbers without them is "
                           "read again, its tests decided by them"};
constexpr Option kSaveSlot{.name = "save-slot",
                           .kind = Kind::File,
                           .placeholder = "<slot>",
                           .meaning = "a save slot of a profile (slotN.osg.tzf): its meta table gives the meta ints"};
constexpr Option kMapOptions[] = {
    kEntities,   kCalls,
    kJsonOption, {.name = "root", .kind = Kind::GameRoot, .placeholder = "<gameRoot>", .meaning = kRootMeaning},
    kStage,      kInts,
    kSaveSlot,
};
constexpr Option kMapCsvOptions[] = {
    {.name = "csv",
     .kind = Kind::OutFile,
     .placeholder = "<out>",
     .required = true,
     .meaning = "write entities as CSV to this file"},
    {.name = "root", .kind = Kind::GameRoot, .placeholder = "<gameRoot>", .required = true, .meaning = kRootMeaning},
    kEntities,
    kCalls,
    kJsonOption,
    kStage,
    kInts,
    kSaveSlot,
};
constexpr Form kMapForms[] = {
    {.id = "map",
     .usage = "thcli map <file.omp> [--entities] [--calls] [--json] [--root <gameRoot>] "
              "[--stage <script>[,<script>]] [--ints <name>=<n>[,<name>=<n>]] [--save-slot <slot>]",
     .description = "map summary (terrain, groups, camera, references, the scripts a stage can be made of); "
                    "--calls the calls of its scripts and the arrows they draw; --root resolves template names; "
                    "--stage the states the scripts named give the pieces; --ints, --save-slot the meta ints the "
                    "scripts read",
     .arguments = kMapArguments,
     .options = kMapOptions},
    {.id = "map.csv",
     .usage = "thcli map <file.omp> --csv <out> --root <gameRoot> [--entities] [--calls] [--json] "
              "[--stage <script>[,<script>]] [--ints <name>=<n>[,<name>=<n>]] [--save-slot <slot>]",
     .description = "the same, and the entities written as CSV, their templates and models named from the "
                    "installation --root names",
     .arguments = kMapArguments,
     .options = kMapCsvOptions,
     .writes = true},
};

} // namespace

const Description kMapDescription{.summary = "map summary: terrain, groups, camera, references, entities",
                                  .forms = kMapForms};

int runMap(const Args& args)
{
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<map::Map> loaded = map::loadMap(path);
    if (!loaded) {
        return fail(loaded.error().message);
    }
    MapRun run{args, path, *loaded};
    // --calls reads the byte code of the scripts of item 25 for the calls
    // they make and the arrows the spatial ones draw
    if (args.has("calls")) {
        run.calls = map::buildScriptCalls(run.m, map::MapScriptIndex::build(run.m));
    }
    run.families = familyCounts(run.m);
    Result<map::MetaInts> ints = metaIntsOf(args, "save-slot", "ints");
    if (!ints) {
        return fail(ints.error().message);
    }
    run.ints = std::move(*ints);
    run.stageScripts = map::stageScripts(run.m, run.ints);
    if (args.has("stage")) {
        Result<map::StageStates> stage = map::stageStates(run.m, map::splitStageNames(args.get("stage")), run.ints);
        if (!stage) {
            return fail(stage.error().message);
        }
        run.stage = std::move(*stage);
    }

    // --root resolves the template ids of the entities against the whole
    // installation; --csv needs that resolution to name templates and models,
    // so its form requires --root too. The index is cached under the system temp
    // directory (the CLI has no per-project cache directory of its own),
    // keyed by pack size and mtime the same way the application's is.
    if (args.has("root")) {
        if (const std::optional<int> code = loadTemplates(run)) {
            return *code;
        }
    }

    // the environment zones with their presets: the influencer templates come
    // from the packs of the resource table and the radii of the zones that
    // store none from the presets, both of which need --root
    if (run.templates) {
        resolveZones(run);
    }

    if (args.fits("map.csv")) {
        if (const std::optional<int> code = writeEntityCsv(run)) {
            return *code;
        }
    }

    if (args.has("json")) {
        printJson(mapJson(run));
        return 0;
    }
    printMapText(run);
    return 0;
}

} // namespace th::cli
