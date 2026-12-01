// A line run as a child process: the words of its command line read back as
// they were given, both streams read whole without a deadlock, the time
// limit, the end on request, and no handle of the parent held. The children
// are thcli itself where it lies beside the tests, and this test executable
// in two hidden cases of its own (one sleeps, one fills both streams).

#include "child_line.hpp"
#include "commands.hpp"

#include <th/core/json.hpp>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
// clang-format off
#include <windows.h>
#include <shellapi.h>
// clang-format on
#endif

using namespace th;

namespace {

constexpr const char* kSleeper = "a child line that sleeps until it is ended";
constexpr const char* kFiller = "a child line that fills both of its streams";
constexpr size_t kFillBytes = 4u << 20;

/// This test executable; the case fails when its path cannot be had.
std::filesystem::path testExecutable()
{
    Result<std::filesystem::path> own = cli::ownExecutable();
    REQUIRE(own);
    return *own;
}

/// thcli beside the tests; the case is skipped when it is not there.
std::filesystem::path thcliOrSkip()
{
    const std::filesystem::path thcli = testExecutable().parent_path() / "thcli.exe";
    if (!std::filesystem::exists(thcli)) {
        SKIP("no thcli.exe beside the tests");
    }
    return thcli;
}

/// A run of a child that has to start and end on its own.
cli::ChildRun ranChild(const std::filesystem::path& program, const std::vector<std::string>& words,
                       const cli::ChildLimits& limits = {})
{
    const std::atomic<bool> stop{false};
    Result<cli::ChildRun> run = cli::runChild(program, words, limits, stop);
    REQUIRE(run);
    return std::move(*run);
}

std::string withoutCarriageReturns(std::string text)
{
    std::erase(text, '\r');
    return text;
}

/// The words a line hands over, each as its own test.
const std::vector<std::string> kWords = {
    "plain",    "two words",    "say \"hi\"", "back\\slash", "a\\\\\"b",  "ends\\",
    "ends\\\\", "\\\"",         "\"",         " lead",       "tab\there", "\xd0\x9a\xd0\xbe\xd1\x82",
    "a\\b c\\", "x \\\\\\\" y",
};

} // namespace

TEST_CASE("a child line that sleeps until it is ended", "[.][child]")
{
    std::puts("asleep");
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::seconds(30));
}

TEST_CASE("a child line that fills both of its streams", "[.][child]")
{
    const std::string chunk(65536, 'x');
    for (size_t written = 0; written < kFillBytes; written += chunk.size()) {
        std::fwrite(chunk.data(), 1, chunk.size(), stdout);
        std::fwrite(chunk.data(), 1, chunk.size(), stderr);
    }
    std::fputs("the end of stderr\n", stderr);
}

#if defined(_WIN32)

TEST_CASE("the command line of a child splits back into the very words", "[cli]")
{
    std::vector<std::vector<std::string>> lines{kWords, {""}, {"", ""}, {"a", "", "b"}, {}};
    for (const std::string& word : kWords) {
        lines.push_back({word});
    }
    const std::filesystem::path program = L"C:\\Program Files\\a b\\thcli.exe";
    for (const std::vector<std::string>& words : lines) {
        const std::wstring line = cli::childCommandLine(program, words);
        const std::u8string shown = std::filesystem::path(line).u8string();
        INFO(std::string(shown.begin(), shown.end()));
        int count = 0;
        LPWSTR* split = CommandLineToArgvW(line.c_str(), &count);
        REQUIRE(split != nullptr);
        std::vector<std::wstring> read(split, split + count);
        LocalFree(split);
        REQUIRE(read.size() == words.size() + 1);
        CHECK(read[0] == program.wstring());
        for (size_t i = 0; i < words.size(); ++i) {
            CHECK(std::filesystem::path(read[i + 1]).u8string() == std::u8string(words[i].begin(), words[i].end()));
        }
    }
}

TEST_CASE("thcli run as a child reads back each word of its line", "[cli]")
{
    const std::filesystem::path thcli = thcliOrSkip();
    for (const std::string& word : kWords) {
        INFO(word);
        const cli::ChildRun run = ranChild(thcli, {word, "--json"});
        CHECK(run.code == 2);
        Result<json::Value> document = json::parse(run.out);
        REQUIRE(document);
        CHECK(document->get("error").get("message").asString() == "unknown command: " + word);
    }
    // the count of the words: an empty one and one with blanks are one word each
    const cli::ChildRun counted = ranChild(thcli, {"help", "", "a b", "x\\\"", "--json"});
    CHECK(counted.code == 2);
    Result<json::Value> document = json::parse(counted.out);
    REQUIRE(document);
    CHECK(document->get("error").get("message").asString() == "help takes at most 2 arguments, 3 given");
}

TEST_CASE("the stdout of a child is read whole beside its stderr", "[cli]")
{
    const std::filesystem::path thcli = thcliOrSkip();
    const cli::ChildRun manifest = ranChild(thcli, {"help", "--json"});
    CHECK(manifest.code == 0);
    CHECK(manifest.outBytes == manifest.out.size());
    CHECK(withoutCarriageReturns(manifest.out) == json::stringify(cli::manifestJson()) + "\n");

    // both streams far past what a pipe holds; the head of one kept, the tail of the other
    cli::ChildLimits limits;
    limits.keptOut = 1000;
    limits.keptErrorTail = 64;
    const cli::ChildRun filled = ranChild(testExecutable(), {kFiller}, limits);
    CHECK(filled.code == 0);
    CHECK(filled.outBytes >= kFillBytes);
    // the head of the test executable names its filter first
    CHECK(filled.out.size() == 1000);
    CHECK(filled.out.ends_with(std::string(500, 'x')));
    CHECK(filled.errorTail.size() == 64);
    CHECK(withoutCarriageReturns(filled.errorTail).ends_with("the end of stderr\n"));
}

TEST_CASE("a child that runs past its time is ended, and one is ended on request", "[cli]")
{
    cli::ChildLimits limits;
    limits.timeout = std::chrono::milliseconds(1000);
    const auto started = std::chrono::steady_clock::now();
    const cli::ChildRun late = ranChild(testExecutable(), {kSleeper}, limits);
    CHECK(late.timedOut);
    CHECK_FALSE(late.stopped);
    // what it printed before it was ended reaches the parent
    CHECK(withoutCarriageReturns(late.out).find("\nasleep\n") != std::string::npos);
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(10));

    std::atomic<bool> stop{false};
    std::thread stopper([&stop]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        stop = true;
    });
    const auto asked = std::chrono::steady_clock::now();
    Result<cli::ChildRun> ended = cli::runChild(testExecutable(), {kSleeper}, {}, stop);
    stopper.join();
    REQUIRE(ended);
    CHECK(ended->stopped);
    CHECK_FALSE(ended->timedOut);
    CHECK(std::chrono::steady_clock::now() - asked < std::chrono::seconds(10));
}

TEST_CASE("a child holds no handle of its parent but its three streams", "[cli]")
{
    // an inheritable pipe of the parent: once the parent closes its write end,
    // the pipe is broken unless the child holds a copy of that end
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE read = nullptr;
    HANDLE write = nullptr;
    REQUIRE(CreatePipe(&read, &write, &inherit, 0));
    std::atomic<bool> stop{false};
    Result<cli::ChildRun> run = Error("not run");
    std::thread child([&]() { run = cli::runChild(testExecutable(), {kSleeper}, {}, stop); });
    std::this_thread::sleep_for(std::chrono::seconds(1));
    CloseHandle(write);
    DWORD waiting = 0;
    const BOOL peeked = PeekNamedPipe(read, nullptr, 0, nullptr, &waiting, nullptr);
    const DWORD error = GetLastError();
    stop = true;
    child.join();
    CloseHandle(read);
    REQUIRE(run);
    CHECK(run->stopped);
    CHECK_FALSE(peeked);
    CHECK(error == ERROR_BROKEN_PIPE);
}

#else

TEST_CASE("a line run as a child is not implemented on this platform", "[cli]")
{
    const std::atomic<bool> stop{false};
    CHECK_FALSE(cli::runChild("thcli", {"help"}, {}, stop));
}

#endif
