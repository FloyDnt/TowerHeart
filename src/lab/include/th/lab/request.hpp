#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/find.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace th::lab {

/// Which half of the bench a request asks for. Tree and Hex are the two sides
/// of the structure view and differ only in where the keyboard lands; Stats
/// and Find are pages of their own.
enum class LabView
{
    Tree,
    Hex,
    Stats,
    Find
};

[[nodiscard]] const char* labViewName(LabView view);

/// What to open in the bench and what to show of it.
struct LabRequest
{
    std::string key; // "<file>|<chunk>", the asset the bench opens
    LabView view = LabView::Tree;
    std::string select; // field path of the node to select, "34" or "1/16"
    std::optional<FindQuery> find;
    std::optional<u64> offset; // byte the cursor starts on, absolute in the file
};

/// Reads the spelling the --lab switch takes:
/// "<key>[,view=hex|tree|stats|find][,select=<path>]
///  [,find=f32:lo[:hi]|i32:N|bytes:<hex digits>|text:<string>][,offset=N]".
/// The key stands first and the fields behind it are separated by commas; no
/// asset key of the game carries one. An unknown field, a field that cannot be
/// read and an empty text are all errors rather than something silently
/// dropped: a research run has to fail loudly.
[[nodiscard]] Result<LabRequest> parseLabSwitch(std::string_view text);

} // namespace th::lab
