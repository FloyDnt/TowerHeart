#pragma once

#include <th/core/content_root.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace th::map {

/// Object template (prefab) stored in the namespace lists of the packs.
/// Map entities reference templates through the global id
///     id = (pack id of the creating pack << 22) | index
/// Templates are copied between packs with the id kept, so the pack that
/// holds a template is not necessarily the pack that created it.
struct ObjectTemplate
{
    u32 id = 0;
    std::array<u8, 4> flag{};
    std::string chunk;
    std::string name;
    std::string modelChunk; // sub list (20 chunk, 21 name) in field 31 (50 for structures)
    std::string modelName;
    std::filesystem::path sourceFile;
    f32 viewDistance = 0; // field 33
    f32 scaleMin = 1;     // field 36
    f32 scaleMax = 1;     // field 37

    [[nodiscard]] u32 creatorPackId() const { return id >> 22; }
    [[nodiscard]] u32 index() const { return id & 0x3FFFFF; }
};

/// Index of every template of every pack of an installation, plus which
/// packs contain which model chunk. Built once per project and cached.
class TemplateIndex
{
public:
    using Progress = std::function<void(size_t done, size_t total, const std::string& file)>;

    [[nodiscard]] static Result<TemplateIndex> build(const ContentRoot& root, const Progress& progress = {});

    [[nodiscard]] const ObjectTemplate* find(u32 id) const;
    [[nodiscard]] const std::map<u32, ObjectTemplate>& templates() const { return m_templates; }
    [[nodiscard]] const std::map<std::string, std::vector<std::filesystem::path>>& modelPacks() const
    {
        return m_modelPacks;
    }
    [[nodiscard]] const std::map<u32, std::filesystem::path>& packFiles() const { return m_packFiles; }

    [[nodiscard]] Status save(const std::filesystem::path& cacheFile) const;
    [[nodiscard]] static Result<TemplateIndex> load(const std::filesystem::path& cacheFile);

private:
    std::map<u32, ObjectTemplate> m_templates;
    std::map<std::string, std::vector<std::filesystem::path>> m_modelPacks;
    std::map<u32, std::filesystem::path> m_packFiles;
};

} // namespace th::map
