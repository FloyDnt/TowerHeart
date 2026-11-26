#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/project/pack_cache.hpp>

#include <system_error>
#include <utility>

namespace th::project {

namespace {

/// Size and write time of a file as plain numbers, or that no file is there.
/// A zero write time of a file that is there means "cannot tell" and never
/// matches a stamp taken earlier, so such a file is read again on every open.
struct Stamp
{
    u64 size = 0;
    u64 mtime = 0;
    bool absent = false;
};

Stamp stampOf(const std::filesystem::path& path)
{
    Stamp stamp;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && !ec) {
        stamp.absent = true;
        return stamp;
    }
    const std::filesystem::file_time_type time = std::filesystem::last_write_time(path, ec);
    if (!ec) {
        const auto ticks = time.time_since_epoch().count();
        stamp.mtime = ticks > 0 ? static_cast<u64>(ticks) : 0;
    }
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (!ec) {
        stamp.size = static_cast<u64>(size);
    }
    return stamp;
}

std::string keyOf(const std::filesystem::path& path)
{
    return file::toUtf8(path.lexically_normal());
}

void noteStamp(SourceStamps* stamps, SourceStamp stamp)
{
    if (stamps != nullptr) {
        stamps->add(std::move(stamp));
    }
}

} // namespace

bool sameSource(const SourceStamp& a, const SourceStamp& b)
{
    if (a.path != b.path || a.shown.owner_before(b.shown) || b.shown.owner_before(a.shown)) {
        return false;
    }
    // a shown pack or bytes given stand by identity alone; an expired one
    // stands for nothing that is still there
    const std::weak_ptr<const void> none;
    if (a.shown.owner_before(none) || none.owner_before(a.shown)) {
        return !a.shown.expired();
    }
    if (a.absent || b.absent) {
        return a.absent && b.absent; // no file then and none now
    }
    return a.size == b.size && a.mtime == b.mtime && a.mtime != 0;
}

SourceStamp fileStamp(const std::filesystem::path& path)
{
    const Stamp stamp = stampOf(path);
    return SourceStamp{keyOf(path), {}, stamp.size, stamp.mtime, stamp.absent};
}

SourceStamp bytesStamp(const std::filesystem::path& path, const std::shared_ptr<const void>& bytes)
{
    return SourceStamp{keyOf(path), bytes, 0, 0};
}

void SourceStamps::add(SourceStamp stamp)
{
    const std::lock_guard lock(m_mutex);
    for (const SourceStamp& known : m_stamps) {
        if (known.path == stamp.path) {
            return;
        }
    }
    m_stamps.push_back(std::move(stamp));
}

std::vector<SourceStamp> SourceStamps::take()
{
    const std::lock_guard lock(m_mutex);
    return std::exchange(m_stamps, {});
}

PackCache::PackCache(u64 limitBytes) : m_limitBytes(limitBytes) {}

std::shared_ptr<const container::Pack> PackCache::shownPack(const std::string& key) const
{
    std::lock_guard lock(m_mutex);
    const auto shown = m_shown.find(key);
    return shown != m_shown.end() ? shown->second : nullptr;
}

SourceStamp PackCache::stamp(const std::filesystem::path& path) const
{
    const std::string key = keyOf(path);
    if (std::shared_ptr<const container::Pack> shown = shownPack(key)) {
        return SourceStamp{key, shown, 0, 0};
    }
    const Stamp stamp = stampOf(path);
    return SourceStamp{key, {}, stamp.size, stamp.mtime, stamp.absent};
}

Result<std::shared_ptr<const container::Pack>> PackCache::open(const std::filesystem::path& path, SourceStamps* stamps)
{
    const std::string key = keyOf(path);
    if (std::shared_ptr<const container::Pack> shown = shownPack(key)) {
        noteStamp(stamps, SourceStamp{key, shown, 0, 0});
        return shown;
    }
    // taken before the read: a file written meanwhile stamps older than what
    // was read, which only reads it again later
    const Stamp stamp = stampOf(path);
    noteStamp(stamps, SourceStamp{key, {}, stamp.size, stamp.mtime, stamp.absent});

    {
        std::lock_guard lock(m_mutex);
        const auto it = m_entries.find(key);
        if (it != m_entries.end() && it->second.size == stamp.size && it->second.mtime == stamp.mtime &&
            stamp.mtime != 0) {
            it->second.lastUse = ++m_useCounter;
            ++m_stats.hits;
            return it->second.pack;
        }
        ++m_stats.misses;
    }

    // read outside the lock: a slow file must not block lookups of other packs.
    // Two threads racing for the same new pack read it twice, but only one of
    // the two copies ends up in the cache.
    log::debug("packs", "reading {}", key);
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return pack.error();
    }
    auto shared = std::make_shared<const container::Pack>(std::move(*pack));

    std::lock_guard lock(m_mutex);
    const auto it = m_entries.find(key);
    if (it != m_entries.end() && it->second.size == stamp.size && it->second.mtime == stamp.mtime && stamp.mtime != 0) {
        it->second.lastUse = ++m_useCounter;
        return it->second.pack;
    }
    if (it != m_entries.end()) {
        m_totalBytes -= it->second.size;
        m_entries.erase(it);
    }
    Entry entry;
    entry.pack = shared;
    entry.size = stamp.size;
    entry.mtime = stamp.mtime;
    entry.lastUse = ++m_useCounter;
    m_totalBytes += entry.size;
    m_entries.emplace(key, std::move(entry));
    evictLocked();
    return shared;
}

void PackCache::evictLocked()
{
    while (m_totalBytes > m_limitBytes && !m_entries.empty()) {
        auto oldest = m_entries.begin();
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if (it->second.lastUse < oldest->second.lastUse) {
                oldest = it;
            }
        }
        log::debug("packs", "dropping {} ({} bytes)", oldest->first, oldest->second.size);
        m_totalBytes -= oldest->second.size;
        m_entries.erase(oldest);
        ++m_stats.evictions;
    }
}

void PackCache::setLimitBytes(u64 bytes)
{
    std::lock_guard lock(m_mutex);
    m_limitBytes = bytes;
    evictLocked();
}

u64 PackCache::limitBytes() const
{
    std::lock_guard lock(m_mutex);
    return m_limitBytes;
}

PackCache::Stats PackCache::stats() const
{
    std::lock_guard lock(m_mutex);
    Stats stats = m_stats;
    stats.totalBytes = m_totalBytes;
    return stats;
}

void PackCache::show(const std::filesystem::path& path, std::shared_ptr<const container::Pack> pack)
{
    std::lock_guard lock(m_mutex);
    if (pack) {
        m_shown[keyOf(path)] = std::move(pack);
    } else {
        m_shown.erase(keyOf(path));
    }
}

bool PackCache::shows(const std::filesystem::path& path) const
{
    std::lock_guard lock(m_mutex);
    return m_shown.contains(keyOf(path));
}

std::vector<std::shared_ptr<const container::Pack>> PackCache::release()
{
    // one lock: an open between taking the packs and dropping the entries
    // would find an entry whose stamp matches and no pack in it
    std::vector<std::shared_ptr<const container::Pack>> held;
    std::lock_guard lock(m_mutex);
    for (auto& [key, entry] : m_entries) {
        held.push_back(std::move(entry.pack));
    }
    for (auto& [key, pack] : m_shown) {
        held.push_back(std::move(pack));
    }
    clearLocked();
    return held;
}

void PackCache::clear()
{
    std::lock_guard lock(m_mutex);
    clearLocked();
}

void PackCache::clearLocked()
{
    m_entries.clear();
    m_shown.clear();
    m_totalBytes = 0;
    m_stats = Stats{};
}

} // namespace th::project
