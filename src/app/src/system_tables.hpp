#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit_session.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// The data tables of System.psp, the items 60 to 91 of its top list, the way
/// the System tables document shows them: an item as the rows of a property
/// grid, every list of records inside one as a grid with a row per record and
/// a column per field. Free of Qt: the document builds its widgets from what
/// this hands out, reading the bytes of the file or of its edit session on a
/// worker, and a cell edit sends the walk this names through the session.

/// The system pack below the game root, the key of its session.
inline constexpr std::string_view kSystemPackFile = "Resources/System.psp";

/// One field of an item as a row of the property grid.
struct TableRow
{
    std::string path; // from the top list, "60/37/20"
    /// The walk a cell edit sends: the path, the key of a reference block
    /// behind it ("70/52/49/20"), the type the bytes suggest behind a field the
    /// schema does not name ("70/48:int32"); empty when the row is not edited.
    std::string walk;
    u32 id = 0;
    int depth = 0;          // 0 a field of the item, 1 a field of a block in it, ...
    std::string name;       // the name the schema gives it, empty when none
    std::string type;       // "int32"; "int32?" for the type the bytes of an unnamed field suggest
    std::string value;      // as an edit takes it back, or what a block holds ("block of 4 fields")
    std::string confidence; // "fact" or "hypothesis", empty when the schema names nothing
    std::string meaning;
    bool block = false; // a list whose fields are the rows behind it, one deeper
    std::string table;  // a list of records: the path of the table that shows them
};

/// One field of the records of a grid.
struct RecordColumn
{
    enum class Kind
    {
        Value,     // a value of the type, edited as one
        Id,        // field 1, which a walk names the record by
        Name,      // the name of the record
        Chunk,     // a Lua chunk, {21 source, 22 size, 23 byte code}
        Reference, // a reference block, shown and edited as its key
        Block      // any other list
    };

    std::string path; // inside the record, "44"
    std::string name; // "cost", or the id when the schema names none
    std::string type;
    std::string meaning;
    std::string confidence;
    Kind kind = Kind::Value;
};

struct RecordCell
{
    std::string value; // "1234", "chunk, 318 bytes"; empty when the record lacks the field
    std::string walk;  // the walk a cell edit sends; empty when the cell is not edited
};

struct RecordRow
{
    std::string key; // the step that names the record, "#7" or "#'SlaveCamp - Halfling'"
    std::vector<RecordCell> cells;
};

/// One entry of the table list: an item of 60 to 91, or a list of records
/// inside one.
struct SystemTable
{
    std::string path; // "60", "70/92"
    std::string name; // "minionSettings", "buyables"; the path when the schema names none
    bool records = false;
    size_t count = 0;           // the fields of an item, the records of a list
    std::vector<TableRow> rows; // an item
    std::string className;      // a list of records: the class of its records
    std::vector<RecordColumn> columns;
    std::vector<RecordRow> recordRows;
};

/// The tables of the bytes of System.psp in file order, every list of records
/// right behind the item that holds it. Refused for bytes that are no pack.
[[nodiscard]] Result<std::vector<SystemTable>> readSystemTables(ByteSpan pack);

/// The table `wanted` names: an item by its number, a table by its path or its
/// name, case aside; null when none does.
[[nodiscard]] const SystemTable* findSystemTable(const std::vector<SystemTable>& tables, std::string_view wanted);

/// The session holds an edit of a field of the table at `path`: a walk below
/// it, alone or as a part of a batch.
[[nodiscard]] bool holdsEditUnder(const lab::EditSession& session, std::string_view path);

/// The request a cell edit sends: the walk of the cell set to `value`.
[[nodiscard]] lab::EditRequest cellRequest(std::string_view walk, std::string value);

} // namespace th::app
