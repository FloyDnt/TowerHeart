#include <th/container/list.hpp>
#include <th/core/strings.hpp>
#include <th/lab/find.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <optional>

namespace th::lab {

namespace {

u8 lower(u8 byte)
{
    return static_cast<u8>(std::tolower(static_cast<unsigned char>(byte)));
}

struct Scanner
{
    ByteSpan file;
    const FindQuery& query;
    Span range;
    Bytes needle;
    bool numeric = false;
    u64 length = 4;
    std::vector<u32> path; // field ids from the root down to the range being scanned
    FindResult result;

    [[nodiscard]] std::string pathText() const
    {
        std::string out;
        for (u32 id : path) {
            out += (out.empty() ? "" : "/") + std::to_string(id);
        }
        return out;
    }

    /// The path with its middle dropped. Wrapped records carry their index as
    /// the field id, so a full path is unique per record and a summary over
    /// full paths would have one line per hit; the branch and the field id are
    /// what a survey is after.
    [[nodiscard]] std::string summaryKey() const
    {
        if (path.size() <= 2) {
            return pathText();
        }
        return std::to_string(path.front()) + "/../" + std::to_string(path.back());
    }

    void takeContext(u64 at, FindHit& hit) const
    {
        const u64 from = at > range.offset + query.context ? at - query.context : range.offset;
        hit.before.assign(file.begin() + static_cast<size_t>(from), file.begin() + static_cast<size_t>(at));
        const u64 matchEnd = std::min<u64>(at + length, range.end);
        hit.match.assign(file.begin() + static_cast<size_t>(at), file.begin() + static_cast<size_t>(matchEnd));
        const u64 to = std::min<u64>(matchEnd + query.context, range.end);
        hit.after.assign(file.begin() + static_cast<size_t>(matchEnd), file.begin() + static_cast<size_t>(to));
    }

    void scan(u32 id, Span span)
    {
        if (span.size() < length) {
            return;
        }
        if (query.fieldsOnly && numeric && span.size() != 4) {
            return;
        }
        const u64 step = numeric && (query.alignedOnly || query.fieldsOnly) ? 4 : 1;
        const u64 last = span.end - length;
        for (u64 at = span.offset; at <= last; at += step) {
            bool match = false;
            i32 asI32 = 0;
            f32 asF32 = 0.0f;
            if (numeric) {
                std::memcpy(&asI32, file.data() + at, 4);
                std::memcpy(&asF32, file.data() + at, 4);
                match = query.mode == FindQuery::Mode::I32Equal
                            ? asI32 == query.value
                            : (!std::isnan(asF32) && asF32 >= query.low && asF32 <= query.high);
            } else if (query.caseSensitive) {
                match = std::memcmp(file.data() + at, needle.data(), needle.size()) == 0;
            } else {
                match = true;
                for (size_t i = 0; i < needle.size() && match; ++i) {
                    match = lower(file[static_cast<size_t>(at) + i]) == lower(needle[i]);
                }
            }
            if (!match) {
                continue;
            }
            ++result.total;
            const std::string where = query.fieldsOnly ? pathText() : std::string();
            if (query.fieldsOnly) {
                ++result.perPath[summaryKey()];
            }
            if (query.maxHits && result.hits.size() >= query.maxHits) {
                result.truncated = true;
                continue;
            }
            FindHit hit;
            hit.offset = at;
            hit.fieldId = id;
            hit.fieldSize = span.size();
            hit.fieldPath = where;
            hit.asI32 = asI32;
            hit.asF32 = asF32;
            if (!numeric) {
                hit.text = str::utf8FromFileBytes(
                    std::string_view(reinterpret_cast<const char*>(file.data() + at), static_cast<size_t>(length)));
            }
            takeContext(at, hit);
            result.hits.push_back(std::move(hit));
        }
    }

    /// Descends the same way the structure tree does, scanning the leaves. A
    /// four byte range is always a leaf: that is how the format spells a
    /// number, and a one entry list would read out of the same bytes.
    void walk(u32 id, Span span, int depth)
    {
        if (span.empty()) {
            return;
        }
        if (span.size() != 4 && depth < query.maxDepth) {
            std::optional<container::List> list = container::parseList(file, span);
            if (!list || list->empty()) {
                list.reset();
                if (span.size() > 5) {
                    std::optional<container::Record> record = container::parseRecord(file, span);
                    if (record && !record->list.empty()) {
                        list = std::move(record->list);
                    }
                }
            }
            if (list) {
                for (const container::Entry& entry : list->entries) {
                    path.push_back(entry.id);
                    walk(entry.id, entry.data, depth + 1);
                    path.pop_back();
                }
                return;
            }
        }
        scan(id, span);
    }
};

} // namespace

Result<FindResult> findValues(ByteSpan file, Span span, const FindQuery& query)
{
    Scanner scanner{file, query, {}, {}, false, 4, {}, {}};
    scanner.range = Span{std::min<u64>(span.offset, file.size()), std::min<u64>(span.end, file.size())};
    scanner.result.span = scanner.range;
    if (scanner.range.empty()) {
        return scanner.result;
    }

    switch (query.mode) {
    case FindQuery::Mode::ByteString:
        scanner.needle = query.pattern;
        if (scanner.needle.empty()) {
            return Error("the byte pattern is empty");
        }
        break;
    case FindQuery::Mode::Text:
        if (query.text.empty()) {
            return Error("the search string is empty");
        }
        scanner.needle.assign(query.text.begin(), query.text.end());
        break;
    default: break;
    }
    scanner.numeric = query.mode == FindQuery::Mode::F32Range || query.mode == FindQuery::Mode::I32Equal;
    scanner.length = scanner.numeric ? 4 : scanner.needle.size();
    if (scanner.range.size() < scanner.length) {
        return scanner.result;
    }

    if (query.fieldsOnly) {
        std::optional<container::List> root = container::parseList(file, scanner.range);
        if ((!root || root->empty()) && scanner.range.size() > 5) {
            std::optional<container::Record> record = container::parseRecord(file, scanner.range);
            if (record && !record->list.empty()) {
                root = std::move(record->list);
            }
        }
        if (!root || root->empty()) {
            return Error("the range does not start with a list or a record");
        }
        scanner.walk(0, scanner.range, 0);
    } else {
        scanner.scan(0, scanner.range);
    }
    return scanner.result;
}

bool parseFloatRange(std::string_view text, f32& low, f32& high)
{
    const std::string trimmed = str::trim(text);
    if (trimmed.empty()) {
        return false;
    }
    const size_t colon = trimmed.find(':');
    const std::string first = colon == std::string::npos ? trimmed : trimmed.substr(0, colon);
    const std::string second = colon == std::string::npos ? trimmed : trimmed.substr(colon + 1);
    try {
        size_t used = 0;
        low = std::stof(first, &used);
        if (used != first.size()) {
            return false;
        }
        high = std::stof(second, &used);
        if (used != second.size()) {
            return false;
        }
    } catch (...) {
        return false;
    }
    if (low > high) {
        std::swap(low, high);
    }
    return true;
}

bool parseHexBytes(std::string_view text, Bytes& out)
{
    std::string digits;
    for (char c : text) {
        if (c == ' ' || c == '_' || c == ':') {
            continue;
        }
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
        digits += c;
    }
    if (digits.empty() || digits.size() % 2 != 0) {
        return false;
    }
    out.clear();
    out.reserve(digits.size() / 2);
    for (size_t i = 0; i < digits.size(); i += 2) {
        out.push_back(static_cast<u8>(std::stoul(digits.substr(i, 2), nullptr, 16)));
    }
    return true;
}

} // namespace th::lab
