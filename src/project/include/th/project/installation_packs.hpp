#pragma once

#include <th/container/pack.hpp>
#include <th/geometry/loader.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/pack_cache.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace th::project {

/// The packs of one installation seen as a geometry::PackSource: a chunk the
/// pack being read does not hold is located in the chunk index and opened
/// through the pack cache. A chunk that several packs store is taken from the
/// first of them by sorted path, so the answer is the same on every run.
///
/// Every pack handed out is also kept here, because a loader keeps the raw
/// pointer: the cache may evict its own reference at any time, this one holds
/// the pack alive for as long as the source itself lives. Safe to call from
/// several threads.
class InstallationPacks final : public geometry::PackSource
{
public:
    /// `stamps`, when given, gets the stamp of every pack opened.
    InstallationPacks(const ChunkIndex& index, PackCache& cache, SourceStamps* stamps = nullptr);

    [[nodiscard]] const container::Pack* packFor(const std::string& chunk) const override;

private:
    [[nodiscard]] std::shared_ptr<const container::Pack> open(const std::filesystem::path& file) const;

    const ChunkIndex& m_index;
    PackCache& m_cache;
    SourceStamps* m_stamps = nullptr;
    mutable std::mutex m_mutex;
    mutable std::unordered_map<std::string, std::shared_ptr<const container::Pack>> m_open;
};

} // namespace th::project
