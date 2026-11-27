#include <th/core/fence.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <system_error>

namespace th::file {

namespace {

/// The path absolute and normal by its spelling, forward slashes, lower case,
/// no slash at the end but that of a root. Making a path absolute joins it to
/// the current folder by its text: the file system is not asked.
std::string spellingOf(const std::filesystem::path& path)
{
    std::error_code error;
    const std::filesystem::path full = path.is_absolute() ? path : std::filesystem::absolute(path, error);
    std::string text = str::toLower(toUtf8((error ? path : full).lexically_normal()));
    std::replace(text.begin(), text.end(), '\\', '/');
    while (text.size() > 1 && text.back() == '/' && text[text.size() - 2] != ':') {
        text.pop_back();
    }
    return text;
}

bool spelledUnder(const std::string& path, const std::string& folder)
{
    if (folder.empty()) {
        return false;
    }
    const std::string within = folder.ends_with('/') ? folder : folder + "/";
    return path == folder || path.starts_with(within);
}

/// A variable of the environment as a path; empty when it is not set.
std::filesystem::path environmentText(std::string_view name)
{
#if defined(_WIN32)
    const std::wstring wide(name.begin(), name.end());
    const wchar_t* value = _wgetenv(wide.c_str());
    return value != nullptr ? std::filesystem::path(value) : std::filesystem::path();
#else
    const char* value = std::getenv(std::string(name).c_str());
    return value != nullptr ? std::filesystem::path(value) : std::filesystem::path();
#endif
}

/// The folders of a list separated by `;`, the empty ones left out.
std::vector<FencedFolder> foldersOf(const std::filesystem::path& list)
{
    std::vector<FencedFolder> folders;
    const std::wstring text = list.wstring();
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = std::min(text.find(L';', start), text.size());
        if (end > start) {
            folders.push_back(fencedFolder(std::filesystem::path(text.substr(start, end - start))));
        }
        start = end + 1;
    }
    return folders;
}

std::atomic<std::shared_ptr<const Fence>>& currentFence()
{
    static std::atomic<std::shared_ptr<const Fence>> fence;
    return fence;
}

} // namespace

FencedFolder fencedFolder(const std::filesystem::path& folder)
{
    std::error_code error;
    std::filesystem::path resolved = std::filesystem::weakly_canonical(std::filesystem::absolute(folder, error), error);
    if (error) {
        resolved = folder.lexically_normal();
    }
    return {folder, resolved, spellingOf(folder), spellingOf(resolved)};
}

bool spelledWithin(const std::filesystem::path& path, std::span<const FencedFolder> folders)
{
    const std::string spelled = spellingOf(path);
    return std::any_of(folders.begin(), folders.end(), [&spelled](const FencedFolder& folder) {
        return spelledUnder(spelled, folder.givenSpelling) || spelledUnder(spelled, folder.resolvedSpelling);
    });
}

bool liesWithin(const std::filesystem::path& path, std::span<const FencedFolder> folders)
{
    if (!spelledWithin(path, folders)) {
        return false;
    }
    return std::any_of(folders.begin(), folders.end(),
                       [&path](const FencedFolder& folder) { return liesUnder(path, folder.resolved); });
}

std::optional<Fence> fenceFromEnvironment()
{
    const std::filesystem::path reads = environmentText(kReadFoldersVariable);
    const std::filesystem::path write = environmentText(kWriteFolderVariable);
    if (reads.empty() && write.empty()) {
        return std::nullopt;
    }
    Fence fence;
    fence.reads = foldersOf(reads);
    if (!write.empty()) {
        fence.writes.push_back(fencedFolder(write));
        fence.reads.push_back(fence.writes.back());
    }
    return fence;
}

void setFence(std::optional<Fence> fence)
{
    currentFence().store(fence ? std::make_shared<const Fence>(std::move(*fence)) : nullptr);
}

Status mayRead(const std::filesystem::path& path)
{
    const std::shared_ptr<const Fence> fence = currentFence().load();
    if (fence && !liesWithin(path, fence->reads)) {
        return Error(toUtf8(path) + " lies outside the folders this run may read (" +
                     std::string(kReadFoldersVariable) + ")");
    }
    return {};
}

Status mayWrite(const std::filesystem::path& path)
{
    const std::shared_ptr<const Fence> fence = currentFence().load();
    if (fence && !liesWithin(path, fence->writes)) {
        return Error(toUtf8(path) +
                     (fence->writes.empty() ? " is not written: this run has no folder to write ("
                                            : " lies outside the folder this run may write (") +
                     std::string(kWriteFolderVariable) + ")");
    }
    return {};
}

std::optional<std::filesystem::path> indexFile(std::string_view folder, std::string_view name)
{
    const std::shared_ptr<const Fence> fence = currentFence().load();
    if (!fence) {
        return std::filesystem::temp_directory_path() / folder / name;
    }
    if (fence->writes.empty()) {
        return std::nullopt;
    }
    return fence->writes.front().resolved / "cache" / folder / name;
}

} // namespace th::file
