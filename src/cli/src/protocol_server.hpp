#pragma once

#include "child_line.hpp"
#include "serve_tools.hpp"

#include <th/core/json.hpp>
#include <th/core/result.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace th::cli {

/// The revisions of the protocol the server answers by name, the latest
/// first; a client that asks for another gets the first. 2025-03-26 obliges a
/// server to take a batch, which this one refuses: a client that asks for it
/// gets the revision before it, which it speaks too and which has no batch.
inline constexpr std::string_view kProtocolRevisions[] = {"2025-11-25", "2025-06-18", "2024-11-05"};
inline constexpr std::string_view kRevisionWithBatches = "2025-03-26";
inline constexpr std::string_view kRevisionBeforeBatches = "2024-11-05";
/// The revision without initialize: each request names it in its _meta, with
/// the capabilities of the client, and is answered by itself.
inline constexpr std::string_view kStatelessRevision = "2026-07-28";

/// How much a call may take: the bytes of the document of its line and the
/// time it runs.
struct ServeLimits
{
    size_t maxResult = 262144;
    std::chrono::milliseconds timeout{600000};
    /// The most characters the words of a line may take on the command line of
    /// a child, what the program leaves of kLongestCommandLine.
    size_t longestWords = kLongestCommandLine - 300;
};

/// What runs the line of a call: the words behind the executable, as
/// runChild() runs them.
using LineRunner = std::function<Result<ChildRun>(const std::vector<std::string>& words, const ChildLimits& limits,
                                                  const std::atomic<bool>& stop)>;
/// Gives the next line of the input, without its end; none at its end.
using LineReader = std::function<std::optional<std::string>()>;
/// Writes one message, a line of its own.
using MessageWriter = std::function<void(const std::string& message)>;

/// The server of the Model Context Protocol over the tools of the command
/// table: one JSON-RPC message a line in and out. It answers initialize,
/// ping, tools/list and tools/call, and as resources the pages of the guide
/// (resources/list, resources/read, resources/templates/list); it takes notifications/initialized and
/// notifications/cancelled, and passes any other notification by. Two eras
/// share it, told apart by the message: initialize and a request that names
/// no revision in its _meta, or one initialize answers, are of the older
/// revisions; server/discover and a request whose _meta names another are
/// answered by the revision without initialize, each by itself. A call is
/// refused at once when the server refuses its arguments or paths; else it
/// waits for those before it and runs on a thread of its own, one at a time,
/// so that the other messages are answered while it runs. A cancelled call
/// gets no reply: the one that runs is ended, one that waits is taken out.
class ProtocolServer
{
public:
    ProtocolServer(ServeFolders folders, ServeLimits limits, LineRunner run, MessageWriter write);
    ~ProtocolServer();
    ProtocolServer(const ProtocolServer&) = delete;
    ProtocolServer& operator=(const ProtocolServer&) = delete;

    /// Reads and answers the messages until the input ends, then finishes
    /// the calls already taken; the exit code, 0.
    int serve(const LineReader& read);

private:
    /// A call taken: the id as the client wrote it and as a value, the words
    /// of its line, the revision whose shape its result takes and whether its
    /// form writes (its document may then go back in brief).
    struct Call
    {
        std::string rawId;
        json::Value id;
        std::vector<std::string> words;
        std::string_view revision;
        bool writes = false;
    };

    /// One line: its message handled, or whatever was thrown while it was
    /// answered as an internal error (-32603).
    void handleLine(std::string_view line);
    void handleMessage(std::string_view line);
    void answerFault(std::string_view line, const std::string& what);
    void handleRequest(const std::string& rawId, const json::Value& id, const json::Value& message);
    /// A request of the revision without initialize: its _meta checked, then
    /// server/discover, a list, a call or a resource; nothing a request before
    /// it said plays a part.
    void handleStateless(const std::string& rawId, const json::Value& id, const json::Value& message);
    /// tools/list, tools/call and the resources, in the shape of `revision`;
    /// another method is not found.
    void handleServed(const std::string& rawId, const json::Value& id, const json::Value& message,
                      std::string_view revision);
    void handleNotification(const json::Value& message);
    void handleCall(const std::string& rawId, const json::Value& id, const json::Value& params,
                    std::string_view revision);
    /// resources/list, resources/read and resources/templates/list: the pages
    /// of the guide; another method of resources is not found.
    void handleResource(const std::string& rawId, const std::string& method, const json::Value& params,
                        std::string_view revision);
    void cancel(const json::Value& id);
    void work();
    /// Runs one call and answers it, -32603 when its run threw; nothing when
    /// it was cancelled.
    void runCall(const Call& call);
    /// The result of a call from the run of its line; none when it was
    /// cancelled. The document of a line that writes and passes the limit of
    /// size goes back in brief (briefOf()).
    [[nodiscard]] std::optional<json::Value> resultOf(const Result<ChildRun>& run, bool writes) const;
    /// The brief of a document over the limit, or too-large when the document
    /// was cut, is no JSON object or its brief passes the limit as well.
    [[nodiscard]] json::Value briefResult(const ChildRun& run) const;
    [[nodiscard]] json::Value tooLarge(size_t bytes) const;
    void sendResult(const std::string& rawId, const json::Value& result);
    /// An error of the protocol; `data` beside it when it is not null.
    void sendError(const std::string& rawId, int code, const std::string& message, const json::Value& data = {});
    void send(const std::string& message);

    ServeFolders m_folders;
    ServeLimits m_limits;
    LineRunner m_run;
    MessageWriter m_write;
    std::vector<Tool> m_tools;
    bool m_initialized = false;
    /// The revision initialize answered.
    std::string_view m_revision = kProtocolRevisions[0];

    std::mutex m_mutex; // the queue, the call that runs and its stop
    std::condition_variable m_ready;
    std::deque<Call> m_waiting;
    std::optional<json::Value> m_running;
    std::atomic<bool> m_stop{false};
    bool m_closed = false;
    std::thread m_worker;
    std::mutex m_writing; // one message at a time on the output
};

} // namespace th::cli
