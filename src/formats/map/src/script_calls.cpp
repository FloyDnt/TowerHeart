#include <th/core/strings.hpp>
#include <th/map/script_calls.hpp>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace th::map {

namespace {

struct ShapeRow
{
    std::string_view function;
    CallShape shape;
};

/// The positions, by what the arguments of every call of the game name (the
/// census of the maps): the first argument of a move names the character or
/// the group, the second the entity it moves to; a teleport names who and
/// where the same way; a spawn, a clone and the open way of a waypoint name
/// the place alone; a waypoint link names the marker first and the point it
/// links to third.
constexpr ShapeRow kShapes[] = {
    {"TeleportCharacterToEntity", {CallFamily::Teleport, 0, 1}},
    {"TeleportEntityToEntity", {CallFamily::Teleport, 0, 1}},
    {"MoveCharacterToTarget", {CallFamily::Move, 0, 1}},
    {"MoveGroupToTarget", {CallFamily::Move, 0, 1}},
    {"PatrolCharacterToTarget", {CallFamily::Move, 0, 1}},
    {"PatrolGroupToTarget", {CallFamily::Move, 0, 1}},
    {"MoveCharacterToEntity", {CallFamily::Move, 0, 1}},
    {"MoveGroupToEntity", {CallFamily::Move, 0, 1}},
    {"AttackMoveTo", {CallFamily::Move, 0, 1}},
    {"WhirlwindMoveTo", {CallFamily::Move, 0, 1}},
    {"SpawnCharacterSet", {CallFamily::Spawn, -1, 0}},
    {"SpawnItemObjectSet", {CallFamily::Spawn, -1, 0}},
    {"CloneEntity", {CallFamily::Spawn, -1, 0}},
    {"SetOpenWayPointIndex", {CallFamily::Waypoint, -1, 0}},
    {"SetWayPointLink", {CallFamily::Waypoint, 0, 2}},
};

/// Where an entity of the map stands, by id.
struct Place
{
    u32 group = 0;
    u32 entity = 0;
    bool placed = false;
    Vec3 position;
};

using Places = std::unordered_map<u32, Place>;

Places placesOf(const Map& map)
{
    Places places;
    places.reserve(map.entityCount());
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            const Entity& entity = group.entities[e];
            Place place;
            place.group = static_cast<u32>(g);
            place.entity = static_cast<u32>(e);
            place.placed = entity.hasTransform;
            place.position = entity.position;
            places.emplace(entity.id, place);
        }
    }
    return places;
}

class Anchors
{
public:
    Anchors(const Map& map, const Places& places, const MapScriptIndex& index) : m_places(places)
    {
        m_anchors.resize(map.scripts.size());
        for (size_t i = 0; i < map.scripts.size(); ++i) {
            m_scriptIndex.emplace(map.scripts[i].id, i);
        }
        // the record of a placed entity hooks the script: a trigger, a
        // spawner, a prop
        for (const EntityGroup& group : map.groups) {
            for (const Entity& entity : group.entities) {
                for (const ScriptHook& hook : entity.hooks) {
                    add(hook.scriptId, entity.id);
                }
            }
        }
        // a unit of a spawn group hooks it: the unit appears at the points
        // of the group, so the script hangs on every one of them
        for (const SpawnGroup& group : map.spawnGroups) {
            for (const SpawnUnit& unit : group.units) {
                for (const ScriptHook& hook : unit.hooks) {
                    for (const SpawnPoint& point : group.points) {
                        add(hook.scriptId, point.entityId);
                    }
                }
            }
        }
        // a cutscene body hooks it: the scene plays around its centre entity
        // when the body names one that stands somewhere
        for (const CutsceneBody& body : map.cutsceneBodies) {
            const std::vector<u32>* centre = body.centerEntity.empty() ? nullptr : index.entities(body.centerEntity);
            if (centre == nullptr) {
                continue;
            }
            const auto hang = [&](const std::vector<ScriptHook>& hooks) {
                for (const ScriptHook& hook : hooks) {
                    for (const u32 id : *centre) {
                        add(hook.scriptId, id);
                    }
                }
            };
            hang(body.hooks);
            for (const CutsceneTrack& track : body.tracks) {
                hang(track.hooks);
            }
        }
    }

    [[nodiscard]] std::vector<std::vector<ScriptAnchor>> take() { return std::move(m_anchors); }

private:
    void add(u32 scriptId, u32 entityId)
    {
        const auto script = m_scriptIndex.find(scriptId);
        const auto place = m_places.find(entityId);
        if (script == m_scriptIndex.end() || place == m_places.end() || !place->second.placed) {
            return;
        }
        std::vector<ScriptAnchor>& list = m_anchors[script->second];
        if (std::any_of(list.begin(), list.end(),
                        [entityId](const ScriptAnchor& a) { return a.entityId == entityId; })) {
            return;
        }
        ScriptAnchor anchor;
        anchor.entityId = entityId;
        anchor.group = place->second.group;
        anchor.entity = place->second.entity;
        anchor.position = place->second.position;
        list.push_back(anchor);
    }

    const Places& m_places;
    std::unordered_map<u32, size_t> m_scriptIndex;
    std::vector<std::vector<ScriptAnchor>> m_anchors;
};

CallEnd endOf(const script::CallArgument& argument, const MapScriptIndex& index, const Places& places,
              const std::unordered_set<std::string>& groupNames)
{
    CallEnd end;
    switch (argument.kind) {
    case script::ArgKind::Number: end.kind = CallEndKind::Number; return end;
    case script::ArgKind::Boolean: end.kind = CallEndKind::Boolean; return end;
    case script::ArgKind::Nil: end.kind = CallEndKind::Nil; return end;
    case script::ArgKind::Dynamic: end.kind = CallEndKind::Dynamic; return end;
    case script::ArgKind::String: break;
    }
    if (const std::vector<u32>* ids = index.entities(argument.text); ids != nullptr) {
        // a name carried by a placed entity and a logic one at once addresses
        // the placed one here: it is the one that stands somewhere
        for (const u32 id : *ids) {
            const auto place = places.find(id);
            if (place != places.end() && place->second.placed) {
                end.entityIds.push_back(id);
            }
        }
        if (!end.entityIds.empty()) {
            end.kind = CallEndKind::Placed;
        } else {
            end.kind = CallEndKind::Logic;
            end.entityIds = *ids;
        }
        return end;
    }
    end.kind = groupNames.count(str::toLower(argument.text)) != 0 ? CallEndKind::Group : CallEndKind::Unmatched;
    return end;
}

/// Counts an end that gives no line: a logic entity or a group stands
/// nowhere, a value that is no constant names nothing, a dead name is
/// carried by nothing.
void countMiss(const CallEnd& end, MapScriptCalls& out)
{
    switch (end.kind) {
    case CallEndKind::Logic:
    case CallEndKind::Group: ++out.placelessEnds; break;
    case CallEndKind::Unmatched: ++out.deadNames; break;
    case CallEndKind::Placed: break;
    default: ++out.dynamicEnds; break;
    }
}

} // namespace

std::string_view callFamilyName(CallFamily family)
{
    switch (family) {
    case CallFamily::Teleport: return "teleport";
    case CallFamily::Move: return "move";
    case CallFamily::Spawn: return "spawn";
    case CallFamily::Waypoint: return "waypoint";
    case CallFamily::Other: break;
    }
    return "other";
}

CallShape callShape(std::string_view function)
{
    for (const ShapeRow& row : kShapes) {
        if (row.function == function) {
            return row.shape;
        }
    }
    return {};
}

std::string_view callEndKindName(CallEndKind kind)
{
    switch (kind) {
    case CallEndKind::Placed: return "placed";
    case CallEndKind::Logic: return "logic";
    case CallEndKind::Group: return "group";
    case CallEndKind::Unmatched: return "unmatched";
    case CallEndKind::Number: return "number";
    case CallEndKind::Boolean: return "bool";
    case CallEndKind::Nil: return "nil";
    case CallEndKind::Dynamic: break;
    }
    return "dynamic";
}

size_t MapScriptCalls::arrowsOf(CallFamily family) const
{
    return static_cast<size_t>(
        std::count_if(arrows.begin(), arrows.end(), [family](const ScriptArrow& a) { return a.family == family; }));
}

MapScriptCalls buildScriptCalls(const Map& map, const MapScriptIndex& index)
{
    MapScriptCalls out;
    const Places places = placesOf(map);
    std::unordered_set<std::string> groupNames;
    for (const SpawnGroup& group : map.spawnGroups) {
        if (!group.name.empty()) {
            groupNames.insert(str::toLower(group.name));
        }
    }
    out.anchors = Anchors(map, places, index).take();
    for (const std::vector<ScriptAnchor>& list : out.anchors) {
        out.anchoredScripts += list.empty() ? 0 : 1;
    }
    for (const EntityGroup& group : map.groups) {
        for (const Entity& entity : group.entities) {
            out.entityHooks += entity.hooks.size();
            out.hookedEntities += entity.hooks.empty() ? 0 : 1;
        }
    }

    for (size_t i = 0; i < map.scripts.size(); ++i) {
        const ScriptEntry& entry = map.scripts[i];
        if (entry.bytecode.empty()) {
            continue;
        }
        const Result<script::LuaChunk> chunk = script::parseChunk(entry.bytecode);
        if (!chunk) {
            continue; // a record the parser refuses calls nothing
        }
        std::vector<script::CallSite> sites = script::callSites(*chunk);
        out.scriptsWithCalls += sites.empty() ? 0 : 1;
        for (script::CallSite& site : sites) {
            ScriptCall call;
            call.script = i;
            call.shape = site.global() ? callShape(site.function) : CallShape{};
            out.notGlobal += site.global() ? 0 : 1;
            call.ends.reserve(site.arguments.size());
            for (const script::CallArgument& argument : site.arguments) {
                call.ends.push_back(endOf(argument, index, places, groupNames));
            }
            call.site = std::move(site);
            const size_t callIndex = out.calls.size();
            out.calls.push_back(std::move(call));
            const ScriptCall& placed = out.calls.back();
            const CallShape& shape = placed.shape;
            if (shape.family == CallFamily::Other || shape.where < 0 ||
                static_cast<size_t>(shape.where) >= placed.ends.size()) {
                continue;
            }
            const CallEnd& where = placed.ends[static_cast<size_t>(shape.where)];
            if (where.kind != CallEndKind::Placed) {
                countMiss(where, out);
                continue;
            }
            // the source: the who argument when it stands somewhere, else
            // wherever the script hangs
            std::vector<ScriptAnchor> sources;
            bool fromAnchor = true;
            if (shape.who >= 0 && static_cast<size_t>(shape.who) < placed.ends.size()) {
                const CallEnd& who = placed.ends[static_cast<size_t>(shape.who)];
                if (who.kind == CallEndKind::Placed) {
                    fromAnchor = false;
                    for (const u32 id : who.entityIds) {
                        const Place& place = places.at(id);
                        sources.push_back(ScriptAnchor{id, place.group, place.entity, place.position});
                    }
                } else {
                    countMiss(who, out);
                }
            }
            if (fromAnchor) {
                sources = out.anchors[i];
                if (sources.empty()) {
                    ++out.unanchored;
                    continue;
                }
            }
            for (const ScriptAnchor& source : sources) {
                for (const u32 target : where.entityIds) {
                    if (target == source.entityId) {
                        ++out.selfArrows;
                        continue;
                    }
                    ScriptArrow arrow;
                    arrow.family = shape.family;
                    arrow.call = callIndex;
                    arrow.fromId = source.entityId;
                    arrow.toId = target;
                    arrow.group = source.group;
                    arrow.entity = source.entity;
                    arrow.from = source.position;
                    arrow.to = places.at(target).position;
                    arrow.fromAnchor = fromAnchor;
                    out.arrows.push_back(arrow);
                }
            }
        }
    }
    return out;
}

std::vector<CallCensusRow> callCensus(const MapScriptCalls& calls)
{
    std::unordered_map<std::string, CallCensusRow> rows;
    for (const ScriptCall& call : calls.calls) {
        CallCensusRow& row = rows[call.site.function];
        if (row.calls == 0) {
            row.function = call.site.function;
            row.shape = call.shape;
        }
        ++row.calls;
        row.openEnded += call.site.openEnded ? 1 : 0;
        ++row.arity[call.ends.size()];
        if (row.positions.size() < call.ends.size()) {
            row.positions.resize(call.ends.size());
        }
        for (size_t i = 0; i < call.ends.size(); ++i) {
            ++row.positions[i][call.ends[i].kind];
        }
    }
    std::vector<CallCensusRow> out;
    out.reserve(rows.size());
    for (auto& [name, row] : rows) {
        out.push_back(std::move(row));
    }
    std::sort(out.begin(), out.end(), [](const CallCensusRow& a, const CallCensusRow& b) {
        return a.calls != b.calls ? a.calls > b.calls : a.function < b.function;
    });
    return out;
}

std::vector<size_t> callsOf(const MapScriptCalls& calls, u32 entityId)
{
    std::vector<size_t> out;
    for (size_t i = 0; i < calls.calls.size(); ++i) {
        for (const CallEnd& end : calls.calls[i].ends) {
            if (std::find(end.entityIds.begin(), end.entityIds.end(), entityId) != end.entityIds.end()) {
                out.push_back(i);
                break;
            }
        }
    }
    for (const ScriptArrow& arrow : calls.arrows) {
        if (arrow.fromAnchor && arrow.fromId == entityId) {
            out.push_back(arrow.call);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace th::map
