#pragma once

#include <th/core/result.hpp>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace th::file {

/// The environment variables that fence a run of the tool: the folders it may
/// read under, separated by `;`, and the one folder it may write under.
inline constexpr std::string_view kReadFoldersVariable = "TH_READ_FOLDERS";
inline constexpr std::string_view kWriteFolderVariable = "TH_WRITE_FOLDER";

/// A folder of a fence as it was given and as it resolved once (made absolute,
/// links followed), each also as the lower case spelling a path is compared by.
struct FencedFolder
{
    std::filesystem::path given;
    std::filesystem::path resolved;
    std::string givenSpelling;
    std::string resolvedSpelling;
};

/// The folder resolved once: the one call of the file system a fence makes for
/// it.
[[nodiscard]] FencedFolder fencedFolder(const std::filesystem::path& folder);

/// Whether `path`, made absolute and normal by its spelling alone, lies under
/// one of the folders as given or as resolved, case aside. No call of the file
/// system or of the network: a path of another machine or of another drive is
/// answered by its spelling.
[[nodiscard]] bool spelledWithin(const std::filesystem::path& path, std::span<const FencedFolder> folders);

/// Whether `path` lies under one of the folders: first spelledWithin(), then
/// with its links followed as far as it exists (liesUnder()).
[[nodiscard]] bool liesWithin(const std::filesystem::path& path, std::span<const FencedFolder> folders);

/// The folders a run may read files under and write files under; a folder to
/// write may be read too.
struct Fence
{
    std::vector<FencedFolder> reads;
    std::vector<FencedFolder> writes;
};

/// The fence the environment names: none when neither variable is set; with
/// only the folders to read set, the run writes nothing.
[[nodiscard]] std::optional<Fence> fenceFromEnvironment();

/// The fence of this process, which every opening of a file below holds to;
/// none, the default, fences nothing. Set before any thread opens a file.
void setFence(std::optional<Fence> fence);

/// An error when a fence is set and `path` lies under no folder to read.
[[nodiscard]] Status mayRead(const std::filesystem::path& path);
/// An error when a fence is set and `path` lies under no folder to write.
[[nodiscard]] Status mayWrite(const std::filesystem::path& path);

/// Where an index kept between runs lies: `<name>` in the folder `folder` of
/// the temporary folder of the user, or of the folder `cache` below the
/// folder to write when a fence is set; none when the fence has no folder to
/// write, and the index is built afresh.
[[nodiscard]] std::optional<std::filesystem::path> indexFile(std::string_view folder, std::string_view name);

} // namespace th::file
