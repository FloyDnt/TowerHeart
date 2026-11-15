#pragma once

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/asset.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace th::project {
class Catalog;
}

namespace th::lab {

/// Where one record lives: the file holding it and its byte range. The range
/// covers the four class bytes and the list that follows them.
struct RecordAddress
{
    std::filesystem::path file; // absolute
    std::string chunk;          // empty when the range was addressed by offset
    std::string name;
    Span span;
};

/// A file read whole together with the range a command works on and, when
/// that range is a record, the record parsed from it.
struct Target
{
    RecordAddress address;
    Bytes data;
    Span span;
    std::optional<container::Record> record;

    [[nodiscard]] ByteSpan bytes() const { return ByteSpan(data); }

    /// "<file name>|<chunk>" or "<file name>@<offset>" for a plain range.
    [[nodiscard]] std::string label() const;

    /// Class flag of the record, empty when the range is not one.
    [[nodiscard]] std::string flagText() const;
};

/// Address of the catalog entry named by `ref`: the file, the offset and the
/// size the catalog stored for it.
[[nodiscard]] Result<RecordAddress> addressOf(const project::Catalog& catalog, const AssetRef& ref);

/// Reads the file of an address and parses the record in its range.
[[nodiscard]] Result<Target> open(const RecordAddress& address);

/// The record of a pack that carries `chunk`, found the way the catalog
/// indexes records: the main list (item 26) first, then every other top level
/// item but the tag, the pack id, the title and the editor XML, which are the
/// namespaces of templates, effects and editor objects. `top` is the top list
/// of `pack`; the first record with the chunk wins.
[[nodiscard]] std::optional<container::AssetRecord> recordByChunk(ByteSpan pack, const container::List& top,
                                                                  std::string_view chunk);

/// The record a chunk key names in `pack`: a key "script:<path>" of the
/// catalog (project::scriptChunkKey) by the field path it carries, the records
/// that lie in neither the main list nor a namespace (project::packScriptRecordAt);
/// every other chunk through recordByChunk. Empty when the key names nothing.
[[nodiscard]] std::optional<container::AssetRecord> recordOfKey(const container::Pack& pack, std::string_view chunk);

/// The key "<file>|<chunk>" without a catalog: `file` is taken relative to
/// `root` (an absolute path is used as it is) and the chunk is looked up in
/// the main list of the pack, then in its namespaces, the records the catalog
/// indexes, a script key by its path (recordOfKey). A key without a chunk
/// addresses the whole file.
[[nodiscard]] Result<Target> openKey(const std::filesystem::path& root, std::string_view key);

/// A plain file, narrowed to [offset, end) when the bounds are given; the
/// whole file otherwise.
[[nodiscard]] Result<Target> openFile(const std::filesystem::path& file, std::optional<u64> offset,
                                      std::optional<u64> end);

} // namespace th::lab
