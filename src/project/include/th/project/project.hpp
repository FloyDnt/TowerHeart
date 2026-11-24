#pragma once

#include <th/core/content_root.hpp>
#include <th/core/json.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace th::project {

/// Project level settings; consumed directly by the application (no
/// speculative viewer/exporter fields until those exist).
struct ProjectSettings
{
    u32 packCacheLimitMb = 1024; // applied to PackCache::setLimitBytes on open
    /// What the scenes of the maps and models whose tabs are out of sight may
    /// hold, on the video card and in the memory of the process (their CPU
    /// sides and the copies the driver keeps of their card sides); zero keeps
    /// none. A map of the size of the Tower holds 132 MB on the card and about
    /// 430 in the process, so the defaults keep about seven on either count:
    /// a sixth of a card of 6 GB, a tenth of 32 GB of memory.
    u32 keptScenesVideoMb = 1024;
    u32 keptScenesPrivateMb = 3072;
    bool useCatalogCache = true; // false: build the catalog fresh and skip catalog.bin
};

/// A project is a small JSON file (`<name>.thproj`) that points at a game
/// installation and remembers where exports and caches go. The launcher
/// window creates / opens projects; the main window loads one.
struct ProjectFile
{
    std::string name;
    std::filesystem::path path;      // the .thproj file itself
    std::filesystem::path gameRoot;  // installation folder
    std::filesystem::path outputDir; // exports
    std::filesystem::path cacheDir;  // catalog / thumbnails / template index
    ProjectSettings settings;

    [[nodiscard]] static ProjectFile create(std::string name, std::filesystem::path projectFile,
                                            std::filesystem::path gameRoot);

    [[nodiscard]] static Result<ProjectFile> load(const std::filesystem::path& projectFile);
    [[nodiscard]] Status save() const;

    [[nodiscard]] ContentRoot contentRoot() const { return ContentRoot(gameRoot); }

    /// Where the catalog cache of this project lives. The folder is created by
    /// whoever writes the cache, so opening a project never touches the disk.
    [[nodiscard]] std::filesystem::path catalogCacheFile() const { return cacheDir / "catalog.bin"; }

    /// Where the rendered asset thumbnails of this project are kept, one file
    /// per asset. Created by whoever writes the first thumbnail.
    [[nodiscard]] std::filesystem::path thumbnailCacheDir() const { return cacheDir / "thumbs"; }

    /// Where the animation signature index of this project lives, next to the
    /// catalog cache. Created by whoever writes the index.
    [[nodiscard]] std::filesystem::path animationIndexCacheFile() const { return cacheDir / "animations.bin"; }

private:
    /// Document as last loaded (or empty for a freshly created project), so
    /// save() keeps keys this version does not know about at the root and
    /// inside "settings" instead of dropping them.
    json::Value m_raw = json::Value::object();
};

/// Recently opened projects, stored per user (%APPDATA%/TowerHeart/recent.json).
struct RecentProject
{
    std::string name;
    std::filesystem::path path;
    std::string lastOpened; // ISO 8601
};

[[nodiscard]] std::filesystem::path userDataDir();
[[nodiscard]] std::vector<RecentProject> loadRecentProjects();
[[nodiscard]] Status saveRecentProjects(const std::vector<RecentProject>& projects);
void touchRecentProject(const ProjectFile& project);

} // namespace th::project
