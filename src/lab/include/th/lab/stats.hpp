#pragma once

#include <th/container/list.hpp>
#include <th/container/tree.hpp>
#include <th/core/asset.hpp>
#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/schema.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::project {
class Catalog;
}

namespace th::lab {

/// How many values of a kind a field survey keeps.
inline constexpr size_t kTopValues = 8;
inline constexpr size_t kTopSizes = 4;
inline constexpr size_t kTopBytes = 16;

/// One field id across every record of a class: how often it is there, how
/// large it is, what its bytes look like and which values it takes.
struct FieldStats
{
    u32 id = 0;
    size_t present = 0; // records carrying the field
    double share = 0.0; // present / records surveyed

    u64 minSize = 0;
    u64 maxSize = 0;
    std::vector<std::pair<u64, size_t>> commonSizes; // most frequent first

    /// Guess of the content, decided the way the structure tree decides it:
    /// list, record, string, int32, floats or raw.
    std::vector<std::pair<container::NodeKind, size_t>> kinds; // most frequent first

    size_t bytes = 0;                              // fields exactly one byte long
    std::vector<std::pair<u8, size_t>> byteValues; // every distinct value, most frequent first
    size_t distinctBytes = 0;

    size_t words = 0; // fields exactly four bytes long
    i32 minI32 = 0;
    i32 maxI32 = 0;
    std::vector<std::pair<i32, size_t>> topI32;
    size_t plausibleF32 = 0; // four byte values that read as a finite float below 1e7
    f32 minF32 = 0.0f;
    f32 maxF32 = 0.0f;
    std::vector<std::pair<f32, size_t>> topF32;

    size_t lists = 0; // fields that parse as a list
    size_t minElements = 0;
    size_t maxElements = 0;

    size_t strings = 0;
    std::vector<std::pair<std::string, size_t>> topStrings;

    size_t raw = 0;
    std::vector<std::pair<u64, size_t>> topRawSizes;
};

/// The survey of one record class.
struct ClassStats
{
    std::array<u8, 4> flag{};
    std::string flagText;
    std::vector<u32> path; // field ids descended into before the survey
    std::string pathText;  // the same path as the schema spells it, "1/16"
    std::string walk;      // the path a file sweep took to the records, empty otherwise
    size_t records = 0;    // records of the class that were read
    size_t surveyed = 0;   // lists the path resolved to
    size_t files = 0;
    std::vector<FieldStats> fields; // ascending id
};

/// Accumulates the records of one class. The catalog sweep feeds it every
/// record of the installation; a test feeds it records it built itself.
class StatsCollector
{
public:
    /// `path` descends into nested lists before the fields are counted: an
    /// empty path surveys the fields of the record itself, {1} the fields of
    /// the list stored in its field 1.
    explicit StatsCollector(std::vector<u32> path = {});

    /// Adds one record; `span` covers the four class bytes and the list.
    void addRecord(ByteSpan file, Span span);

    /// Adds a record that is already parsed, without descending the path.
    void addRecord(ByteSpan file, const std::array<u8, 4>& flag, const container::List& list);

    /// The path a file sweep took to reach the records. It stands in front of
    /// them, not inside them, so it is reported but never used to name a field.
    void setWalk(std::string text) { m_walk = std::move(text); }

    /// Adds the fields of an already parsed list (no record, no path descent).
    void addList(ByteSpan file, const container::List& list);

    void noteFile() { ++m_files; }

    [[nodiscard]] size_t records() const { return m_records; }
    [[nodiscard]] ClassStats build() const;

private:
    struct Field
    {
        size_t present = 0;
        std::map<u64, size_t> sizes;
        std::map<container::NodeKind, size_t> kinds;
        std::map<u8, size_t> byteValues;
        std::map<u32, size_t> words; // raw bits of the four byte fields
        size_t lists = 0;
        size_t minElements = 0;
        size_t maxElements = 0;
        std::map<std::string, size_t> strings;
        size_t raw = 0;
        std::map<u64, size_t> rawSizes;
    };

    std::vector<u32> m_path;
    std::string m_walk;
    std::array<u8, 4> m_flag{};
    bool m_haveFlag = false;
    size_t m_records = 0;
    size_t m_surveyed = 0;
    size_t m_files = 0;
    std::map<u32, Field> m_fields;
};

using Progress = std::function<void(size_t done, size_t total, const std::string& current)>;

struct StatsRequest
{
    std::array<u8, 4> flag{};
    std::vector<u32> path;
};

/// Surveys every record of `request.flag` in the installation the catalog
/// indexes. Each pack is opened once and its records are read through the
/// pack's own record cache. A flagged `cancel` stops the sweep between files
/// and reports "cancelled", so a window can put the survey on a worker and
/// still let the user take it back.
[[nodiscard]] Result<ClassStats> fieldStats(const project::Catalog& catalog, const StatsRequest& request,
                                            const Progress& progress = {}, const CancelToken* cancel = nullptr);

/// A survey of the records inside one file. The catalog indexes the records of
/// a pack, but the entities of a map lie deep in its main list and no entry
/// names them, so they are reached by walking a path instead.
struct FileStatsRequest
{
    u64 start = 0;    // where the structure begins: the main list of a map
    std::string path; // "21/20/1/*/32/1/*", a "*" standing for every entry
    ClassFlag accept; // by default every class the path ends on is counted
};

[[nodiscard]] Result<ClassStats> fileStats(const std::filesystem::path& file, const FileStatsRequest& request);

/// Class flags the catalog holds for assets of `kind`, by descending count.
[[nodiscard]] std::vector<std::array<u8, 4>> classesOfKind(const project::Catalog& catalog, AssetKind kind);

/// "53,0,65,0" -> the four bytes. Fails on anything else.
[[nodiscard]] std::optional<std::array<u8, 4>> parseClassFlag(std::string_view text);

/// "1.16" or "1/16" -> {1, 16}. An empty text is the empty path.
[[nodiscard]] std::optional<std::vector<u32>> parseFieldPath(std::string_view text);

} // namespace th::lab
