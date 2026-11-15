#pragma once

// What the test files share of their surroundings: the installation the
// [game] cases read (TH_GAME_ROOT), the folders a case writes into and the
// spellings of their paths, and the bytes an edit session holds.

#include <th/core/types.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <system_error>

namespace th::test {

/// The installation the [game] cases read; empty when TH_GAME_ROOT is not set.
inline std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// The same, and the case skipped when TH_GAME_ROOT is not set.
inline std::filesystem::path gameRootOrSkip()
{
    std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    return root;
}

/// Notes `folder` to be removed once the test case running now ends without a
/// failed assertion; after a failure it stays for a look and its path is
/// printed.
void removeAfterCase(const std::filesystem::path& folder);

/// The same for a folder the cases of a whole run share: removed when the run
/// ends without a failed assertion.
void removeAfterRun(const std::filesystem::path& folder);

/// A folder of that name in the temporary directory, emptied: what was left
/// there by an earlier run is removed first. It is removed again when the case
/// ends well (removeAfterCase).
inline std::filesystem::path scratchFolder(const std::filesystem::path& name)
{
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / name;
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    std::filesystem::create_directories(folder);
    removeAfterCase(folder);
    return folder;
}

/// A scratch folder laid out as an installation: Resources and Maps, empty.
inline std::filesystem::path scratchInstallation(const std::filesystem::path& name)
{
    const std::filesystem::path root = scratchFolder(name);
    std::filesystem::create_directories(root / "Resources");
    std::filesystem::create_directories(root / "Maps");
    return root;
}

#if defined(_WIN32)
/// The path as its short (8.3) names spell it, the way the temporary folder of
/// a CI runner is spelled; a part without a short name keeps its own. The path
/// has to exist.
std::filesystem::path shortSpelling(const std::filesystem::path& path);

/// A file written at `path` and deleted while a handle holds it open: until
/// the handle closes, the file system refuses to resolve the path, while the
/// folder of the file resolves.
class DeletePending
{
public:
    explicit DeletePending(const std::filesystem::path& path);
    ~DeletePending();
    DeletePending(const DeletePending&) = delete;
    DeletePending& operator=(const DeletePending&) = delete;

private:
    void* m_handle = nullptr;
};
#endif

/// The bytes an edit session holds now, copied out.
template <class Session>
Bytes bytesOf(const Session& session)
{
    const ByteSpan bytes = session.bytes();
    return Bytes(bytes.begin(), bytes.end());
}

/// The same through a handle, which has to hold a session.
template <class Session>
Bytes bytesOf(const std::shared_ptr<Session>& session)
{
    REQUIRE(session);
    return bytesOf(*session);
}

} // namespace th::test
