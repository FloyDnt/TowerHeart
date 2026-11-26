#pragma once

#include "description.hpp"

#include <th/core/fence.hpp>
#include <th/core/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::cli {

/// The folders a server is bound to, resolved: the installation, the folder
/// the calls write into (none: no form that writes is a tool) and the other
/// folders a call may read from; and the same as the fence of the line of a
/// call, each folder as given and as resolved.
struct ServeFolders
{
    std::filesystem::path gameRoot;
    std::optional<std::filesystem::path> work;
    std::vector<std::filesystem::path> reads;
    file::Fence fence;
};

/// A form of the command table offered as a tool: its name, the words of the
/// line that name its command (`lab set`) and the form.
struct Tool
{
    std::string name;
    std::vector<std::string> words;
    const Form* form = nullptr;
};

/// The name a tool or a property takes for `text`: every character outside
/// the ASCII letters, the digits, `_` and `-` turned into `_`.
[[nodiscard]] std::string protocolName(std::string_view text);

/// The tools of a server bound to `folders`: every form of the table but those
/// of help and of serve, in the order of the help; a form that writes only
/// when the server has a work folder.
[[nodiscard]] std::vector<Tool> toolsFor(const ServeFolders& folders);

/// Whether a call has to give the argument: the form requires it, or it names
/// what the form writes, which a tool never leaves to a default (the current
/// folder of `extract`). A file-or-root may be left out: it is the root.
[[nodiscard]] bool requiredInTool(const Argument& argument);

/// The property of the input of a tool that gives the argument; none for an
/// argument the server gives itself (the game root).
[[nodiscard]] std::optional<std::string> propertyOf(const Argument& argument);
/// The property that gives the option of `form`; none for one the server gives
/// itself (a game root the form needs, --json). An option whose name an
/// argument of the form has already takes `_option` behind it.
[[nodiscard]] std::optional<std::string> propertyOf(const Form& form, const Option& option);

/// The tool as tools/list lists it: its name, the description of its form, the
/// input schema made from the arguments and the options, and whether it only
/// reads.
[[nodiscard]] json::Value toolJson(const Tool& tool);

} // namespace th::cli
