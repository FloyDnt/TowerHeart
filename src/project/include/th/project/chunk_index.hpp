#pragma once

#include <th/core/types.hpp>

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace th::project {

class Catalog;

/// Where every record chunk of the installation lives. A model names its
/// meshes, materials and clips by chunk alone, and a chunk may sit in more
/// than one pack: shared vegetation is copied into several environment packs.
/// The files of one chunk are therefore all kept, sorted by path, and the
/// first of them is the deterministic pick until the map decides which
/// environment pack has priority.
class ChunkIndex
{
public:
    /// Indexes the records of the main asset lists; the namespace records
    /// (templates, effects, editor objects) are left out, they are addressed
    /// by global id rather than by chunk.
    [[nodiscard]] static ChunkIndex build(const Catalog& catalog);

    /// The pack file that holds `chunk`, or null when no pack does.
    [[nodiscard]] const std::filesystem::path* file(const std::string& chunk) const;

    /// Every pack file holding `chunk`, sorted by path.
    [[nodiscard]] std::vector<const std::filesystem::path*> filesOf(const std::string& chunk) const;

    [[nodiscard]] size_t chunkCount() const { return m_chunks.size(); }
    [[nodiscard]] size_t fileCount() const { return m_files.size(); }
    /// Chunks stored by more than one pack.
    [[nodiscard]] size_t ambiguousCount() const { return m_ambiguous; }

private:
    std::vector<std::filesystem::path> m_files;                 // sorted by path
    std::unordered_map<std::string, std::vector<u32>> m_chunks; // indices into m_files, ascending
    size_t m_ambiguous = 0;
};

} // namespace th::project
