// A file mapped into memory holds the bytes on disk, keeps its view through a
// move, takes new bytes once the mapping is closed, and names a missing file in
// its error instead of answering with an empty view.

#include <th/core/file.hpp>
#include <th/core/mapped_file.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <filesystem>
#include <system_error>

using namespace th;

namespace {

std::filesystem::path makeFolder(const char* name)
{
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder, ec);
    return folder;
}

Bytes pattern(size_t size, u8 seed)
{
    Bytes out(size);
    for (size_t i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(seed + i * 7);
    }
    return out;
}

} // namespace

TEST_CASE("a mapped file reads as the bytes on disk and moves with its view", "[core]")
{
    const std::filesystem::path folder = makeFolder("th_mapped_file");
    const std::filesystem::path path = folder / "pack.bin";
    const Bytes written = pattern(70000, 3);
    REQUIRE(file::writeAll(path, written));

    Result<file::MappedFile> mapped = file::MappedFile::open(path);
    REQUIRE(mapped);
    REQUIRE(mapped->size() == written.size());
    CHECK(std::memcmp(mapped->bytes().data(), written.data(), written.size()) == 0);

    const u8* before = mapped->bytes().data();
    file::MappedFile moved = std::move(*mapped);
    CHECK(moved.bytes().data() == before);
    CHECK(moved.size() == written.size());
    CHECK(mapped->empty());

    // the system keeps a mapped file from being rewritten in place; once the
    // mapping is closed the file takes new bytes and maps again as those
    moved = file::MappedFile{};
    CHECK(moved.empty());
    const Bytes replacement = pattern(100, 9);
    REQUIRE(file::writeAll(path, replacement));
    Result<file::MappedFile> again = file::MappedFile::open(path);
    REQUIRE(again);
    REQUIRE(again->size() == replacement.size());
    CHECK(std::memcmp(again->bytes().data(), replacement.data(), replacement.size()) == 0);

    again = file::MappedFile{};
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

TEST_CASE("an empty file maps to an empty view and a missing one to an error", "[core]")
{
    const std::filesystem::path folder = makeFolder("th_mapped_file_empty");
    const std::filesystem::path path = folder / "empty.bin";
    REQUIRE(file::writeAll(path, Bytes{}));

    Result<file::MappedFile> empty = file::MappedFile::open(path);
    REQUIRE(empty);
    CHECK(empty->empty());
    CHECK(empty->bytes().empty());

    const Result<file::MappedFile> missing = file::MappedFile::open(folder / "nowhere.bin");
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message.find("nowhere.bin") != std::string::npos);

    empty = file::MappedFile{};
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}
