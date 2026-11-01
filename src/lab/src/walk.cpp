#include "walk.hpp"

#include <charconv>
#include <string>

namespace th::lab::walk {
namespace {

/// The next segment of a path and what is left of it.
std::string_view head(std::string_view path, std::string_view& rest)
{
    const size_t slash = path.find('/');
    if (slash == std::string_view::npos) {
        rest = {};
        return path;
    }
    rest = path.substr(slash + 1);
    return path.substr(0, slash);
}

std::optional<u32> idOf(std::string_view segment)
{
    u32 value = 0;
    const char* end = segment.data() + segment.size();
    const std::from_chars_result result = std::from_chars(segment.data(), end, value);
    if (result.ec != std::errc() || result.ptr != end) {
        return std::nullopt;
    }
    return value;
}

/// The last step of a path. `expectRecord` says which reading is tried first:
/// the wrapped record lists of the format hold records, the items of a pack
/// hold plain lists, and a record and a list start with different bytes only
/// often enough to make the order matter.
bool endOn(ByteSpan file, const container::Entry& entry, bool expectRecord, Target& target)
{
    target.span = entry.data;
    if (expectRecord && entry.size() > 5) {
        if (std::optional<container::Record> record = container::parseRecord(file, entry);
            record && !record->list.empty()) {
            target.list = std::move(record->list);
            target.flag = record->flag;
            target.hasFlag = true;
            return true;
        }
    }
    if (std::optional<container::List> list = nested(file, entry)) {
        target.list = std::move(*list);
        return true;
    }
    return false;
}

void step(ByteSpan file, const container::List& list, std::string_view path, bool expectRecord, const Visit& visit,
          const ListVisit& onList)
{
    if (path.empty()) {
        Target target;
        target.list = list;
        target.span = list.bounds;
        visit(target);
        return;
    }
    std::string_view rest;
    const std::string_view segment = head(path, rest);
    const bool anyId = segment == "*";
    const std::optional<u32> wanted = anyId ? std::nullopt : idOf(segment);
    if (!anyId && !wanted) {
        return;
    }
    for (const container::Entry& entry : list.entries) {
        if (wanted && entry.id != *wanted) {
            continue;
        }
        if (rest.empty()) {
            Target target;
            if (endOn(file, entry, expectRecord, target)) {
                visit(target);
            }
            continue;
        }
        if (const std::optional<container::List> inner = nested(file, entry)) {
            if (onList) {
                onList(*inner);
            }
            step(file, *inner, rest, expectRecord, visit, onList);
        }
    }
}

} // namespace

std::optional<container::List> nested(ByteSpan file, const container::Entry& entry)
{
    if (entry.size() == 4) {
        return std::nullopt; // four bytes are always a number in this format
    }
    if (std::optional<container::List> list = container::parseList(file, entry); list && !list->empty()) {
        return list;
    }
    if (entry.size() > 5) {
        if (std::optional<container::Record> record = container::parseRecord(file, entry);
            record && !record->list.empty()) {
            return record->list;
        }
    }
    return std::nullopt;
}

void forEach(ByteSpan file, const container::List& list, std::string_view path, bool expectRecord, const Visit& visit,
             const ListVisit& onList)
{
    step(file, list, path, expectRecord, visit, onList);
}

void forEachEntry(ByteSpan file, const container::List& list, std::string_view path, const EntryVisit& visit,
                  const ListVisit& onList)
{
    std::string_view rest;
    const std::string_view segment = head(path, rest);
    const bool anyId = segment == "*";
    const std::optional<u32> wanted = anyId ? std::nullopt : idOf(segment);
    if (!anyId && !wanted) {
        return;
    }
    for (const container::Entry& entry : list.entries) {
        if (wanted && entry.id != *wanted) {
            continue;
        }
        if (rest.empty()) {
            visit(entry);
            continue;
        }
        if (const std::optional<container::List> inner = nested(file, entry)) {
            if (onList) {
                onList(*inner);
            }
            forEachEntry(file, *inner, rest, visit, onList);
        }
    }
}

bool hasPath(ByteSpan file, const container::List& list, std::string_view path)
{
    std::string_view rest;
    const std::string_view segment = head(path, rest);
    const bool anyId = segment == "*";
    const std::optional<u32> wanted = anyId ? std::nullopt : idOf(segment);
    if (!anyId && !wanted) {
        return false;
    }
    for (const container::Entry& entry : list.entries) {
        if (wanted && entry.id != *wanted) {
            continue;
        }
        if (rest.empty()) {
            return true;
        }
        if (const std::optional<container::List> inner = nested(file, entry)) {
            if (hasPath(file, *inner, rest)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace th::lab::walk
