#include <th/core/file.hpp>
#include <th/core/mapped_file.hpp>

#include <cstdint>
#include <string>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace th::file {

namespace {

#if defined(_WIN32)
std::string lastErrorText()
{
    const DWORD code = GetLastError();
    char* text = nullptr;
    const DWORD length =
        FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, code, 0, reinterpret_cast<char*>(&text), 0, nullptr);
    std::string message = length != 0 ? std::string(text, length) : "error " + std::to_string(code);
    if (text != nullptr) {
        LocalFree(text);
    }
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r' || message.back() == ' ')) {
        message.pop_back();
    }
    return message;
}
#endif

} // namespace

MappedFile::~MappedFile()
{
    close();
}

MappedFile::MappedFile(MappedFile&& other) noexcept
{
    *this = std::move(other);
}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept
{
    if (this != &other) {
        close();
        m_data = std::exchange(other.m_data, nullptr);
        m_size = std::exchange(other.m_size, 0);
        m_file = std::exchange(other.m_file, nullptr);
        m_mapping = std::exchange(other.m_mapping, nullptr);
    }
    return *this;
}

Result<MappedFile> MappedFile::open(const std::filesystem::path& path)
{
    MappedFile mapped;
#if defined(_WIN32)
    // every sharing mode: a reader must not stop the game, an installer or
    // the user from replacing the file by rename
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return Error("cannot open " + toUtf8(path) + ": " + lastErrorText());
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        const std::string why = lastErrorText();
        CloseHandle(file);
        return Error("cannot stat " + toUtf8(path) + ": " + why);
    }
    mapped.m_file = file;
    if (size.QuadPart == 0) {
        return mapped;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (mapping == nullptr) {
        const std::string why = lastErrorText();
        CloseHandle(file);
        mapped.m_file = nullptr;
        return Error("cannot map " + toUtf8(path) + ": " + why);
    }
    mapped.m_mapping = mapping;
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (view == nullptr) {
        const std::string why = lastErrorText();
        mapped.close();
        return Error("cannot map " + toUtf8(path) + ": " + why);
    }
    mapped.m_data = static_cast<const u8*>(view);
    mapped.m_size = static_cast<size_t>(size.QuadPart);
#else
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        return Error("cannot open " + toUtf8(path));
    }
    struct stat info{};
    if (fstat(fd, &info) != 0) {
        ::close(fd);
        return Error("cannot stat " + toUtf8(path));
    }
    mapped.m_file = reinterpret_cast<void*>(static_cast<std::intptr_t>(fd) + 1);
    if (info.st_size == 0) {
        return mapped;
    }
    void* view = mmap(nullptr, static_cast<size_t>(info.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    if (view == MAP_FAILED) {
        mapped.close();
        return Error("cannot map " + toUtf8(path));
    }
    mapped.m_data = static_cast<const u8*>(view);
    mapped.m_size = static_cast<size_t>(info.st_size);
#endif
    return mapped;
}

void MappedFile::close()
{
#if defined(_WIN32)
    if (m_data != nullptr) {
        UnmapViewOfFile(m_data);
    }
    if (m_mapping != nullptr) {
        CloseHandle(m_mapping);
    }
    if (m_file != nullptr) {
        CloseHandle(m_file);
    }
#else
    if (m_data != nullptr) {
        munmap(const_cast<u8*>(m_data), m_size);
    }
    if (m_file != nullptr) {
        ::close(static_cast<int>(reinterpret_cast<std::intptr_t>(m_file) - 1));
    }
#endif
    m_data = nullptr;
    m_size = 0;
    m_file = nullptr;
    m_mapping = nullptr;
}

} // namespace th::file
