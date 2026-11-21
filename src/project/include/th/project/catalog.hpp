#pragma once

#include <th/core/asset.hpp>
#include <th/core/content_root.hpp>
#include <th/core/job_system.hpp>
#include <th/core/result.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace th::container {
class Pack;
} // namespace th::container

namespace th::project {

using th::AssetKind;

/// One asset of the catalog: a record inside a pack, a map, or a loose
/// media file. Enough to list, search and open it; parsing happens later.
struct AssetEntry
{
    AssetKind kind = AssetKind::Unknown;
    std::string name;
    std::string chunk;          // pack records only
    std::filesystem::path file; // pack / map / loose file
    u32 packId = 0;             // pack records only
    u32 globalId = 0;           // namespace records only, field 22 taken as stored
    std::array<u8, 4> flag{};   // record class (pack records only)
    u64 offset = 0;             // record offset inside the file
    u64 size = 0;               // record size (or file size)
    bool expansion = false;
};

struct PackSummary
{
    std::filesystem::path file;
    std::string title;
    u32 packId = 0;
    u16 version = 0;
    u64 fileSize = 0;
    size_t recordCount = 0;
    std::map<std::string, size_t> classHistogram; // "(53,0,65,0)" -> count
    std::vector<u32> topLevelItems;
};

/// Maps record class flags to asset kinds. Unknown classes stay Unknown and
/// are listed by the catalog so the research notes can grow.
[[nodiscard]] AssetKind classifyRecord(const std::array<u8, 4>& flag);

/// Same for the records of the namespace items: object templates, effects,
/// editor side actions and the remaining editor objects.
[[nodiscard]] AssetKind classifyNamespaceRecord(const std::array<u8, 4>& flag);

/// The kind of a content file that is an asset of its own (everything but a
/// resource pack): decided by the content kind of the scan and, for the
/// families that mix, by the place and name of the file. A file nothing is
/// known about stays Unknown.
[[nodiscard]] AssetKind classifyContentFile(const ContentFile& file);

/// Layout version of the on-disk catalog cache. Bump it whenever the cached
/// records change shape; a cache written by any other version is discarded.
/// The kind is stored by number, so a new member of AssetKind bumps it too.
inline constexpr u32 kCatalogCacheVersion = 5;

class Catalog
{
public:
    using Progress = std::function<void(size_t done, size_t total, const std::string& current)>;

    /// How much of the last buildCached() came out of the cache.
    struct CacheStats
    {
        bool loaded = false; // the cache file was present, current and readable
        size_t reused = 0;   // content files taken from the cache
        size_t scanned = 0;  // content files read from disk
    };

    /// Scans the installation: every content file is classified and every
    /// resource pack is opened to enumerate its records.
    [[nodiscard]] static Result<Catalog> build(const ContentRoot& root, const Progress& progress = {},
                                               const CancelToken* cancel = nullptr);

    /// Same result as build(), kept in `cacheFile` between runs. A content file
    /// whose size and modification time still match the cached ones is taken
    /// from the cache, the rest are scanned again and the cache is rewritten.
    /// A missing, outdated or damaged cache costs a full scan and nothing else.
    [[nodiscard]] static Result<Catalog> buildCached(const ContentRoot& root, const std::filesystem::path& cacheFile,
                                                     const Progress& progress = {},
                                                     const CancelToken* cancel = nullptr);

    [[nodiscard]] const std::vector<AssetEntry>& assets() const { return m_assets; }
    [[nodiscard]] const std::vector<PackSummary>& packs() const { return m_packs; }
    [[nodiscard]] const std::vector<ContentFile>& files() const { return m_files; }
    [[nodiscard]] const std::vector<std::string>& warnings() const { return m_warnings; }
    [[nodiscard]] const CacheStats& cacheStats() const { return m_cacheStats; }

    [[nodiscard]] std::vector<const AssetEntry*> byKind(AssetKind kind) const;
    [[nodiscard]] std::vector<const AssetEntry*> search(const std::string& text, AssetKind kind = AssetKind::Unknown,
                                                        bool anyKind = true) const;
    [[nodiscard]] std::map<AssetKind, size_t> kindHistogram() const;
    [[nodiscard]] std::map<std::string, size_t> unknownClassHistogram() const;

    /// The stable key of a catalog entry (survives a rebuild, good for bookmarks).
    [[nodiscard]] AssetRef refOf(const AssetEntry& entry) const;

    /// Resolves a key back to the entry, or nullptr if no entry carries it
    /// (asset removed, or the key never matched one).
    [[nodiscard]] const AssetEntry* find(const AssetRef& ref) const;

private:
    /// Fills m_index from m_assets. Called once at the end of build()/buildCached(),
    /// never lazily from a const method: a shared Catalog is read by several
    /// panels at once, and filling it on first use would race between them.
    void buildIndex();

    std::filesystem::path m_root;
    std::vector<ContentFile> m_files;
    std::vector<PackSummary> m_packs;
    std::vector<AssetEntry> m_assets;
    std::vector<std::string> m_warnings;
    CacheStats m_cacheStats;
    std::unordered_map<std::string, size_t> m_index; // AssetRef::toString() -> index in m_assets
};

/// The span of the record a catalogue entry names, found again in `pack`: the
/// pack as installed, or as the window shows it with the pictures of an edit
/// session, which may lay it out otherwise than the file the catalogue read. A
/// record keyed by its chunk is read at the span of the entry while the record
/// there carries the chunk, else looked up by the chunk; a script of the
/// campaign item by the field path its key holds. The span of the entry is
/// never taken on trust: a record not found again is an error that says so.
[[nodiscard]] Result<Span> recordSpanIn(const container::Pack& pack, const AssetEntry& entry);

} // namespace th::project
