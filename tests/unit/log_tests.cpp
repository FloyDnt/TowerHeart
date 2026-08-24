#include <th/core/file.hpp>
#include <th/core/log.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

std::filesystem::path makeTempDir(const char* name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

std::string readFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    std::ostringstream out;
    out << stream.rdbuf();
    return out.str();
}

} // namespace

TEST_CASE("log file sink writes lines", "[log]")
{
    const std::filesystem::path dir = makeTempDir("th_log_tests_basic");
    const th::log::Level previous = th::log::minimumLevel();
    th::log::setMinimumLevel(th::log::Level::Info);
    const int id = th::log::addFileSink(dir, "towerheart");
    th::log::info("test", "hello {}", 1);
    th::log::removeSink(id);
    th::log::setMinimumLevel(previous);

    const std::string text = readFile(dir / "towerheart.log");
    REQUIRE(text.find("[info] test: hello 1") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("log file sink respects minimum level", "[log]")
{
    const std::filesystem::path dir = makeTempDir("th_log_tests_level");
    const th::log::Level previous = th::log::minimumLevel();
    th::log::setMinimumLevel(th::log::Level::Info);
    const int id = th::log::addFileSink(dir, "towerheart");
    th::log::debug("test", "should not appear");
    th::log::info("test", "should appear");
    th::log::removeSink(id);
    th::log::setMinimumLevel(previous);

    const std::string text = readFile(dir / "towerheart.log");
    REQUIRE(text.find("should not appear") == std::string::npos);
    REQUIRE(text.find("should appear") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("log file sink rotates once the file grows past the limit", "[log]")
{
    const std::filesystem::path dir = makeTempDir("th_log_tests_rotate");
    const th::log::Level previous = th::log::minimumLevel();
    th::log::setMinimumLevel(th::log::Level::Info);
    const int id = th::log::addFileSink(dir, "towerheart", 200, 3);
    for (int i = 0; i < 40; ++i) {
        th::log::info("test", "line number {} padding padding padding", i);
    }
    th::log::removeSink(id);
    th::log::setMinimumLevel(previous);

    REQUIRE(std::filesystem::exists(dir / "towerheart.log"));
    REQUIRE(std::filesystem::exists(dir / "towerheart.1.log"));
    REQUIRE(std::filesystem::file_size(dir / "towerheart.log") <= 400);
    std::filesystem::remove_all(dir);
}
