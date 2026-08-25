#include <th/core/content_root.hpp>
#include <th/core/file.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>

namespace {

std::filesystem::path makeTempDir(const std::filesystem::path& name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

} // namespace

// \u escapes so no non-ASCII bytes land in the repo file itself.
constexpr const char8_t* kNonAsciiFolder = u8"\u0422\u0435\u0441\u0442\u0020\u043f\u0440\u043f"; // "Test prp"
constexpr const char8_t* kNonAsciiRoot = u8"\u0422\u0435\u0441\u0442\u0418\u0433\u0440\u0430";   // "TestGame"

TEST_CASE("toUtf8/fromUtf8 round-trip a path with non-ASCII text and spaces", "[paths]")
{
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / kNonAsciiFolder / u8"Character Beetle.prp";
    const std::string utf8 = th::file::toUtf8(path);
    REQUIRE(utf8.find(std::string(reinterpret_cast<const char*>(kNonAsciiFolder))) != std::string::npos);
    REQUIRE(th::file::fromUtf8(utf8) == path);
}

TEST_CASE("ContentRoot scans a game folder with a non-ASCII name", "[paths]")
{
    const std::filesystem::path root = makeTempDir(std::filesystem::path(kNonAsciiRoot));
    std::filesystem::create_directories(root / "Resources");
    std::filesystem::create_directories(root / "Maps");
    {
        std::ofstream stream(root / "Resources" / "Character Beetle.prp", std::ios::binary);
        stream << "x";
    }

    const th::ContentRoot contentRoot(root);
    REQUIRE(contentRoot.valid());

    const std::vector<th::ContentFile> files = contentRoot.scan();
    REQUIRE(files.size() == 1);
    REQUIRE(th::file::toUtf8(files[0].relative) == "Resources/Character Beetle.prp");

    std::filesystem::remove_all(root);
}

TEST_CASE("ContentRoot marks files under Expansion/ and leaves the rest alone", "[paths]")
{
    const std::filesystem::path root = makeTempDir("th_expansion_flag");
    std::filesystem::create_directories(root / "Resources");
    std::filesystem::create_directories(root / "Maps");
    std::filesystem::create_directories(root / "Expansion" / "Resources");
    {
        std::ofstream base(root / "Resources" / "Character Beetle.prp", std::ios::binary);
        base << "x";
        std::ofstream expansion(root / "Expansion" / "Resources" / "Exp - Character Reaper.prp", std::ios::binary);
        expansion << "x";
    }

    const th::ContentRoot contentRoot(root);
    REQUIRE(contentRoot.valid());

    const std::vector<th::ContentFile> files = contentRoot.scan();
    REQUIRE(files.size() == 2);
    for (const th::ContentFile& file : files) {
        const bool expectedExpansion = th::file::toUtf8(file.relative).starts_with("Expansion/");
        REQUIRE(file.expansion == expectedExpansion);
    }

    std::filesystem::remove_all(root);
}
