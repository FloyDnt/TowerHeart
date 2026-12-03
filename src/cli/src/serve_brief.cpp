#include "serve_brief.hpp"

#include <string>
#include <utility>

namespace th::cli {

namespace {

/// Whether an object is the report of an edit that made an entity or a record:
/// its `edit` holds a copy or an add.
bool madeSomething(const json::Value& object)
{
    const json::Value& edit = object.get("edit");
    return edit.isObject() && (edit.has("copy") || edit.has("add"));
}

/// The entities and records the copies and adds of `value` made, depth first,
/// each with its label and the id or the chunk it was given.
void collectCreated(const json::Value& value, json::Value& created)
{
    if (value.isArray()) {
        for (const json::Value& item : value.asArray()) {
            collectCreated(item, created);
        }
        return;
    }
    if (!value.isObject()) {
        return;
    }
    if (madeSomething(value)) {
        json::Value made = json::Value::object();
        made.set("label", value.get("label"));
        for (const char* key : {"id", "chunk"}) {
            if (value.has(key) && !value.get(key).isNull()) {
                made.set(key, value.get(key));
            }
        }
        created.push(std::move(made));
    }
    for (const auto& [key, member] : value.asObject()) {
        if (key != "edit") {
            collectCreated(member, created);
        }
    }
}

} // namespace

json::Value briefOf(const json::Value& document, size_t bytes, size_t limit)
{
    json::Value head = json::Value::object();
    head.set("bytes", static_cast<unsigned long long>(bytes));
    head.set("limit", static_cast<unsigned long long>(limit));
    json::Value out = json::Value::object();
    out.set("brief", std::move(head));
    json::Value omitted = json::Value::object();
    for (const auto& [key, member] : document.asObject()) {
        const size_t size = json::stringify(member, false).size();
        if (size <= kBriefMemberBytes || key == "written") {
            out.set(key, member);
            continue;
        }
        json::Value left = json::Value::object();
        left.set("bytes", static_cast<unsigned long long>(size));
        if (member.isArray()) {
            left.set("items", static_cast<unsigned long long>(member.size()));
        }
        omitted.set(key, std::move(left));
    }
    out.set("omitted", std::move(omitted));
    json::Value created = json::Value::array();
    collectCreated(document, created);
    if (created.size() > 0) {
        out.set("created", std::move(created));
    }
    return out;
}

} // namespace th::cli
