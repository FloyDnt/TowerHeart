#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <string>
#include <string_view>
#include <vector>

// The text of the game lives in Excel 2003 XML (SpreadsheetML) workbooks:
// UTF-8 without a BOM, CR LF line ends, one Table inside one Worksheet, cells
// placed by ss:Index. The copies kept in the packs end on a NUL that the size
// field counts.
namespace th::text {

/// The table of a workbook: the name of the worksheet that carries it and its
/// rows, in the order they are written. A cell the file leaves out is an empty
/// string, so a row is indexed by column; the rows themselves are not, because
/// nothing addresses a row by its place on the sheet and the empty templates of
/// the packs end on a formatting row at 65536.
struct Sheet
{
    std::string name;
    std::vector<std::vector<std::string>> rows;

    /// Text of the cell at that position, empty past the end of either axis.
    [[nodiscard]] std::string_view cell(size_t row, size_t column) const;
};

/// Reads the one table of a workbook. Only the layout of the game is accepted:
/// its XML declaration, a Workbook, worksheets holding at most one Table (the
/// extra sheets of one scene file carry none), exactly one Table in the file
/// and cells whose Data is of type String, Number or Boolean. Anything else is
/// an error rather than a guess - this reads one layout, it is not a general
/// XML parser.
[[nodiscard]] Result<Sheet> parseSheet(std::string_view xml);

/// The text of a cell as the sheets of the game write it: & < > and the
/// double quote as entities, a line feed as &#10;, a no-break space as
/// &#160;, a hyphen followed by another hyphen as &#45;, the apostrophe and
/// every other character as it is. Every plain String cell of the
/// installation (38 016) reads back to its own bytes through it.
[[nodiscard]] std::string escapeCellText(std::string_view text);

/// What rewriteCell() did to the cell.
enum class CellChange : u8
{
    Unchanged, // the cell already read that way: an empty text for an empty cell
    Replaced,  // the text of its String Data replaced
    Written,   // a cell without a Data element given one
    Inserted,  // a cell the row did not write put in at its column
    Plain,     // a formatted cell (html40 markup), or a Number or Boolean one, made a plain String cell
    Emptied,   // the Data element taken out, the cell kept
    Removed    // the cell taken out: an empty cell the game does not write
};

/// "replaced", "inserted" ...: the word a log gives the change.
[[nodiscard]] std::string_view cellChangeName(CellChange change);

/// A cell of a sheet: `row` an index into Sheet::rows, `column` from 0 (as
/// ss:Index counts from 1).
struct CellPosition
{
    size_t row = 0;
    size_t column = 0;
};

/// A workbook with one cell changed.
struct CellRewrite
{
    std::string xml; // the whole text with the cell changed, every other byte as it was
    CellChange change = CellChange::Unchanged;
    std::string oldText; // what the cell read before, as parseSheet() reads it
};

/// The workbook with the cell at `position` set to `text`, every other
/// byte kept: the declaration, the line ends, the other rows and sheets, a
/// NUL behind the text. A plain String cell takes the new text in place of
/// its own; an absent cell is put in behind the cell before it, on a line of
/// its own as the row writes its cells, with the ss:Index that keeps every
/// cell where it was; a cell without a Data element is given one; a
/// formatted cell, or a Number or Boolean one, becomes a plain String cell.
/// An empty text takes the Data element out (the game writes no empty Data),
/// and a cell left with nothing but an ss:Index goes when the cell behind it
/// names its own column. So a change and the change back give the bytes back
/// on every cell but a formatted or numeric one. Refused: a row past the
/// table, a row written as <Row/>, a cell that holds a formula, a text that
/// is not UTF-8 or holds a control character other than a line feed or a tab.
[[nodiscard]] Result<CellRewrite> rewriteCell(std::string_view xml, CellPosition position, std::string_view text);

} // namespace th::text
