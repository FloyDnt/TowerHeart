#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>

namespace th::file {

/// A file mapped into memory, read only. The bytes come off the page cache
/// as they are touched: nothing is copied and nothing is read ahead of use,
/// so a pack of thirty megabytes whose map needs a dozen of its records costs
/// a dozen pages rather than the file. The view stays valid for the life of
/// the object, through moves. The file is shared for reading, writing and
/// deleting, so another process may replace it by renaming a new file over
/// it (the old bytes stay with the mapping); truncating it in place is
/// refused by the system while a mapping is open.
class MappedFile
{
public:
    MappedFile() = default;
    ~MappedFile();
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    /// Maps the whole file. An empty file maps to an empty view.
    [[nodiscard]] static Result<MappedFile> open(const std::filesystem::path& path);

    [[nodiscard]] ByteSpan bytes() const { return {m_data, m_size}; }
    [[nodiscard]] size_t size() const { return m_size; }
    [[nodiscard]] bool empty() const { return m_size == 0; }

private:
    void close();

    const u8* m_data = nullptr;
    size_t m_size = 0;
    void* m_file = nullptr;    // the file handle (or the descriptor, as a number)
    void* m_mapping = nullptr; // the section object, Windows only
};

} // namespace th::file
