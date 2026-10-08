#include <th/core/strings.hpp>
#include <th/map/references.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>

namespace th::map {

namespace {

const Entity* entityById(const Map& map, u32 id)
{
    for (const EntityGroup& group : map.groups) {
        for (const Entity& entity : group.entities) {
            if (entity.id == id) {
                return &entity;
            }
        }
    }
    return nullptr;
}

/// "entity 33554700 (SPAWN_1)": the id and the name the scripts use, or the
/// display name of a logic entity.
std::string entityLabel(const Entity& entity)
{
    const std::string& name = !entity.scriptName.empty() ? entity.scriptName : entity.displayName;
    return name.empty() ? str::format("entity {}", entity.id) : str::format("entity {} ({})", entity.id, name);
}

/// The names an entity answers to.
std::vector<std::string_view> namesOf(const Entity& entity)
{
    std::vector<std::string_view> names;
    for (const std::string* name : {&entity.scriptName, &entity.displayName}) {
        if (!name->empty() && std::find(names.begin(), names.end(), *name) == names.end()) {
            names.push_back(*name);
        }
    }
    return names;
}

bool namesOne(const std::vector<std::string_view>& names, std::string_view text)
{
    return !text.empty() &&
           std::any_of(names.begin(), names.end(), [text](std::string_view name) { return str::iequals(name, text); });
}

const char* eventClassName(u8 recordClass)
{
    switch (recordClass) {
    case cutsceneEvent::kAnimation: return "Animation";
    case cutsceneEvent::kFace: return "Face Expression";
    case cutsceneEvent::kDialogue: return "Dialogue";
    case cutsceneEvent::kSound: return "SFX";
    case cutsceneEvent::kSpawnMinion: return "Spawn Minion";
    case cutsceneEvent::kCenter: return "Center";
    case cutsceneEvent::kScript: return "Script";
    default: return "event";
    }
}

} // namespace

u32 highestId(const Map& map)
{
    u32 highest = 0;
    for (const EntityGroup& group : map.groups) {
        for (const Entity& entity : group.entities) {
            highest = std::max(highest, entity.id);
        }
    }
    for (const SpawnGroup& group : map.spawnGroups) {
        highest = std::max(highest, group.id);
    }
    for (const MapCamera& camera : map.cameras) {
        highest = std::max(highest, camera.id);
    }
    for (const Cutscene& scene : map.cutscenes) {
        highest = std::max(highest, scene.id);
    }
    for (const CutsceneBody& body : map.cutsceneBodies) {
        highest = std::max(highest, body.id);
    }
    for (const ScriptEntry& script : map.scripts) {
        highest = std::max(highest, script.id);
    }
    return highest;
}

bool carriesId(const Map& map, u32 id)
{
    for (const EntityGroup& group : map.groups) {
        for (const Entity& entity : group.entities) {
            if (entity.id == id) {
                return true;
            }
        }
    }
    const auto any = [id](const auto& records) {
        return std::any_of(records.begin(), records.end(), [id](const auto& record) { return record.id == id; });
    };
    return any(map.spawnGroups) || any(map.cameras) || any(map.cutscenes) || any(map.cutsceneBodies) ||
           any(map.scripts);
}

u32 nextFreeId(const Map& map)
{
    const u32 highest = highestId(map);
    // a map whose ids reach the top of the range has no next id; none of the
    // game's maps comes within a factor of eight of it
    return highest == 0xFFFFFFFFu ? highest : highest + 1;
}

std::string_view referenceKindName(ReferenceKind kind)
{
    switch (kind) {
    case ReferenceKind::Target: return "target";
    case ReferenceKind::Link: return "link";
    case ReferenceKind::Member: return "member";
    case ReferenceKind::Script: return "script";
    case ReferenceKind::MapChunk: return "map chunk";
    case ReferenceKind::EventScript: return "event script";
    case ReferenceKind::Event: return "event";
    case ReferenceKind::Body: return "body";
    }
    return "reference";
}

std::vector<EntityReference> referencesTo(const Map& map, const MapScriptIndex& index, u32 id)
{
    std::vector<EntityReference> out;
    const Entity* entity = entityById(map, id);
    if (entity == nullptr) {
        return out;
    }
    const std::vector<std::string_view> names = namesOf(*entity);

    // by id: the fields of the other entities
    for (const EntityGroup& group : map.groups) {
        for (const Entity& other : group.entities) {
            if (&other == entity) {
                continue;
            }
            if (other.targetId == id) {
                out.push_back({ReferenceKind::Target, other.id, str::format("field 42 of {}", entityLabel(other))});
            }
            if (other.linkId == id) {
                out.push_back({ReferenceKind::Link, other.id, str::format("field 70 of {}", entityLabel(other))});
            }
            const size_t members = static_cast<size_t>(std::count(other.members.begin(), other.members.end(), id));
            if (members > 0) {
                out.push_back({ReferenceKind::Member, other.id,
                               str::format("field 61 of {}{}", entityLabel(other),
                                           members > 1 ? str::format(", {} times", members) : std::string())});
            }
        }
    }
    if (names.empty()) {
        return out;
    }

    // by name: the scripts of item 25, then the chunks of the map itself
    for (const size_t script : index.scriptsOf(*entity)) {
        const std::string& name = script < map.scripts.size() ? map.scripts[script].name : std::string();
        out.push_back({ReferenceKind::Script, 0, str::format("script {} (item 25, record {})", name, script)});
    }
    const auto chunkNamesOne = [&names](const Bytes& bytecode) {
        if (bytecode.empty()) {
            return false;
        }
        const Result<script::LuaChunk> chunk = script::parseChunk(bytecode);
        if (!chunk) {
            return false;
        }
        const ChunkNames constants = chunkNames(*chunk);
        return std::any_of(constants.strings.begin(), constants.strings.end(),
                           [&names](const std::string& value) { return namesOne(names, value); });
    };
    for (const ScriptEntry& chunk : map.mapChunks) {
        if (chunkNamesOne(chunk.bytecode)) {
            out.push_back({ReferenceKind::MapChunk, 0, str::format("the chunk of {} of the map", chunk.name)});
        }
    }

    // by name: the cutscene bodies and their events
    for (const CutsceneBody& body : map.cutsceneBodies) {
        if (namesOne(names, body.centerEntity)) {
            out.push_back({ReferenceKind::Body, 0, str::format("body {} (field 48, the centre)", body.name)});
        }
        for (const CutsceneTrack& track : body.tracks) {
            for (const CutsceneEvent& event : track.events) {
                if (event.recordClass == cutsceneEvent::kScript) {
                    if (chunkNamesOne(event.script.bytecode)) {
                        out.push_back({ReferenceKind::EventScript, 0,
                                       str::format("script event {} of body {}", event.name, body.name)});
                    }
                    continue;
                }
                // the actor of an animation, a face, a line or a sound; the
                // spawn point and the target of a spawn; the centre entity
                const bool actor = namesOne(names, event.actor);
                const bool subject =
                    (event.recordClass == cutsceneEvent::kSpawnMinion || event.recordClass == cutsceneEvent::kCenter) &&
                    namesOne(names, event.subject);
                if (actor || subject) {
                    out.push_back({ReferenceKind::Event, 0,
                                   str::format("{} event {} of body {} ({})", eventClassName(event.recordClass),
                                               event.name, body.name, actor ? "the actor" : "the place")});
                }
            }
        }
    }
    return out;
}

} // namespace th::map
