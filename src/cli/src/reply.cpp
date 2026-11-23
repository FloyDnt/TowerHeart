#include "cli_common.hpp"
#include "description.hpp"

#include <th/core/json.hpp>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>

namespace th::cli {

struct JsonReply::State
{
    std::optional<json::Value> document;
    size_t documents = 0;
    std::string stray;                  // text printed on stdout
    std::string failure;                // the message of the first failure
    std::string fault;                  // "internal: ..." of the first fault of the tool
    std::optional<json::Value> refusal; // the error document of a wrong call
};

namespace {

/// The reply open for the line being run; null when none is.
JsonReply::State* openReply = nullptr;

void printDocument(const json::Value& value)
{
    std::fputs((json::stringify(value) + "\n").c_str(), stdout);
}

/// The faults the reply finds in the run itself: text beside the document,
/// more documents than one, none for a run that went well, and a run that
/// ended with a code other than 0 without saying why. The exit code of the
/// run, 1 for such a fault.
int checkRun(const JsonReply::State& state, int code)
{
    const int faulty = code == 0 ? 1 : code;
    if (!state.stray.empty()) {
        faultOfTool("text printed on stdout beside the JSON document: " +
                    state.stray.substr(0, state.stray.find('\n')));
        return faulty;
    }
    if (state.documents > 1) {
        faultOfTool(std::to_string(state.documents) + " JSON documents printed for one line");
        return faulty;
    }
    if (code == 0 && state.documents == 0) {
        faultOfTool("the run ended with 0 and printed no JSON document");
        return faulty;
    }
    const bool said = code == 2 ? state.refusal.has_value() : !state.failure.empty();
    if (code != 0 && !said && state.fault.empty()) {
        faultOfTool(str::format("the run ended with {} and gave no error", code));
        return faulty;
    }
    return code;
}

/// The one document of a run that ended with `code`: a run that failed with a
/// result of its own keeps the members of its document beside `error`.
json::Value answerOf(const JsonReply::State& state, int code)
{
    if (!state.fault.empty()) {
        return errorJson("internal", state.fault);
    }
    if (code == 2) {
        return *state.refusal;
    }
    if (code == 0) {
        return *state.document;
    }
    json::Value out = errorJson("failed", state.failure);
    if (state.document && state.document->isObject()) {
        for (const auto& [key, value] : state.document->asObject()) {
            out.set(key, value);
        }
    }
    return out;
}

} // namespace

void print(const std::string& text)
{
    if (openReply != nullptr) {
        openReply->stray += text;
        return;
    }
    std::fputs(text.c_str(), stdout);
}

int fail(const std::string& message)
{
    std::fprintf(stderr, "error: %s\n", message.c_str());
    if (openReply != nullptr && openReply->failure.empty()) {
        openReply->failure = message;
    }
    return 1;
}

void warn(const std::string& message)
{
    std::fprintf(stderr, "warning: %s\n", message.c_str());
}

void printJson(const json::Value& value)
{
    if (openReply == nullptr) {
        printDocument(value);
        return;
    }
    ++openReply->documents;
    if (!openReply->document) {
        openReply->document = value;
    }
}

int faultOfTool(const std::string& message)
{
    std::fprintf(stderr, "error: internal: %s\n", message.c_str());
    if (openReply != nullptr && openReply->fault.empty()) {
        openReply->fault = "internal: " + message;
    }
    return 1;
}

void noteRefusal(const std::string& message, const Command* command, std::string_view form)
{
    if (openReply != nullptr && !openReply->refusal) {
        openReply->refusal = refusalJson(message, command, form);
    }
}

json::Value errorJson(std::string_view kind, const std::string& message)
{
    json::Value error = json::Value::object();
    error.set("kind", kind);
    error.set("message", message);
    json::Value out = json::Value::object();
    out.set("error", std::move(error));
    return out;
}

json::Value refusalJson(const std::string& message, const Command* command, std::string_view form)
{
    json::Value usage = json::Value::array();
    if (command != nullptr) {
        for (const Form* each : formsOf(*command)) {
            usage.push(each->usage);
        }
    }
    json::Value out = errorJson("usage", message);
    json::Value& error = out.asObject().front().second;
    error.set("form", form.empty() ? json::Value() : json::Value(form));
    error.set("usage", std::move(usage));
    return out;
}

bool holdsJson(const Args& args)
{
    return std::any_of(args.options.begin(), args.options.end(),
                       [](const auto& option) { return option.first == kJsonOption.name; });
}

JsonReply::JsonReply(bool open)
{
    if (open && openReply == nullptr) {
        m_state = std::make_unique<State>();
        openReply = m_state.get();
    }
}

JsonReply::~JsonReply()
{
    if (m_state && openReply == m_state.get()) {
        openReply = nullptr;
    }
}

int JsonReply::finish(int code)
{
    if (!m_state) {
        return code;
    }
    const int checked = checkRun(*m_state, code);
    openReply = nullptr;
    printDocument(answerOf(*m_state, checked));
    return checked;
}

} // namespace th::cli
