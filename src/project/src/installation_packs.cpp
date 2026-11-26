#include <th/core/file.hpp>
#include <th/project/installation_packs.hpp>

namespace th::project {

InstallationPacks::InstallationPacks(const ChunkIndex& index, PackCache& cache, SourceStamps* stamps)
    : m_index(index), m_cache(cache), m_stamps(stamps)
{}

const container::Pack* InstallationPacks::packFor(const std::string& chunk) const
{
    for (const std::filesystem::path* file : m_index.filesOf(chunk)) {
        const std::shared_ptr<const container::Pack> pack = open(*file);
        if (pack && pack->findRecord(chunk)) {
            return pack.get();
        }
    }
    return nullptr;
}

std::shared_ptr<const container::Pack> InstallationPacks::open(const std::filesystem::path& file) const
{
    const std::string key = file::toUtf8(file);
    const std::lock_guard lock(m_mutex);
    const auto known = m_open.find(key);
    if (known != m_open.end()) {
        return known->second;
    }
    // a pack that cannot be read is remembered as null: the next chunk of the
    // same file does not try the disk again
    Result<std::shared_ptr<const container::Pack>> pack = m_cache.open(file, m_stamps);
    return m_open.emplace(key, pack ? *pack : nullptr).first->second;
}

} // namespace th::project
