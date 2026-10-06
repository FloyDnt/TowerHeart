#include <th/core/strings.hpp>
#include <th/map/script_index.hpp>

#include <algorithm>

namespace th::map {
namespace {

/// Marks the constants the code reads or writes as globals.
void collect(const script::LuaFunction& function, ChunkNames& out, std::vector<bool>& isGlobal)
{
    isGlobal.assign(function.constants.size(), false);
    for (const u32 word : function.code) {
        const script::Instruction in = script::decodeInstruction(word);
        if (in.op() != script::OpCode::GetGlobal && in.op() != script::OpCode::SetGlobal) {
            continue;
        }
        if (in.bx < isGlobal.size()) {
            isGlobal[static_cast<size_t>(in.bx)] = true;
        }
    }
    const auto add = [](std::vector<std::string>& list, const std::string& value) {
        if (std::find(list.begin(), list.end(), value) == list.end()) {
            list.push_back(value);
        }
    };
    for (size_t i = 0; i < function.constants.size(); ++i) {
        const script::LuaConstant& constant = function.constants[i];
        if (constant.type != script::LuaType::String) {
            continue;
        }
        add(isGlobal[i] ? out.globals : out.strings, constant.string);
    }
    for (const script::LuaFunction& child : function.children) {
        collect(child, out, isGlobal);
    }
}

/// A name a constant may be compared against: empty ones name nothing.
bool usable(const std::string& name)
{
    return !name.empty();
}

} // namespace

ChunkNames chunkNames(const script::LuaFunction& function)
{
    ChunkNames names;
    std::vector<bool> isGlobal;
    collect(function, names, isGlobal);
    // a name used both ways in one chunk is a global first: that is what the
    // instruction says about it
    names.strings.erase(std::remove_if(names.strings.begin(), names.strings.end(),
                                       [&names](const std::string& value) {
                                           return std::find(names.globals.begin(), names.globals.end(), value) !=
                                                  names.globals.end();
                                       }),
                        names.strings.end());
    return names;
}

ChunkNames chunkNames(const script::LuaChunk& chunk)
{
    return chunkNames(chunk.main);
}

MapScriptIndex MapScriptIndex::build(const map::Map& map)
{
    MapScriptIndex index;
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            for (const std::string& name : {entity.scriptName, entity.displayName}) {
                if (usable(name)) {
                    std::vector<u32>& ids = index.m_entityIds[str::toLower(name)];
                    if (std::find(ids.begin(), ids.end(), entity.id) == ids.end()) {
                        ids.push_back(entity.id);
                    }
                }
            }
        }
    }

    index.m_mentions.resize(map.scripts.size());
    std::vector<u32> named;
    for (size_t i = 0; i < map.scripts.size(); ++i) {
        const map::ScriptEntry& entry = map.scripts[i];
        if (entry.bytecode.empty()) {
            continue;
        }
        const Result<script::LuaChunk> chunk = script::parseChunk(entry.bytecode);
        if (!chunk) {
            continue; // a record the parser refuses names nothing
        }
        for (const std::string& value : chunkNames(*chunk).strings) {
            const auto found = index.m_entityIds.find(str::toLower(value));
            if (found == index.m_entityIds.end()) {
                continue;
            }
            index.m_mentions[i].push_back(Mention{value, found->second});
            index.m_byName[found->first].push_back(i);
            named.insert(named.end(), found->second.begin(), found->second.end());
        }
        index.m_scriptsWithMention += index.m_mentions[i].empty() ? 0 : 1;
    }
    std::sort(named.begin(), named.end());
    named.erase(std::unique(named.begin(), named.end()), named.end());
    index.m_namedEntities = named.size();
    return index;
}

const std::vector<MapScriptIndex::Mention>& MapScriptIndex::mentions(size_t index) const
{
    static const std::vector<Mention> none;
    return index < m_mentions.size() ? m_mentions[index] : none;
}

std::vector<size_t> MapScriptIndex::scriptsNaming(std::string_view name) const
{
    const auto found = m_byName.find(str::toLower(name));
    if (found == m_byName.end()) {
        return {};
    }
    std::vector<size_t> scripts = found->second;
    std::sort(scripts.begin(), scripts.end());
    scripts.erase(std::unique(scripts.begin(), scripts.end()), scripts.end());
    return scripts;
}

const std::vector<u32>* MapScriptIndex::entities(std::string_view name) const
{
    const auto found = m_entityIds.find(str::toLower(name));
    return found != m_entityIds.end() ? &found->second : nullptr;
}

std::vector<size_t> MapScriptIndex::scriptsOf(const map::Entity& entity) const
{
    std::vector<size_t> scripts = scriptsNaming(entity.scriptName);
    for (const size_t script : scriptsNaming(entity.displayName)) {
        scripts.push_back(script);
    }
    std::sort(scripts.begin(), scripts.end());
    scripts.erase(std::unique(scripts.begin(), scripts.end()), scripts.end());
    return scripts;
}

} // namespace th::map
