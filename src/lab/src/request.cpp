#include <th/core/strings.hpp>
#include <th/lab/request.hpp>

#include <charconv>

namespace th::lab {

namespace {

Status parseView(std::string_view value, LabRequest& request)
{
    const std::string name = str::toLower(str::trim(value));
    if (name == "tree") {
        request.view = LabView::Tree;
    } else if (name == "hex") {
        request.view = LabView::Hex;
    } else if (name == "stats") {
        request.view = LabView::Stats;
    } else if (name == "find") {
        request.view = LabView::Find;
    } else {
        return Error("unknown view \"" + name + "\": tree, hex, stats or find is expected");
    }
    return Status::success();
}

Status parseFind(std::string_view value, LabRequest& request)
{
    const size_t colon = value.find(':');
    if (colon == std::string_view::npos) {
        return Error("find expects f32:lo[:hi], i32:N, bytes:<hex digits> or text:<string>");
    }
    const std::string mode = str::toLower(str::trim(value.substr(0, colon)));
    const std::string_view rest = value.substr(colon + 1);
    FindQuery query;
    if (mode == "f32") {
        query.mode = FindQuery::Mode::F32Range;
        if (!parseFloatRange(rest, query.low, query.high)) {
            return Error("find=f32 expects a value or a range, for instance 16 or 0.0001:1000");
        }
    } else if (mode == "i32") {
        query.mode = FindQuery::Mode::I32Equal;
        const std::string number = str::trim(rest);
        const char* first = number.data();
        const char* last = first + number.size();
        if (std::from_chars(first, last, query.value).ptr != last || number.empty()) {
            return Error("find=i32 expects a signed number, for instance -1");
        }
    } else if (mode == "bytes") {
        query.mode = FindQuery::Mode::ByteString;
        if (!parseHexBytes(rest, query.pattern) || query.pattern.empty()) {
            return Error("find=bytes expects an even number of hex digits, for instance 4f4e");
        }
    } else if (mode == "text") {
        query.mode = FindQuery::Mode::Text;
        query.text = rest;
        if (query.text.empty()) {
            return Error("find=text expects a string to look for");
        }
    } else {
        return Error("unknown find mode \"" + mode + "\": f32, i32, bytes or text is expected");
    }
    request.find = std::move(query);
    return Status::success();
}

Status parseOffset(std::string_view value, LabRequest& request)
{
    const std::string number = str::trim(value);
    u64 offset = 0;
    const char* first = number.data();
    const char* last = first + number.size();
    if (number.empty() || std::from_chars(first, last, offset).ptr != last) {
        return Error("offset expects a byte number");
    }
    request.offset = offset;
    return Status::success();
}

} // namespace

const char* labViewName(LabView view)
{
    switch (view) {
    case LabView::Tree: return "tree";
    case LabView::Hex: return "hex";
    case LabView::Stats: return "stats";
    case LabView::Find: return "find";
    }
    return "?";
}

Result<LabRequest> parseLabSwitch(std::string_view text)
{
    const std::vector<std::string> parts = str::split(text, ',');
    LabRequest request;
    for (size_t i = 0; i < parts.size(); ++i) {
        const std::string field = str::trim(parts[i]);
        if (i == 0) {
            request.key = field;
            continue;
        }
        if (field.empty()) {
            continue;
        }
        const size_t equals = field.find('=');
        if (equals == std::string::npos) {
            return Error("unknown field \"" + field + "\": every field behind the key is <name>=<value>");
        }
        const std::string name = str::toLower(str::trim(std::string_view(field).substr(0, equals)));
        const std::string_view value = std::string_view(field).substr(equals + 1);
        Status parsed = Status::success();
        if (name == "view") {
            parsed = parseView(value, request);
        } else if (name == "select") {
            request.select = str::trim(value);
        } else if (name == "find") {
            parsed = parseFind(value, request);
        } else if (name == "offset") {
            parsed = parseOffset(value, request);
        } else {
            parsed = Error("unknown field \"" + name + "\": view, select, find or offset is expected");
        }
        if (!parsed) {
            return parsed.error();
        }
    }
    if (request.key.empty()) {
        return Error("the key of the asset to open is expected in front of the fields");
    }
    return request;
}

} // namespace th::lab
