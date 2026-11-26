#include <th/core/fence.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <system_error>
#include <vector>

namespace th::file {

namespace {

std::string pathText(const std::filesystem::path& path)
{
    return toUtf8(path);
}

/// Characters no Windows path may carry; the other systems accept all but
/// '/', and one set keeps a name portable between them.
constexpr std::string_view kReservedChars = "\\/:*?\"<>|";

/// Names Windows keeps reserved whatever the extension is; a file called
/// exactly one of them cannot be created.
bool isReservedDeviceName(std::string_view stem)
{
    static constexpr std::string_view kNames[] = {"con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4",
                                                  "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3",
                                                  "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
    const std::string lowered = str::toLower(stem);
    for (std::string_view name : kNames) {
        if (lowered == name) {
            return true;
        }
    }
    return false;
}

} // namespace

Result<Bytes> readAll(const std::filesystem::path& path)
{
    if (Status fenced = mayRead(path); !fenced) {
        return fenced.error();
    }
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
    if (Status fenced = mayRead(path); !fenced) {
        return fenced.error();
    }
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
    if (Status fenced = mayWrite(path); !fenced) {
        return fenced;
    }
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
    return writeAll(path, asBytes(text));
}

Status ensureDirectory(const std::filesystem::path& path)
{
    if (Status fenced = mayWrite(path); !fenced) {
        return fenced;
    }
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

std::string safeFileName(std::string_view name, size_t maxLength)
{
    std::string out;
    out.reserve(name.size());
    for (const char c : name) {
        const auto byte = static_cast<unsigned char>(c);
        const bool reserved = kReservedChars.find(c) != std::string_view::npos;
        out += (reserved || byte < 0x20 || byte == 0x7f) ? '_' : c;
    }
    if (maxLength > 0 && out.size() > maxLength) {
        out.resize(maxLength);
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
        out.pop_back();
    }
    if (out.empty()) {
        return "_";
    }
    const size_t dot = out.find('.');
    if (isReservedDeviceName(std::string_view(out).substr(0, dot == std::string::npos ? out.size() : dot))) {
        out.insert(out.begin(), '_');
    }
    return out;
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

namespace {

/// `path` made absolute, its links followed and its names in the long spelling
/// as far as the file system resolves it. A path it refuses to resolve (a file
/// deleted while a handle holds it open) is resolved up to the longest part
/// that resolves and the rest is kept as written, so a short name in that part
/// still meets its long one; a path of which nothing resolves stays as written.
std::filesystem::path resolvedPath(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::path resolved = std::filesystem::weakly_canonical(path, error);
    if (!error) {
        return resolved;
    }
    const std::filesystem::path full = std::filesystem::absolute(path, error);
    if (error) {
        return path;
    }
    std::vector<std::filesystem::path> rest;
    for (std::filesystem::path head = full.lexically_normal(); head.has_relative_path(); head = head.parent_path()) {
        rest.push_back(head.filename());
        resolved = std::filesystem::weakly_canonical(head.parent_path(), error);
        if (!error) {
            for (auto name = rest.rbegin(); name != rest.rend(); ++name) {
                resolved /= *name;
            }
            return resolved;
        }
    }
    return full;
}

/// The full form of a path for comparing it with another: resolvedPath(),
/// forward slashes, lower case, no slash at the end.
std::string comparablePath(const std::filesystem::path& path)
{
    const std::filesystem::path full = resolvedPath(path);
    std::string text = str::toLower(toUtf8(full.lexically_normal()));
    std::replace(text.begin(), text.end(), '\\', '/');
    while (text.size() > 1 && text.back() == '/') {
        text.pop_back();
    }
    return text;
}

} // namespace

bool samePath(const std::filesystem::path& a, const std::filesystem::path& b)
{
    return comparablePath(a) == comparablePath(b);
}

bool liesUnder(const std::filesystem::path& path, const std::filesystem::path& folder)
{
    const std::string inner = comparablePath(path);
    const std::string outer = comparablePath(folder);
    return inner == outer || inner.rfind(outer + "/", 0) == 0;
}

} // namespace th::file
