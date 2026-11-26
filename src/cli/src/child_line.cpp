#include "child_line.hpp"

#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#if defined(_WIN32)
#include <windows.h>

#include <cstddef>
#include <thread>
#endif

namespace th::cli {

#if defined(_WIN32)

namespace {

/// "<what> failed (Windows error <n>)" for the last error of this thread.
Error windowsError(std::string_view what)
{
    return Error(str::format("{} failed (Windows error {})", what, GetLastError()));
}

void appendWord(std::wstring& line, const std::wstring& word)
{
    if (!word.empty() && word.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        line += word;
        return;
    }
    line += L'"';
    size_t slashes = 0;
    for (const wchar_t c : word) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        // backslashes in front of a quote are doubled, and one more makes the quote a character
        line.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        line += c;
        slashes = 0;
    }
    line.append(slashes * 2, L'\\'); // in front of the closing quote
    line += L'"';
}

/// The handles of one child; each one held is closed with it, and closing the
/// job ends every process left in it.
struct ChildHandles
{
    HANDLE job = nullptr;
    HANDLE process = nullptr;
    HANDLE thread = nullptr;
    HANDLE outRead = nullptr;
    HANDLE outWrite = nullptr;
    HANDLE errorRead = nullptr;
    HANDLE errorWrite = nullptr;
    HANDLE input = nullptr;

    ChildHandles() = default;
    ChildHandles(const ChildHandles&) = delete;
    ChildHandles& operator=(const ChildHandles&) = delete;
    ~ChildHandles()
    {
        for (HANDLE* handle : {&process, &thread, &outRead, &outWrite, &errorRead, &errorWrite, &input, &job}) {
            close(*handle);
        }
    }

    static void close(HANDLE& handle)
    {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
        handle = nullptr;
    }
};

/// A pipe whose write end the child inherits; the read end stays here.
Status openPipe(HANDLE& read, HANDLE& write)
{
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    if (!CreatePipe(&read, &write, &inherit, 0)) {
        return windowsError("CreatePipe");
    }
    if (!SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0)) {
        return windowsError("SetHandleInformation");
    }
    return {};
}

/// The job that ends the child with this process, or when it crashes instead
/// of waiting on a dialog; the pipes and the null device of its streams.
Status openStreams(ChildHandles& handles)
{
    handles.job = CreateJobObjectW(nullptr, nullptr);
    if (handles.job == nullptr) {
        return windowsError("CreateJobObject");
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    if (!SetInformationJobObject(handles.job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
        return windowsError("SetInformationJobObject");
    }
    if (const Status out = openPipe(handles.outRead, handles.outWrite); !out) {
        return out;
    }
    if (const Status error = openPipe(handles.errorRead, handles.errorWrite); !error) {
        return error;
    }
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    handles.input =
        CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    if (handles.input == INVALID_HANDLE_VALUE) {
        return windowsError("CreateFile of the null device");
    }
    return {};
}

/// The child created suspended with exactly the three handles of its streams
/// to inherit, put into the job, then let run. The ends of its streams this
/// process held are closed, so the pipes end when the child does.
Status startChild(ChildHandles& handles, const std::filesystem::path& program, const std::vector<std::string>& words,
                  const std::filesystem::path& folder)
{
    std::wstring line = childCommandLine(program, words);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<std::byte> buffer(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
        return windowsError("InitializeProcThreadAttributeList");
    }
    HANDLE inherited[] = {handles.input, handles.outWrite, handles.errorWrite};
    STARTUPINFOEXW info{};
    info.StartupInfo.cb = sizeof info;
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    info.StartupInfo.hStdInput = handles.input;
    info.StartupInfo.hStdOutput = handles.outWrite;
    info.StartupInfo.hStdError = handles.errorWrite;
    info.lpAttributeList = attributes;
    PROCESS_INFORMATION process{};
    const BOOL listed = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                                  sizeof inherited, nullptr, nullptr);
    const BOOL created =
        listed && CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                                 CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                 folder.empty() ? nullptr : folder.c_str(), &info.StartupInfo, &process);
    const Error failure = windowsError(listed ? "CreateProcess" : "UpdateProcThreadAttribute");
    DeleteProcThreadAttributeList(attributes);
    ChildHandles::close(handles.outWrite);
    ChildHandles::close(handles.errorWrite);
    ChildHandles::close(handles.input);
    if (!created) {
        return failure;
    }
    handles.process = process.hProcess;
    handles.thread = process.hThread;
    if (!AssignProcessToJobObject(handles.job, handles.process)) {
        const Error refused = windowsError("AssignProcessToJobObject");
        TerminateProcess(handles.process, 1);
        return refused;
    }
    ResumeThread(handles.thread);
    return {};
}

/// One stream of the child read to its end: the head or the tail kept.
struct StreamSink
{
    HANDLE pipe = nullptr;
    size_t keep = 0;
    bool tail = false;
    std::string text;
    size_t total = 0;
};

void drain(StreamSink& sink)
{
    char chunk[65536];
    DWORD read = 0;
    while (ReadFile(sink.pipe, chunk, sizeof chunk, &read, nullptr) && read > 0) {
        sink.total += read;
        if (sink.tail) {
            sink.text.append(chunk, read);
            if (sink.text.size() > 2 * sink.keep) {
                sink.text.erase(0, sink.text.size() - sink.keep);
            }
        } else if (sink.text.size() < sink.keep) {
            sink.text.append(chunk, std::min<size_t>(read, sink.keep - sink.text.size()));
        }
    }
    if (sink.tail && sink.text.size() > sink.keep) {
        sink.text.erase(0, sink.text.size() - sink.keep);
    }
}

/// Waits for the child, ending it past its time or once `stop` is set; then
/// ends whatever it left in the job.
ChildRun waitFor(const ChildHandles& handles, std::chrono::milliseconds timeout, const std::atomic<bool>& stop)
{
    ChildRun run;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    constexpr DWORD kPollMs = 50;
    while (WaitForSingleObject(handles.process, kPollMs) == WAIT_TIMEOUT) {
        if (stop.load()) {
            run.stopped = true;
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            run.timedOut = true;
            break;
        }
    }
    constexpr UINT kEndedCode = 1;
    TerminateJobObject(handles.job, kEndedCode);
    WaitForSingleObject(handles.process, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(handles.process, &code);
    run.code = static_cast<long long>(code);
    return run;
}

} // namespace

Result<std::filesystem::path> ownExecutable()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return windowsError("GetModuleFileName");
        }
        if (length < path.size()) {
            path.resize(length);
            return std::filesystem::path(path);
        }
        path.resize(path.size() * 2);
    }
}

std::wstring childCommandLine(const std::filesystem::path& program, const std::vector<std::string>& words)
{
    std::wstring line = L"\"" + program.wstring() + L"\"";
    for (const std::string& word : words) {
        line += L' ';
        appendWord(line, file::fromUtf8(word).wstring());
    }
    return line;
}

size_t wordsLength(const std::vector<std::string>& words)
{
    return childCommandLine(std::filesystem::path(), words).size() - 2; // the quotes of no program
}

Result<ChildRun> runChild(const std::filesystem::path& program, const std::vector<std::string>& words,
                          const ChildLimits& limits, const std::atomic<bool>& stop)
{
    ChildHandles handles;
    if (const Status opened = openStreams(handles); !opened) {
        return opened.error();
    }
    if (const Status started = startChild(handles, program, words, limits.folder); !started) {
        return started.error();
    }
    StreamSink out{handles.outRead, limits.keptOut, false};
    StreamSink error{handles.errorRead, limits.keptErrorTail, true};
    std::thread outReader([&out]() { drain(out); });
    std::thread errorReader([&error]() { drain(error); });
    ChildRun run = waitFor(handles, limits.timeout, stop);
    outReader.join();
    errorReader.join();
    run.out = std::move(out.text);
    run.outBytes = out.total;
    run.errorTail = std::move(error.text);
    return run;
}

#else

size_t wordsLength(const std::vector<std::string>& words)
{
    size_t length = 0;
    for (const std::string& word : words) {
        length += word.size() + 1;
    }
    return length;
}

Result<std::filesystem::path> ownExecutable()
{
    return Error("the path of the executable is not implemented yet on this platform (see the plan: contract-3a)");
}

Result<ChildRun> runChild(const std::filesystem::path&, const std::vector<std::string>&, const ChildLimits&,
                          const std::atomic<bool>&)
{
    return Error("running a line as a child process is not implemented yet on this platform (see the plan: "
                 "contract-3a)");
}

#endif

} // namespace th::cli
