#pragma once

// Shared by the test files that place the entities of a map: the template
// index of the installation, the pack cache behind it and the catalog the
// chunk index needs. The pieces are inline rather than in an anonymous
// namespace so that two test files share one index instead of building one
// each - a cold pass reads every pack of three gigabytes.

#include "gl_fixture.hpp"

#include <th/core/content_root.hpp>
#include <th/map/map.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/render/map_objects.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace th::test {

/// The template index of the installation, built once for the whole run.
class TemplateFixture
{
public:
    static TemplateFixture& instance()
    {
        static TemplateFixture fixture;
        return fixture;
    }

    [[nodiscard]] const map::TemplateIndex* index() const { return m_index.get(); }
    [[nodiscard]] const std::string& failure() const { return m_failure; }

private:
    TemplateFixture()
    {
        const std::filesystem::path root = gameRoot();
        if (root.empty()) {
            m_failure = "TH_GAME_ROOT is not set";
            return;
        }
        std::vector<ContentFile> packs;
        for (const ContentFile& content : ContentRoot(root).scan()) {
            if (content.kind == ContentKind::ResourcePack) {
                packs.push_back(content);
            }
        }
        Result<map::TemplateIndex> built =
            map::TemplateIndex::buildCached(packs, renderDumpDir() / "map_objects_templates.bin");
        if (!built) {
            m_failure = built.error().message;
            return;
        }
        m_index = std::make_unique<map::TemplateIndex>(std::move(*built));
    }

    std::unique_ptr<map::TemplateIndex> m_index;
    std::string m_failure;
};

/// The pack cache of the test run seen as the opener the builder asks for.
class CachePacks final : public render::PackOpener
{
public:
    explicit CachePacks(project::PackCache& cache) : m_cache(cache) {}

    [[nodiscard]] Result<std::shared_ptr<const container::Pack>> open(const std::filesystem::path& file) override
    {
        return m_cache.open(file);
    }

private:
    project::PackCache& m_cache;
};

/// Everything a [game] test needs to place one map: the catalog behind the
/// chunk index, the caches and the two indexes.
struct Installation
{
    std::unique_ptr<project::Catalog> catalog;
    std::unique_ptr<project::ChunkIndex> chunks;
    project::PackCache packs;
    std::unique_ptr<project::InstallationPacks> source;
};

inline std::unique_ptr<Installation> openInstallation(const std::filesystem::path& root)
{
    auto out = std::make_unique<Installation>();
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    if (!catalog) {
        return nullptr;
    }
    out->catalog = std::make_unique<project::Catalog>(std::move(*catalog));
    out->chunks = std::make_unique<project::ChunkIndex>(project::ChunkIndex::build(*out->catalog));
    out->source = std::make_unique<project::InstallationPacks>(*out->chunks, out->packs);
    return out;
}

inline std::filesystem::path mapFile(const std::filesystem::path& root, const char* folder, const char* name)
{
    return root / "Maps" / folder / name;
}

/// Pixels of a rendered frame that are not the background of the tests, which
/// is left black on purpose.
inline size_t nonBackground(const Bytes& frame)
{
    size_t count = 0;
    for (size_t i = 0; i + 3 < frame.size(); i += 4) {
        if (frame[i] != 0 || frame[i + 1] != 0 || frame[i + 2] != 0) {
            ++count;
        }
    }
    return count;
}

/// Pixels two frames of the same size disagree on, alpha left out.
inline size_t differingPixels(const Bytes& a, const Bytes& b)
{
    size_t count = 0;
    for (size_t i = 0; i + 3 < a.size() && i + 3 < b.size(); i += 4) {
        if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2]) {
            ++count;
        }
    }
    return count;
}

} // namespace th::test
