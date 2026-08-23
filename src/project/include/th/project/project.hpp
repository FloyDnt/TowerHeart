#pragma once

#include <th/core/content_root.hpp>
#include <th/core/result.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace th::project {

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

    [[nodiscard]] static ProjectFile create(std::string name, std::filesystem::path projectFile,
                                            std::filesystem::path gameRoot);

    [[nodiscard]] static Result<ProjectFile> load(const std::filesystem::path& projectFile);
    [[nodiscard]] Status save() const;

    [[nodiscard]] ContentRoot contentRoot() const { return ContentRoot(gameRoot); }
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
