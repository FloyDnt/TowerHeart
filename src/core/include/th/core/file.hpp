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

/// UTF-8 text with forward slashes <-> path (for JSON and logs).
[[nodiscard]] std::string toUtf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path fromUtf8(std::string_view text);

} // namespace th::file
