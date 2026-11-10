#include "test_env.hpp"

#include <th/core/file.hpp>

#include <string>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace th::test {

#if defined(_WIN32)
std::filesystem::path shortSpelling(const std::filesystem::path& path)
{
    const DWORD size = GetShortPathNameW(path.c_str(), nullptr, 0);
    REQUIRE(size > 0);
    std::wstring text(size, L'\0');
    const DWORD length = GetShortPathNameW(path.c_str(), text.data(), size);
    REQUIRE(length > 0);
    REQUIRE(length < size);
    text.resize(length);
    return std::filesystem::path(text);
}

DeletePending::DeletePending(const std::filesystem::path& path)
{
    REQUIRE(file::writeAll(path, Bytes{'R', 'P', 'K', 0}));
    const HANDLE handle =
        CreateFileW(path.c_str(), DELETE | GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(handle != INVALID_HANDLE_VALUE);
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    const BOOL marked = SetFileInformationByHandle(handle, FileDispositionInfo, &disposition, sizeof disposition);
    if (!marked) {
        CloseHandle(handle);
    }
    REQUIRE(marked);
    m_handle = handle;
}

DeletePending::~DeletePending()
{
    CloseHandle(m_handle);
}
#endif

} // namespace th::test
