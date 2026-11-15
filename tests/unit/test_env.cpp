#include "test_env.hpp"

#include <th/core/file.hpp>

#include <algorithm>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>
#include <iostream>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace th::test {

namespace {

/// The scratch folders noted for the end of the case running now and for the
/// end of the run.
struct ScratchNotes
{
    std::mutex mutex;
    std::vector<std::filesystem::path> ofCase;
    std::vector<std::filesystem::path> ofRun;
};

ScratchNotes& scratchNotes()
{
    static ScratchNotes notes;
    return notes;
}

void note(std::vector<std::filesystem::path>& list, const std::filesystem::path& folder)
{
    if (std::find(list.begin(), list.end(), folder) == list.end()) {
        list.push_back(folder);
    }
}

/// Removes the folders of `list` when `passed`, prints them otherwise, and
/// forgets them.
void settle(std::vector<std::filesystem::path>& list, bool passed)
{
    for (const std::filesystem::path& folder : list) {
        std::error_code ignored;
        if (passed) {
            std::filesystem::remove_all(folder, ignored);
        } else if (std::filesystem::exists(folder, ignored)) {
            std::cerr << "scratch folder kept for a look: " << file::toUtf8(folder) << "\n";
        }
    }
    list.clear();
}

/// Ends the scratch folders with the case or the run that made them.
class ScratchListener : public Catch::EventListenerBase
{
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testCaseEnded(const Catch::TestCaseStats& stats) override
    {
        ScratchNotes& notes = scratchNotes();
        const std::lock_guard lock(notes.mutex);
        settle(notes.ofCase, stats.totals.assertions.failed == 0);
    }

    void testRunEnded(const Catch::TestRunStats& stats) override
    {
        ScratchNotes& notes = scratchNotes();
        const std::lock_guard lock(notes.mutex);
        settle(notes.ofRun, stats.totals.assertions.failed == 0);
    }
};

} // namespace

void removeAfterCase(const std::filesystem::path& folder)
{
    ScratchNotes& notes = scratchNotes();
    const std::lock_guard lock(notes.mutex);
    note(notes.ofCase, folder);
}

void removeAfterRun(const std::filesystem::path& folder)
{
    ScratchNotes& notes = scratchNotes();
    const std::lock_guard lock(notes.mutex);
    note(notes.ofRun, folder);
}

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

CATCH_REGISTER_LISTENER(th::test::ScratchListener)
