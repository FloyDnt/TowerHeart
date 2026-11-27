#pragma once

#include "serve_tools.hpp"

#include <th/core/json.hpp>
#include <th/core/result.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace th::cli {

/// Why the server refuses a call before a child starts: the code of the Error
/// of lineOfCall() and resolvedPath().
enum class CallFault : int
{
    Arguments = 1, ///< an unknown property, a wrong type, a value the form does not take
    Path = 2,      ///< a path outside the folders, a device, a stream, a folder the server has not
};

/// The kind of the error document of a refusal: "arguments" or "path".
[[nodiscard]] std::string_view callFaultName(CallFault fault);

/// How a path of a call is used: read, or written.
enum class Access
{
    Read,
    Write,
};

/// The folder below the work folder a cache option is given.
inline constexpr std::string_view kCacheFolder = "cache";

/// The folders of a server checked and resolved: the game root a folder that
/// holds Resources, the work folder (when given) and each folder to read from a
/// folder; the work folder neither under the game root nor holding it.
[[nodiscard]] Result<ServeFolders> serveFolders(const std::filesystem::path& gameRoot,
                                                const std::optional<std::filesystem::path>& work,
                                                const std::vector<std::filesystem::path>& reads);

/// A path value of a call resolved: `game:<path>` below the game root,
/// `work:<path>` below the work folder, a relative path below the game root
/// (read) or the work folder (written), or an absolute path; its links
/// followed. A path read lies under the game root, the work folder or a folder
/// to read from; a path written under the work folder. A device name, a stream
/// name or a path of the device namespace is refused anywhere in it.
[[nodiscard]] Result<std::filesystem::path> resolvedPath(std::string_view value, Access access,
                                                         const ServeFolders& folders);

/// The words of the line a call of `tool` with `arguments` (an object) runs,
/// behind the executable: the words of its command, its arguments in order
/// (behind `--` when one starts with a dash), its options as `--name=value`, a
/// flag that is true as `--name`, a repeatable option once for each item, and
/// `--json`. The game root of the server where the form takes one, the root
/// for a file-or-root left out, the cache folder below the work folder for a
/// cache option that is true. An Error whose code is a CallFault otherwise.
[[nodiscard]] Result<std::vector<std::string>> lineOfCall(const Tool& tool, const json::Value& arguments,
                                                          const ServeFolders& folders);

} // namespace th::cli
