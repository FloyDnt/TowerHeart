#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/project/project.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>

using namespace th;
using namespace th::test;

TEST_CASE("ProjectFile settings round-trip through save/load", "[project]")
{
    const std::filesystem::path dir = scratchFolder("th_project_settings_roundtrip");
    project::ProjectFile project = project::ProjectFile::create("Test", dir / "Test.thproj", dir / "game");
    project.settings.packCacheLimitMb = 256;
    project.settings.useCatalogCache = false;
    project.settings.keptScenesVideoMb = 300;
    project.settings.keptScenesPrivateMb = 0;
    REQUIRE(project.save());

    Result<project::ProjectFile> loaded = project::ProjectFile::load(project.path);
    REQUIRE(loaded);
    CHECK(loaded->settings.packCacheLimitMb == 256);
    CHECK(loaded->settings.useCatalogCache == false);
    CHECK(loaded->settings.keptScenesVideoMb == 300);
    CHECK(loaded->settings.keptScenesPrivateMb == 0);

    std::filesystem::remove_all(dir);
}

TEST_CASE("ProjectFile loads a project file a text editor saved with a byte order mark", "[project]")
{
    const std::filesystem::path dir = scratchFolder("th_project_byte_order_mark");
    project::ProjectFile project = project::ProjectFile::create("Marked", dir / "Marked.thproj", dir / "game");
    project.settings.packCacheLimitMb = 512;
    REQUIRE(project.save());
    Result<Bytes> saved = file::readAll(project.path);
    REQUIRE(saved);
    Bytes marked = {0xEF, 0xBB, 0xBF};
    marked.insert(marked.end(), saved->begin(), saved->end());
    REQUIRE(file::writeAll(project.path, marked));

    Result<project::ProjectFile> loaded = project::ProjectFile::load(project.path);
    REQUIRE(loaded);
    CHECK(loaded->name == "Marked");
    CHECK(loaded->settings.packCacheLimitMb == 512);

    std::filesystem::remove_all(dir);
}

TEST_CASE("ProjectFile falls back to default settings when the section is missing", "[project]")
{
    const std::filesystem::path dir = scratchFolder("th_project_settings_defaults");
    const std::filesystem::path file = dir / "Test.thproj";
    {
        std::ofstream stream(file, std::ios::binary);
        stream << R"({"format":"towerheart-project","version":1,"name":"Test","gameRoot":"game"})";
    }

    Result<project::ProjectFile> loaded = project::ProjectFile::load(file);
    REQUIRE(loaded);
    CHECK(loaded->settings.packCacheLimitMb == 1024);
    CHECK(loaded->settings.useCatalogCache == true);
    // the budget of the kept scenes: about seven maps of the size of the Tower
    CHECK(loaded->settings.keptScenesVideoMb == 1024);
    CHECK(loaded->settings.keptScenesPrivateMb == 3072);

    std::filesystem::remove_all(dir);
}

TEST_CASE("ProjectFile keeps unknown keys at the root and inside settings", "[project]")
{
    const std::filesystem::path dir = scratchFolder("th_project_settings_unknown_keys");
    const std::filesystem::path file = dir / "Test.thproj";
    {
        std::ofstream stream(file, std::ios::binary);
        stream << R"({
            "format": "towerheart-project",
            "version": 1,
            "name": "Test",
            "gameRoot": "game",
            "futureRootField": "kept",
            "settings": {
                "packCacheLimitMb": 512,
                "useCatalogCache": false,
                "futureSettingsField": 42
            }
        })";
    }

    Result<project::ProjectFile> loaded = project::ProjectFile::load(file);
    REQUIRE(loaded);
    REQUIRE(loaded->save());

    Result<Bytes> raw = file::readAll(file);
    REQUIRE(raw);
    Result<json::Value> doc = json::parse(asText(*raw));
    REQUIRE(doc);
    CHECK(doc->get("futureRootField").asString() == "kept");
    const json::Value& settings = doc->get("settings");
    CHECK(settings.get("futureSettingsField").asInt() == 42);
    CHECK(settings.get("packCacheLimitMb").asInt() == 512);
    CHECK(settings.get("useCatalogCache").asBool(true) == false);

    std::filesystem::remove_all(dir);
}
