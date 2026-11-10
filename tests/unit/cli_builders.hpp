#pragma once

// What the [cli] cases share: the streams a command prints to, caught in a
// file, and the arguments of a command line as main() hands them over.

#include "cli_common.hpp"
#include "test_env.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#define TH_DUP _dup
#define TH_DUP2 _dup2
#define TH_CLOSE _close
#define TH_FILENO _fileno
#else
#include <unistd.h>
#define TH_DUP dup
#define TH_DUP2 dup2
#define TH_CLOSE close
#define TH_FILENO fileno
#endif

namespace th::test::cli {

/// What `run` writes to `stream` (stdout or stderr), caught in a file of the
/// scratch folder: the commands print through the C streams.
inline std::string captured(std::FILE* stream, const std::string& name, const std::function<void()>& run)
{
    const std::filesystem::path path = th::test::scratchFolder("cli_dispatch") / name;
    std::FILE* sink = std::fopen(path.string().c_str(), "wb");
    REQUIRE(sink != nullptr);
    std::fflush(stream);
    const int saved = TH_DUP(TH_FILENO(stream));
    TH_DUP2(TH_FILENO(sink), TH_FILENO(stream));
    run();
    std::fflush(stream);
    TH_DUP2(saved, TH_FILENO(stream));
    TH_CLOSE(saved);
    std::fclose(sink);
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    // the C streams of a console write a line end as CR LF
    std::string out = text.str();
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return out;
}

/// The arguments of `thcli <words>`, read the way main() reads them.
inline th::cli::Args argsOf(std::vector<std::string> words)
{
    words.insert(words.begin(), "thcli");
    std::vector<char*> argv;
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    th::cli::Args args = th::cli::parseArgs(static_cast<int>(argv.size()), argv.data());
    REQUIRE(args.exitCode == -1);
    return args;
}

/// The exit code of one run of a command and what it printed.
struct Ran
{
    int code = 0;
    std::string out;
    std::string error;
};

inline Ran ran(int (*command)(const th::cli::Args&), const std::vector<std::string>& words)
{
    const th::cli::Args args = argsOf(words);
    Ran out;
    out.error = captured(stderr, "ran_error.txt",
                         [&] { out.out = captured(stdout, "ran_out.txt", [&] { out.code = command(args); }); });
    return out;
}

} // namespace th::test::cli
