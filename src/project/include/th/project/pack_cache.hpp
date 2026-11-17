#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace th::project {

/// Registry of the resource packs that are currently open. A pack is read from
/// disk once and handed out as a shared pointer, so every panel showing records
/// of the same file works on one copy in memory.
///
/// The cache holds one reference per pack; when an entry is dropped the memory
/// comes back only after the last holder releases its pointer, so a pointer
/// taken before the eviction stays valid.
class PackCache
{
public:
    /// Counters for the debug log and the tests. `totalBytes` is the sum of the
    /// file sizes of the packs the cache currently keeps a reference to.
    struct Stats
    {
        size_t hits = 0;
        size_t misses = 0;
        size_t evictions = 0;
        u64 totalBytes = 0;
    };

    static constexpr u64 kDefaultLimitBytes = 1024ull * 1024 * 1024;

    explicit PackCache(u64 limitBytes = kDefaultLimitBytes);

    /// Opens `path`, or returns the pack already in the cache. The cached pack
    /// is reused only while the file's size and write time still match the ones
    /// seen when it was read; otherwise the file is read again.
    [[nodiscard]] Result<std::shared_ptr<const container::Pack>> open(const std::filesystem::path& path);

    /// Hands out pack for path from now on in place of the file, until it
    /// is shown no more (a null pack) or the cache is cleared: the window shows
    /// a pack whose edit session holds new pictures this way. The shown packs
    /// are not counted against the limit.
    void show(const std::filesystem::path& path, std::shared_ptr<const container::Pack> pack);
    [[nodiscard]] bool shows(const std::filesystem::path& path) const;

    /// Cached bytes above this limit are dropped in least recently used order.
    void setLimitBytes(u64 bytes);
    [[nodiscard]] u64 limitBytes() const;

    [[nodiscard]] Stats stats() const;

    /// Drops every entry, the shown packs and the counters. Holders keep their
    /// packs.
    void clear();

private:
    struct Entry
    {
        std::shared_ptr<const container::Pack> pack;
        u64 size = 0;
        u64 mtime = 0;
        u64 lastUse = 0;
    };

    void evictLocked();

    mutable std::mutex m_mutex;
    std::unordered_map<std::string, Entry> m_entries; // key: the path in UTF-8
    std::unordered_map<std::string, std::shared_ptr<const container::Pack>> m_shown;
    u64 m_limitBytes;
    u64 m_totalBytes = 0;
    u64 m_useCounter = 0;
    Stats m_stats;
};

} // namespace th::project
