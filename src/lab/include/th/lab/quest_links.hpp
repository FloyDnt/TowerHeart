#pragma once

#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/script/lua50.hpp>
#include <th/text/quests.hpp>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What ties the quests of the campaign. Nothing in a quest record says what
// follows what: a quest is enabled, completed, counted and read by the calls
// of nine functions of the script API, and the name of the quest is a string
// constant of the call in every chunk of the game. The links are those call
// sites, read off the byte code; no flow of control is followed, so a site
// says that a chunk makes the call, never under which condition. The byte
// code is the one the files keep, and for the Lua a map keeps as source alone
// (the conditions of the lines of its spawners) the one that source compiles
// to.
namespace th::lab {

/// The nine quest functions of the script API, the five that set first.
enum class QuestFunction : u8
{
    SetEnabled,
    SetCompleted,
    SetCompletedEvil,
    SetCompletedSilent,
    IncreaseCounter,
    GetEnabled,
    GetCompleted,
    GetCompletedEvil,
    GetCounter,
};

inline constexpr size_t kQuestFunctionCount = 9;

/// "SetQuestEnabled" .. "GetQuestCounter".
[[nodiscard]] std::string_view questFunctionName(QuestFunction function);
[[nodiscard]] std::optional<QuestFunction> questFunctionNamed(std::string_view name);

/// What a call of a quest function does to the quest it names.
enum class QuestTie : u8
{
    Enables,   // SetQuestEnabled
    Completes, // SetQuestCompleted, SetQuestCompletedEvil, SetQuestCompletedSilent
    Counts,    // IncreaseQuestCounter
    Reads,     // the four that read
};

[[nodiscard]] QuestTie questTie(QuestFunction function);
/// "enables", "completes", "counts", "reads".
[[nodiscard]] std::string_view questTieName(QuestTie tie);

/// Where a chunk of the installation lies.
enum class ChunkKind : u8
{
    QuestCompleted, // field 48 of a quest record of System_Quests.spf
    MapScript,      // a record of item 25 of a map
    MapChunk,       // item 33, 36 or 127 of a map: a script of the map itself
    CutsceneEvent,  // a script event of a cutscene body, item 120 of a map
    MapOther,       // another item of a map (45, 122, 123)
    Template,       // a record of a pack
    Buyable,        // System.psp 70/92
    DebugCommand,   // System.psp 70/98
    /// The condition of a line of a spawner of a map (field 49 of its record):
    /// Lua kept as source lines alone, compiled here.
    EntityCondition,
};

inline constexpr size_t kChunkKindCount = 9;

/// "quest", "map script", "map chunk", "cutscene event", "map other",
/// "template", "buyable", "debug command", "entity condition".
[[nodiscard]] std::string_view chunkKindName(ChunkKind kind);

/// A name of the script document and of `thcli script` reaches a chunk of
/// this kind: every kind, the chunks of a map outside its item 25 (the
/// conditions of its spawners among them) by the walk to their block.
[[nodiscard]] bool chunkKindNamed(ChunkKind kind);

/// One chunk and where it lies.
struct ChunkPlace
{
    ChunkKind kind = ChunkKind::MapScript;
    std::string file; // below the game root, forward slashes
    /// What the chunk is called: the quest, the script record, the template
    /// or campaign record, "item 123" for an item of a map, "<body> / <event>"
    /// for a script event of a cutscene, "<entity> / line <n>" for a condition
    /// (the script name of the spawner, its id when it has none, and the place
    /// of the line among its lines, from 0).
    std::string name;
    /// What opens the chunk in its file: the name of a script record of a map
    /// (its number among the scripts when another record carries the name),
    /// the chunk of a pack record or the path of a campaign record ("#<n>"
    /// behind it when the record holds several), the number of the chunk in
    /// the quest file, and for any other chunk of a map the walk from its main
    /// list to the block (lab::FileScript::selector).
    std::string selector;
    /// An entity condition: the id of the spawner in its map; 0 on any other kind.
    u32 entity = 0;
};

/// A chunk the links are read from.
struct ScriptChunk
{
    ChunkPlace place;
    script::LuaChunk code;
    /// Why the source of the chunk did not compile ("line 1: ..."); empty for
    /// a chunk that holds code. Only a chunk kept as source can carry one.
    std::string error;
};

/// A chunk kept as source that is no Lua: no calls are read from it.
struct NotCompiled
{
    ChunkPlace place;
    std::string message;
};

/// One call of a quest function.
struct QuestSite
{
    size_t chunk = 0; // index into QuestLinks::chunks
    QuestFunction function = QuestFunction::SetEnabled;
    /// The string constant the call names the quest by; empty when the first
    /// argument is no string constant (`constant` false).
    std::string quest;
    bool constant = false;
    /// The record the name belongs to, an index into the quests; none when no
    /// record carries the name.
    std::optional<size_t> record;
    i32 line = 0;     // source line of the call, 0 when the chunk carries none
    std::string text; // the call as source, SetQuestEnabled("D1_KAHN")
};

/// One call of the OnCompleted chunk of a quest, whatever it calls.
struct CompletionCall
{
    i32 line = 0;
    std::string text;           // ActivateCorruptionTitle("PLAYER1", "D1_FOOD_EVIL")
    std::optional<size_t> site; // the site, when the call is one of a quest function
};

/// The completion of `from` enables, completes or counts `to`: a site that
/// sets `to` lies in the OnCompleted chunk of `from`.
struct QuestEdge
{
    size_t from = 0; // indices into the quests
    size_t to = 0;
    size_t site = 0;
};

/// What ties one quest, as indices into QuestLinks::sites in the order of
/// the chunks.
struct QuestTies
{
    std::vector<size_t> enabledBy;
    std::vector<size_t> completedBy;
    std::vector<size_t> countedBy;
    std::vector<size_t> readBy;
    /// Its OnCompleted chunk, an index into QuestLinks::chunks, and every
    /// call of that chunk in code order.
    std::optional<size_t> chunk;
    std::vector<CompletionCall> completion;
};

struct QuestLinks
{
    /// The chunks that hold a site, and the OnCompleted chunk of every quest
    /// that has one, in the order they were given.
    std::vector<ChunkPlace> chunks;
    std::vector<QuestSite> sites;
    std::vector<QuestEdge> edges;
    std::vector<QuestTies> quests; // one per quest, aligned with the quests given
    size_t chunksRead = 0;         // the chunks the links were read from, those that did not compile among them
    /// The chunks whose source did not compile, in the order given.
    std::vector<NotCompiled> notCompiled;
    size_t notConstant = 0; // sites whose quest is no string constant
    size_t noRecord = 0;    // sites whose constant names no record

    /// The sites of the chunk, ascending.
    [[nodiscard]] std::vector<size_t> sitesOf(size_t chunk) const;
    [[nodiscard]] size_t sitesOf(QuestFunction function) const;
    [[nodiscard]] size_t sitesIn(ChunkKind kind) const;
};

/// The links of `quests` over `chunks`. A name is compared as it is spelled.
[[nodiscard]] QuestLinks questLinks(const std::vector<quest::Quest>& quests, const std::vector<ScriptChunk>& chunks);

/// The OnCompleted chunks of the quest file, in record order. `file` names
/// the file below the game root.
[[nodiscard]] Result<std::vector<ScriptChunk>> questFileChunks(ByteSpan bytes, const std::vector<quest::Quest>& quests,
                                                               std::string_view file);

/// How far the read of the installation is, 0 to 1, and the file it reads.
using ChunkProgress = std::function<void(float fraction, const std::string& file)>;

/// Every chunk of the installation a quest function can be called from: the
/// quest file, the maps (item 25, the scripts of the map itself, the script
/// events of the cutscenes, the other items, and the conditions of the lines
/// of the spawners, compiled from the source the map keeps) and the packs
/// (the templates, the buyables and debug commands of the system pack). A
/// condition that does not compile is handed out with its error and no code.
/// The copy of the quest file inside the system pack is left out, being the
/// file once more, and so are the loose byte code files, which are no game
/// files.
[[nodiscard]] Result<std::vector<ScriptChunk>> installationChunks(const std::filesystem::path& root,
                                                                  const ChunkProgress& progress = {},
                                                                  const CancelToken* cancel = nullptr);

/// A sub map of a domain: the name of its record and the key of the name the
/// game shows. A quest names one by its place among the sub maps (field 46).
struct CampaignSubMap
{
    std::string name;
    std::string nameKey;
};

/// A domain of the campaign a quest links to by field 45: domain n is item
/// 51 + n of item 70 of the system pack.
struct CampaignDomain
{
    i32 id = 0; // 1 to 5
    std::string name;
    std::string nameKey; // SYSTEM_RPK@DOMAIN_NAMES@D<n>
    std::vector<CampaignSubMap> subMaps;
};

/// The five story domains of the bytes of System.psp, in id order. Refused
/// for bytes that are no pack or hold no item 70.
[[nodiscard]] Result<std::vector<CampaignDomain>> campaignDomains(ByteSpan systemPack);

} // namespace th::lab
