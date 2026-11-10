#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>

namespace th::file {

/// Reads the whole file into memory. The game files are at most a few dozen
/// megabytes, so whole-file reads keep every parser simple.
[[nodiscard]] Result<Bytes> readAll(const std::filesystem::path& path);

/// Reads only the first `count` bytes (format detection, headers).
[[nodiscard]] Result<Bytes> readHead(const std::filesystem::path& path, u64 count);

[[nodiscard]] Status writeAll(const std::filesystem::path& path, ByteSpan data);
[[nodiscard]] Status writeText(const std::filesystem::path& path, std::string_view text);

[[nodiscard]] Status ensureDirectory(const std::filesystem::path& path);

/// Per-user data directory (%APPDATA%/TowerHeart on Windows, ~/.towerheart elsewhere).
[[nodiscard]] std::filesystem::path userDataDir();

/// Lower-case extension without the dot ("prp", "omp", "").
[[nodiscard]] std::string extension(const std::filesystem::path& path);

/// Turns a record chunk or an asset name into a file name every filesystem
/// accepts: reserved characters and control bytes become '_', trailing dots
/// and spaces are dropped (Windows would strip them silently), the reserved
/// device names get a '_' in front, and the result is cut to `maxLength`
/// bytes. An empty result becomes "_", so a name is never lost entirely.
[[nodiscard]] std::string safeFileName(std::string_view name, size_t maxLength = 120);

/// UTF-8 text with forward slashes <-> path (for JSON and logs).
[[nodiscard]] std::string toUtf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path fromUtf8(std::string_view text);

/// Whether two paths name the same file: both made absolute, links followed and
/// short names spelled long as far as the file system resolves the path (the
/// rest as written), compared without regard to case, since the file system of
/// the game ignores it.
[[nodiscard]] bool samePath(const std::filesystem::path& a, const std::filesystem::path& b);

/// Whether `path` is `folder` itself or lies anywhere below it, compared the
/// way samePath() compares.
[[nodiscard]] bool liesUnder(const std::filesystem::path& path, const std::filesystem::path& folder);

} // namespace th::file
