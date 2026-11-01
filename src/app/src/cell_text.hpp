#pragma once

#include <string>
#include <string_view>

namespace th::app {

/// A string as a one line cell of a grid shows and edits it: a line feed as
/// \n, a carriage return as \r, and a backslash the editor would read as the
/// start of one of those (or of \\) as \\, so every string comes back from the
/// editor as it was while a path keeps its single backslashes. Free of Qt;
/// the escapes are ASCII, so UTF-8 passes through as it is.
[[nodiscard]] std::string shownCellText(std::string_view value);

/// The string a typed cell stands for: \n a line feed, \r a carriage return,
/// \\ a backslash, any other backslash as it is.
[[nodiscard]] std::string typedCellText(std::string_view shown);

} // namespace th::app
