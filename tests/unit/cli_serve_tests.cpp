// The protocol server: its messages and their errors, the ids as they were
// sent, the results of a call from the run of its line, the queue of the calls
// with a call that hangs, a cancellation and the order of two calls, all with a
// runner the test gives; then one run of thcli serve with a file of requests
// on stdin.

#include "guide_pages.hpp"
#include "protocol_server.hpp"
#include "serve_line.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace th;

namespace {

using namespace std::chrono_literals;

/// The input of a server the test feeds line by line.
class Feed
{
public:
    void push(std::string line)
    {
        const std::lock_guard lock(m_mutex);
        m_lines.push_back(std::move(line));
        m_ready.notify_all();
    }
    void close()
    {
        const std::lock_guard lock(m_mutex);
        m_closed = true;
        m_ready.notify_all();
    }
    std::optional<std::string> read()
    {
        std::unique_lock lock(m_mutex);
        m_ready.wait(lock, [this]() { return m_closed || !m_lines.empty(); });
        if (m_lines.empty()) {
            return std::nullopt;
        }
        std::string line = std::move(m_lines.front());
        m_lines.pop_front();
        return line;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_ready;
    std::deque<std::string> m_lines;
    bool m_closed = false;
};

/// A reader that takes JSON as the standard spells it and nothing else: the
/// reader of the tool takes more (a sign in front of a number, a leading zero,
/// a control character in a string), so a reply is checked by this one first.
class StrictJson
{
public:
    static bool valid(std::string_view text)
    {
        StrictJson reader(text);
        return reader.value() && reader.space() == text.size();
    }

private:
    explicit StrictJson(std::string_view text) : m_text(text) {}

    char peek() const { return m_at < m_text.size() ? m_text[m_at] : '\0'; }
    bool take(char c) { return peek() == c ? (++m_at, true) : false; }
    size_t space()
    {
        while (peek() == ' ' || peek() == '\t' || peek() == '\n' || peek() == '\r') {
            ++m_at;
        }
        return m_at;
    }
    bool word(std::string_view expected)
    {
        if (m_text.substr(m_at, expected.size()) != expected) {
            return false;
        }
        m_at += expected.size();
        return true;
    }
    bool digits()
    {
        const size_t start = m_at;
        while (std::isdigit(static_cast<unsigned char>(peek()))) {
            ++m_at;
        }
        return m_at > start;
    }
    bool number()
    {
        take('-');
        if (!take('0') && !(std::isdigit(static_cast<unsigned char>(peek())) && digits())) {
            return false;
        }
        if (take('.') && !digits()) {
            return false;
        }
        if (take('e') || take('E')) {
            if (!take('+')) {
                take('-');
            }
            return digits();
        }
        return true;
    }
    bool string()
    {
        if (!take('"')) {
            return false;
        }
        for (char c = peek(); m_at < m_text.size(); c = peek()) {
            ++m_at;
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                return false;
            }
            if (c == '\\' && !escape()) {
                return false;
            }
        }
        return false;
    }
    bool escape()
    {
        const char c = peek();
        ++m_at;
        if (std::string_view("\"\\/bfnrt").find(c) != std::string_view::npos) {
            return true;
        }
        for (int i = 0; c == 'u' && i < 4; ++i, ++m_at) {
            if (!std::isxdigit(static_cast<unsigned char>(peek()))) {
                return false;
            }
        }
        return c == 'u';
    }
    bool members(char close, bool keyed)
    {
        space();
        if (take(close)) {
            return true;
        }
        do {
            space();
            if (keyed && !(string() && (space(), take(':')))) {
                return false;
            }
            if (!value()) {
                return false;
            }
            space();
        } while (take(','));
        return take(close);
    }
    bool value()
    {
        space();
        switch (peek()) {
        case '{': ++m_at; return members('}', true);
        case '[': ++m_at; return members(']', false);
        case '"': return string();
        case 't': return word("true");
        case 'f': return word("false");
        case 'n': return word("null");
        default: return number();
        }
    }

    std::string_view m_text;
    size_t m_at = 0;
};

/// What a server wrote, each message parsed.
class Sink
{
public:
    void write(const std::string& message)
    {
        // the threads of the server write here: no assertion, which only the thread of the case may make
        const std::lock_guard lock(m_mutex);
        if (!throwOnce.empty() && message.find(throwOnce) != std::string::npos) {
            throwOnce.clear();
            throw std::runtime_error("the output is gone");
        }
        m_raw.push_back(message);
        m_ready.notify_all();
    }
    /// Waits until a reply with that raw id is there; the reply.
    json::Value replyTo(const std::string& rawId)
    {
        std::unique_lock lock(m_mutex);
        const bool there = m_ready.wait_for(lock, 20s, [&]() { return indexOf(rawId) >= 0; });
        // no REQUIRE here or below: a case may wait on a reply while the thread of its server runs
        INFO("a reply to " << rawId);
        CHECK(there);
        return there ? parsed(m_raw[static_cast<size_t>(indexOf(rawId))]) : json::Value();
    }
    /// A message that holds this throws from the writer, once.
    std::string throwOnce;

    std::vector<std::string> raw()
    {
        const std::lock_guard lock(m_mutex);
        for (const std::string& message : m_raw) {
            CHECK(message.find('\n') == std::string::npos);
        }
        return m_raw;
    }
    long long indexOf(const std::string& rawId) const
    {
        const std::string marker = R"("id":)" + rawId + ",";
        for (size_t i = 0; i < m_raw.size(); ++i) {
            if (m_raw[i].find(marker) != std::string::npos) {
                return static_cast<long long>(i);
            }
        }
        return -1;
    }
    static json::Value parsed(const std::string& message)
    {
        INFO(message);
        CHECK(StrictJson::valid(message));
        Result<json::Value> value = json::parse(message);
        CHECK(value);
        return value ? *value : json::Value();
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_ready;
    std::vector<std::string> m_raw;
};

/// The document of a batch of edits as mod recipe prints it, its layout of
/// the lists long: a copy and an add among its parts, two files written.
std::string bigEditDocument()
{
    json::Value lists = json::Value::array();
    for (int i = 0; i < 400; ++i) {
        lists.push(json::Value::object());
        lists.asArray().back().set("offset", i);
    }
    const auto part = [&lists](const std::string& label, const char* kind, int id) {
        json::Value edit = json::Value::object();
        edit.set(kind, json::Value::object());
        json::Value out = json::Value::object();
        out.set("label", label);
        out.set("edit", std::move(edit));
        out.set("id", id);
        out.set("lists", lists);
        return out;
    };
    json::Value parts = json::Value::array();
    parts.push(part("copy of SPAWNER", "copy", 268447693));
    parts.push(part("addition of template 163579186", "add", 268447694));
    parts.push(part("removal of entity 33554713", "remove", 33554713));
    json::Value batch = json::Value::object();
    batch.set("label", "camp");
    batch.set("parts", std::move(parts));
    json::Value edits = json::Value::array();
    edits.push(std::move(batch));
    json::Value written = json::Value::array();
    written.push("mod/Maps/Built.omp");
    written.push("mod/Maps/Built.omp.recipe.json");
    json::Value document = json::Value::object();
    document.set("file", "Maps/Built.omp");
    document.set("edits", std::move(edits));
    document.set("written", std::move(written));
    return json::stringify(document);
}

/// The runner the test gives: a line of lab schema whose class names what it
/// does (hang until stopped, print too much, run past its time, crash, fail,
/// not start); any other prints the words it was given.
struct FakeRunner
{
    std::mutex mutex;
    std::vector<std::vector<std::string>> lines;
    std::atomic<bool> hanging{false};

    Result<cli::ChildRun> run(const std::vector<std::string>& words, const std::atomic<bool>& stop)
    {
        {
            const std::lock_guard lock(mutex);
            lines.push_back(words);
        }
        const auto holds = [&words](std::string_view word) {
            return std::find(words.begin(), words.end(), word) != words.end();
        };
        cli::ChildRun run;
        if (holds("--class=hang")) {
            hanging = true;
            for (int i = 0; i < 2000 && !stop; ++i) {
                std::this_thread::sleep_for(10ms);
            }
            hanging = false;
            run.stopped = stop.load();
            return run;
        }
        if (holds("--class=throw")) {
            throw std::runtime_error("the runner broke");
        }
        if (holds("--class=start")) {
            return Error("CreateProcess failed (Windows error 2)");
        }
        run.timedOut = holds("--class=late");
        run.code = holds("--class=crash") ? 0xC0000005LL : holds("--class=fail") ? 1 : 0;
        json::Value document = json::Value::object();
        json::Value list = json::Value::array();
        for (const std::string& word : words) {
            list.push(word);
        }
        document.set("words", std::move(list));
        run.out = holds("--class=crash") ? std::string() : json::stringify(document);
        run.out = holds("--class=big") ? std::string(5000, ' ') + run.out : run.out;
        run.out = holds("--batch=big") ? bigEditDocument() : run.out;
        run.outBytes = run.out.size();
        run.errorTail = holds("--class=crash") ? "the tail of stderr\r\n" : "";
        // a child with stdout in text mode ends each line with CR LF
        std::string crlf;
        for (const char c : run.out) {
            crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
        }
        run.out = crlf;
        return run;
    }
};

/// A server serving `feed` on a thread of its own for a case: the input is
/// closed and the thread joined when it goes, also when an assertion ends the
/// case early, so no failure leaves a thread to end the test executable.
class Serving
{
public:
    Serving(cli::ProtocolServer& server, Feed& feed)
        : m_feed(feed), m_thread([&server, &feed, this]() { m_code = server.serve([&feed]() { return feed.read(); }); })
    {}
    ~Serving()
    {
        m_feed.close();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }
    Serving(const Serving&) = delete;
    Serving& operator=(const Serving&) = delete;

    /// The input ended and the calls taken finished: the exit code.
    int finish()
    {
        m_feed.close();
        m_thread.join();
        return m_code;
    }

private:
    Feed& m_feed;
    int m_code = -1;
    std::thread m_thread;
};

/// A server over a scratch installation with a work folder, a result limit
/// of 4000 bytes and a runner the test gives.
struct Served
{
    FakeRunner runner;
    Sink sink;
    cli::ServeFolders folders;
    std::unique_ptr<cli::ProtocolServer> server;

    explicit Served(const std::string& name, bool work = true)
    {
        const std::filesystem::path game = th::test::scratchInstallation("th_serve_" + name + "_game");
        const std::filesystem::path folder = th::test::scratchFolder("th_serve_" + name + "_work");
        Result<cli::ServeFolders> made = cli::serveFolders(game, work ? std::optional(folder) : std::nullopt, {});
        REQUIRE(made);
        folders = *made;
        // as a child is read: the bytes past what the server keeps are counted alone
        cli::LineRunner run = [this](const std::vector<std::string>& words, const cli::ChildLimits& limits,
                                     const std::atomic<bool>& stop) {
            Result<cli::ChildRun> ran = runner.run(words, stop);
            if (ran && ran->out.size() > limits.keptOut) {
                ran->out.resize(limits.keptOut);
            }
            return ran;
        };
        server = std::make_unique<cli::ProtocolServer>(folders, cli::ServeLimits{4000, 600000ms}, std::move(run),
                                                       [this](const std::string& message) { sink.write(message); });
    }

    /// Serves every line given, then the end of the input.
    void serveAll(const std::vector<std::string>& lines)
    {
        Feed feed;
        for (const std::string& line : lines) {
            feed.push(line);
        }
        feed.close();
        CHECK(server->serve([&feed]() { return feed.read(); }) == 0);
    }
};

std::string request(const std::string& rawId, const std::string& method, const std::string& params = "{}")
{
    return R"({"jsonrpc":"2.0","id":)" + rawId + R"(,"method":")" + method + R"(","params":)" + params + "}";
}

std::string call(const std::string& rawId, const std::string& tool, const std::string& arguments)
{
    return request(rawId, "tools/call", R"({"name":")" + tool + R"(","arguments":)" + arguments + "}");
}

const std::string kInitialize = request("0", "initialize", R"({"protocolVersion":"2025-06-18"})");

/// A request of the revision without initialize: `members` of its params
/// (the text inside the braces) behind the _meta that names `revision`.
std::string stateless(const std::string& rawId, const std::string& method, const std::string& members = "",
                      const std::string& revision = std::string(cli::kStatelessRevision))
{
    const std::string meta = R"("_meta":{"io.modelcontextprotocol/protocolVersion":")" + revision +
                             R"(","io.modelcontextprotocol/clientCapabilities":{},)" +
                             R"("io.modelcontextprotocol/clientInfo":{"name":"case","version":"1"}})";
    return request(rawId, method, "{" + meta + (members.empty() ? "" : "," + members) + "}");
}

std::string statelessCall(const std::string& rawId, const std::string& tool, const std::string& arguments)
{
    return stateless(rawId, "tools/call", R"("name":")" + tool + R"(","arguments":)" + arguments);
}

/// The texts of an array of strings.
std::vector<std::string> textsOf(const json::Value& array)
{
    std::vector<std::string> texts;
    for (const json::Value& each : array.asArray()) {
        texts.push_back(each.asString());
    }
    return texts;
}

const std::vector<std::string> kSpoken = {"2026-07-28", "2025-11-25", "2025-06-18", "2024-11-05"};

/// A result of the revision without initialize: its type and the server in its _meta.
void checkComplete(const json::Value& result)
{
    CHECK(result.get("resultType").asString() == "complete");
    CHECK(result.get("_meta").get("io.modelcontextprotocol/serverInfo").get("name").asString() == "towerheart");
}

/// The same for a result a client may keep: how long and for whom.
void checkKept(const json::Value& result)
{
    checkComplete(result);
    CHECK(result.get("ttlMs").asInt(-1) == 3600000);
    CHECK(result.get("cacheScope").asString() == "public");
}

/// A result of the older revisions: none of the members of the newer one.
void checkOlder(const json::Value& result)
{
    CHECK(result.isObject());
    CHECK_FALSE(result.has("resultType"));
    CHECK_FALSE(result.has("_meta"));
    CHECK_FALSE(result.has("ttlMs"));
}

int errorCode(const json::Value& reply)
{
    return static_cast<int>(reply.get("error").get("code").asInt());
}

/// The document of the text block of a result.
json::Value textOf(const json::Value& reply)
{
    const json::Value& content = reply.get("result").get("content");
    REQUIRE(content.size() == 1);
    CHECK(content.asArray().front().get("type").asString() == "text");
    return Sink::parsed(content.asArray().front().get("text").asString());
}

/// The replies to the messages that are no request, and to a request before initialize.
void checkMalformed(const std::vector<std::string>& raw)
{
    const auto at = [&raw](size_t i) { return Sink::parsed(raw[i]); };
    for (size_t i = 0; i < 4; ++i) {
        CHECK(raw[i].find(R"("id":null)") != std::string::npos);
    }
    CHECK(errorCode(at(0)) == -32700);
    CHECK(errorCode(at(1)) == -32700);
    CHECK(errorCode(at(2)) == -32600);
    CHECK(errorCode(at(3)) == -32600);
    CHECK(errorCode(at(4)) == -32600);
    CHECK(raw[4].find(R"("id":null)") != std::string::npos);
    CHECK(errorCode(at(5)) == -32600);
    CHECK(raw[5].find(R"("id":7,)") != std::string::npos);
    // before initialize only ping is answered
    CHECK(errorCode(at(6)) == -32600);
    CHECK(at(7).get("result").size() == 0);
}

/// The replies to the requests after initialize.
void checkRequests(const std::vector<std::string>& raw)
{
    const auto at = [&raw](size_t i) { return Sink::parsed(raw[i]); };
    // a revision answered by name, another with the latest; an id as it was written
    CHECK(raw[8].starts_with(R"({"jsonrpc":"2.0","id":"a\u0062","result":)"));
    const json::Value first = at(8).get("result");
    // the revision that obliges a batch is answered with the one before it
    CHECK(first.get("protocolVersion").asString() == "2024-11-05");
    CHECK(first.get("serverInfo").get("name").asString() == "towerheart");
    CHECK(first.get("capabilities").size() == 2);
    CHECK(first.get("capabilities").has("tools"));
    // the pages of the guide: neither a subscription nor a list that changes
    CHECK(first.get("capabilities").get("resources").size() == 0);
    CHECK_FALSE(first.get("instructions").asString().empty());
    CHECK(raw[9].find(R"("id":1.50,)") != std::string::npos);
    CHECK(at(9).get("result").get("protocolVersion").asString() == "2025-11-25");
    CHECK(raw[10].find(R"("id":-3,)") != std::string::npos);
    CHECK(errorCode(at(10)) == -32601);
    CHECK(raw[11].find(R"("id":12345678901234567890,)") != std::string::npos);
    CHECK(errorCode(at(11)) == -32602);
    CHECK(errorCode(at(12)) == -32602);
    CHECK(errorCode(at(13)) == -32602);
    // no work folder: the forms that write are no tools
    CHECK(at(14).get("result").get("tools").size() == 38);
    CHECK(errorCode(at(15)) == -32602);
    CHECK(at(15).get("error").get("message").asString() == "Unknown tool: lab_set_walk");
}

} // namespace

TEST_CASE("the server answers each message or its error, an id as it was sent", "[cli]")
{
    Served served("messages", false);
    served.serveAll({
        "not json",
        "\xff\xfe",
        "[1,2]",
        R"("text")",
        R"({"jsonrpc":"2.0","id":true,"method":"ping"})",
        R"({"id":7,"method":"ping"})",
        request("1", "tools/list"),
        request("2", "ping"),
        "",
        request("\"a\\u0062\"", "initialize", R"({"protocolVersion":"2025-03-26"})"),
        request("1.50", "initialize", R"({"protocolVersion":"1999-01-01"})"),
        R"({"jsonrpc":"2.0","method":"notifications/initialized"})",
        R"({"jsonrpc":"2.0","method":"notifications/whatever","params":{}})",
        request("-3", "bogus") + "\r",
        request("12345678901234567890", "tools/call", R"({"name":"nosuch"})"),
        request("5", "tools/call", R"({"name":"scan","arguments":[]})"),
        request("6", "tools/list", R"({"cursor":"x"})"),
        request("8", "tools/list"),
        request("9", "tools/call", R"({"name":"lab_set_walk","arguments":{}})"),
    });
    const std::vector<std::string> raw = served.sink.raw();
    REQUIRE(raw.size() == 16);
    checkMalformed(raw);
    checkRequests(raw);
    CHECK(served.runner.lines.empty());
}

TEST_CASE("the revisions answered by name, the one with batches, and server/discover with no revision", "[cli]")
{
    Served served("revisions", false);
    const auto asking = [](const std::string& id, const std::string& revision) {
        return request(id, "initialize", R"({"protocolVersion":")" + revision + R"("})");
    };
    served.serveAll({request("1", "server/discover"), asking("2", "2025-11-25"), asking("3", "2025-06-18"),
                     asking("4", "2025-03-26"), asking("5", "2024-11-05"), asking("6", "2026-07-28")});
    // server/discover is of the revision without initialize, whose requests name it in their _meta
    CHECK(errorCode(served.sink.replyTo("1")) == -32602);
    CHECK(served.sink.indexOf("1") == 0);
    const auto answered = [&](const std::string& id) {
        return served.sink.replyTo(id).get("result").get("protocolVersion").asString();
    };
    CHECK(answered("2") == "2025-11-25");
    CHECK(answered("3") == "2025-06-18");
    CHECK(answered("4") == "2024-11-05");
    CHECK(answered("5") == "2024-11-05");
    CHECK(answered("6") == "2025-11-25");
}

TEST_CASE("the pages of the guide are resources: listed in one page, read by their uri", "[cli]")
{
    Served served("resources", false);
    REQUIRE_FALSE(cli::guidePages().empty());
    const cli::GuidePage& first = cli::guidePages().front();
    const std::string uri = std::string(cli::kGuideUriPrefix) + std::string(first.id);
    served.serveAll({request("1", "resources/list"), kInitialize, request("2", "resources/list"),
                     request("3", "resources/read", R"({"uri":")" + uri + R"("})"),
                     request("4", "resources/read", R"({"uri":"towerheart://guide/nosuch"})"),
                     request("5", "resources/read", R"({"uri":"file:///C:/Windows/win.ini"})"),
                     request("6", "resources/read", "{}"), request("7", "resources/list", R"({"cursor":"x"})"),
                     request("8", "resources/templates/list"),
                     request("9", "resources/subscribe", R"({"uri":")" + uri + R"("})"),
                     request("10", "resources/read", R"({"uri":")" + std::string(first.id) + R"("})")});
    // before initialize as any request but ping
    CHECK(errorCode(served.sink.replyTo("1")) == -32600);
    const json::Value listed = served.sink.replyTo("2");
    const json::Value& resources = listed.get("result").get("resources");
    REQUIRE(resources.size() == cli::guidePages().size());
    CHECK_FALSE(listed.get("result").has("nextCursor"));
    const json::Value& resource = resources.asArray().front();
    CHECK(resource.get("uri").asString() == uri);
    CHECK(resource.get("name").asString() == first.id);
    CHECK(resource.get("title").asString() == first.title);
    CHECK(resource.get("description").asString() == first.summary);
    CHECK(resource.get("mimeType").asString() == "text/markdown");
    CHECK(resource.get("size").asInt() == static_cast<long long>(first.text.size()));
    const json::Value read = served.sink.replyTo("3");
    const json::Value& contents = read.get("result").get("contents");
    REQUIRE(contents.size() == 1);
    CHECK(contents.asArray().front().get("uri").asString() == uri);
    CHECK(contents.asArray().front().get("mimeType").asString() == "text/markdown");
    CHECK(contents.asArray().front().get("text").asString() == first.text);
    // a uri the server has no resource of: the error every revision names, the uri beside it
    // the id of a page alone is no uri of it
    for (const std::string id : {"4", "5", "10"}) {
        CHECK(errorCode(served.sink.replyTo(id)) == -32002);
        CHECK(served.sink.replyTo(id).get("error").get("message").asString() == "Resource not found");
        CHECK(served.sink.replyTo(id).get("error").get("data").get("uri").isString());
    }
    CHECK(errorCode(served.sink.replyTo("6")) == -32602);
    CHECK(errorCode(served.sink.replyTo("7")) == -32602);
    CHECK(served.sink.replyTo("8").get("result").get("resourceTemplates").size() == 0);
    CHECK(errorCode(served.sink.replyTo("9")) == -32601);
    CHECK(served.runner.lines.empty());
}

TEST_CASE("a client of 2024-11-05 gets resources without a title and a size", "[cli]")
{
    Served served("resources_old", false);
    served.serveAll(
        {request("0", "initialize", R"({"protocolVersion":"2024-11-05"})"), request("1", "resources/list")});
    const json::Value listed = served.sink.replyTo("1");
    REQUIRE(listed.get("result").get("resources").size() > 0);
    const json::Value& resource = listed.get("result").get("resources").asArray().front();
    CHECK(resource.has("uri"));
    CHECK(resource.has("name"));
    CHECK(resource.has("description"));
    CHECK_FALSE(resource.has("title"));
    CHECK_FALSE(resource.has("size"));
}

TEST_CASE("server/discover answers before any other request; a revision not spoken is -32022 with those spoken",
          "[cli]")
{
    Served served("discover", false);
    served.serveAll({stateless("1", "server/discover"), stateless("2", "server/discover", "", "1900-01-01"),
                     request("3", "server/discover", R"({"_meta":{"io.modelcontextprotocol/protocolVersion":"x"}})"),
                     stateless("4", "server/discover", "", "2025-11-25"),
                     stateless("5", "tools/list", "", "2099-01-01"), stateless("6", "ping"),
                     stateless("7", "tools/list", "", "2025-03-26"),
                     request("8", "tools/list", R"({"_meta":{"io.modelcontextprotocol/protocolVersion":5}})")});
    const json::Value discovered = served.sink.replyTo("1").get("result");
    checkKept(discovered);
    CHECK(textsOf(discovered.get("supportedVersions")) == kSpoken);
    CHECK(discovered.get("capabilities").size() == 2);
    CHECK(discovered.get("capabilities").has("tools"));
    CHECK(discovered.get("capabilities").get("resources").size() == 0);
    CHECK(discovered.get("instructions").asString().find("2026-07-28") != std::string::npos);
    const json::Value refused = served.sink.replyTo("2");
    CHECK(errorCode(refused) == -32022);
    CHECK(refused.get("error").get("message").asString() == "Unsupported protocol version");
    CHECK(textsOf(refused.get("error").get("data").get("supported")) == kSpoken);
    CHECK(refused.get("error").get("data").get("requested").asString() == "1900-01-01");
    // a _meta without the capabilities of the client, a revision that is no string: malformed
    CHECK(errorCode(served.sink.replyTo("3")) == -32602);
    CHECK(errorCode(served.sink.replyTo("8")) == -32602);
    // a revision initialize answers is spoken, so it is no error to discover by
    CHECK(textsOf(served.sink.replyTo("4").get("result").get("supportedVersions")) == kSpoken);
    CHECK(served.sink.replyTo("5").get("error").get("data").get("requested").asString() == "2099-01-01");
    // the revision without initialize has no ping; the one with batches is answered by initialize alone
    CHECK(errorCode(served.sink.replyTo("6")) == -32601);
    CHECK(errorCode(served.sink.replyTo("7")) == -32022);
    CHECK(served.runner.lines.empty());
}

TEST_CASE("a request of 2026-07-28 lists and calls the tools with no initialize, in the shape of its revision", "[cli]")
{
    Served served("stateless_tools");
    served.serveAll({stateless("1", "tools/list"), statelessCall("2", "scan", "{}"),
                     statelessCall("3", "scan", R"({"bogus":true})"),
                     statelessCall("4", "lab_schema", R"({"class":"fail"})"),
                     stateless("5", "tools/list", R"("cursor":"x")"), statelessCall("6", "nosuch", "{}"),
                     stateless("7", "tools/call", R"("name":"scan","arguments":[])"), request("8", "tools/list")});
    const json::Value listed = served.sink.replyTo("1").get("result");
    checkKept(listed);
    CHECK(listed.get("tools").size() == 62);
    CHECK_FALSE(listed.has("nextCursor"));
    const json::Value scan = served.sink.replyTo("2");
    checkComplete(scan.get("result"));
    CHECK_FALSE(scan.get("result").has("ttlMs"));
    CHECK_FALSE(scan.get("result").get("isError").asBool());
    CHECK(textOf(scan).get("words").size() == 3);
    // what the server refuses of a call is a result of the call, in the same shape
    const json::Value refused = served.sink.replyTo("3");
    checkComplete(refused.get("result"));
    CHECK(refused.get("result").get("isError").asBool());
    CHECK(textOf(refused).get("error").get("kind").asString() == "arguments");
    checkComplete(served.sink.replyTo("4").get("result"));
    CHECK(served.sink.replyTo("4").get("result").get("isError").asBool());
    CHECK(errorCode(served.sink.replyTo("5")) == -32602);
    CHECK(served.sink.replyTo("6").get("error").get("message").asString() == "Unknown tool: nosuch");
    CHECK(errorCode(served.sink.replyTo("7")) == -32602);
    // a request that names no revision is of the older ones, and those still need initialize
    CHECK(errorCode(served.sink.replyTo("8")) == -32600);
    CHECK(served.runner.lines.size() == 2);
}

TEST_CASE("a request of 2026-07-28 lists and reads the pages of the guide, a page not there is -32602", "[cli]")
{
    Served served("stateless_resources", false);
    REQUIRE_FALSE(cli::guidePages().empty());
    const cli::GuidePage& first = cli::guidePages().front();
    const std::string uri = std::string(cli::kGuideUriPrefix) + std::string(first.id);
    served.serveAll({stateless("1", "resources/list"), stateless("2", "resources/read", R"("uri":")" + uri + "\""),
                     stateless("3", "resources/read", R"("uri":"towerheart://guide/nosuch")"),
                     stateless("4", "resources/templates/list"), stateless("5", "resources/list", R"("cursor":"x")"),
                     stateless("6", "resources/subscribe", R"("uri":")" + uri + "\""),
                     stateless("7", "resources/read")});
    const json::Value listed = served.sink.replyTo("1").get("result");
    checkKept(listed);
    REQUIRE(listed.get("resources").size() == cli::guidePages().size());
    const json::Value& resource = listed.get("resources").asArray().front();
    CHECK(resource.get("title").asString() == first.title);
    CHECK(resource.get("size").asInt() == static_cast<long long>(first.text.size()));
    const json::Value read = served.sink.replyTo("2").get("result");
    checkKept(read);
    REQUIRE(read.get("contents").size() == 1);
    CHECK(read.get("contents").asArray().front().get("text").asString() == first.text);
    const json::Value missing = served.sink.replyTo("3");
    CHECK(errorCode(missing) == -32602);
    CHECK(missing.get("error").get("message").asString() == "Resource not found");
    CHECK(missing.get("error").get("data").get("uri").asString() == "towerheart://guide/nosuch");
    checkKept(served.sink.replyTo("4").get("result"));
    CHECK(served.sink.replyTo("4").get("result").get("resourceTemplates").size() == 0);
    CHECK(errorCode(served.sink.replyTo("5")) == -32602);
    CHECK(errorCode(served.sink.replyTo("6")) == -32601);
    CHECK(errorCode(served.sink.replyTo("7")) == -32602);
}

TEST_CASE("a client of the older revisions and one of 2026-07-28 on one server, each answered in its shape", "[cli]")
{
    Served served("eras", false);
    served.serveAll({request("0", "initialize", R"({"protocolVersion":"2024-11-05"})"),
                     stateless("1", "resources/list"), request("2", "resources/list"), call("3", "scan", "{}"),
                     statelessCall("4", "scan", "{}"),
                     request("5", "resources/read", R"({"uri":"towerheart://guide/nosuch"})"),
                     stateless("6", "resources/read", R"("uri":"towerheart://guide/nosuch")"),
                     request("7", "tools/list"), stateless("8", "tools/list"), request("9", "ping"),
                     stateless("10", "initialize", R"("protocolVersion":"2025-06-18")")});
    const json::Value initialized = served.sink.replyTo("0").get("result");
    checkOlder(initialized);
    CHECK(initialized.get("protocolVersion").asString() == "2024-11-05");
    const json::Value newer = served.sink.replyTo("1").get("result");
    checkKept(newer);
    REQUIRE(newer.get("resources").size() > 0);
    CHECK(newer.get("resources").asArray().front().has("title"));
    // the request of the newer revision left the revision initialize answered as it was
    const json::Value older = served.sink.replyTo("2").get("result");
    checkOlder(older);
    REQUIRE(older.get("resources").size() > 0);
    CHECK_FALSE(older.get("resources").asArray().front().has("title"));
    checkOlder(served.sink.replyTo("3").get("result"));
    checkComplete(served.sink.replyTo("4").get("result"));
    CHECK(errorCode(served.sink.replyTo("5")) == -32002);
    CHECK(errorCode(served.sink.replyTo("6")) == -32602);
    checkOlder(served.sink.replyTo("7").get("result"));
    CHECK(served.sink.replyTo("7").get("result").get("tools").size() == 38);
    checkKept(served.sink.replyTo("8").get("result"));
    CHECK(served.sink.replyTo("8").get("result").get("tools").size() == 38);
    CHECK(served.sink.replyTo("9").get("result").size() == 0);
    // initialize is answered as initialize, whatever its _meta names
    CHECK(served.sink.replyTo("10").get("result").get("protocolVersion").asString() == "2025-06-18");
    CHECK(served.runner.lines.size() == 2);
}

TEST_CASE("a client of both eras asks server/discover first, picks a revision listed and goes on without initialize",
          "[cli]")
{
    Served served("both_eras", false);
    Feed feed;
    Serving serving(*served.server, feed);
    // it prefers a revision this server does not speak, then the first one listed that it speaks too
    const std::vector<std::string> mine = {"2027-01-01", "2026-07-28", "2025-11-25"};
    feed.push(stateless("1", "server/discover", "", mine.front()));
    const json::Value first = served.sink.replyTo("1");
    CHECK(errorCode(first) == -32022);
    std::string picked;
    for (const std::string& revision : textsOf(first.get("error").get("data").get("supported"))) {
        if (picked.empty() && std::find(mine.begin(), mine.end(), revision) != mine.end()) {
            picked = revision;
        }
    }
    CHECK(picked == "2026-07-28");
    feed.push(stateless("2", "server/discover", "", picked));
    const json::Value discovered = served.sink.replyTo("2");
    checkKept(discovered.get("result"));
    feed.push(statelessCall("3", "scan", "{}"));
    const json::Value scan = served.sink.replyTo("3");
    checkComplete(scan.get("result"));
    CHECK_FALSE(scan.get("result").get("isError").asBool());
    CHECK(serving.finish() == 0);
    CHECK(served.sink.raw().size() == 3);
}

TEST_CASE("a call of 2026-07-28 is cancelled while it runs and while it waits, and gets no reply", "[cli]")
{
    Served served("stateless_queue");
    Feed feed;
    Serving serving(*served.server, feed);
    feed.push(statelessCall("20", "lab_schema", R"({"class":"hang"})"));
    for (int i = 0; i < 2000 && !served.runner.hanging; ++i) {
        std::this_thread::sleep_for(5ms);
    }
    REQUIRE(served.runner.hanging);
    feed.push(statelessCall("21", "lab_schema", R"({"class":"waits"})"));
    feed.push(statelessCall("22", "lab_schema", R"({"class":"runs"})"));
    feed.push(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":21}})");
    feed.push(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":20,"reason":"x"}})");
    checkComplete(served.sink.replyTo("22").get("result"));
    CHECK(serving.finish() == 0);
    CHECK(served.sink.indexOf("20") < 0);
    CHECK(served.sink.indexOf("21") < 0);
    CHECK(served.runner.lines.size() == 2);
}

TEST_CASE("the result of a call is the document of its line, or what the server refuses or finds", "[cli]")
{
    Served served("results");
    const std::u8string native = served.folders.gameRoot.u8string();
    const std::string root(native.begin(), native.end());
    served.serveAll({
        kInitialize,
        request("1", "tools/list"),
        call("2", "scan", "{}"),
        call("3", "lab_schema", R"({"class":"fail"})"),
        call("4", "scan", R"({"bogus":true})"),
        call("5", "dump", R"({"file":"../../x"})"),
        call("6", "lab_schema", R"({"class":"big"})"),
        call("7", "lab_schema", R"({"class":"late"})"),
        call("8", "lab_schema", R"({"class":"crash"})"),
        call("9", "lab_schema", R"({"class":"start"})"),
    });
    CHECK(served.sink.replyTo("1").get("result").get("tools").size() == 62);
    const json::Value scan = served.sink.replyTo("2");
    CHECK_FALSE(scan.get("result").get("isError").asBool());
    CHECK(textOf(scan).get("words").size() == 3);
    CHECK(textOf(scan).get("words").asArray()[1].asString() == root);
    const json::Value failed = served.sink.replyTo("3");
    CHECK(failed.get("result").get("isError").asBool());
    // the text as the child printed it, its carriage returns aside
    const std::string text = failed.get("result").get("content").asArray().front().get("text").asString();
    CHECK(text.find('\r') == std::string::npos);
    CHECK(text.find('\n') != std::string::npos);
    const auto kindOf = [&](const std::string& id) {
        const json::Value reply = served.sink.replyTo(id);
        CHECK(reply.get("result").get("isError").asBool());
        return textOf(reply).get("error").get("kind").asString();
    };
    CHECK(kindOf("4") == "arguments");
    CHECK(kindOf("5") == "path");
    CHECK(kindOf("6") == "too-large");
    CHECK(kindOf("7") == "timed-out");
    CHECK(kindOf("8") == "child");
    CHECK(textOf(served.sink.replyTo("8")).get("error").get("message").asString().find("the tail of stderr") !=
          std::string::npos);
    CHECK(kindOf("9") == "child");
    // the end of the input waited for the calls taken; the refused ones never ran
    CHECK(served.runner.lines.size() == 6);
}

TEST_CASE("a byte order mark in front of the input is passed by, and an id JSON does not spell is refused", "[cli]")
{
    Served served("ids", false);
    served.serveAll({"\xEF\xBB\xBF" + request("1", "ping"), request("+5", "ping"), request("05", "ping"),
                     request(".5", "ping"), request("\"a\rb\"", "ping"), request("\"a\tb\"", "ping"),
                     "\xEF\xBB\xBF" + request("2", "ping"), request("-0.5e+3", "ping"), request("\"ok\"", "ping")});
    const std::vector<std::string> raw = served.sink.raw();
    REQUIRE(raw.size() == 9);
    // every line written is JSON as the standard spells it
    for (const std::string& line : raw) {
        INFO(line);
        CHECK(StrictJson::valid(line));
    }
    CHECK(served.sink.replyTo("1").get("result").size() == 0);
    for (size_t i = 1; i <= 5; ++i) {
        CHECK(raw[i].find(R"("id":null)") != std::string::npos);
        CHECK(errorCode(Sink::parsed(raw[i])) == -32600);
    }
    // a mark is passed by at the very start of the input alone
    CHECK(errorCode(Sink::parsed(raw[6])) == -32700);
    CHECK(raw[7].starts_with(R"({"jsonrpc":"2.0","id":-0.5e+3,"result":)"));
    CHECK(raw[8].starts_with(R"({"jsonrpc":"2.0","id":"ok","result":)"));
}

TEST_CASE("whatever is thrown while a message is answered or a call runs is answered, and the next line is read",
          "[cli]")
{
    Served served("thrown");
    served.sink.throwOnce = R"("id":77,)";
    served.serveAll({kInitialize, call("70", "lab_schema", R"({"class":"throw"})"), request("77", "ping"),
                     request("78", "ping"), call("79", "lab_schema", R"({"class":"after"})")});
    const json::Value thrown = served.sink.replyTo("70");
    CHECK(errorCode(thrown) == -32603);
    CHECK(thrown.get("error").get("message").asString().find("the runner broke") != std::string::npos);
    const json::Value written = served.sink.replyTo("77");
    CHECK(errorCode(written) == -32603);
    CHECK(written.get("error").get("message").asString().find("the output is gone") != std::string::npos);
    CHECK(served.sink.replyTo("78").get("result").size() == 0);
    CHECK_FALSE(served.sink.replyTo("79").get("result").get("isError").asBool());
}

TEST_CASE("a line that writes answers in brief when its document passes the limit; one that reads does not", "[cli]")
{
    Served served("brief");
    served.serveAll({kInitialize,
                     call("1", "mod_recipe", R"({"file": "Maps/Built.omp", "set": ["x"], "batch": "big", "out": "m"})"),
                     call("2", "lab_schema", R"({"class":"big"})")});
    const json::Value reply = served.sink.replyTo("1");
    CHECK_FALSE(reply.get("result").get("isError").asBool());
    const json::Value brief = textOf(reply);
    CHECK(brief.get("brief").get("limit").asInt() == 4000);
    CHECK(brief.get("brief").get("bytes").asInt() > 4000);
    CHECK(brief.get("file").asString() == "Maps/Built.omp");
    CHECK(brief.get("written").size() == 2);
    CHECK(brief.get("omitted").get("edits").get("items").asInt() == 1);
    CHECK_FALSE(brief.has("edits"));
    // the copy and the add, not the removal, with the ids they were given
    REQUIRE(brief.get("created").size() == 2);
    CHECK(brief.get("created").asArray()[0].get("id").asInt() == 268447693);
    CHECK(brief.get("created").asArray()[1].get("label").asString() == "addition of template 163579186");
    CHECK(textOf(served.sink.replyTo("2")).get("error").get("kind").asString() == "too-large");
}

TEST_CASE("a call whose line is longer than a command line is refused for its arguments", "[cli]")
{
    Served served("long");
    served.serveAll({kInitialize, call("1", "lab_schema", R"({"class":")" + std::string(33000, 'x') + R"("})"),
                     call("2", "lab_schema", R"({"class":")" + std::string(30000, 'y') + R"("})")});
    const json::Value error = textOf(served.sink.replyTo("1")).get("error");
    CHECK(error.get("kind").asString() == "arguments");
    CHECK(error.get("message").asString().find("--value-file") != std::string::npos);
    // one a little shorter runs (its document of the words is then over the limit of size of this server)
    CHECK(textOf(served.sink.replyTo("2")).get("error").get("kind").asString() == "too-large");
    CHECK(served.runner.lines.size() == 1);
}

TEST_CASE("a ping and a cancellation are answered while a call hangs, and the calls run in their order", "[cli]")
{
    Served served("queue");
    Feed feed;
    Serving serving(*served.server, feed);
    feed.push(kInitialize);
    feed.push(call("10", "lab_schema", R"({"class":"hang"})"));
    for (int i = 0; i < 2000 && !served.runner.hanging; ++i) {
        std::this_thread::sleep_for(5ms);
    }
    REQUIRE(served.runner.hanging);
    feed.push(request("11", "ping"));
    CHECK(served.sink.replyTo("11").get("result").size() == 0);
    CHECK(served.runner.hanging);
    // two calls wait behind it; the first of them is cancelled while it waits
    feed.push(call("12", "lab_schema", R"({"class":"twelve"})"));
    feed.push(call("13", "lab_schema", R"({"class":"thirteen"})"));
    feed.push(call("14", "lab_schema", R"({"class":"fourteen"})"));
    feed.push(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":12,"reason":"x"}})");
    feed.push(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":10}})");
    served.sink.replyTo("14");
    CHECK(serving.finish() == 0);
    CHECK(served.sink.indexOf("10") < 0);
    CHECK(served.sink.indexOf("12") < 0);
    CHECK(served.sink.indexOf("13") < served.sink.indexOf("14"));
    REQUIRE(served.runner.lines.size() == 3);
    CHECK(std::find(served.runner.lines[1].begin(), served.runner.lines[1].end(), "--class=thirteen") !=
          served.runner.lines[1].end());
    CHECK(std::find(served.runner.lines[2].begin(), served.runner.lines[2].end(), "--class=fourteen") !=
          served.runner.lines[2].end());
}

#if defined(_WIN32)

namespace {

/// The lines thcli serve answers a file of `requests` with (each ended by CR LF),
/// on a scratch installation with a work folder; it has to end with 0. Empty
/// when there is no thcli.exe beside the tests.
std::vector<std::string> servedByExecutable(const std::vector<std::string>& requests)
{
    const std::filesystem::path thcli = cli::ownExecutable()->parent_path() / "thcli.exe";
    if (!std::filesystem::exists(thcli)) {
        return {};
    }
    const std::filesystem::path game = th::test::scratchInstallation("th_serve_exe_game");
    const std::filesystem::path work = th::test::scratchFolder("th_serve_exe_work");
    {
        std::ofstream file(work / "requests.txt", std::ios::binary);
        for (const std::string& line : requests) {
            file << line << "\r\n";
        }
    }
    std::filesystem::create_directories(work / "w");
    const std::wstring command = L"\"\"" + thcli.wstring() + L"\" serve \"" + game.wstring() + L"\" --work \"" +
                                 (work / "w").wstring() + L"\" < \"" + (work / "requests.txt").wstring() + L"\" > \"" +
                                 (work / "replies.txt").wstring() + L"\" 2> \"" + (work / "stderr.txt").wstring() +
                                 L"\"\"";
    CHECK(_wsystem(command.c_str()) == 0);
    std::ifstream replies(work / "replies.txt", std::ios::binary);
    std::stringstream text;
    text << replies.rdbuf();
    CHECK(text.str().find('\r') == std::string::npos);
    std::vector<std::string> lines;
    std::istringstream split(text.str());
    for (std::string line; std::getline(split, line);) {
        lines.push_back(line);
    }
    return lines;
}

} // namespace

TEST_CASE("thcli serve answers a file of requests on stdin and ends with 0", "[cli]")
{
    const std::vector<std::string> lines =
        servedByExecutable({kInitialize, std::string(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"),
                            request("1", "tools/list"), call("2", "lab_schema", R"({"class":"nosuch"})"),
                            call("3", "dump", R"({"file":"C:/Windows/win.ini"})"), request("4", "ping"),
                            call("5", "nosuch", "{}"), call("6", "lab_schema", R"({"class":"nosuch"})")});
    if (lines.empty()) {
        SKIP("no thcli.exe beside the tests");
    }
    Sink sink;
    for (const std::string& line : lines) {
        sink.write(line);
    }
    CHECK(sink.raw().size() == 7);
    CHECK(sink.replyTo("0").get("result").get("protocolVersion").asString() == "2025-06-18");
    CHECK(sink.replyTo("1").get("result").get("tools").size() == 62);
    for (const std::string id : {"2", "6"}) {
        const json::Value failed = sink.replyTo(id);
        CHECK(failed.get("result").get("isError").asBool());
        CHECK(textOf(failed).get("error").get("kind").asString() == "failed");
    }
    CHECK(textOf(sink.replyTo("3")).get("error").get("kind").asString() == "path");
    CHECK(sink.replyTo("4").get("result").size() == 0);
    CHECK(errorCode(sink.replyTo("5")) == -32602);
}

TEST_CASE("thcli serve lists the pages of the guide and reads one, and its tools read them too", "[cli]")
{
    const cli::GuidePage* server = cli::findGuidePage("server");
    REQUIRE(server != nullptr);
    const std::vector<std::string> lines = servedByExecutable(
        {kInitialize, request("1", "resources/list"),
         request("2", "resources/read", R"({"uri":"towerheart://guide/server"})"),
         call("3", "guide_page", R"({"page":"server"})"), call("4", "guide_search", R"({"search":"resources/read"})")});
    if (lines.empty()) {
        SKIP("no thcli.exe beside the tests");
    }
    Sink sink;
    for (const std::string& line : lines) {
        sink.write(line);
    }
    CHECK(sink.replyTo("0").get("result").get("capabilities").has("resources"));
    CHECK(sink.replyTo("1").get("result").get("resources").size() == cli::guidePages().size());
    const json::Value read = sink.replyTo("2");
    REQUIRE(read.get("result").get("contents").size() == 1);
    CHECK(read.get("result").get("contents").asArray().front().get("text").asString() == server->text);
    CHECK(textOf(sink.replyTo("3")).get("text").asString() == server->text);
    CHECK(textOf(sink.replyTo("4")).get("found").asInt() > 0);
}

TEST_CASE("thcli serve answers a file of requests of 2026-07-28, with no initialize in it", "[cli]")
{
    const std::vector<std::string> lines = servedByExecutable(
        {stateless("1", "server/discover"), stateless("2", "tools/list"),
         statelessCall("3", "lab_schema", R"({"class":"nosuch"})"),
         stateless("4", "resources/read", R"("uri":"towerheart://guide/server")"),
         std::string(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":99}})"),
         stateless("5", "ping"), stateless("6", "tools/list", "", "1900-01-01"), request("7", "tools/list")});
    if (lines.empty()) {
        SKIP("no thcli.exe beside the tests");
    }
    Sink sink;
    for (const std::string& line : lines) {
        sink.write(line);
    }
    CHECK(sink.raw().size() == 7);
    const json::Value discovered = sink.replyTo("1").get("result");
    checkKept(discovered);
    CHECK(textsOf(discovered.get("supportedVersions")) == kSpoken);
    checkKept(sink.replyTo("2").get("result"));
    CHECK(sink.replyTo("2").get("result").get("tools").size() == 62);
    const json::Value failed = sink.replyTo("3");
    checkComplete(failed.get("result"));
    CHECK(failed.get("result").get("isError").asBool());
    CHECK(textOf(failed).get("error").get("kind").asString() == "failed");
    const cli::GuidePage* server = cli::findGuidePage("server");
    REQUIRE(server != nullptr);
    const json::Value read = sink.replyTo("4").get("result");
    checkKept(read);
    REQUIRE(read.get("contents").size() == 1);
    CHECK(read.get("contents").asArray().front().get("text").asString() == server->text);
    CHECK(errorCode(sink.replyTo("5")) == -32601);
    CHECK(errorCode(sink.replyTo("6")) == -32022);
    CHECK(errorCode(sink.replyTo("7")) == -32600);
}

TEST_CASE("thcli serve carries a line feed, a carriage return and a tab in a text and in an argument", "[cli]")
{
    // the escapes of JSON, made here so that no control character stands in the source
    const std::string slash(1, static_cast<char>(92));
    const std::string breaks = "x" + slash + "ny" + slash + "rz" + slash + "tw";
    const std::vector<std::string> lines =
        servedByExecutable({kInitialize, call("1", "lab_schema", R"({"class":")" + breaks + R"("})"),
                            call("2", "sound_record", R"({"pack":"game:x.prp","chunk_name":")" + breaks + R"("})"),
                            call("3", "lab_schema", R"({"class":")" + std::string(33000, 'x') + R"("})")});
    if (lines.empty()) {
        SKIP("no thcli.exe beside the tests");
    }
    Sink sink;
    for (const std::string& line : lines) {
        sink.write(line);
    }
    // the command line took both lines: they ran and failed for their data, no usage
    CHECK(textOf(sink.replyTo("1")).get("error").get("kind").asString() == "failed");
    CHECK(textOf(sink.replyTo("2")).get("error").get("kind").asString() == "failed");
    // a text longer than a command line is refused before anything starts
    CHECK(textOf(sink.replyTo("3")).get("error").get("kind").asString() == "arguments");
}

TEST_CASE("thcli serve ends a line at its line feed whatever bytes it holds", "[cli]")
{
    const std::vector<std::string> lines =
        servedByExecutable({std::string("garbage\0more", 12), request("1", "ping"),
                            std::string("{\"jsonrpc\":\"2.0\",\0", 18), request("2", "ping")});
    if (lines.empty()) {
        SKIP("no thcli.exe beside the tests");
    }
    REQUIRE(lines.size() == 4);
    CHECK(errorCode(Sink::parsed(lines[0])) == -32700);
    CHECK(lines[1].starts_with(R"({"jsonrpc":"2.0","id":1,"result":)"));
    CHECK(errorCode(Sink::parsed(lines[2])) == -32700);
    CHECK(lines[3].starts_with(R"({"jsonrpc":"2.0","id":2,"result":)"));
}

TEST_CASE("thcli serve carries a pair of \\u halves in a path and in a text, and lives past a half alone", "[cli]")
{
    const std::vector<std::string> lines =
        servedByExecutable({kInitialize, call("1", "info", R"({"file":"game:Resources/\ud83d\ude00.prp"})"),
                            call("2", "sound_record", R"({"pack":"game:Resources/x.prp","chunk_name":"\ud83d\ude00"})"),
                            request("3", "ping", R"({"x":"\ud83d"})"), request("4", "ping")});
    if (lines.empty()) {
        SKIP("no thcli.exe beside the tests");
    }
    Sink sink;
    for (const std::string& line : lines) {
        sink.write(line);
    }
    CHECK(sink.raw().size() == 5);
    // the character reached the line: the file it names is not there
    const json::Value info = sink.replyTo("1");
    CHECK(textOf(info).get("error").get("kind").asString() == "failed");
    CHECK(textOf(info).get("error").get("message").asString().find("\xF0\x9F\x98\x80.prp") != std::string::npos);
    CHECK(textOf(sink.replyTo("2")).get("error").get("kind").asString() == "failed");
    CHECK(std::count_if(lines.begin(), lines.end(), [](const std::string& line) {
              return line.find("-32700") != std::string::npos && line.find(R"("id":null)") != std::string::npos;
          }) == 1);
    CHECK(sink.replyTo("4").get("result").size() == 0);
}
#endif
