#pragma once

#include <th/container/list.hpp>
#include <th/core/mapped_file.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace th::container {

/// 176 byte header of a resource pack (.prp / .psp / .pvp / .rpk).
struct PackHeader
{
    u16 version = 0;     // 6, System pack uses 7
    u16 tag = 0;         // always 70
    u32 packId = 0;      // unique per file; templates embed it in their global ids
    u32 payloadSize = 0; // file size minus 192
    std::string title;   // "Character Beetle", "Minion Voices", ...

    static constexpr u64 kSize = 176;
    static constexpr u64 kTitleOffset = 16;
    static constexpr u64 kTitleSize = 160;
};

/// The 16 byte tail that closes every pack and 36 of the 37 maps: the two
/// markers, then eight bytes that differ from file to file. The lists of a
/// file end in front of it.
struct FileTail
{
    static constexpr u64 kSize = 16;
    static constexpr u32 kFirstMarker = 0xDEADBEEFu;
    static constexpr u32 kSecondMarker = 0xFEEDDEAFu;
};

/// Whether the last 16 bytes of `file` carry the two markers of the tail.
[[nodiscard]] bool hasFileTail(ByteSpan file);

/// Where the lists of a file end: 16 bytes before the end when the tail is
/// there, the end of the file otherwise.
[[nodiscard]] u64 listsEnd(ByteSpan file);

/// Ids of the top level list of a pack. Items other than these are
/// namespaces: list { 20 number, 21 -> [1] -> records, 30 -> [1] -> ... }
/// holding object templates, effects and other editor side objects.
namespace packItem {
inline constexpr u32 kTag = 19; // always 70
inline constexpr u32 kPackId = 20;
inline constexpr u32 kTitle = 22;
inline constexpr u32 kRecords = 26;   // -> list -> [1] -> one record per asset
inline constexpr u32 kEditorXml = 28; // 10 original path, 11 size, 12 XML text
} // namespace packItem

/// A record of the main asset list together with the two fields almost every
/// record carries: 20 = chunk ("[4884]0"), 21 = display name.
struct AssetRecord
{
    Record record;
    std::string chunk;
    std::string name;
    Span span; // whole record including the flag
};

/// The records one top level item of a pack holds, in stored order: item 26
/// as `list { [n] -> list of records }`, a namespace as `list { 20 number,
/// 21 -> list { [n] -> list of records }, ... }`; any other item holds none.
/// Reads `file` alone, so a pack in the course of an edit is read the way an
/// opened one is.
[[nodiscard]] std::vector<AssetRecord> recordsInItem(ByteSpan file, const Entry& item);

class Pack;

/// The record a catalog took at `span` of a pack: read there while the record
/// at that place carries `chunk` in field 20, else looked up by its chunk in
/// every item of the pack, since a pack the window shows with the pictures of
/// an edit session may lay out otherwise than the file the catalog read. None
/// when neither finds it.
[[nodiscard]] std::optional<AssetRecord> recordAtOrByChunk(const Pack& pack, Span span, std::string_view chunk);

/// Resource pack in memory. Parsing is lazy: the header and the top level
/// list are read on open, records on demand. A pack opened from disk is a
/// mapping of its file (see file::MappedFile), so only the pages the readers
/// touch are ever paged in; a pack built in memory, or unpacked from the
/// console compressor, owns its bytes.
class Pack
{
public:
    [[nodiscard]] static Result<Pack> open(const std::filesystem::path& path);
    [[nodiscard]] static Result<Pack> fromMemory(Bytes data, std::filesystem::path path = {});

    [[nodiscard]] const PackHeader& header() const { return m_header; }
    [[nodiscard]] const std::filesystem::path& path() const { return m_path; }
    [[nodiscard]] ByteSpan bytes() const { return m_view; }
    /// The top level list: it runs from the end of the header to the tail.
    [[nodiscard]] const List& topList() const { return m_top; }

    /// All records of the main asset list (top item 26). Parsed once and kept
    /// for the life of the Pack: the reference stays valid as long as the Pack
    /// does, so a loader built over the pack reads the list without a copy.
    [[nodiscard]] const std::vector<AssetRecord>& assetRecords() const;

    /// Records stored under any other top level item (templates and other
    /// namespaces); `itemId` selects the top level item. Kept the same way.
    [[nodiscard]] const std::vector<AssetRecord>& recordsOf(u32 itemId) const;

    /// Counts records per class flag of the main list — the quickest summary of a pack.
    [[nodiscard]] std::vector<std::pair<std::string, size_t>> recordHistogram() const;

    /// Main list record by chunk, O(1) after the first call. Points into the
    /// pack's own record cache; valid for the lifetime of the Pack. Safe to
    /// call from several threads, like every other const method.
    [[nodiscard]] const AssetRecord* findRecord(std::string_view chunk) const;

    /// Bytes of `record` (span.offset..span.end) inside the pack buffer.
    [[nodiscard]] ByteSpan recordBytes(const AssetRecord& record) const;

private:
    // Records are parsed once per top level item and kept for the life of the
    // Pack; findRecord() looks the chunk up in an index built over the same
    // cache. The cache sits behind one heap block with its own mutex: const
    // lookups stay safe to run concurrently, and cached records keep their
    // addresses even when the Pack itself is moved.
    struct Cache
    {
        std::mutex mutex;
        std::unordered_map<u32, std::vector<AssetRecord>> records;
        std::optional<std::unordered_map<std::string, size_t>> chunkIndex;
    };

    Status parseHeader();
    std::vector<AssetRecord> recordsIn(const Entry& entry) const;
    const std::vector<AssetRecord>& cachedRecordsOf(u32 itemId) const;
    const std::vector<AssetRecord>& recordsLocked(u32 itemId) const;

    std::filesystem::path m_path;
    /// One of the two holds the bytes, m_view reads whichever it is. The
    /// view survives a move: a vector keeps its buffer and a mapping its
    /// address.
    Bytes m_owned;
    file::MappedFile m_mapped;
    ByteSpan m_view;
    PackHeader m_header;
    List m_top;
    mutable std::unique_ptr<Cache> m_cache = std::make_unique<Cache>();
};

} // namespace th::container
