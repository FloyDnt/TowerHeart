#pragma once

#include <th/core/result.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

namespace th::cli {

/// The path of the executable of this process.
[[nodiscard]] Result<std::filesystem::path> ownExecutable();

#if defined(_WIN32)
/// The command line that hands `words` to `program` as they are: a program
/// splits its line at blanks outside quotes, reads `\"` as a quote and doubles
/// of backslashes in front of a quote as half as many. A word that is empty or
/// holds a blank or a quote is quoted, its backslashes doubled where a quote
/// follows them (its own or the closing one); the program is quoted whole, a
/// path holds no quote.
[[nodiscard]] std::wstring childCommandLine(const std::filesystem::path& program,
                                            const std::vector<std::string>& words);
#endif

/// The most characters a command line holds, the program and its words, on
/// Windows (the end of the text aside).
inline constexpr size_t kLongestCommandLine = 32766;

/// The characters the words take on the command line of a child, each behind
/// a blank and quoted as childCommandLine() quotes them; the program aside.
[[nodiscard]] size_t wordsLength(const std::vector<std::string>& words);

/// What a child may take: its time, and the bytes of each stream kept.
struct ChildLimits
{
    std::chrono::milliseconds timeout{600000};
    /// The bytes of stdout kept; the rest is read and counted.
    size_t keptOut = std::numeric_limits<size_t>::max();
    /// The last bytes of stderr kept.
    size_t keptErrorTail = 16384;
    /// The current folder of the child; that of this process when empty.
    std::filesystem::path folder = {};
};

/// How a child ended and what it printed.
struct ChildRun
{
    /// The exit code; the code it was ended with when it was ended.
    long long code = 0;
    /// Stdout from its first byte, at most ChildLimits::keptOut bytes.
    std::string out;
    /// Every byte stdout carried.
    size_t outBytes = 0;
    /// The last bytes of stderr.
    std::string errorTail;
    /// Ended because it ran past its time.
    bool timedOut = false;
    /// Ended because `stop` was set.
    bool stopped = false;
};

/// Runs `program` with `words` as a child process and waits for it: no shell,
/// its stdin the null device, its stdout and stderr read through pipes of
/// their own while it runs, so a full pipe never stops it. It inherits no
/// handle of this process but those three, and it lives in a job that ends it
/// with this process. It is ended when it runs past its time or once `stop` is
/// set. An error when it could not be started.
[[nodiscard]] Result<ChildRun> runChild(const std::filesystem::path& program, const std::vector<std::string>& words,
                                        const ChildLimits& limits, const std::atomic<bool>& stop);

} // namespace th::cli
