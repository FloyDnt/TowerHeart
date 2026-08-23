#include <th/map/template_index.hpp>

namespace th::map {

const ObjectTemplate* TemplateIndex::find(u32 id) const
{
    auto it = m_templates.find(id);
    return it == m_templates.end() ? nullptr : &it->second;
}

Result<TemplateIndex> TemplateIndex::build(const ContentRoot& root, const Progress& progress)
{
    (void)root;
    (void)progress;
    return Error("the template index is not implemented yet (see the plan: Phase 6)");
}

Status TemplateIndex::save(const std::filesystem::path& cacheFile) const
{
    (void)cacheFile;
    return Error("the template index cache is not implemented yet (see the plan: Phase 6)");
}

Result<TemplateIndex> TemplateIndex::load(const std::filesystem::path& cacheFile)
{
    (void)cacheFile;
    return Error("the template index cache is not implemented yet (see the plan: Phase 6)");
}

} // namespace th::map
