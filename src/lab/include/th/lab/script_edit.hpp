#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// The places a Lua chunk of a file is kept in that a script is named by: a
/// block {21 source lines, 22 size, 23 byte code} of a record of a map or of a
/// pack, an item of a map that is such a block itself, or a block of a map
/// that keeps the source lines alone.
enum class ScriptPlace
{
    MapRecord,     // a record (149,0,0,4) of item 25 of a map, the block in its field 30
    Template,      // a record of the main list or a namespace of a pack, the block in a field its class picks
    Buyable,       // System.psp 70/92: a buyable of the tower, blocks in its fields 42 and 43
    DebugCommand,  // System.psp 70/98: a debug command of the campaign, the block in its field 20
    QuestCopy,     // System.psp 70/99: a quest of the copy of System_Quests.spf, the block in its field 48
    MapChunk,      // item 33, 36, 45, 122, 123 or 127 of a map: the block is the item, a script of the map itself
    CutsceneEvent, // a script event (97,6,70,0) of a cutscene body of item 120, the block in its field 30
    /// A line (8,17,70,0) of a spawner, field 49 of the entity: its condition,
    /// the block 20/25, keeps the source lines alone and no byte code.
    EntityCondition,
};

/// "map record", "template", "buyable", "debug command", "quest copy", "map
/// chunk", "cutscene event", "entity condition".
[[nodiscard]] const char* scriptPlaceName(ScriptPlace place);

/// The place is named by the walk from the main list of its map to its block
/// (FileScript::selector): a map chunk, a cutscene event, an entity condition.
[[nodiscard]] bool namedByWalk(ScriptPlace place);

/// Why a chunk of the place is not written, or nothing when it is.
[[nodiscard]] std::optional<std::string> scriptPlaceRefusal(ScriptPlace place);

/// One chunk of a file and the record that keeps it.
struct FileScript
{
    /// What the script is called: the name of a map record (field 30/20), the
    /// chunk of a pack record, the field path of a campaign record of the
    /// system pack ("70/92/1/0"); "item 36" for a map chunk, "<body> /
    /// <event>" for a script event of a cutscene, "<spawner> / line <n>" for a
    /// condition (the script name of the spawner, its id when it has none, and
    /// the place of the line among its lines, from 0).
    std::string name;
    /// The name a pack record carries beside its chunk or its path; empty on a map.
    std::string title;
    /// What a request names the chunk by, as findScript() takes it: the name
    /// of a map record, or its number when another record carries the name;
    /// the chunk of a pack record or the path of a campaign record, "#<n>"
    /// behind it when the record holds several. For a place named by a walk
    /// (namedByWalk()) the walk from the main list to the block, a record on
    /// the way by its name where no sibling carries it and by its place where
    /// one does: "scripts36", "120/#'CS1_START'/20/#@0/34/30/#'Script'/30",
    /// "21/20/#'BASE'/32/#'JESTER_MINION'/49/#@4/20/25".
    std::string selector;
    /// A map record: its number among the records of item 25 that carry a
    /// block (the number `thcli script` takes). A pack record: the place of the
    /// chunk among the chunks of its record (`#1` names the second).
    size_t index = 0;
    ScriptPlace place = ScriptPlace::MapRecord;
    /// The record in the file, class bytes first; for a map chunk the item.
    Span record;
    /// The field path from the record to the block: "30", "39", "115/13",
    /// "20/25"; empty for a map chunk, whose item is the block.
    std::string block;
    /// The block in the file, for a place named by a walk; empty for the others.
    Span blockSpan;
    Span bytecode; // field 23 of the block, in the file; empty for a condition
    /// Field 21 as text, its lines joined by line feeds, the Windows-1252 of
    /// the file read as UTF-8; none when the block keeps no field 21.
    std::optional<std::string> stored;
    u32 item = 0;   // a map chunk: the id of its item
    u32 entity = 0; // an entity condition: the id of the spawner, field 10
};

/// Every chunk of the file a script can be named by: the records of item 25
/// of a map with a non empty field 23, then the chunks of the map itself in
/// the order of its items, the script events of its cutscene bodies with a
/// non empty field 23 and the conditions of the lines of its spawners, each
/// in file order; the chunks of the records of a pack (the main list and the
/// namespaces) and of the records of the campaign item of the system pack. A
/// file of another kind holds none.
[[nodiscard]] std::vector<FileScript> scriptsOf(const EditableFile& file);

/// The lines of a source text as field 21 keeps them: split at every line
/// feed, a carriage return before one dropped, the line feed that ends the
/// text ending its last line; an empty text is no line.
[[nodiscard]] std::vector<std::string> sourceLines(std::string_view text);

/// The bytes of field 21 for `lines` (UTF-8): an i32 count, then per line an
/// i32 length and the Windows-1252 bytes, no NUL. Refused with the line
/// (from 1) and the character when one is not in that code page.
[[nodiscard]] Result<Bytes> sourceLinesBytes(const std::vector<std::string>& lines);

/// The block of `script` given `bytecode` in field 23 and its size in field
/// 22, and, when `source` is given and the block keeps a field 21, that
/// field set from it (sourceLinesBytes); every other entry of the block as
/// stored. The block is rewritten as a list of its own and put back into its
/// record with replaceAt(), so every list above it is laid out again; a block
/// whose offsets do not move keeps its stored header. Refused when the block
/// has no field 22 of four bytes or no field 23.
[[nodiscard]] Result<container::EntryReplacement> writeChunk(const EditableFile& file, const FileScript& script,
                                                             ByteSpan bytecode,
                                                             const std::optional<std::vector<std::string>>& source);

/// The condition `script` (a block that keeps its source lines alone, no
/// field 23) given `lines` in its field 21, every other entry of the block as
/// stored, put back as writeChunk() puts a block back. Refused for a block
/// that holds byte code or no field 21, and for a character Windows-1252
/// lacks, with its line. Nothing is compiled here.
[[nodiscard]] Result<container::EntryReplacement> writeSourceLines(const EditableFile& file, const FileScript& script,
                                                                   const std::vector<std::string>& lines);

/// What the listing calls the chunk a walk of scriptsOf leads to, read off the
/// walk alone: "item 36" for scripts36, "<body> / <event>" for a script event,
/// "<spawner> / line <n>" for the condition of a line, a step by its place as
/// it stands ("#@2"). Empty for any other selector.
[[nodiscard]] std::string walkName(std::string_view selector);

/// The chunk `name` names in the file, the way `thcli script` names it: on a
/// map the name of a record of item 25 (any case) or its number, and any
/// other chunk by a walk to its block (placeInFile(): the selector the listing
/// prints, or another spelling of the same walk); in a pack the chunk or the
/// name of a record, or the path of a campaign record or its name. `#<n>`
/// behind the name picks the chunk of a record that holds several. Refused
/// when no chunk answers to the name, when chunks of several records do, when
/// the record holds several and the name picks none, and when a walk leads
/// to no block of a script.
[[nodiscard]] Result<FileScript> findScript(const EditableFile& file, std::string_view name);

/// Every chunk `name` names, the way `thcli script` reads them: as
/// findScript() finds them, and every chunk of every record that answers to
/// the name where several do or one holds several. Refused when none
/// answers, when `#<n>` names no chunk of the record, and when a walk leads
/// to no block of a script.
[[nodiscard]] Result<std::vector<FileScript>> scriptsNamed(const EditableFile& file, std::string_view name);

/// The selector the listing (scriptsOf) gives the one chunk `name` names in
/// the file: by names where the names tell the records apart, so a walk by
/// places and one by names give one selector. None when `name` answers to no
/// chunk or to several.
[[nodiscard]] std::optional<std::string> listedSelector(const EditableFile& file, std::string_view name);

/// A script written from its source, and what that did.
struct ScriptWrite
{
    Bytes file;
    std::vector<container::ListChange> lists; // the lists from the top of the file to the block
    FileScript script;                        // the chunk as it stood before
    u64 oldCode = 0;                          // the size of the byte code before and after; 0 for a condition
    u64 newCode = 0;
    /// The lines field 21 held and holds; none when the block keeps no source.
    std::optional<size_t> oldLines;
    std::optional<size_t> newLines;
};

/// The script `name` names (findScript) given `source`: its carriage returns
/// before a line feed dropped, the text compiled the way the stored chunk was
/// (script::numeralsOf), then written with writeChunk(), the lines of the text
/// into field 21 where the block keeps one. A condition is compiled the same
/// way and its lines alone written (writeSourceLines()): no size and no byte
/// code are made. Refused, and nothing written, for a place that is not
/// written (scriptPlaceRefusal), a character Windows-1252 lacks and a text
/// that does not compile, each with the line it stands on ("line 3: ...").
[[nodiscard]] Result<ScriptWrite> writeScript(const EditableFile& file, std::string_view name, std::string_view source);

} // namespace th::lab
