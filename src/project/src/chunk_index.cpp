#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>

#include <algorithm>

namespace th::project {

namespace {

/// The records of the namespace items carry chunks of their own, but nothing
/// looks them up by chunk and their names collide with nothing; only the main
/// asset list belongs in the index. A script record carries no chunk at all -
/// its key is the field path that reaches it.
bool inMainList(AssetKind kind)
{
    return kind != AssetKind::Template && kind != AssetKind::Effect && kind != AssetKind::Action &&
           kind != AssetKind::Editor && kind != AssetKind::Script;
}

} // namespace

ChunkIndex ChunkIndex::build(const Catalog& catalog)
{
    ChunkIndex index;

    // the file table is sorted, so the first file of a chunk is the same one on
    // every run whatever order the catalog walked the installation in
    std::vector<std::filesystem::path> files;
    for (const AssetEntry& entry : catalog.assets()) {
        if (!entry.chunk.empty() && inMainList(entry.kind)) {
            files.push_back(entry.file);
        }
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());

    std::unordered_map<std::string, u32> ids;
    ids.reserve(files.size());
    for (size_t i = 0; i < files.size(); ++i) {
        ids.emplace(file::toUtf8(files[i]), static_cast<u32>(i));
    }
    index.m_files = std::move(files);

    for (const AssetEntry& entry : catalog.assets()) {
        if (entry.chunk.empty() || !inMainList(entry.kind)) {
            continue;
        }
        const auto id = ids.find(file::toUtf8(entry.file));
        if (id == ids.end()) {
            continue;
        }
        std::vector<u32>& holders = index.m_chunks[entry.chunk];
        if (std::find(holders.begin(), holders.end(), id->second) == holders.end()) {
            holders.push_back(id->second);
        }
    }

    for (auto& [chunk, holders] : index.m_chunks) {
        std::sort(holders.begin(), holders.end());
        index.m_ambiguous += holders.size() > 1 ? 1 : 0;
    }

    log::debug("packs", "chunk index: {} chunks in {} packs, {} in more than one", index.m_chunks.size(),
               index.m_files.size(), index.m_ambiguous);
    return index;
}

const std::filesystem::path* ChunkIndex::file(const std::string& chunk) const
{
    const auto it = m_chunks.find(chunk);
    if (it == m_chunks.end() || it->second.empty()) {
        return nullptr;
    }
    return &m_files[it->second.front()];
}

std::vector<const std::filesystem::path*> ChunkIndex::filesOf(const std::string& chunk) const
{
    std::vector<const std::filesystem::path*> out;
    const auto it = m_chunks.find(chunk);
    if (it == m_chunks.end()) {
        return out;
    }
    out.reserve(it->second.size());
    for (const u32 id : it->second) {
        out.push_back(&m_files[id]);
    }
    return out;
}

} // namespace th::project
