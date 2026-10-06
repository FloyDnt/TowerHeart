#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/map/script_index.hpp>
#include <th/script/call_sites.hpp>

#include <map>
#include <string>
#include <string_view>
#include <vector>

// The calls the scripts of a map (item 25) make, with every string argument
// looked up among the names of the map, and the arrows the spatial calls draw:
// who moves, teleports or spawns where. Read once per map from the byte code;
// the viewer and the command line tool consume the result.
namespace th::map {

/// What a call of the script API does on the map. Everything else the
/// scripts call is counted and draws nothing.
enum class CallFamily : u8
{
    Teleport,
    Move,
    Spawn,
    Waypoint,
    Other
};

[[nodiscard]] std::string_view callFamilyName(CallFamily family);

/// How a function of the API reads its arguments, found by what the
/// arguments of every call of the game name: `who` is the position naming
/// the character or group that moves, `where` the one naming the entity it
/// moves to, spawns at or is cloned from. -1 when the function has no such
/// position: a spawn or a clone names only the place.
struct CallShape
{
    CallFamily family = CallFamily::Other;
    int who = -1;
    int where = -1;
};

/// The shape of a function by name; Other with no positions for a name the
/// table does not know.
[[nodiscard]] CallShape callShape(std::string_view function);

/// What an argument of a call stands for on the map.
enum class CallEndKind : u8
{
    Placed,    // a string naming an entity that stands somewhere
    Logic,     // a string naming an entity without a position: a side, a squad, a script agent
    Group,     // a string naming a spawn group of item 100
    Unmatched, // a string no entity and no spawn group of the map carries
    Number,
    Boolean,
    Nil,
    Dynamic // not a constant: a result, a field, a value of a variable
};

[[nodiscard]] std::string_view callEndKindName(CallEndKind kind);

struct CallEnd
{
    CallEndKind kind = CallEndKind::Dynamic;
    /// Placed: the placed entities carrying the name (a name may be carried by
    /// several); Logic: the logic ones. Empty for every other kind.
    std::vector<u32> entityIds;
};

/// One call of one script of the map.
struct ScriptCall
{
    size_t script = 0; // index into Map::scripts
    script::CallSite site;
    CallShape shape;
    std::vector<CallEnd> ends; // one per argument of the site
};

/// A placed entity a script hangs on: the entity whose record hooks it, a
/// spawn point of a group whose unit hooks it, or the centre entity of a
/// cutscene body hooking it. Where an arrow starts when the call itself
/// names no placed source.
struct ScriptAnchor
{
    u32 entityId = 0;
    u32 group = 0;  // index into Map::groups
    u32 entity = 0; // index into the entities of that group
    Vec3 position;
};

/// One arrow of the layer: a spatial call with a placed source and a placed
/// target. The source is the `who` argument when it stands somewhere, else
/// the anchor of the script.
struct ScriptArrow
{
    CallFamily family = CallFamily::Other;
    size_t call = 0; // index into MapScriptCalls::calls
    u32 fromId = 0;
    u32 toId = 0;
    u32 group = 0;  // object group of the source entity; the arrow follows its switch
    u32 entity = 0; // index of the source entity inside that group
    Vec3 from;
    Vec3 to;
    bool fromAnchor = false; // the source is where the script hangs, not an argument
};

struct MapScriptCalls
{
    /// Every call of every script of item 25 that parses, in script order and
    /// code order.
    std::vector<ScriptCall> calls;
    std::vector<ScriptArrow> arrows;
    /// Per script of Map::scripts: the placed entities it hangs on.
    std::vector<std::vector<ScriptAnchor>> anchors;
    size_t scriptsWithCalls = 0;
    /// Calls whose callee is no global: a table field, a method, a local.
    size_t notGlobal = 0;
    /// Who or where ends of spatial calls naming a logic entity or a spawn
    /// group: nothing to draw a line to.
    size_t placelessEnds = 0;
    /// Who or where ends that are no string constant.
    size_t dynamicEnds = 0;
    /// Who or where string ends no record of the map carries.
    size_t deadNames = 0;
    /// Spatial calls with a placed target whose source would be the anchor,
    /// and whose script hangs on nothing placed.
    size_t unanchored = 0;
    /// Arrows that would start and end on one entity, left out.
    size_t selfArrows = 0;
    /// Script hooks the entity records of the map carry (Entity::hooks), and
    /// the entities carrying at least one.
    size_t entityHooks = 0;
    size_t hookedEntities = 0;
    /// Scripts of item 25 hanging on at least one placed entity, through an
    /// entity record, a spawn unit or a cutscene body.
    size_t anchoredScripts = 0;

    [[nodiscard]] size_t arrowsOf(CallFamily family) const;
};

/// Reads the calls of the scripts of `map` and resolves their ends against
/// the names of its entities and spawn groups. `index` is the one built from
/// the same map.
[[nodiscard]] MapScriptCalls buildScriptCalls(const Map& map, const MapScriptIndex& index);

/// One row of the census: a function, how often it is called with how many
/// arguments, and what each argument position was found to hold.
struct CallCensusRow
{
    std::string function; // empty for the calls that are no global
    CallShape shape;
    size_t calls = 0;
    size_t openEnded = 0;
    std::map<size_t, size_t> arity;                       // argument count -> calls
    std::vector<std::map<CallEndKind, size_t>> positions; // per argument position
};

/// The census of `calls`, most called function first, a name before another
/// at the same count.
[[nodiscard]] std::vector<CallCensusRow> callCensus(const MapScriptCalls& calls);

/// Indices of the calls that name the entity in an argument or start an
/// arrow from it as an anchor, ascending.
[[nodiscard]] std::vector<size_t> callsOf(const MapScriptCalls& calls, u32 entityId);

} // namespace th::map
