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
/// record of a map or of a pack whose block {21 source lines, 22 size, 23 byte
/// code} holds it.
enum class ScriptPlace
{
    MapRecord,    // a record (149,0,0,4) of item 25 of a map, the block in its field 30
    Template,     // a record of the main list or a namespace of a pack, the block in a field its class picks
    Buyable,      // System.psp 70/92: a buyable of the tower, blocks in its fields 42 and 43
    DebugCommand, // System.psp 70/98: a debug command of the campaign, the block in its field 20
    QuestCopy,    // System.psp 70/99: a quest of the copy of System_Quests.spf, the block in its field 48
};

/// "map record", "template", "buyable", "debug command", "quest copy".
[[nodiscard]] const char* scriptPlaceName(ScriptPlace place);

/// Why a chunk of the place is not written, or nothing when it is.
[[nodiscard]] std::optional<std::string> scriptPlaceRefusal(ScriptPlace place);

/// One chunk of a file and the record that keeps it.
struct FileScript
{
    /// What names the script: the name of a map record (field 30/20), the
    /// chunk of a pack record, the field path of a campaign record of the
    /// system pack ("70/92/1/0").
    std::string name;
    /// The name a pack record carries beside its chunk or its path; empty on a map.
    std::string title;
    /// A map record: its number among the records of item 25 that carry a
    /// block (the number `thcli script` takes). A pack record: the place of the
    /// chunk among the chunks of its record (`#1` names the second).
    size_t index = 0;
    ScriptPlace place = ScriptPlace::MapRecord;
    Span record;       // the record in the file, class bytes first
    std::string block; // the field path from the record to the block: "30", "39", "115/13"
    Span bytecode;     // field 23 of the block, in the file
    /// Field 21 as text, its lines joined by line feeds, the Windows-1252 of
    /// the file read as UTF-8; none when the block keeps no field 21.
    std::optional<std::string> stored;
};

/// Every chunk of the file a script can be named by, in file order: the
/// records of item 25 of a map with a non empty field 23; the chunks of the
/// records of a pack (the main list and the namespaces) and of the records of
/// the campaign item of the system pack. A file of another kind holds none.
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

/// The chunk `name` names in the file, the way `thcli script` names it: on a
/// map the name of a record (any case) or its number; in a pack the chunk or
/// the name of a record, or the path of a campaign record or its name. `#<n>`
/// behind the name picks the chunk of a record that holds several. Refused
/// when no chunk answers to the name, when chunks of several records do, and
/// when the record holds several and the name picks none.
[[nodiscard]] Result<FileScript> findScript(const EditableFile& file, std::string_view name);

/// A script written from its source, and what that did.
struct ScriptWrite
{
    Bytes file;
    std::vector<container::ListChange> lists; // the lists from the top of the file to the block
    FileScript script;                        // the chunk as it stood before
    u64 oldCode = 0;                          // the size of the byte code before and after
    u64 newCode = 0;
    /// The lines field 21 held and holds; none when the block keeps no source.
    std::optional<size_t> oldLines;
    std::optional<size_t> newLines;
};

/// The script `name` names (findScript) given `source`: its carriage returns
/// before a line feed dropped, the text compiled the way the stored chunk was
/// (script::numeralsOf), then written with writeChunk(), the lines of the text
/// into field 21 where the block keeps one. Refused, and nothing written, for
/// a place that is not written (scriptPlaceRefusal), a character Windows-1252
/// lacks and a text that does not compile, each with the line it stands on
/// ("line 3: ...").
[[nodiscard]] Result<ScriptWrite> writeScript(const EditableFile& file, std::string_view name, std::string_view source);

} // namespace th::lab
