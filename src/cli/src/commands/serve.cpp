#include "child_line.hpp"
#include "commands.hpp"
#include "protocol_server.hpp"
#include "serve_line.hpp"

#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace th::cli {

namespace {

constexpr Argument kServeArguments[] = {
    {.name = "game root", .kind = Kind::GameRoot, .meaning = "the installation the server is bound to"},
};

constexpr Option kReadOption{
    .name = "read",
    .kind = Kind::Folder,
    .placeholder = "<folder>",
    .repeatable = true,
    .meaning = "a folder the calls may read files under besides the game root and the work folder; once per folder"};
constexpr Option kMaxResultOption{.name = "max-result",
                                  .kind = Kind::Number,
                                  .placeholder = "<bytes>",
                                  .meaning = "the largest JSON document a call answers with, 262144 unless given; a "
                                             "larger one is refused as too-large"};
constexpr Option kTimeoutOption{.name = "timeout",
                                .kind = Kind::Number,
                                .placeholder = "<seconds>",
                                .meaning =
                                    "how long the line of a call may run, 600 unless given; it is ended past that"};

constexpr Option kServeOptions[] = {kReadOption, kMaxResultOption, kTimeoutOption};
constexpr Option kServeWorkOptions[] = {
    {.name = "work",
     .kind = Kind::OutFolder,
     .placeholder = "<folder>",
     .required = true,
     .meaning = "the folder the calls write into and may read from, apart from the game root; the forms that write "
                "are tools only with it, and the cache of a call lies in its folder cache"},
    kReadOption,
    kMaxResultOption,
    kTimeoutOption};

constexpr Form kServeForms[] = {
    {.id = "serve",
     .usage = "thcli serve <game root> [--read <folder>]... [--max-result <bytes>] [--timeout <seconds>]",
     .description = "a server of the Model Context Protocol on stdin and stdout: every form that only reads is a "
                    "tool whose call runs its line as a child process with --json; one call at a time",
     .arguments = kServeArguments,
     .options = kServeOptions},
    {.id = "serve.work",
     .usage = "thcli serve <game root> --work <folder> [--read <folder>]... [--max-result <bytes>] "
              "[--timeout <seconds>]",
     .description = "the same with a work folder: the forms that write are tools too, and write below it",
     .arguments = kServeArguments,
     .options = kServeWorkOptions,
     .writes = true},
};

/// The next line of stdin without its line end; none at its end.
std::optional<std::string> stdinLine()
{
    std::string line;
    char chunk[65536];
    while (std::fgets(chunk, sizeof chunk, stdin) != nullptr) {
        line += chunk;
        if (line.ends_with('\n')) {
            line.pop_back();
            return line;
        }
    }
    return line.empty() ? std::nullopt : std::optional<std::string>(line);
}

void stdoutMessage(const std::string& message)
{
    std::fwrite(message.data(), 1, message.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

} // namespace

const Description kServeDescription{
    .summary = "serve the forms of the tool over the Model Context Protocol on stdin and stdout", .forms = kServeForms};

int runServe(const Args& args)
{
    const long long maxResult = args.getInt("max-result", 262144);
    const long long timeout = args.getInt("timeout", 600);
    if (maxResult < 1 || timeout < 1) {
        return fail("--max-result and --timeout take a number above 0");
    }
    std::vector<std::filesystem::path> reads;
    for (const std::string& read : args.getAll("read")) {
        reads.push_back(file::fromUtf8(read));
    }
    const std::optional<std::filesystem::path> work =
        args.fits("serve.work") ? std::optional(file::fromUtf8(args.get("work"))) : std::nullopt;
    Result<ServeFolders> folders = serveFolders(file::fromUtf8(args.positional[0]), work, reads);
    if (!folders) {
        return fail(folders.error().message);
    }
    Result<std::filesystem::path> program = ownExecutable();
    if (!program) {
        return fail(program.error().message);
    }
#if defined(_WIN32)
    // the messages are UTF-8 lines ended by a line feed alone, both ways
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const std::filesystem::path executable = *program;
    LineRunner run = [executable](const std::vector<std::string>& words, const ChildLimits& limits,
                                  const std::atomic<bool>& stop) { return runChild(executable, words, limits, stop); };
    const ServeLimits limits{static_cast<size_t>(maxResult), std::chrono::seconds(timeout)};
    ProtocolServer server(std::move(*folders), limits, std::move(run), stdoutMessage);
    return server.serve(stdinLine);
}

} // namespace th::cli
