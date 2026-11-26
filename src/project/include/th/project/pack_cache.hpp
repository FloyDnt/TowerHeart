#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace th::project {

/// One file a build read, as the pack cache tells files apart: the pack shown
/// in its place (an edit session's) or the bytes it was given, by identity;
/// else the size and the write time of the file, or that no file stood there.
/// A file that is there whose write time cannot be read stamps a time of zero,
/// which stands for nothing twice.
struct SourceStamp
{
    /// The path, in UTF-8, as the pack cache keys it.
    std::string path;
    std::weak_ptr<const void> shown;
    u64 size = 0;
    u64 mtime = 0;
    /// No file stood at the path: the same absence each time it is stamped.
    bool absent = false;
};

/// Whether `a` and `b` stamp the same bytes of the same file.
[[nodiscard]] bool sameSource(const SourceStamp& a, const SourceStamp& b);

/// The stamp of a file on the disk now: its size and its write time.
[[nodiscard]] SourceStamp fileStamp(const std::filesystem::path& path);

/// The stamp of `bytes` read in place of the file at `path`, by identity.
[[nodiscard]] SourceStamp bytesStamp(const std::filesystem::path& path, const std::shared_ptr<const void>& bytes);

/// The stamps of the files one build opened, each file once, in the order
/// first opened. Safe to add to from several threads.
class SourceStamps
{
public:
    void add(SourceStamp stamp);
    [[nodiscard]] std::vector<SourceStamp> take();

private:
    std::mutex m_mutex;
    std::vector<SourceStamp> m_stamps;
};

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
    /// `stamps`, when given, gets the stamp the pack handed out was taken by:
    /// the pack shown, or the size and the time of the file compared.
    [[nodiscard]] Result<std::shared_ptr<const container::Pack>> open(const std::filesystem::path& path,
                                                                      SourceStamps* stamps = nullptr);

    /// What open() would hand out for `path` now: the pack shown, else the
    /// size and the time of the file.
    [[nodiscard]] SourceStamp stamp(const std::filesystem::path& path) const;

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
    /// The same, the packs the cache held handed to the caller, which frees
    /// them when it lets them go (a window that closes, in an event of their
    /// own).
    [[nodiscard]] std::vector<std::shared_ptr<const container::Pack>> release();

private:
    struct Entry
    {
        std::shared_ptr<const container::Pack> pack;
        u64 size = 0;
        u64 mtime = 0;
        u64 lastUse = 0;
    };

    void evictLocked();
    void clearLocked();
    /// The pack shown for the path key, null when none is.
    [[nodiscard]] std::shared_ptr<const container::Pack> shownPack(const std::string& key) const;

    mutable std::mutex m_mutex;
    std::unordered_map<std::string, Entry> m_entries; // key: the path in UTF-8
    std::unordered_map<std::string, std::shared_ptr<const container::Pack>> m_shown;
    u64 m_limitBytes;
    u64 m_totalBytes = 0;
    u64 m_useCounter = 0;
    Stats m_stats;
};

} // namespace th::project
