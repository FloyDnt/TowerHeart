#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/script/lua50.hpp>

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace th::map {

/// The names a Lua chunk carries, split the way the byte code itself splits
/// them: a constant an instruction reaches through GETGLOBAL or SETGLOBAL is
/// the name of a global (a function of the script API of the game), and every
/// string constant left over is a plain one. Only a plain constant can name an
/// entity of a map, because that is how the game addresses one:
/// SetAnimationBlockAnimPos("C_GATE", ...).
struct ChunkNames
{
    std::vector<std::string> globals; // in constant order, without repeats
    std::vector<std::string> strings; // the same, globals left out
};

[[nodiscard]] ChunkNames chunkNames(const script::LuaFunction& function);
[[nodiscard]] ChunkNames chunkNames(const script::LuaChunk& chunk);

/// Cross reference between the scripts of one map (item 25) and the entities
/// placed on it, both ways: which entities a script names, and which scripts
/// name an entity. An entity carries two names - the one scripts address it
/// by (Entity::scriptName) and the label the editor shows
/// (Entity::displayName) - and either counts; names are compared without
/// case, the way the game reads its own keys.
class MapScriptIndex
{
public:
    /// One name a script mentions, with the entities of the map that carry it.
    struct Mention
    {
        std::string name; // spelled as the constant spells it
        std::vector<u32> entityIds;
    };

    [[nodiscard]] static MapScriptIndex build(const map::Map& map);

    /// The names script `index` of the map mentions, in constant order.
    [[nodiscard]] const std::vector<Mention>& mentions(size_t index) const;

    /// The scripts of the map naming `name`, as indices into Map::scripts.
    [[nodiscard]] std::vector<size_t> scriptsNaming(std::string_view name) const;

    /// The same for both names of one entity, each script listed once.
    [[nodiscard]] std::vector<size_t> scriptsOf(const map::Entity& entity) const;

    /// The entities of the map carrying `name`, or null when none does. This
    /// is what turns a string constant of any chunk - a script of this map, a
    /// template of a pack, a quest - into a selection on the map.
    [[nodiscard]] const std::vector<u32>* entities(std::string_view name) const;

    /// Scripts of the map, whether they name an entity or not.
    [[nodiscard]] size_t scriptCount() const { return m_mentions.size(); }
    /// Scripts naming at least one entity.
    [[nodiscard]] size_t scriptsWithMention() const { return m_scriptsWithMention; }
    /// Entities at least one script names.
    [[nodiscard]] size_t namedEntities() const { return m_namedEntities; }
    /// Distinct names the entities of the map carry.
    [[nodiscard]] size_t nameCount() const { return m_entityIds.size(); }

private:
    /// Mentions per script, aligned with Map::scripts.
    std::vector<std::vector<Mention>> m_mentions;
    /// Lower cased name -> the entity ids carrying it.
    std::unordered_map<std::string, std::vector<u32>> m_entityIds;
    /// Lower cased name -> the scripts mentioning it, ascending.
    std::unordered_map<std::string, std::vector<size_t>> m_byName;
    size_t m_scriptsWithMention = 0;
    size_t m_namedEntities = 0;
};

} // namespace th::map
