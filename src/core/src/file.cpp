#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <cstdlib>
#include <fstream>
#include <system_error>

namespace th::file {

namespace {

std::string pathText(const std::filesystem::path& path)
{
    return path.string();
}

} // namespace

Result<Bytes> readAll(const std::filesystem::path& path)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return Error("cannot stat " + pathText(path) + ": " + ec.message());
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return Error("cannot open " + pathText(path));
    }
    Bytes data(static_cast<size_t>(size));
    if (size > 0 && !stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size))) {
        return Error("short read on " + pathText(path));
    }
    return data;
}

Result<Bytes> readHead(const std::filesystem::path& path, u64 count)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return Error("cannot open " + pathText(path));
    }
    Bytes data(static_cast<size_t>(count));
    stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(count));
    data.resize(static_cast<size_t>(stream.gcount()));
    return data;
}

Status writeAll(const std::filesystem::path& path, ByteSpan data)
{
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return Error("cannot create " + pathText(path));
    }
    stream.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!stream) {
        return Error("write failed on " + pathText(path));
    }
    return Status::success();
}

Status writeText(const std::filesystem::path& path, std::string_view text)
{
    return writeAll(path, ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size()));
}

Status ensureDirectory(const std::filesystem::path& path)
{
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    if (ec) {
        return Error("cannot create directory " + pathText(path) + ": " + ec.message());
    }
    return Status::success();
}

std::filesystem::path userDataDir()
{
#if defined(_WIN32)
    if (const char* appData = std::getenv("APPDATA")) {
        return std::filesystem::path(appData) / "TowerHeart";
    }
#endif
    if (const char* home = std::getenv("HOME")) {
        return std::filesystem::path(home) / ".towerheart";
    }
    return std::filesystem::temp_directory_path() / "TowerHeart";
}

std::string extension(const std::filesystem::path& path)
{
    std::string ext = path.extension().string();
    if (!ext.empty() && ext[0] == '.') {
        ext.erase(0, 1);
    }
    return str::toLower(ext);
}

std::string toUtf8(const std::filesystem::path& path)
{
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path fromUtf8(std::string_view text)
{
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

} // namespace th::file
