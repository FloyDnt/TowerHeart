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

} // namespace th::text
