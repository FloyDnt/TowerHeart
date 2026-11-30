// The fence of a run: every file opened to read lies under a folder to read,
// every file written or folder made under the folder to write, links followed;
// the folders as the environment names them, and where an index kept between
// runs lies under a fence.

#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/fence.hpp>
#include <th/core/file.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;

namespace {

/// The fence of the process for the length of a case.
class FenceFor
{
public:
    explicit FenceFor(file::Fence fence) { file::setFence(std::move(fence)); }
    ~FenceFor() { file::setFence(std::nullopt); }
    FenceFor(const FenceFor&) = delete;
    FenceFor& operator=(const FenceFor&) = delete;
};

bool mentions(const Error& error, std::string_view text)
{
    return error.message.find(text) != std::string::npos;
}

} // namespace

TEST_CASE("a fence refuses a file outside its folders to read and to write", "[core]")
{
    const std::filesystem::path read = th::test::scratchFolder("th_fence_read");
    const std::filesystem::path write = th::test::scratchFolder("th_fence_write");
    const std::filesystem::path outside = th::test::scratchFolder("th_fence_outside");
    REQUIRE(file::writeAll(read / "a.bin", asBytes("inside")));
    REQUIRE(file::writeAll(outside / "b.bin", asBytes("outside")));
    {
        FenceFor fence({{file::fencedFolder(read), file::fencedFolder(write)}, {file::fencedFolder(write)}});
        CHECK(file::readAll(read / "a.bin"));
        CHECK(file::readHead(read / "a.bin", 2));
        // a pack is mapped where it is opened: refused outside before the file is asked, read inside
        const Result<container::Pack> notAPack = container::Pack::open(read / "a.bin");
        REQUIRE_FALSE(notAPack);
        CHECK_FALSE(mentions(notAPack.error(), "TH_READ_FOLDERS"));
        const Result<Bytes> refused = file::readAll(outside / "b.bin");
        REQUIRE_FALSE(refused);
        CHECK(mentions(refused.error(), "TH_READ_FOLDERS"));
        CHECK_FALSE(file::readHead(outside / "b.bin", 2));
        const Result<container::Pack> outsidePack = container::Pack::open(outside / "b.bin");
        REQUIRE_FALSE(outsidePack);
        CHECK(mentions(outsidePack.error(), "TH_READ_FOLDERS"));
        CHECK_FALSE(ContentRoot(outside).valid());
        CHECK_FALSE(file::readAll(read / ".." / "th_fence_outside" / "b.bin"));
        // a folder to write may be read; a folder to read may not be written
        CHECK(file::writeAll(write / "c.bin", asBytes("c")));
        CHECK(file::readAll(write / "c.bin"));
        CHECK(file::ensureDirectory(write / "d" / "e"));
        const Status written = file::writeAll(outside / "c.bin", asBytes("c"));
        REQUIRE_FALSE(written);
        CHECK(mentions(written.error(), "TH_WRITE_FOLDER"));
        CHECK_FALSE(file::writeAll(read / "c.bin", asBytes("c")));
        CHECK_FALSE(file::ensureDirectory(outside / "d"));
        // the index of the templates lies below the folder to write
        CHECK(file::indexFile("th_cli", "templates.bin") ==
              file::fencedFolder(write).resolved / "cache" / "th_cli" / "templates.bin");
    }
    CHECK_FALSE(std::filesystem::exists(outside / "c.bin"));
    CHECK_FALSE(std::filesystem::exists(outside / "d"));
    CHECK_FALSE(std::filesystem::exists(read / "c.bin"));
    {
        FenceFor fence({{file::fencedFolder(read)}, {}});
        const Status written = file::writeAll(read / "c.bin", asBytes("c"));
        REQUIRE_FALSE(written);
        CHECK(mentions(written.error(), "no folder to write"));
        CHECK_FALSE(file::indexFile("th_cli", "templates.bin"));
    }
    // no fence: every file, and the index in the temporary folder of the user
    CHECK(file::readAll(outside / "b.bin"));
    CHECK(file::indexFile("th_cli", "templates.bin") ==
          std::filesystem::temp_directory_path() / "th_cli" / "templates.bin");
}

TEST_CASE("a path of another machine or another drive is answered by its spelling alone", "[core]")
{
    const std::filesystem::path folder = th::test::scratchFolder("th_fence_spelling");
    const std::vector<file::FencedFolder> folders{file::fencedFolder(folder)};
    // spelledWithin() calls no function of the file system: these two are never asked of the disk or the network
    for (const std::filesystem::path& path :
         {std::filesystem::path(L"\\\\th-absent-host.invalid\\share\\x.prp"),
          std::filesystem::path(L"//th-absent-host.invalid/share/x.prp"),
          std::filesystem::path(folder.root_name() == L"Q:" ? L"R:\\x.prp" : L"Q:\\x.prp"),
          std::filesystem::path(L"\\\\?\\" + folder.wstring() + L"\\x.prp"),
          folder / ".." / "th_fence_other" / "x.prp"}) {
        INFO(path.string());
        CHECK_FALSE(file::spelledWithin(path, folders));
    }
    // inside, a file that is not there, in another case and with dots that stay inside
    CHECK(file::spelledWithin(folder / "a" / ".." / "x.prp", folders));
    CHECK(file::liesWithin(folder / "missing" / "x.prp", folders));
    std::wstring upper = folder.wstring();
    for (wchar_t& c : upper) {
        c = static_cast<wchar_t>(std::towupper(c));
    }
    CHECK(file::spelledWithin(std::filesystem::path(upper) / "X.PRP", folders));
}

#if defined(_WIN32)
TEST_CASE("the fence of a run is named by two variables of the environment", "[core]")
{
    const std::filesystem::path read = th::test::scratchFolder("th_fence_env_read");
    const std::filesystem::path other = th::test::scratchFolder("th_fence_env_other");
    const std::filesystem::path write = th::test::scratchFolder("th_fence_env_write");
    CHECK_FALSE(file::fenceFromEnvironment());
    const std::wstring reads = read.wstring() + L";;" + other.wstring();
    REQUIRE(_wputenv_s(L"TH_READ_FOLDERS", reads.c_str()) == 0);
    const std::optional<file::Fence> readOnly = file::fenceFromEnvironment();
    REQUIRE(readOnly);
    CHECK(readOnly->reads.size() == 2);
    CHECK(readOnly->writes.empty());
    REQUIRE(_wputenv_s(L"TH_WRITE_FOLDER", write.wstring().c_str()) == 0);
    const std::optional<file::Fence> both = file::fenceFromEnvironment();
    REQUIRE(both);
    // the folder to write is read too
    CHECK(both->reads.size() == 3);
    REQUIRE(both->writes.size() == 1);
    CHECK(file::samePath(both->writes.front().resolved, write));
    CHECK(file::liesWithin(write / "x", both->reads));
    _wputenv_s(L"TH_READ_FOLDERS", L"");
    _wputenv_s(L"TH_WRITE_FOLDER", L"");
    CHECK_FALSE(file::fenceFromEnvironment());
}
#endif

TEST_CASE("a fenced run takes no installation outside its folders to read", "[core]")
{
    const std::filesystem::path game = th::test::scratchInstallation("th_fence_game_outside");
    const std::filesystem::path read = th::test::scratchFolder("th_fence_read_only");
    REQUIRE(file::writeAll(game / "Resources" / "a.prp", asBytes("pack")));
    // unfenced the folder is an installation and its file is listed
    REQUIRE(ContentRoot(game).valid());
    CHECK(ContentRoot(game).scan().size() == 1);
    {
        FenceFor fence({{file::fencedFolder(read)}, {}});
        const ContentRoot outside(game);
        CHECK_FALSE(outside.valid());
        CHECK(outside.scan().empty());
    }
    {
        FenceFor fence({{file::fencedFolder(read), file::fencedFolder(game)}, {}});
        CHECK(ContentRoot(game).valid());
    }
}
