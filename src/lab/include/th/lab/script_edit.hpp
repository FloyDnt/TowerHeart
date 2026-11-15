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
/// feed, a carriage return before one dropped; an empty text is no line.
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
[[nodiscard]] Result<Bytes> writeChunk(const EditableFile& file, const FileScript& script, ByteSpan bytecode,
                                       const std::optional<std::vector<std::string>>& source);

} // namespace th::lab
