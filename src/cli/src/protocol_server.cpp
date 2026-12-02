#include "protocol_server.hpp"

#include "cli_common.hpp"
#include "guide_pages.hpp"
#include "serve_brief.hpp"
#include "serve_line.hpp"

#include <th/core/strings.hpp>
#include <th/core/version.hpp>

#include <algorithm>
#include <utility>

namespace th::cli {

namespace {

// the error codes of JSON-RPC 2.0
constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
// what the revisions with initialize name for a uri the server has no resource
// of; the revision without it answers that -32602
constexpr int kResourceNotFound = -32002;
constexpr int kInternalError = -32603;
// a revision the server does not speak, named in the _meta of a request
constexpr int kUnsupportedRevision = -32022;

constexpr std::string_view kNullId = "null";

// the members of _meta the revision without initialize names
constexpr std::string_view kRevisionKey = "io.modelcontextprotocol/protocolVersion";
constexpr std::string_view kCapabilitiesKey = "io.modelcontextprotocol/clientCapabilities";
constexpr std::string_view kServerInfoKey = "io.modelcontextprotocol/serverInfo";
// how long a client may keep a list or a page it read: neither changes while
// the server runs, and they hold nothing of one client alone
constexpr long long kKeptMilliseconds = 3600000;
constexpr std::string_view kKeptScope = "public";

size_t stringEnd(std::string_view text, size_t at)
{
    for (++at; at < text.size() && text[at] != '"'; ++at) {
        at += text[at] == '\\' ? 1 : 0;
    }
    return std::min(at + 1, text.size());
}

/// Where the value that starts at `at` ends: a string, an object or an array
/// with all it holds, or a number, true, false or null.
size_t valueEnd(std::string_view text, size_t at)
{
    if (at < text.size() && text[at] == '"') {
        return stringEnd(text, at);
    }
    if (at < text.size() && (text[at] == '{' || text[at] == '[')) {
        size_t depth = 0;
        for (size_t i = at; i < text.size(); ++i) {
            if (text[i] == '"') {
                i = stringEnd(text, i) - 1;
            } else if (text[i] == '{' || text[i] == '[') {
                ++depth;
            } else if ((text[i] == '}' || text[i] == ']') && --depth == 0) {
                return i + 1;
            }
        }
        return text.size();
    }
    const size_t end = text.find_first_of(",}] \t\r\n", at);
    return end == std::string_view::npos ? text.size() : end;
}

size_t skipSpace(std::string_view text, size_t at)
{
    const size_t found = text.find_first_not_of(" \t\r\n", at);
    return found == std::string_view::npos ? text.size() : found;
}

bool sameId(const json::Value& a, const json::Value& b)
{
    if (a.isString() && b.isString()) {
        return a.asString() == b.asString();
    }
    return a.isNumber() && b.isNumber() && a.asNumber() == b.asNumber();
}

/// The text block of a result: a JSON document, an error of the line or of
/// the server, with isError.
json::Value textResult(const std::string& text, bool isError)
{
    json::Value block = json::Value::object();
    block.set("type", "text");
    block.set("text", text);
    json::Value content = json::Value::array();
    content.push(std::move(block));
    json::Value out = json::Value::object();
    out.set("content", std::move(content));
    out.set("isError", isError);
    return out;
}

/// What the server refuses or finds about a call, in the shape of the error
/// document of a line.
json::Value serverError(std::string_view kind, const std::string& message)
{
    return textResult(json::stringify(errorJson(kind, message)), true);
}

/// Why the line of a call is too long, and what to do instead.
std::string tooLongText(size_t length, size_t longest)
{
    return str::format("the line of this call takes {} characters, more than the {} a command line leaves it; give a "
                       "long value through a file: --value-file of lab set, @<file> in a line of --set of mod "
                       "recipe, --source-file of script set",
                       length, longest);
}

std::string withoutCarriageReturns(std::string text)
{
    // a JSON document holds no carriage return of its own: each is the line end
    // of a child whose stdout is in text mode
    std::erase(text, '\r');
    return text;
}

std::string instructionsText(bool work)
{
    // each rule once: a property says in a few words which applies to it
    std::string text =
        "Each tool runs one form of the thcli command line against the installation this server was started with "
        "and answers with the JSON document of that line, isError true when the line did not end with 0. A path read "
        "is game:<path> or a path relative to the game root, work:<path> below the work folder, or an absolute path "
        "under the game root, the work folder or a folder given to read; a path written is work:<path>, a path "
        "relative to the work folder or an absolute path under it; <file>|<chunk> names a file as a path read and a "
        "chunk in it. A number is an integer or a string such as \"0x10\"; a game root or a cache given true is the "
        "game root of the server or the folder cache below its work folder. What the server refuses comes back as "
        "{\"error\": {\"kind\", \"message\"}} with isError true; calls run one at a time. The guide of the tool "
        "(the formats of the game, every edit, the functions of its scripts) is served as the resources "
        "towerheart://guide/<id> and by the tools guide, guide_page and guide_search. The revision 2026-07-28 is "
        "spoken without initialize, by its name in the _meta of each request; 2025-11-25, 2025-06-18 and 2024-11-05 "
        "after initialize.";
    text += work ? "" : " This server has no work folder: the forms that write are no tools.";
    return text;
}

json::Value serverInfo()
{
    json::Value info = json::Value::object();
    info.set("name", "towerheart");
    info.set("version", kVersionString);
    return info;
}

json::Value serverCapabilities()
{
    json::Value capabilities = json::Value::object();
    capabilities.set("tools", json::Value::object());
    // the pages of the guide: a fixed list, nothing to subscribe to
    capabilities.set("resources", json::Value::object());
    return capabilities;
}

/// Whether initialize answers this revision by its name.
bool spokenAfterInitialize(std::string_view revision)
{
    return std::find(std::begin(kProtocolRevisions), std::end(kProtocolRevisions), revision) !=
           std::end(kProtocolRevisions);
}

/// Every revision the server speaks, the latest first: the one without
/// initialize, then those initialize answers by name.
json::Value spokenRevisions()
{
    json::Value revisions = json::Value::array();
    revisions.push(kStatelessRevision);
    for (const std::string_view revision : kProtocolRevisions) {
        revisions.push(revision);
    }
    return revisions;
}

/// A result of the revision without initialize: its type, and the server
/// that answers in its _meta.
json::Value completeResult(json::Value result)
{
    json::Value meta = json::Value::object();
    meta.set(std::string(kServerInfoKey), serverInfo());
    result.set("resultType", "complete");
    result.set("_meta", std::move(meta));
    return result;
}

/// A result in the shape of the revision that asked: the revision without
/// initialize adds its type and the server, the older ones take it as it is.
json::Value inRevision(std::string_view revision, json::Value result)
{
    return revision == kStatelessRevision ? completeResult(std::move(result)) : result;
}

/// The same for a result a client may keep, a list or a page read: the
/// revision without initialize says for how long and for whom.
json::Value keptInRevision(std::string_view revision, json::Value result)
{
    if (revision != kStatelessRevision) {
        return result;
    }
    result.set("ttlMs", kKeptMilliseconds);
    result.set("cacheScope", kKeptScope);
    return completeResult(std::move(result));
}

json::Value discoverResult(bool work)
{
    json::Value out = json::Value::object();
    out.set("supportedVersions", spokenRevisions());
    out.set("capabilities", serverCapabilities());
    out.set("instructions", instructionsText(work));
    return keptInRevision(kStatelessRevision, std::move(out));
}

/// The error for a revision the server does not speak: those it speaks and
/// the one asked, from which a client picks and asks again.
json::Value unsupportedData(const std::string& requested)
{
    json::Value data = json::Value::object();
    data.set("supported", spokenRevisions());
    data.set("requested", requested);
    return data;
}

/// The revision initialize answers for these params.
std::string_view answeredRevision(const json::Value& params)
{
    const json::Value& asked = params.get("protocolVersion");
    std::string_view revision = kProtocolRevisions[0];
    for (const std::string_view known : kProtocolRevisions) {
        revision = asked.isString() && asked.asString() == known ? known : revision;
    }
    return asked.isString() && asked.asString() == kRevisionWithBatches ? kRevisionBeforeBatches : revision;
}

json::Value initializeResult(const json::Value& params, bool work)
{
    const std::string_view revision = answeredRevision(params);
    json::Value out = json::Value::object();
    out.set("protocolVersion", revision);
    out.set("capabilities", serverCapabilities());
    out.set("serverInfo", serverInfo());
    out.set("instructions", instructionsText(work));
    return out;
}

/// The pages of the guide as resources, in one page. A resource of 2024-11-05
/// has no title and no size.
json::Value resourceList(std::string_view revision)
{
    json::Value resources = json::Value::array();
    for (const GuidePage& page : guidePages()) {
        json::Value resource = json::Value::object();
        resource.set("uri", std::string(kGuideUriPrefix) + std::string(page.id));
        resource.set("name", page.id);
        if (revision != kRevisionBeforeBatches) {
            resource.set("title", page.title);
        }
        resource.set("description", page.summary);
        resource.set("mimeType", "text/markdown");
        if (revision != kRevisionBeforeBatches) {
            resource.set("size", page.text.size());
        }
        resources.push(std::move(resource));
    }
    json::Value out = json::Value::object();
    out.set("resources", std::move(resources));
    return out;
}

/// The page a uri names; null for one the server has no resource of.
const GuidePage* pageOfUri(std::string_view uri)
{
    return uri.starts_with(kGuideUriPrefix) ? findGuidePage(uri.substr(kGuideUriPrefix.size())) : nullptr;
}

json::Value resourceContents(std::string_view uri, const GuidePage& page)
{
    json::Value content = json::Value::object();
    content.set("uri", uri);
    content.set("mimeType", "text/markdown");
    content.set("text", page.text);
    json::Value contents = json::Value::array();
    contents.push(std::move(content));
    json::Value out = json::Value::object();
    out.set("contents", std::move(contents));
    return out;
}

/// The raw text of the member `key` of the JSON object `text`, a valid
/// document, as it stands there; none when the object has no such member.
std::optional<std::string> rawMember(std::string_view text, std::string_view key)
{
    size_t at = skipSpace(text, 0);
    if (at >= text.size() || text[at] != '{') {
        return std::nullopt;
    }
    at = skipSpace(text, at + 1);
    while (at < text.size() && text[at] == '"') {
        const size_t keyEnd = stringEnd(text, at);
        const Result<json::Value> name = json::parse(text.substr(at, keyEnd - at));
        at = skipSpace(text, keyEnd);
        at = skipSpace(text, at + 1); // the colon
        const size_t end = valueEnd(text, at);
        if (name && name->isString() && name->asString() == key) {
            return std::string(text.substr(at, end - at));
        }
        at = skipSpace(text, end);
        at = at < text.size() && text[at] == ',' ? skipSpace(text, at + 1) : text.size();
    }
    return std::nullopt;
}

size_t digitsFrom(std::string_view text, size_t at)
{
    while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
        ++at;
    }
    return at;
}

/// Whether the raw id is a string or a number as JSON spells one: a string
/// with no control character in it, a number with no sign but a minus, no
/// leading zero, digits on both sides of a point. The reader of the tool takes
/// more; an id is written back as it came, so it has to be JSON itself.
bool strictId(std::string_view raw)
{
    if (raw.starts_with('"')) {
        return std::none_of(raw.begin(), raw.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; });
    }
    size_t at = raw.starts_with('-') ? 1 : 0;
    const size_t whole = digitsFrom(raw, at);
    if (whole == at || (raw[at] == '0' && whole > at + 1)) {
        return false;
    }
    at = whole;
    if (at < raw.size() && raw[at] == '.') {
        const size_t fraction = digitsFrom(raw, at + 1);
        if (fraction == at + 1) {
            return false;
        }
        at = fraction;
    }
    if (at < raw.size() && (raw[at] == 'e' || raw[at] == 'E')) {
        at += at + 1 < raw.size() && (raw[at + 1] == '+' || raw[at + 1] == '-') ? 2 : 1;
        const size_t exponent = digitsFrom(raw, at);
        if (exponent == at) {
            return false;
        }
        at = exponent;
    }
    return at == raw.size();
}

} // namespace

ProtocolServer::ProtocolServer(ServeFolders folders, ServeLimits limits, LineRunner run, MessageWriter write)
    : m_folders(std::move(folders)), m_limits(limits), m_run(std::move(run)), m_write(std::move(write)),
      m_tools(toolsFor(m_folders))
{}

ProtocolServer::~ProtocolServer()
{
    {
        const std::lock_guard lock(m_mutex);
        m_closed = true;
        m_waiting.clear();
        m_stop = true;
    }
    m_ready.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

int ProtocolServer::serve(const LineReader& read)
{
    m_worker = std::thread([this]() { work(); });
    bool first = true;
    for (std::optional<std::string> line = read(); line; line = read()) {
        // a byte order mark in front of the input, as an editor or a shell may write one
        if (constexpr std::string_view kMark = "\xEF\xBB\xBF"; first && line->starts_with(kMark)) {
            line->erase(0, kMark.size());
        }
        first = false;
        handleLine(*line);
    }
    {
        const std::lock_guard lock(m_mutex);
        m_closed = true;
    }
    m_ready.notify_all();
    m_worker.join();
    return 0;
}

void ProtocolServer::handleLine(std::string_view line)
{
    try {
        handleMessage(line);
    } catch (const std::exception& e) {
        answerFault(line, e.what());
    } catch (...) {
        answerFault(line, "an exception of no known type");
    }
}

void ProtocolServer::answerFault(std::string_view line, const std::string& what)
{
    // the id of the message when it can still be had, else null; a reply that
    // cannot be written either is let go, and the next line is read
    try {
        const std::optional<std::string> raw = rawMember(line, "id");
        sendError(raw && strictId(*raw) ? *raw : std::string(kNullId), kInternalError, "Internal error: " + what);
    } catch (...) {
    }
}

void ProtocolServer::handleMessage(std::string_view line)
{
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }
    if (line.find_first_not_of(" \t") == std::string_view::npos) {
        return; // no message
    }
    if (!str::isUtf8(line) || line.starts_with("\xEF\xBB\xBF")) {
        // a byte order mark is passed by in front of the input alone (serve)
        sendError(std::string(kNullId), kParseError, "Parse error: the line is not UTF-8 text of JSON");
        return;
    }
    const Result<json::Value> message = json::parse(line);
    if (!message) {
        sendError(std::string(kNullId), kParseError, "Parse error: " + message.error().message);
        return;
    }
    if (!message->isObject()) {
        sendError(std::string(kNullId), kInvalidRequest,
                  message->isArray() ? "Invalid Request: a batch is not taken, one message a line"
                                     : "Invalid Request: a message is an object");
        return;
    }
    const json::Value& id = message->get("id");
    const bool hasId = message->has("id");
    if (hasId && !id.isString() && !id.isNumber()) {
        sendError(std::string(kNullId), kInvalidRequest, "Invalid Request: an id is a string or a number");
        return;
    }
    const std::optional<std::string> raw = hasId ? rawMember(line, "id") : std::optional<std::string>(kNullId);
    if (!raw || (hasId && !strictId(*raw))) {
        sendError(std::string(kNullId), kInvalidRequest,
                  "Invalid Request: an id is a string or a number as JSON spells one, written back as it came");
        return;
    }
    const std::string& rawId = *raw;
    if (message->get("jsonrpc").asString("") != "2.0" || !message->get("method").isString()) {
        sendError(rawId, kInvalidRequest, "Invalid Request: a request has jsonrpc 2.0 and a method");
        return;
    }
    if (hasId) {
        handleRequest(rawId, id, *message);
    } else {
        handleNotification(*message);
    }
}

void ProtocolServer::handleRequest(const std::string& rawId, const json::Value& id, const json::Value& message)
{
    const std::string& method = message.get("method").asString();
    const json::Value& params = message.get("params");
    const json::Value& meta = params.get("_meta");
    const json::Value& asked = meta.get(kRevisionKey);
    const bool olderEra = !meta.has(kRevisionKey) || (asked.isString() && spokenAfterInitialize(asked.asString()));
    if (method == "initialize") {
        m_initialized = true;
        m_revision = answeredRevision(params);
        sendResult(rawId, initializeResult(params, m_folders.work.has_value()));
    } else if (method == "server/discover" || !olderEra) {
        handleStateless(rawId, id, message);
    } else if (method == "ping") {
        sendResult(rawId, json::Value::object());
    } else if (!m_initialized) {
        sendError(rawId, kInvalidRequest, "Invalid Request: " + method + " before initialize");
    } else {
        handleServed(rawId, id, message, m_revision);
    }
}

void ProtocolServer::handleStateless(const std::string& rawId, const json::Value& id, const json::Value& message)
{
    const std::string& method = message.get("method").asString();
    const json::Value& meta = message.get("params").get("_meta");
    const json::Value& asked = meta.get(kRevisionKey);
    if (!asked.isString() || !meta.get(kCapabilitiesKey).isObject()) {
        sendError(rawId, kInvalidParams,
                  "Invalid params: a request of the revision " + std::string(kStatelessRevision) + " carries " +
                      std::string(kRevisionKey) + ", a string, and " + std::string(kCapabilitiesKey) +
                      ", an object, in its _meta");
        return;
    }
    const std::string& revision = asked.asString();
    if (revision != kStatelessRevision && !spokenAfterInitialize(revision)) {
        sendError(rawId, kUnsupportedRevision, "Unsupported protocol version", unsupportedData(revision));
    } else if (method == "server/discover") {
        sendResult(rawId, discoverResult(m_folders.work.has_value()));
    } else if (method == "ping") {
        // the revision without initialize has no ping
        sendError(rawId, kMethodNotFound, "Method not found: " + method);
    } else {
        handleServed(rawId, id, message, kStatelessRevision);
    }
}

void ProtocolServer::handleServed(const std::string& rawId, const json::Value& id, const json::Value& message,
                                  std::string_view revision)
{
    const std::string& method = message.get("method").asString();
    const json::Value& params = message.get("params");
    if (method == "tools/list") {
        if (params.has("cursor")) {
            sendError(rawId, kInvalidParams, "Invalid params: the list of the tools is one page, it has no cursor");
            return;
        }
        json::Value tools = json::Value::array();
        for (const Tool& tool : m_tools) {
            tools.push(toolJson(tool));
        }
        json::Value result = json::Value::object();
        result.set("tools", std::move(tools));
        sendResult(rawId, keptInRevision(revision, std::move(result)));
    } else if (method == "tools/call") {
        handleCall(rawId, id, params, revision);
    } else if (method.starts_with("resources/")) {
        handleResource(rawId, method, params, revision);
    } else {
        sendError(rawId, kMethodNotFound, "Method not found: " + method);
    }
}

void ProtocolServer::handleResource(const std::string& rawId, const std::string& method, const json::Value& params,
                                    std::string_view revision)
{
    if (method == "resources/list") {
        if (params.has("cursor")) {
            sendError(rawId, kInvalidParams, "Invalid params: the list of the resources is one page, it has no cursor");
            return;
        }
        sendResult(rawId, keptInRevision(revision, resourceList(revision)));
    } else if (method == "resources/templates/list") {
        // every page has a uri of its own: no template
        json::Value result = json::Value::object();
        result.set("resourceTemplates", json::Value::array());
        sendResult(rawId, keptInRevision(revision, std::move(result)));
    } else if (method == "resources/read") {
        const json::Value& uri = params.get("uri");
        if (!uri.isString()) {
            sendError(rawId, kInvalidParams, "Invalid params: resources/read takes the uri of a resource");
            return;
        }
        const GuidePage* page = pageOfUri(uri.asString());
        if (page == nullptr) {
            json::Value data = json::Value::object();
            data.set("uri", uri.asString());
            sendError(rawId, revision == kStatelessRevision ? kInvalidParams : kResourceNotFound, "Resource not found",
                      data);
            return;
        }
        sendResult(rawId, keptInRevision(revision, resourceContents(uri.asString(), *page)));
    } else {
        sendError(rawId, kMethodNotFound, "Method not found: " + method);
    }
}

void ProtocolServer::handleNotification(const json::Value& message)
{
    if (message.get("method").asString() == "notifications/cancelled") {
        cancel(message.get("params").get("requestId"));
    }
    // notifications/initialized and any other notification need nothing
}

void ProtocolServer::handleCall(const std::string& rawId, const json::Value& id, const json::Value& params,
                                std::string_view revision)
{
    const json::Value& name = params.get("name");
    if (!params.isObject() || !name.isString()) {
        sendError(rawId, kInvalidParams, "Invalid params: tools/call takes the name of a tool");
        return;
    }
    const auto tool = std::find_if(m_tools.begin(), m_tools.end(),
                                   [&name](const Tool& each) { return each.name == name.asString(); });
    if (tool == m_tools.end()) {
        sendError(rawId, kInvalidParams, "Unknown tool: " + name.asString());
        return;
    }
    const json::Value& arguments = params.get("arguments");
    if (params.has("arguments") && !arguments.isObject()) {
        sendError(rawId, kInvalidParams, "Invalid params: the arguments of a call are an object");
        return;
    }
    Result<std::vector<std::string>> line = lineOfCall(*tool, arguments, m_folders);
    if (!line) {
        const auto fault = static_cast<CallFault>(line.error().code);
        sendResult(rawId, inRevision(revision, serverError(callFaultName(fault), line.error().message)));
        return;
    }
    if (const size_t length = wordsLength(*line); length > m_limits.longestWords) {
        sendResult(rawId, inRevision(revision, serverError("arguments", tooLongText(length, m_limits.longestWords))));
        return;
    }
    {
        const std::lock_guard lock(m_mutex);
        m_waiting.push_back({rawId, id, std::move(*line), revision, tool->form != nullptr && tool->form->writes});
    }
    m_ready.notify_one();
}

void ProtocolServer::cancel(const json::Value& id)
{
    const std::lock_guard lock(m_mutex);
    if (m_running && sameId(*m_running, id)) {
        m_stop = true;
        return;
    }
    std::erase_if(m_waiting, [&id](const Call& call) { return sameId(call.id, id); });
}

void ProtocolServer::work()
{
    for (;;) {
        Call call;
        {
            std::unique_lock lock(m_mutex);
            m_ready.wait(lock, [this]() { return m_closed || !m_waiting.empty(); });
            if (m_waiting.empty()) {
                return;
            }
            call = std::move(m_waiting.front());
            m_waiting.pop_front();
            m_running = call.id;
            m_stop = false;
        }
        runCall(call);
    }
}

void ProtocolServer::runCall(const Call& call)
{
    std::optional<Result<ChildRun>> run;
    std::string fault;
    try {
        // a line that writes is read whole, as far as a brief of it is made
        const size_t kept = call.writes ? std::max(kBriefSourceBytes, m_limits.maxResult + 1) : m_limits.maxResult + 1;
        const ChildLimits limits{m_limits.timeout, kept, 4096};
        run = m_run(call.words, limits, m_stop);
    } catch (const std::exception& e) {
        fault = e.what();
    } catch (...) {
        fault = "an exception of no known type";
    }
    bool cancelled = false;
    {
        const std::lock_guard lock(m_mutex);
        cancelled = m_stop.load();
        m_running.reset();
    }
    if (cancelled) {
        return;
    }
    try {
        if (!run) {
            sendError(call.rawId, kInternalError, "Internal error: the call stopped: " + fault);
        } else if (std::optional<json::Value> result = resultOf(*run, call.writes)) {
            sendResult(call.rawId, inRevision(call.revision, std::move(*result)));
        }
    } catch (...) {
        // a reply that cannot be written is let go; the next call runs
    }
}

json::Value ProtocolServer::tooLarge(size_t bytes) const
{
    return serverError("too-large", str::format("the document of the line is {} bytes, over the {} of --max-result, "
                                                "which only the one who starts the server sets; what it wrote is "
                                                "written. Ask for a narrower line: a filter, fewer flags, or a form "
                                                "that writes into the work folder",
                                                bytes, m_limits.maxResult));
}

json::Value ProtocolServer::briefResult(const ChildRun& run) const
{
    if (run.out.size() < run.outBytes) {
        return tooLarge(run.outBytes);
    }
    const Result<json::Value> document = json::parse(withoutCarriageReturns(run.out));
    if (!document || !document->isObject()) {
        return tooLarge(run.outBytes);
    }
    std::string text = json::stringify(briefOf(*document, run.outBytes, m_limits.maxResult));
    if (text.size() > m_limits.maxResult) {
        return tooLarge(run.outBytes);
    }
    return textResult(text, run.code != 0);
}

std::optional<json::Value> ProtocolServer::resultOf(const Result<ChildRun>& run, bool writes) const
{
    if (!run) {
        return serverError("child", "the line could not be started: " + run.error().message);
    }
    if (run->stopped) {
        return std::nullopt;
    }
    if (run->timedOut) {
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(m_limits.timeout).count();
        return serverError("timed-out", str::format("the line ran past {} s (--timeout) and was ended; a file it was "
                                                    "writing may be cut short",
                                                    seconds));
    }
    if (run->outBytes > m_limits.maxResult) {
        return writes ? briefResult(*run) : tooLarge(run->outBytes);
    }
    std::string text = withoutCarriageReturns(run->out);
    const Result<json::Value> document = json::parse(text);
    if (!document || !document->isObject()) {
        std::string tail = withoutCarriageReturns(run->errorTail);
        return serverError("child", str::format("the line ended with {} and printed no JSON document; the end of its "
                                                "stderr: {}",
                                                run->code, tail.empty() ? std::string("(nothing)") : tail));
    }
    return textResult(text, run->code != 0);
}

void ProtocolServer::sendResult(const std::string& rawId, const json::Value& result)
{
    send(R"({"jsonrpc":"2.0","id":)" + rawId + R"(,"result":)" + json::stringify(result, false) + "}");
}

void ProtocolServer::sendError(const std::string& rawId, int code, const std::string& message, const json::Value& data)
{
    json::Value error = json::Value::object();
    error.set("code", code);
    error.set("message", message);
    if (!data.isNull()) {
        error.set("data", data);
    }
    send(R"({"jsonrpc":"2.0","id":)" + rawId + R"(,"error":)" + json::stringify(error, false) + "}");
}

void ProtocolServer::send(const std::string& message)
{
    const std::lock_guard lock(m_writing);
    m_write(message);
}

} // namespace th::cli
