#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/core/strings.hpp>
#include <th/interface/layout.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <span>

namespace th::lab {

namespace {

using container::Entry;
using container::List;

/// Parses spent on the way down to a record before the search gives up; the
/// deepest record of the game sits about twenty lists down.
constexpr size_t kSearchBudget = 200'000;
constexpr size_t kMaxDepth = 64;

/// The bytes in front of the list a record keeps: its four class bytes.
constexpr u64 kRecordPrefix = 4;

// --- the place of a field ---

/// The list a step leads into: the entry `step.entry` of `list`, read from
/// `step.prefix` bytes into it. Four bytes are always a number in this format,
/// and an empty list holds nothing to step into.
std::optional<List> listIn(ByteSpan file, const List& list, const RouteStep& step)
{
    const Entry& e = list.entries[step.entry];
    if (e.size() <= step.prefix || (step.prefix == 0 && e.size() == 4)) {
        return std::nullopt;
    }
    std::optional<List> inner = container::parseList(file, Span{e.data.offset + step.prefix, e.data.end});
    if (!inner || inner->empty()) {
        return std::nullopt;
    }
    return inner;
}

/// Every way down from `list` to the entry whose bytes are exactly `target`.
/// An entry that holds the target is read both as a list and as a record (a
/// list behind four class bytes), and both readings are followed, so a record
/// that two readings of the bytes reach is not taken for one of them.
void routesTo(ByteSpan file, const List& list, Span target, std::vector<RouteStep>& route,
              std::vector<std::vector<RouteStep>>& found, size_t& budget)
{
    if (route.size() >= kMaxDepth) {
        return;
    }
    for (size_t i = 0; i < list.entries.size(); ++i) {
        const Entry& e = list.entries[i];
        if (e.data.offset > target.offset || target.end > e.data.end) {
            continue;
        }
        if (e.data.offset == target.offset && e.data.end == target.end) {
            route.push_back({i, 0});
            found.push_back(route);
            route.pop_back();
            continue;
        }
        for (const u64 prefix : {u64{0}, kRecordPrefix}) {
            if (budget == 0) {
                return;
            }
            --budget;
            const std::optional<List> inner = listIn(file, list, RouteStep{i, prefix});
            if (!inner) {
                continue;
            }
            route.push_back({i, prefix});
            routesTo(file, *inner, target, route, found, budget);
            route.pop_back();
        }
    }
}

bool isFieldId(std::string_view segment)
{
    return !segment.empty() && std::all_of(segment.begin(), segment.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::optional<u32> fieldId(std::string_view segment)
{
    u32 value = 0;
    const char* end = segment.data() + segment.size();
    if (!isFieldId(segment) || std::from_chars(segment.data(), end, value).ptr != end) {
        return std::nullopt;
    }
    return value;
}

/// The names of the classes, for an error.
std::string classNames(const std::vector<const ClassSchema*>& classes)
{
    std::string names;
    for (const ClassSchema* schema : classes) {
        names += (names.empty() ? "" : ", ") + std::string(schema->name);
    }
    return names;
}

/// The schema entry `text` names in one of `classes`, the first class that
/// names it winning: a path of the schema, "*" filled in, or the name of a
/// field; a path no class names itself may still be named by a class nested
/// in one of them at an outer path (namedField()). The concrete path goes to
/// `path`.
Result<std::pair<const ClassSchema*, const FieldEntry*>> resolveField(const std::vector<const ClassSchema*>& classes,
                                                                      std::string_view text, std::string& path)
{
    if (text.empty()) {
        return Error("no field was named");
    }
    const bool byPath = text.front() >= '0' && text.front() <= '9';
    for (const ClassSchema* schema : classes) {
        for (const FieldEntry& field : schema->fields) {
            if (byPath ? !pathMatches(field.path, text) : !str::iequals(field.name, text)) {
                continue;
            }
            const std::string_view concrete = byPath ? text : field.path;
            if (concrete.find('*') != std::string_view::npos) {
                return Error(
                    str::format("the field {} sits at {}; give its path with the * filled in", field.name, field.path));
            }
            for (const std::string& segment : str::split(concrete, '/')) {
                if (!fieldId(segment)) {
                    return Error(str::format("{} is not a field path: ids separated by slashes, 1/16", concrete));
                }
            }
            path = std::string(concrete);
            return std::pair{schema, &field};
        }
    }
    // the last class first: the system tables of a pack name their items
    // before a namespace, which may stand at any item of the pack
    for (auto it = classes.rbegin(); byPath && it != classes.rend(); ++it) {
        if (const NamedField nested = namedField(**it, text); nested.schema != nullptr) {
            path = std::string(text);
            return std::pair{nested.schema, nested.field};
        }
    }
    return Error(str::format("the schema of {} names no field {}, so nothing says how to read a value there",
                             classNames(classes), text));
}

/// The place of the entry `id` in `list`; refused when the list holds none or
/// holds it twice. `walked` is the path up to it, for the error.
Result<size_t> entryIndex(const List& list, u32 id, std::string_view walked, std::string_view what)
{
    size_t index = list.entries.size();
    for (size_t i = 0; i < list.entries.size(); ++i) {
        if (list.entries[i].id != id) {
            continue;
        }
        if (index != list.entries.size()) {
            return Error(str::format("the list holds field {} twice, so the path does not name one", walked));
        }
        index = i;
    }
    if (index == list.entries.size()) {
        return Error(str::format("{} holds no field {}", what, walked));
    }
    return index;
}

/// The list the entry at `index` of `list` holds, read as a list first and as
/// a record second, the step put onto `route`; none when it holds no list.
std::optional<List> enterEntry(ByteSpan file, const List& list, size_t index, std::vector<RouteStep>& route)
{
    for (const u64 prefix : {u64{0}, kRecordPrefix}) {
        if (std::optional<List> inner = listIn(file, list, RouteStep{index, prefix})) {
            route.push_back({index, prefix});
            return inner;
        }
    }
    return std::nullopt;
}

/// Steps from `list` along `path`: the entry of every segment, read as a list
/// before the last one (a list first, then a record, as the lab walk reads a
/// field path); the last step names the field.
Status walkPath(ByteSpan file, List list, std::string_view path, std::string_view what, std::vector<RouteStep>& route)
{
    const std::vector<std::string> segments = str::split(path, '/');
    std::string walked;
    for (size_t s = 0; s < segments.size(); ++s) {
        const std::optional<u32> id = fieldId(segments[s]);
        if (!id) {
            return Error(str::format("{} is not a field path", path));
        }
        walked += (walked.empty() ? "" : "/") + segments[s];
        Result<size_t> index = entryIndex(list, *id, walked, what);
        if (!index) {
            return index.error();
        }
        if (s + 1 == segments.size()) {
            route.push_back({*index, 0});
            return Status::success();
        }
        std::optional<List> inner = enterEntry(file, list, *index, route);
        if (!inner) {
            return Error(str::format("field {} holds no list to go on into", walked));
        }
        list = std::move(*inner);
    }
    return Error("an empty field path names no field");
}

/// The classes a record of `flag` is read in: its own class, then the
/// families its bytes belong to, the most specific first.
std::vector<const ClassSchema*> classesOf(const std::array<u8, 4>& flag, Scope scope)
{
    std::vector<const ClassSchema*> out;
    for (const ClassSchema& schema : allClasses()) {
        if (schema.flagged && schema.scope == scope && schema.flag.matches(flag)) {
            out.push_back(&schema);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const ClassSchema* a, const ClassSchema* b) {
        return a->flag.fixedBytes() > b->flag.fixedBytes();
    });
    return out;
}

// --- reading and writing values ---

/// Text blocks: a field whose text fills it, with the size kept by another
/// field of the same list.
struct TextBlockField
{
    std::string_view className;
    std::string_view path;
    u32 sizeId;
};

/// Item 28 of a pack and items 82-85 and 90 of System.psp: {10 source path,
/// 11 size, 12 text}; field 11 equals the size of field 12, its NUL counted,
/// on all 123 blocks of the game. Item 88 of System.psp, the multiplayer
/// maps, is {10 size, 11 text} the same way.
constexpr TextBlockField kTextBlocks[] = {{"pack", "28/12", 11},         {"systemTables", "82/12", 11},
                                          {"systemTables", "83/12", 11}, {"systemTables", "84/12", 11},
                                          {"systemTables", "85/12", 11}, {"systemTables", "90/12", 11},
                                          {"systemTables", "88/11", 10}};

const TextBlockField* textBlockOf(const ClassSchema& schema, std::string_view path)
{
    for (const TextBlockField& block : kTextBlocks) {
        if (schema.name == block.className && path == block.path) {
            return &block;
        }
    }
    return nullptr;
}

/// Bytes a value of a fixed size type takes; zero for the others.
size_t fixedSize(FieldType type)
{
    switch (type) {
    case FieldType::Byte:
    case FieldType::Bool8: return 1;
    case FieldType::Int32:
    case FieldType::UInt32:
    case FieldType::Id:
    case FieldType::Float32: return 4;
    case FieldType::UInt64: return 8;
    case FieldType::Vec3: return 12;
    case FieldType::Quaternion:
    case FieldType::Sphere: return 16;
    case FieldType::Box: return 60;
    default: return 0;
    }
}

bool isListType(FieldType type)
{
    return type == FieldType::List || type == FieldType::Ref || type == FieldType::Record ||
           type == FieldType::Records || type == FieldType::Empty;
}

bool isFloatType(FieldType type)
{
    return type == FieldType::Float32 || type == FieldType::Vec3 || type == FieldType::Quaternion ||
           type == FieldType::Sphere || type == FieldType::Box || type == FieldType::Floats;
}

/// Types whose bytes are written as hex.
bool isHexType(FieldType type)
{
    return type == FieldType::Bytes || type == FieldType::Strings || type == FieldType::Color ||
           type == FieldType::Colors;
}

template <typename T>
T load(ByteSpan bytes, size_t at)
{
    T value{};
    std::memcpy(&value, bytes.data() + at, sizeof(T));
    return value;
}

template <typename T>
void store(Bytes& out, T value)
{
    const size_t at = out.size();
    out.resize(at + sizeof(T));
    std::memcpy(out.data() + at, &value, sizeof(T));
}

/// Nine significant digits bring every finite float back to its bits; the
/// rest (a NaN with its payload) goes out as the bits themselves.
std::string floatText(f32 value)
{
    char text[48];
    std::snprintf(text, sizeof(text), "%.9g", static_cast<double>(value));
    f32 back = 0.0f;
    const char* end = text + std::strlen(text);
    if (std::isfinite(value) && std::from_chars(text, end, back).ptr == end &&
        std::bit_cast<u32>(back) == std::bit_cast<u32>(value)) {
        return text;
    }
    std::snprintf(text, sizeof(text), "0x%08X", std::bit_cast<u32>(value));
    return text;
}

std::string trimmed(std::string_view text)
{
    return str::trim(text);
}

bool isHexPrefix(std::string_view text)
{
    return text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
}

Result<u64> parseHex(std::string_view digits, std::string_view what)
{
    u64 value = 0;
    const char* end = digits.data() + digits.size();
    const std::from_chars_result result = std::from_chars(digits.data(), end, value, 16);
    if (result.ec != std::errc() || result.ptr != end) {
        return Error(str::format("{} is not a hexadecimal number", what));
    }
    return value;
}

/// A float as typed, or its bits as 0x followed by eight hex digits.
Result<f32> parseFloat(std::string_view text)
{
    if (isHexPrefix(text)) {
        Result<u64> bits = parseHex(text.substr(2), text);
        if (!bits || *bits > 0xFFFFFFFFu) {
            return Error(str::format("{} is not the bits of a float: 0x and at most eight hex digits", text));
        }
        return std::bit_cast<f32>(static_cast<u32>(*bits));
    }
    const std::string_view digits = !text.empty() && text.front() == '+' ? text.substr(1) : text;
    f32 value = 0.0f;
    const char* end = digits.data() + digits.size();
    const std::from_chars_result result = std::from_chars(digits.data(), end, value);
    if (digits.empty() || result.ec != std::errc() || result.ptr != end) {
        return Error(str::format("{} is not a number", text));
    }
    return value;
}

/// An integer in decimal, with a sign, or in hex after 0x, between `low` and
/// `high`.
Result<i64> parseInteger(std::string_view text, i64 low, i64 high)
{
    i64 value = 0;
    if (isHexPrefix(text)) {
        Result<u64> bits = parseHex(text.substr(2), text);
        if (!bits || *bits > static_cast<u64>(std::numeric_limits<i64>::max())) {
            return Error(str::format("{} is not a number", text));
        }
        value = static_cast<i64>(*bits);
    } else {
        const std::string_view digits = !text.empty() && text.front() == '+' ? text.substr(1) : text;
        const char* end = digits.data() + digits.size();
        const std::from_chars_result result = std::from_chars(digits.data(), end, value);
        if (digits.empty() || result.ec != std::errc() || result.ptr != end) {
            return Error(str::format("{} is not a whole number", text));
        }
    }
    if (value < low || value > high) {
        return Error(str::format("{} lies outside {} .. {}", text, low, high));
    }
    return value;
}

/// The parts of a vector or an array: numbers separated by commas, spaces,
/// tabs, semicolons or line breaks.
std::vector<std::string> parts(std::string_view text)
{
    std::vector<std::string> out;
    std::string current;
    for (const char c : text) {
        if (c == ',' || c == ' ' || c == '\t' || c == ';' || c == '\r' || c == '\n') {
            if (!current.empty()) {
                out.push_back(std::move(current));
                current.clear();
            }
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) {
        out.push_back(std::move(current));
    }
    return out;
}

Result<Bytes> parseHexBytes(std::string_view text)
{
    std::string digits;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',') {
            continue;
        }
        digits.push_back(c);
    }
    if (isHexPrefix(digits)) {
        digits.erase(0, 2);
    }
    if (digits.size() % 2 != 0) {
        return Error("hex bytes come in pairs of digits");
    }
    Bytes out;
    out.reserve(digits.size() / 2);
    for (size_t i = 0; i < digits.size(); i += 2) {
        u8 byte = 0;
        const char* end = digits.data() + i + 2;
        if (std::from_chars(digits.data() + i, end, byte, 16).ptr != end) {
            return Error(str::format("{} is not a hex byte", digits.substr(i, 2)));
        }
        out.push_back(byte);
    }
    return out;
}

std::string hexText(ByteSpan bytes)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const u8 byte : bytes) {
        out.push_back(kDigits[byte >> 4]);
        out.push_back(kDigits[byte & 15]);
    }
    return out;
}

/// The numbers of a vector or an array as typed, each in four bytes: floats
/// for the float types, i32 for the rest; a fixed size type takes its count.
Result<Bytes> encodeNumbers(FieldType type, std::string_view text)
{
    const size_t size = fixedSize(type);
    const std::vector<std::string> numbers = parts(text);
    if (size != 0 && numbers.size() != size / 4) {
        return Error(str::format("a {} takes {} numbers, {} were given", typeName(type), size / 4, numbers.size()));
    }
    Bytes out;
    for (const std::string& number : numbers) {
        if (isFloatType(type)) {
            Result<f32> value32 = parseFloat(number);
            if (!value32) {
                return value32.error();
            }
            store<f32>(out, *value32);
            continue;
        }
        Result<i64> value32 = parseInteger(number, std::numeric_limits<i32>::min(), std::numeric_limits<i32>::max());
        if (!value32) {
            return value32.error();
        }
        store<i32>(out, static_cast<i32>(*value32));
    }
    return out;
}

/// The four byte values of a vector or an array, separated by commas: i32
/// for an array of ints, floats with nine digits for the rest.
Result<std::string> numbersText(FieldType type, ByteSpan stored)
{
    if (stored.size() % 4 != 0) {
        return Error(str::format("the field holds {} bytes, not a whole number of four byte values", stored.size()));
    }
    std::string out;
    for (size_t at = 0; at < stored.size(); at += 4) {
        out += at == 0 ? "" : ",";
        out += type == FieldType::Ints ? std::to_string(load<i32>(stored, at)) : floatText(load<f32>(stored, at));
    }
    return out;
}

/// A packed colour as #RRGGBB, red the byte at the lowest address, and with
/// an alpha in the fourth byte as #AARRGGBB; any other size as hex bytes.
std::string colorText(ByteSpan stored)
{
    static constexpr char kDigits[] = "0123456789ABCDEF";
    if (stored.size() != 3 && stored.size() != 4) {
        return hexText(stored);
    }
    std::string out = "#";
    const auto put = [&out](u8 byte) {
        out.push_back(kDigits[byte >> 4]);
        out.push_back(kDigits[byte & 15]);
    };
    if (stored.size() == 4 && stored[3] != 0) {
        put(stored[3]);
    }
    for (size_t i = 0; i < 3; ++i) {
        put(stored[i]);
    }
    return out;
}

/// The bytes of #RRGGBB or #AARRGGBB in a colour field of `stored`: three
/// bytes, or four with the alpha last (the one the field holds for #RRGGBB).
Result<Bytes> encodeColor(ByteSpan stored, std::string_view text)
{
    const std::string_view digits = text.substr(1);
    Result<Bytes> bytes = digits.size() == 6 || digits.size() == 8
                              ? parseHexBytes(digits)
                              : Result<Bytes>(Error(str::format("{} is no colour: #RRGGBB or #AARRGGBB", text)));
    if (!bytes) {
        return bytes.error();
    }
    if (stored.size() != 3 && stored.size() != 4) {
        return Error(str::format("the field holds {} bytes, no colour of three or four", stored.size()));
    }
    if (stored.size() == 3 && bytes->size() == 4) {
        return Error(str::format("the field holds three bytes, no room for the alpha of {}", text));
    }
    Bytes out;
    const size_t first = bytes->size() == 4 ? 1 : 0;
    out.assign(bytes->begin() + static_cast<std::ptrdiff_t>(first), bytes->end());
    if (stored.size() == 4) {
        out.push_back(first == 1 ? bytes->front() : stored[3]);
    }
    return out;
}

/// A string the way the game stores most of them: an i32 length, then that
/// many bytes, the NUL that closes it counted when the writer stored one.
struct CountedString
{
    u64 length = 0;
    bool nul = false;
};

Result<CountedString> countedString(ByteSpan stored)
{
    if (stored.size() < 4) {
        return Error(str::format("the field holds {} bytes, too few for the length of a string", stored.size()));
    }
    const i32 length = load<i32>(stored, 0);
    if (length < 0 || static_cast<u64>(length) != stored.size() - 4) {
        return Error(str::format("the field does not hold a counted string: an i32 of {} in front of {} bytes", length,
                                 stored.size() - 4));
    }
    CountedString out;
    out.length = static_cast<u64>(length);
    out.nul = length > 0 && stored[stored.size() - 1] == 0;
    return out;
}

/// The text of a string field without its closing NUL.
Result<ByteSpan> storedText(const FieldCodec& codec, ByteSpan stored)
{
    ByteSpan text = stored;
    if (!codec.textBlock) {
        Result<CountedString> counted = countedString(stored);
        if (!counted) {
            return counted.error();
        }
        text = stored.subspan(4);
    }
    if (!text.empty() && text.back() == 0) {
        text = text.first(text.size() - 1);
    }
    return text;
}

Result<Bytes> encodeString(const FieldCodec& codec, ByteSpan stored, const EditValue& value)
{
    const std::string_view text = value.text;
    if (value.fromFile && text.size() >= 3 && static_cast<u8>(text[0]) == 0xEF && static_cast<u8>(text[1]) == 0xBB &&
        static_cast<u8>(text[2]) == 0xBF) {
        return Error("the value file starts with a UTF-8 byte order mark, which no stored text of the game carries; "
                     "save it without one");
    }
    if (text.find('\0') != std::string_view::npos) {
        return Error("the text holds a NUL byte; the NUL that closes a stored string is kept by the edit itself");
    }
    std::string bytes;
    if (codec.utf8) {
        if (!str::isUtf8(text)) {
            return Error("the text is not UTF-8");
        }
        bytes = std::string(text);
    } else {
        Result<std::string> converted = str::windows1252FromUtf8(text);
        if (!converted) {
            return converted.error();
        }
        bytes = std::move(*converted);
    }
    Bytes out;
    if (codec.textBlock) {
        out.assign(bytes.begin(), bytes.end());
        if (!stored.empty() && stored.back() == 0) {
            out.push_back(0);
        }
        return out;
    }
    Result<CountedString> counted = countedString(stored);
    if (!counted) {
        return counted.error();
    }
    const u64 length = bytes.size() + (counted->nul ? 1 : 0);
    if (length > 0x7FFFFFFFu) {
        return Error("the text is too long for the i32 length of a string");
    }
    out.reserve(4 + length);
    store<i32>(out, static_cast<i32>(length));
    out.insert(out.end(), bytes.begin(), bytes.end());
    if (counted->nul) {
        out.push_back(0);
    }
    return out;
}

// --- derived fields an edit leaves as they are ---

struct DerivedNote
{
    std::string_view className;
    std::string_view path;
    std::string_view note;
};

/// The fields of the schema other fields are counted, sized or bounded from.
constexpr DerivedNote kDerivedNotes[] = {
    {"mesh", "1/10/22", "1/10/21, the index count, the boxes 1/14 and 1/16 and the BVH 1/15 keep their values"},
    {"mesh", "1/11/22",
     "1/11/21, the vertex count, the boxes 1/14 and 1/16, the BVH 1/15 and the box and sphere of the models that draw "
     "the mesh keep their values"},
    {"mesh", "1/13/22", "1/13/21, the local node count, keeps its value"},
    {"mesh", "1/13/24/22", "1/13/24/21, the matrix count, keeps its value"},
    {"mesh", "1/13/25/22", "1/13/25/21, the box count, keeps its value"},
    {"mesh", "1/15/21", "1/15/20, the node count, keeps its value"},
    {"mesh", "1/15/22/23", "1/15/22/22, the triangle count, keeps its value"},
    {"model", "33/22", "33/21, the bone count, keeps its value"},
    {"boneMap", "23", "22, the count, keeps its value"},
    {"track", "24/22", "24/21, the position count, keeps its value"},
    {"track", "25/21/23", "25/21/22, the frame count, and the sign bits 25/21/24 keep their values"},
    {"mipLevel", "22", "20 and 21, the width and the height, keep their values"},
    {"vertexShader", "1/61", "1/60 and 61, the size of the byte code, keep their values"},
    {"pixelShader", "1/61", "1/60 and 61, the size of the byte code, keep their values"},
    {"map", "20/33",
     "20/30 and 20/31, the size of the grid, the cover mask 20/37 and the sectors 20/39 keep their "
     "values"},
    {"mapState", "21/22/23", "21/22/22, the count, keeps its value"},
    {"mapState", "21/23/23", "21/23/22, the count, keeps its value"},
    {"structurePiece", "60", "set by hand, it may disagree with the position, which sets it again when it moves"},
};

/// The edit on the file of the kind at hand: a pack recomputes its payload
/// size, a map goes through its two lists, a bare list is the file.
Result<container::EntryReplacement> editIn(const EditableFile& file, std::span<const container::ChainStep> chain,
                                           const container::EntryEdit& edit)
{
    switch (file.kind) {
    case container::FileKind::ResourcePack: return container::editEntryInPack(file.bytes(), chain, edit);
    case container::FileKind::MapFile: return map::editEntryInMapFile(file.bytes(), chain, edit);
    case container::FileKind::BareList: return container::editEntryInBareList(file.bytes(), chain, edit);
    default: return Error("no writer for this kind of file");
    }
}

Result<container::EntryReplacement> replaceIn(const EditableFile& file, std::span<const container::ChainStep> chain,
                                              ByteSpan bytes)
{
    return editIn(file, chain, container::EntryEdit{container::EntryEditKind::Replace, 0, bytes});
}

/// The entry `id` of the list that holds the field of `place` replaced by
/// `bytes`: the file after, and the bytes the entry held.
struct SiblingEdit
{
    Bytes file;
    Bytes before;
};

Result<SiblingEdit> replaceSibling(const EditableFile& file, const FieldPlace& place, u32 id, ByteSpan bytes)
{
    Result<std::vector<container::ChainStep>> chain = chainOf(file, place);
    if (!chain) {
        return chain.error();
    }
    const List& holder = chain->back().list;
    size_t index = holder.entries.size();
    for (size_t i = 0; i < holder.entries.size(); ++i) {
        if (holder.entries[i].id == id) {
            index = i;
            break;
        }
    }
    if (index == holder.entries.size()) {
        return Error(str::format("the list of the field has no entry {}", id));
    }
    chain->back().entry = index;
    const Entry& entry = holder.entries[index];
    SiblingEdit out;
    out.before.assign(file.bytes().begin() + static_cast<std::ptrdiff_t>(entry.offset()),
                      file.bytes().begin() + static_cast<std::ptrdiff_t>(entry.data.end));
    Result<container::EntryReplacement> replaced = replaceIn(file, *chain, bytes);
    if (!replaced) {
        return replaced.error();
    }
    out.file = std::move(replaced->bytes);
    return out;
}

/// The classes whose field 20 is the position of a placed entity and whose
/// fields 22 and 23 are its navigation cell.
bool isEntityClass(std::string_view className)
{
    return className == "entity" || className == "pointLight" || className == "environmentZone" ||
           className == "structurePiece";
}

/// The navigation cell of a position: twice the coordinate, rounded down
/// (55 009 of the 55 146 pairs of the game agree with it).
i32 navigationCell(f32 coordinate)
{
    return static_cast<i32>(std::floor(2.0 * static_cast<double>(coordinate)));
}

/// The chunk `[namespace]kind\index` split into its prefix up to the
/// backslash and its index.
struct ChunkParts
{
    std::string prefix; // "[15]0\"
    u32 index = 0;
};

std::optional<ChunkParts> splitChunk(std::string_view chunk)
{
    const size_t slash = chunk.rfind('\\');
    if (chunk.empty() || chunk.front() != '[' || chunk.find(']') == std::string_view::npos ||
        slash == std::string_view::npos || slash + 1 == chunk.size()) {
        return std::nullopt;
    }
    const std::string_view digits = chunk.substr(slash + 1);
    u32 index = 0;
    const char* end = digits.data() + digits.size();
    if (!isFieldId(digits) || std::from_chars(digits.data(), end, index).ptr != end) {
        return std::nullopt;
    }
    return ChunkParts{std::string(chunk.substr(0, slash + 1)), index};
}

std::string spanText(Span span)
{
    return str::format("{}..{}", span.offset, span.end);
}

} // namespace

bool isEncryptedText(const EditableFile& file)
{
    return file.extension == "8ld" && file.tops.empty();
}

Result<EditableFile> openEditable(Bytes data, std::string_view extension)
{
    return openEditable(std::make_shared<const Bytes>(std::move(data)), extension);
}

Result<EditableFile> openEditable(std::shared_ptr<const Bytes> data, std::string_view extension)
{
    if (!data) {
        return Error("no bytes to open");
    }
    EditableFile file;
    file.extension = str::toLower(!extension.empty() && extension.front() == '.' ? extension.substr(1) : extension);
    const ByteSpan bytes(*data);
    if (container::isPackedPack(bytes)) {
        return Error("a console pack cannot be written back: there is no compressor for its packed form");
    }
    if (file.extension == "8ld") {
        // "M8LD", the seed byte, the ciphered text: no list to walk
        if (bytes.size() < 5 || std::memcmp(bytes.data(), "M8LD", 4) != 0) {
            return Error("not an encrypted text file: the magic M8LD is missing");
        }
        file.kind = container::FileKind::Unknown;
        file.data = std::move(data);
        return file;
    }
    file.kind = container::detectFileKind(bytes.first(std::min<size_t>(bytes.size(), 512)), bytes.size());
    switch (file.kind) {
    case container::FileKind::ResourcePack: {
        if (bytes.size() <= container::PackHeader::kSize) {
            return Error("the file is too small to be a pack");
        }
        std::optional<List> top =
            container::parseList(bytes, Span{container::PackHeader::kSize, container::listsEnd(bytes)});
        if (!top) {
            return Error("the top list of the pack is malformed");
        }
        file.tops.push_back(std::move(*top));
        break;
    }
    case container::FileKind::MapFile: {
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        if (!layout) {
            return layout.error();
        }
        file.tops.push_back(std::move(layout->header));
        file.tops.push_back(std::move(layout->main));
        break;
    }
    case container::FileKind::BareList: {
        std::optional<List> list = container::parseList(bytes, Span{0, bytes.size()});
        if (!list) {
            return Error("the file does not parse as a list");
        }
        file.tops.push_back(std::move(*list));
        break;
    }
    default: return Error(str::format("no writer for a file of the kind {}", container::fileKindName(file.kind)));
    }
    file.data = std::move(data);
    return file;
}

Result<RecordPlace> findRecord(const EditableFile& file, Span record, Scope scope)
{
    const ByteSpan bytes = file.bytes();
    if (record.end > bytes.size() || record.offset + 5 > record.end) {
        return Error(str::format("the record at bytes {} does not lie inside the file of {} bytes", spanText(record),
                                 bytes.size()));
    }
    RecordPlace place;
    std::vector<std::vector<RouteStep>> found;
    for (size_t t = 0; t < file.tops.size() && found.empty(); ++t) {
        const List& top = file.tops[t];
        if (record.offset < top.dataBase || record.end > top.bounds.end) {
            continue;
        }
        std::vector<RouteStep> route;
        size_t budget = kSearchBudget;
        routesTo(bytes, top, record, route, found, budget);
        place.top = t;
    }
    if (found.empty()) {
        return Error(str::format("no entry of the lists of the file holds exactly the bytes {}", spanText(record)));
    }
    if (found.size() > 1) {
        return Error(str::format("the bytes {} are reached by {} readings of the lists above them; the edit would not "
                                 "know which lists to lay out again",
                                 spanText(record), found.size()));
    }
    std::optional<container::Record> parsed = container::parseRecord(bytes, record);
    if (!parsed || parsed->list.empty()) {
        return Error(str::format("the bytes {} are not a record", spanText(record)));
    }
    place.route = std::move(found.front());
    place.route.back().prefix = kRecordPrefix;
    place.flag = parsed->flag;
    place.classes = classesOf(parsed->flag, scope);
    if (place.classes.empty()) {
        return Error(str::format("the schema names no class {} of the {} scope", parsed->flagText(), scopeName(scope)));
    }
    return place;
}

namespace {

/// The list of a record: its route followed to its end, past the class bytes.
Result<List> recordList(const EditableFile& file, const RecordPlace& record)
{
    if (record.top >= file.tops.size() || record.route.empty() || record.classes.empty()) {
        return Error("the record place names no record of the file");
    }
    List list = file.tops[record.top];
    for (const RouteStep& step : record.route) {
        if (step.entry >= list.entries.size()) {
            return Error(str::format("the list at byte {} has no entry {}", list.headerOffset, step.entry));
        }
        std::optional<List> inner = listIn(file.bytes(), list, step);
        if (!inner) {
            return Error(str::format("entry {} of the list at byte {} holds no list", list.entries[step.entry].id,
                                     list.headerOffset));
        }
        list = std::move(*inner);
    }
    return list;
}

} // namespace

Result<FieldPlace> placeInRecord(const EditableFile& file, const RecordPlace& record, std::string_view path)
{
    Result<List> list = recordList(file, record);
    if (!list) {
        return list.error();
    }
    FieldPlace place;
    place.top = record.top;
    place.route = record.route;
    place.inRecord = true;
    place.flag = record.flag;
    Result<std::pair<const ClassSchema*, const FieldEntry*>> field = resolveField(record.classes, path, place.path);
    if (!field) {
        return field.error();
    }
    place.schema = field->first;
    place.field = field->second;
    if (Status status = walkPath(file.bytes(), std::move(*list), place.path, "the record", place.route); !status) {
        return status.error();
    }
    return place;
}

Result<FieldLookup> lookupField(const EditableFile& file, const RecordPlace& record, std::string_view path)
{
    Result<List> list = recordList(file, record);
    if (!list) {
        return list.error();
    }
    FieldLookup lookup;
    Result<std::pair<const ClassSchema*, const FieldEntry*>> field = resolveField(record.classes, path, lookup.path);
    if (!field) {
        return field.error();
    }
    lookup.schema = field->first;
    lookup.field = field->second;
    FieldPlace place;
    place.top = record.top;
    place.route = record.route;
    place.inRecord = true;
    place.flag = record.flag;
    place.path = lookup.path;
    place.schema = lookup.schema;
    place.field = lookup.field;
    // a field below the record's own list is looked for the long way; one of
    // the list itself is there or not
    if (lookup.path.find('/') == std::string::npos) {
        const std::optional<u32> id = fieldId(lookup.path);
        if (id && list->findAll(*id).size() > 1) {
            return Error(str::format("the record holds field {} twice, so the path does not name one", lookup.path));
        }
        if (!id || !list->has(*id)) {
            return lookup;
        }
    }
    if (Status status = walkPath(file.bytes(), std::move(*list), place.path, "the record", place.route); !status) {
        return lookup;
    }
    lookup.place = std::move(place);
    return lookup;
}

namespace {

// --- the steps of a walk path ---

constexpr std::string_view kRawMeaning = "A field the schema does not name, read and written by the type the walk "
                                         "path gives it.";

/// The entry every field of one type shares that the schema does not name
/// and a walk types itself; null for a type no value is written to.
const FieldEntry* rawField(FieldType type)
{
    static constexpr FieldEntry kRaw[] = {
        {"", "raw", FieldType::Byte, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Bool8, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Int32, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::UInt32, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::UInt64, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Float32, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Id, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::String, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Strings, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Bytes, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Ints, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Floats, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Vec3, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Quaternion, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Box, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Sphere, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Color, kRawMeaning, Confidence::Hypothesis},
        {"", "raw", FieldType::Colors, kRawMeaning, Confidence::Hypothesis},
    };
    for (const FieldEntry& entry : kRaw) {
        if (entry.type == type) {
            return &entry;
        }
    }
    return nullptr;
}

/// The string key of a reference block, {20 SYSTEM_RPK@...}: a walk that
/// names the block sets the key.
constexpr FieldEntry kReferenceKey{"20", "key", FieldType::String,
                                   "The string key a reference block keeps in its "
                                   "field 20.",
                                   Confidence::Fact};

Scope scopeOf(const EditableFile& file)
{
    return file.kind == container::FileKind::MapFile ? Scope::Map : Scope::Pack;
}

/// The steps of a walk path: split at the slashes outside a quoted name,
/// which runs from a double or a single quote to the next of the same.
Result<std::vector<std::string>> walkSegments(std::string_view path)
{
    std::vector<std::string> out(1);
    char quote = 0;
    for (const char c : path) {
        if (c == '"' || c == '\'') {
            quote = quote == 0 ? c : (quote == c ? char{0} : quote);
        }
        if (c == '/' && quote == 0) {
            out.emplace_back();
            continue;
        }
        out.back().push_back(c);
    }
    if (quote != 0) {
        return Error(str::format("{} opens a quoted name it does not close", path));
    }
    if (std::any_of(out.begin(), out.end(), [](const std::string& step) { return step.empty(); })) {
        return Error(str::format("{} holds an empty step", path));
    }
    return out;
}

/// A step `#7`, `#"Banner 02 R 01"`, `#'Banner 02 R 01'` or `#@2`: the id a
/// record carries in field 1, the name it carries in the field its class
/// names "name", in either quote (a name may hold the other one), or its
/// place in the list, 0 the first (a control of a window whose name another
/// control of its list carries).
struct RecordKey
{
    std::optional<i32> id;
    std::optional<size_t> place;
    std::string name;
    std::string text; // the step as given
};

Result<RecordKey> recordKeyOf(std::string_view step)
{
    RecordKey key;
    key.text = std::string(step);
    const std::string_view body = step.substr(1);
    if (body.size() >= 2 && (body.front() == '"' || body.front() == '\'') && body.back() == body.front()) {
        key.name = std::string(body.substr(1, body.size() - 2));
        if (!key.name.empty() && key.name.find(body.front()) == std::string::npos) {
            return key;
        }
    } else if (!body.empty() && body.front() == '@') {
        if (Result<i64> place = parseInteger(body.substr(1), 0, std::numeric_limits<i32>::max())) {
            key.place = static_cast<size_t>(*place);
            return key;
        }
    } else if (Result<i64> id = parseInteger(body, std::numeric_limits<i32>::min(), std::numeric_limits<i32>::max())) {
        key.id = static_cast<i32>(*id);
        return key;
    }
    return Error(str::format("{} names no record: #<id> takes the number in field 1 of the record, #\"<name>\" or "
                             "#'<name>' its name, #@<place> its place in the list (0 the first)",
                             step));
}

/// The list is a wrapped record list: its entries numbered 0, 1, 2 ... in
/// order, as every such list of the game is, and every one a record, four
/// class bytes and a list. The numbers keep a list of one nested list from
/// passing for one (the action slots of the system pack, {20 -> {19, 20}}).
bool holdsRecords(ByteSpan file, const List& list)
{
    for (size_t i = 0; i < list.entries.size(); ++i) {
        const std::optional<container::Record> record = container::parseRecord(file, list.entries[i]);
        if (list.entries[i].id != i || !record || record->list.empty()) {
            return false;
        }
    }
    return !list.entries.empty();
}

/// The records a `#` step chooses among (recordListAt()), whose step into
/// field 1 goes onto `route`.
Result<List> recordsAt(ByteSpan file, const List& list, std::string_view where, std::vector<RouteStep>& route)
{
    if (std::optional<RecordList> found = recordListAt(file, list)) {
        if (found->field1) {
            route.push_back({*found->field1, 0});
        }
        return std::move(found->records);
    }
    if (const Entry* field1 = list.find(1); field1 != nullptr && field1->size() == 1) {
        return Error(str::format("{} holds no record: its field 1 is an empty list", where));
    }
    return Error(str::format("{} is no list of records: its entries are no records and its field 1 holds none", where));
}

} // namespace

std::optional<RecordList> recordListAt(ByteSpan file, const container::List& list)
{
    if (holdsRecords(file, list)) {
        return RecordList{list, std::nullopt};
    }
    for (size_t i = 0; i < list.entries.size(); ++i) {
        if (list.entries[i].id != 1) {
            continue;
        }
        std::optional<List> inner = listIn(file, list, RouteStep{i, 0});
        if (inner && holdsRecords(file, *inner)) {
            return RecordList{std::move(*inner), i};
        }
    }
    return std::nullopt;
}

std::optional<i32> recordId(ByteSpan file, const container::Record& record)
{
    const Entry* entry = record.list.find(1);
    if (entry == nullptr || entry->size() != 4) {
        return std::nullopt;
    }
    return load<i32>(file, static_cast<size_t>(entry->offset()));
}

namespace {

/// The text of the first field of the record's classes named `name`; none
/// when no class names one or the record lacks it.
std::optional<std::string> namedText(ByteSpan file, const container::Record& record, Scope scope, std::string_view name)
{
    for (const ClassSchema* schema : classesOf(record.flag, scope)) {
        for (const FieldEntry& field : schema->fields) {
            const std::optional<u32> id = fieldId(field.path);
            const Entry* entry = id && field.name == name ? record.list.find(*id) : nullptr;
            if (entry == nullptr) {
                continue;
            }
            Result<ByteSpan> text =
                storedText(FieldCodec{FieldType::String},
                           file.subspan(static_cast<size_t>(entry->offset()), static_cast<size_t>(entry->size())));
            return text ? str::utf8FromFileBytes(asText(*text)) : std::string();
        }
    }
    return std::nullopt;
}

} // namespace

std::string recordName(ByteSpan file, const container::Record& record, Scope scope)
{
    // an entity of a map carries no name but the one its scripts address it
    // by, field 12
    std::optional<std::string> name = namedText(file, record, scope, "name");
    if (!name) {
        name = namedText(file, record, scope, "scriptName");
    }
    return name.value_or(std::string());
}

namespace {

/// The record of `records` the key names, and its place among them.
struct ChosenRecord
{
    size_t index = 0;
    container::Record record;
};

Result<ChosenRecord> chooseRecord(const EditableFile& file, const List& records, const RecordKey& key,
                                  std::string_view where)
{
    const ByteSpan bytes = file.bytes();
    if (key.place) {
        if (*key.place >= records.entries.size()) {
            return Error(str::format("{} holds {} records, 0 to {}; {} names none of them", where,
                                     records.entries.size(), records.entries.size() - 1, key.text));
        }
        return ChosenRecord{*key.place, *container::parseRecord(bytes, records.entries[*key.place])};
    }
    std::vector<size_t> found;
    std::vector<i32> ids;
    for (size_t i = 0; i < records.entries.size(); ++i) {
        const std::optional<container::Record> record = container::parseRecord(bytes, records.entries[i]);
        const std::optional<i32> id = record ? recordId(bytes, *record) : std::nullopt;
        if (id) {
            ids.push_back(*id);
        }
        if (record && (key.id ? id == key.id : recordName(bytes, *record, scopeOf(file)) == key.name)) {
            found.push_back(i);
        }
    }
    if (found.size() > 1) {
        return Error(str::format("{} records of {} carry {}, so the step names none of them; #@<place> names one by "
                                 "its place",
                                 found.size(), where, key.text));
    }
    if (found.empty() && key.id && ids.empty()) {
        return Error(str::format("the records of {} carry no id in field 1; name one by its name, #'<name>'", where));
    }
    if (found.empty() && key.id) {
        const auto [low, high] = std::minmax_element(ids.begin(), ids.end());
        return Error(str::format("no record of {} carries the id {}: {} of its {} records carry one, {} to {}", where,
                                 *key.id, ids.size(), records.entries.size(), *low, *high));
    }
    if (found.empty()) {
        return Error(str::format("no record of {} carries the name {}", where, key.name));
    }
    ChosenRecord out;
    out.index = found.front();
    out.record = *container::parseRecord(bytes, records.entries[out.index]);
    return out;
}

/// Where a walk stands between its steps: the list, the route from the top,
/// the classes the fields of the list are read in, the record it entered and
/// the path so far, in ids and in the names of the schema.
struct WalkState
{
    List list;
    std::vector<RouteStep> route;
    std::vector<const ClassSchema*> classes;
    bool inRecord = false;
    std::array<u8, 4> flag{};
    std::string subject;
    std::string path;
    std::string names;

    [[nodiscard]] std::string where() const { return path.empty() ? std::string("the top list") : path; }
    void append(std::string_view step, std::string_view name)
    {
        path += (path.empty() ? "" : "/") + std::string(step);
        names += (names.empty() ? "" : "/") + std::string(name);
    }
};

/// The name the classes give `path` itself, or the path when none does.
std::string nameOfPath(const std::vector<const ClassSchema*>& classes, std::string_view path)
{
    for (const ClassSchema* schema : classes) {
        if (const FieldEntry* entry = fieldEntry(*schema, path); entry != nullptr && entry->path == path) {
            return std::string(entry->name);
        }
    }
    return std::string(path);
}

/// A run of plain steps in front of a `#` step: ids, or the one name the
/// schema gives the whole run; every list on it entered.
Status enterSteps(const EditableFile& file, WalkState& state, std::string_view steps)
{
    std::string concrete(steps);
    if (!isFieldId(steps.substr(0, steps.find('/')))) {
        Result<std::pair<const ClassSchema*, const FieldEntry*>> named = resolveField(state.classes, steps, concrete);
        if (!named) {
            return named.error();
        }
    }
    std::string walked = state.path;
    for (const std::string& segment : str::split(concrete, '/')) {
        const std::optional<u32> id = fieldId(segment);
        if (!id) {
            return Error(str::format("{} is not a field path", concrete));
        }
        walked += (walked.empty() ? "" : "/") + segment;
        Result<size_t> index = entryIndex(state.list, *id, walked, state.where());
        if (!index) {
            return index.error();
        }
        std::optional<List> inner = enterEntry(file.bytes(), state.list, *index, state.route);
        if (!inner) {
            return Error(str::format("field {} holds no list to go on into", walked));
        }
        state.list = std::move(*inner);
    }
    state.append(concrete, nameOfPath(state.classes, concrete));
    return Status::success();
}

/// A `#` step: the record its key names among the records the list holds,
/// entered past its four class bytes; its class names the fields behind it.
Status enterRecord(const EditableFile& file, WalkState& state, std::string_view step)
{
    Result<RecordKey> key = recordKeyOf(step);
    if (!key) {
        return key.error();
    }
    Result<List> records = recordsAt(file.bytes(), state.list, state.where(), state.route);
    if (!records) {
        return records.error();
    }
    Result<ChosenRecord> chosen = chooseRecord(file, *records, *key, state.where());
    if (!chosen) {
        return chosen.error();
    }
    // the class of the record alone: a family its bytes also belong to, the
    // object templates of (x,y,70,0), names fields of other records
    const ClassSchema* own = classSchema(chosen->record.flag, scopeOf(file));
    state.classes = own != nullptr ? std::vector<const ClassSchema*>{own} : std::vector<const ClassSchema*>{};
    if (state.classes.empty()) {
        return Error(str::format("the record {} of {} is of the class {}, which the schema does not know", key->text,
                                 state.where(), ClassFlag(chosen->record.flag).text()));
    }
    state.route.push_back({chosen->index, kRecordPrefix});
    state.subject = recordName(file.bytes(), chosen->record, scopeOf(file));
    if (state.subject.empty()) {
        state.subject = key->text;
    }
    state.list = std::move(chosen->record.list);
    state.inRecord = true;
    state.flag = chosen->record.flag;
    state.append(key->text, key->text);
    return Status::success();
}

/// The field the last steps of a walk name: the class and the entry that
/// type it, its path from the list the walk stands in, and the name the edit
/// is labelled with.
struct LastField
{
    const ClassSchema* schema = nullptr;
    const FieldEntry* field = nullptr;
    std::string concrete;
    std::string fieldName;
    bool raw = false;
};

/// A field typed by the walk itself: the schema names nothing there, or names
/// the type the walk gives.
Result<LastField> typedField(const WalkState& state, std::string_view steps, std::string_view typeText)
{
    const std::optional<FieldType> type = fieldTypeNamed(typeText);
    const FieldEntry* raw = type ? rawField(*type) : nullptr;
    if (raw == nullptr) {
        return Error(str::format("{} is no type a value is written to: int32, float32, byte, bool8, string, color, "
                                 "bytes ...",
                                 typeText));
    }
    LastField out;
    std::string concrete;
    if (Result<std::pair<const ClassSchema*, const FieldEntry*>> named = resolveField(state.classes, steps, concrete)) {
        if (named->second->type != *type) {
            return Error(str::format("the schema types {} {}, not {}", steps, typeName(named->second->type), typeText));
        }
        return LastField{named->first, named->second, concrete, std::string(named->second->name), false};
    }
    for (const std::string& segment : str::split(steps, '/')) {
        if (!fieldId(segment)) {
            return Error(str::format("{} is not a field path: a typed field is named by its ids", steps));
        }
    }
    // the class that names the list holding the field reads it, else the
    // class of the list the walk stands in
    const size_t slash = steps.rfind('/');
    out.schema = state.classes.front();
    for (const ClassSchema* schema :
         slash == std::string_view::npos ? std::vector<const ClassSchema*>{} : state.classes) {
        if (namedField(*schema, steps.substr(0, slash)).schema != nullptr) {
            out.schema = schema;
            break;
        }
    }
    out.field = raw;
    out.concrete = std::string(steps);
    out.fieldName = std::string(steps.substr(slash == std::string_view::npos ? 0 : slash + 1));
    out.raw = true;
    return out;
}

Result<LastField> lastField(const WalkState& state, std::string_view steps, std::string_view typeText)
{
    if (!typeText.empty()) {
        return typedField(state, steps, typeText);
    }
    std::string concrete;
    Result<std::pair<const ClassSchema*, const FieldEntry*>> named = resolveField(state.classes, steps, concrete);
    // the key of a reference block named by its own path, <block>/20
    const size_t slash = steps.rfind('/');
    if (!named && slash != std::string_view::npos && steps.substr(slash + 1) == "20") {
        Result<std::pair<const ClassSchema*, const FieldEntry*>> block =
            resolveField(state.classes, steps.substr(0, slash), concrete);
        if (block && block->second->type == FieldType::Ref) {
            named = std::move(block);
        }
    }
    if (!named) {
        return Error(named.error().message + str::format("; a field the schema does not name takes the type its "
                                                         "bytes hold, {}:int32",
                                                         steps));
    }
    LastField out{named->first, named->second, concrete, std::string(named->second->name), false};
    if (out.field->type == FieldType::Ref) {
        // the string key of the block is the value a reference is set to
        out.concrete += "/20";
        out.field = &kReferenceKey;
    }
    return out;
}

/// The name of the list that holds a field of the top list, the table it
/// belongs to; empty for a field of the file's own class, which the file
/// name stands for.
std::string holderName(const EditableFile& file, const WalkState& state, const LastField& last)
{
    const size_t slash = last.concrete.rfind('/');
    if (slash == std::string::npos || last.schema == fileSchema(file.kind, file.extension)) {
        return {};
    }
    const std::string holder = last.concrete.substr(0, slash);
    for (const ClassSchema* schema : state.classes) {
        if (const NamedField named = namedField(*schema, holder); named.schema != nullptr) {
            return std::string(named.field->name);
        }
    }
    return holder;
}

/// The last step of a walk path split into the step and the type it gives.
std::pair<std::string, std::string> stepAndType(std::string_view step)
{
    const size_t colon = step.rfind(':');
    if (colon == std::string_view::npos || step.find_first_of("\"'", colon) != std::string_view::npos) {
        return {std::string(step), {}};
    }
    return {std::string(step.substr(0, colon)), std::string(step.substr(colon + 1))};
}

/// Walks the steps up to the last `#` step and with it: each run of plain
/// steps entered list by list, each `#` step into its record.
Status walkToRecord(const EditableFile& file, WalkState& state, std::span<const std::string> steps)
{
    std::string run;
    for (const std::string& step : steps) {
        if (step.front() != '#') {
            run += (run.empty() ? "" : "/") + step;
            continue;
        }
        if (!run.empty()) {
            if (Status status = enterSteps(file, state, run); !status) {
                return status;
            }
            run.clear();
        }
        if (Status status = enterRecord(file, state, step); !status) {
            return status;
        }
    }
    return Status::success();
}

/// The walk that ended on `field`, as placeOnWalk() hands it out.
WalkField walkFieldOf(const EditableFile& file, const WalkState& state, const LastField& field,
                      std::string_view typeText)
{
    WalkField out;
    out.place.top = file.kind == container::FileKind::MapFile ? 1 : 0;
    out.place.route = state.route;
    out.place.schema = field.schema;
    out.place.field = field.field;
    out.place.path = field.concrete;
    out.place.inRecord = state.inRecord;
    out.place.flag = state.flag;
    const std::string suffix = field.raw ? ":" + std::string(typeText) : std::string();
    out.path = state.path + (state.path.empty() ? "" : "/") + field.concrete + suffix;
    // the field by the name the schema gives it, behind the steps in front of
    // it; a field the walk types itself by its ids and its type
    out.names =
        state.names + (state.names.empty() ? "" : "/") + (field.raw ? field.concrete + suffix : field.fieldName);
    out.fieldName = field.fieldName;
    out.subject = state.inRecord ? state.subject : holderName(file, state, field);
    return out;
}

} // namespace

namespace {

/// A walk up to its last field: where it stands in front of the field, the
/// field the last steps name and the type the walk gives it.
struct WalkEnd
{
    WalkState state;
    LastField field;
    std::string typeText;
};

Result<WalkEnd> walkEnd(const EditableFile& file, std::string_view path)
{
    const ClassSchema* schema = fileSchema(file.kind, file.extension);
    const size_t top = file.kind == container::FileKind::MapFile ? 1 : 0;
    if (schema == nullptr || top >= file.tops.size()) {
        return Error("the schema names no class for the lists of this file");
    }
    Result<std::vector<std::string>> segments = walkSegments(path);
    if (!segments) {
        return segments.error();
    }
    const std::vector<std::string>& steps = *segments;
    if (steps.back().front() == '#') {
        return Error(str::format("{} names a record, not a field of it: {}/<field>", path, path));
    }
    WalkEnd out;
    out.state.list = file.tops[top];
    out.state.classes = {schema};
    // the data tables of System.psp, its string tables among them, are items
    // of the top list of the pack
    if (const ClassSchema* tables = classSchema("systemTables");
        tables != nullptr && file.kind == container::FileKind::ResourcePack) {
        out.state.classes.push_back(tables);
    }
    // the plain steps behind the last record step name the field together,
    // from the list of that record
    size_t fieldStart = steps.size() - 1;
    while (fieldStart > 0 && steps[fieldStart - 1].front() != '#') {
        --fieldStart;
    }
    if (Status status = walkToRecord(file, out.state, std::span(steps).first(fieldStart)); !status) {
        return status.error();
    }
    std::string fieldSteps;
    for (size_t i = fieldStart; i + 1 < steps.size(); ++i) {
        fieldSteps += steps[i] + "/";
    }
    const auto [last, typeText] = stepAndType(steps.back());
    fieldSteps += last;
    Result<LastField> field = lastField(out.state, fieldSteps, typeText);
    if (!field) {
        return field.error();
    }
    out.field = std::move(*field);
    out.typeText = typeText;
    return out;
}

} // namespace

Result<WalkField> placeOnWalk(const EditableFile& file, std::string_view path)
{
    Result<WalkEnd> end = walkEnd(file, path);
    if (!end) {
        return end.error();
    }
    if (Status status = walkPath(file.bytes(), end->state.list, end->field.concrete,
                                 end->state.inRecord ? "the record" : "the top list", end->state.route);
        !status) {
        return status.error();
    }
    return walkFieldOf(file, end->state, end->field, end->typeText);
}

Result<FieldPlace> placeInFile(const EditableFile& file, std::string_view path)
{
    Result<WalkField> walked = placeOnWalk(file, path);
    if (!walked) {
        return walked.error();
    }
    return std::move(walked->place);
}

Result<std::vector<container::ChainStep>> chainOf(const EditableFile& file, const FieldPlace& place)
{
    if (place.top >= file.tops.size() || place.route.empty()) {
        return Error("the place names no list of the file");
    }
    std::vector<container::ChainStep> chain;
    chain.reserve(place.route.size());
    List list = file.tops[place.top];
    for (size_t k = 0; k < place.route.size(); ++k) {
        const RouteStep& step = place.route[k];
        if (step.entry >= list.entries.size()) {
            return Error(str::format("the list at byte {} has no entry {}", list.headerOffset, step.entry));
        }
        std::optional<List> inner;
        if (k + 1 < place.route.size()) {
            inner = listIn(file.bytes(), list, step);
            if (!inner) {
                return Error(str::format("entry {} of the list at byte {} holds no list", list.entries[step.entry].id,
                                         list.headerOffset));
            }
        }
        chain.push_back(container::ChainStep{std::move(list), step.entry});
        if (inner) {
            list = std::move(*inner);
        }
    }
    return chain;
}

Result<container::EntryReplacement> replaceAt(const EditableFile& file, const FieldPlace& place, ByteSpan bytes)
{
    Result<std::vector<container::ChainStep>> chain = chainOf(file, place);
    if (!chain) {
        return chain.error();
    }
    return replaceIn(file, *chain, bytes);
}

Result<std::vector<container::ChainStep>> chainOfRecord(const EditableFile& file, const RecordPlace& place)
{
    if (place.top >= file.tops.size() || place.route.empty()) {
        return Error("the place names no record of the file");
    }
    FieldPlace asField;
    asField.top = place.top;
    asField.route = place.route;
    // the route of a record ends on its own entry, which is what the chain
    // of a field ends on too: the last step is not followed into a list
    return chainOf(file, asField);
}

namespace {

Result<RecordEdit> recordEditOf(const EditableFile& file, const RecordPlace& place, const container::EntryEdit& edit,
                                size_t index)
{
    Result<std::vector<container::ChainStep>> chain = chainOfRecord(file, place);
    if (!chain) {
        return chain.error();
    }
    const List& holder = chain->back().list;
    RecordEdit out;
    out.oldSize = file.size();
    out.index = index;
    if (edit.kind == container::EntryEditKind::Insert) {
        // the lists of the game number their records from 0; a list that does
        // not is refused by the primitive unless the id is free, and an empty
        // list takes 0
        out.entryId = holder.entries.empty() ? 0 : holder.entries.front().id + static_cast<u32>(index);
    } else {
        out.entryId = holder.entries[index].id;
    }
    container::EntryEdit at = edit;
    at.id = out.entryId;
    chain->back().entry = edit.kind == container::EntryEditKind::Insert ? 0 : index;
    Result<container::EntryReplacement> edited =
        edit.kind == container::EntryEditKind::Insert
            ? (file.kind == container::FileKind::ResourcePack
                   ? container::insertEntryInPack(file.bytes(), *chain, index, at.id, at.bytes)
               : file.kind == container::FileKind::MapFile
                   ? map::insertEntryInMapFile(file.bytes(), *chain, index, at.id, at.bytes)
                   : container::insertEntryInBareList(file.bytes(), *chain, index, at.id, at.bytes))
            : (file.kind == container::FileKind::ResourcePack
                   ? container::removeEntryInPack(file.bytes(), *chain, index)
               : file.kind == container::FileKind::MapFile
                   ? map::removeEntryInMapFile(file.bytes(), *chain, index)
                   : container::removeEntryInBareList(file.bytes(), *chain, index));
    if (!edited) {
        return edited.error();
    }
    out.lists = std::move(edited->lists);
    out.newSize = edited->bytes.size();
    out.file = std::move(edited->bytes);
    return out;
}

/// A counted string the way the stored one is laid out: the i32 length, the
/// text, and the NUL when the stored string carried one.
Bytes countedStringLike(ByteSpan stored, std::string_view text)
{
    const bool nul = stored.size() >= 5 && stored.back() == 0;
    Bytes out;
    store<i32>(out, static_cast<i32>(text.size() + (nul ? 1 : 0)));
    out.insert(out.end(), text.begin(), text.end());
    if (nul) {
        out.push_back(0);
    }
    return out;
}

/// The record at `span` with some of its fields replaced or left out: the
/// class bytes as stored, then the list built by the game's rule from the
/// fields in their stored order. `rewrite` gives the new bytes of a field,
/// an empty optional to drop it, or nothing to keep it.
Result<Bytes> rewrittenRecord(const EditableFile& file, Span span,
                              const std::function<std::optional<std::optional<Bytes>>(const Entry&)>& rewrite)
{
    const std::optional<container::Record> record = container::parseRecord(file.bytes(), span);
    if (!record || record->list.empty()) {
        return Error(str::format("the bytes {} are not a record", spanText(span)));
    }
    std::vector<Bytes> kept;
    std::vector<container::NewListEntry> entries;
    kept.reserve(record->list.entries.size());
    for (const Entry& e : record->list.entries) {
        std::optional<std::optional<Bytes>> changed = rewrite(e);
        if (changed && !*changed) {
            continue; // the field is left out of the copy
        }
        if (changed) {
            kept.push_back(std::move(**changed));
        } else {
            kept.emplace_back(file.bytes().begin() + static_cast<std::ptrdiff_t>(e.offset()),
                              file.bytes().begin() + static_cast<std::ptrdiff_t>(e.data.end));
        }
        entries.push_back({e.id, ByteSpan(kept.back())});
    }
    Result<Bytes> list = container::buildList(entries);
    if (!list) {
        return list.error();
    }
    Bytes out(record->flag.begin(), record->flag.end());
    out.insert(out.end(), list->begin(), list->end());
    return out;
}

} // namespace

Result<RecordEdit> insertRecordBeside(const EditableFile& file, const RecordPlace& sibling, ByteSpan bytes)
{
    Result<std::vector<container::ChainStep>> chain = chainOfRecord(file, sibling);
    if (!chain) {
        return chain.error();
    }
    const size_t end = chain->back().list.entries.size();
    return recordEditOf(file, sibling, container::EntryEdit{container::EntryEditKind::Insert, 0, bytes}, end);
}

Result<RecordEdit> removeRecord(const EditableFile& file, const RecordPlace& place)
{
    return recordEditOf(file, place, container::EntryEdit{container::EntryEditKind::Remove, 0, {}},
                        place.route.back().entry);
}

Result<GroupPlace> entityListOfGroup(const EditableFile& file, std::string_view group)
{
    if (file.kind != container::FileKind::MapFile || file.tops.size() < 2) {
        return Error("a group names a layer of a map; this file is no map");
    }
    const ByteSpan bytes = file.bytes();
    // main list -> 21 -> 20 -> 1 -> the group records; a group record ->
    // 32 -> 1 -> the entity records
    GroupPlace place;
    List list = file.tops[1];
    const auto step = [&](u32 id, std::string_view what, u64 prefix) -> Status {
        size_t index = list.entries.size();
        for (size_t i = 0; i < list.entries.size(); ++i) {
            if (list.entries[i].id == id) {
                index = i;
                break;
            }
        }
        if (index == list.entries.size()) {
            return Error(str::format("{} holds no entry {}", what, id));
        }
        std::optional<List> inner = listIn(bytes, list, RouteStep{index, prefix});
        if (!inner && prefix == 0) {
            // the wrapped lists of a group with no entity are an empty list
            // (one byte) inside a list of four, which listIn() takes for a
            // number; here the shape of the entry is known
            inner = container::parseList(bytes, list.entries[index].data);
        }
        if (!inner) {
            return Error(str::format("entry {} of {} holds no list", id, what));
        }
        place.chain.push_back(container::ChainStep{list, index});
        list = std::move(*inner);
        return Status::success();
    };
    if (Status s = step(map::mapItem::kObjectGroups, "the main list", 0); !s) {
        return s.error();
    }
    if (Status s = step(20, "item 21", 0); !s) {
        return s.error();
    }
    if (Status s = step(1, "item 21/20", 0); !s) {
        return s.error();
    }
    // the group by its name, field 31
    size_t groupIndex = list.entries.size();
    for (size_t i = 0; i < list.entries.size(); ++i) {
        const std::optional<container::Record> record = container::parseRecord(bytes, list.entries[i]);
        if (!record) {
            continue;
        }
        const Entry* name = record->list.find(31);
        if (name == nullptr || name->size() < 4) {
            continue;
        }
        try {
            if (container::readLengthString(bytes, *name) == group) {
                groupIndex = i;
                break;
            }
        } catch (const ReadError&) {
            continue;
        }
    }
    if (groupIndex == list.entries.size()) {
        return Error(str::format("the map has no group named {}", group));
    }
    place.name = std::string(group);
    place.index = groupIndex;
    std::optional<List> fields = listIn(bytes, list, RouteStep{groupIndex, kRecordPrefix});
    if (!fields) {
        return Error("the group record holds no list");
    }
    place.chain.push_back(container::ChainStep{list, groupIndex});
    list = std::move(*fields);
    if (Status s = step(32, "the group record", 0); !s) {
        return s.error();
    }
    if (Status s = step(1, "field 32 of the group", 0); !s) {
        return s.error();
    }
    place.entities = list.entries.size();
    place.chain.push_back(container::ChainStep{std::move(list), 0});
    return place;
}

Result<RecordEdit> appendEntityToGroup(const EditableFile& file, const GroupPlace& group, ByteSpan bytes)
{
    if (group.chain.empty()) {
        return Error("the group place names no list of the file");
    }
    const List& holder = group.chain.back().list;
    RecordEdit out;
    out.oldSize = file.size();
    out.index = holder.entries.size();
    // the entity lists number their records from 0
    out.entryId = holder.entries.empty() ? 0 : holder.entries.front().id + static_cast<u32>(out.index);
    Result<container::EntryReplacement> edited =
        map::insertEntryInMapFile(file.bytes(), group.chain, out.index, out.entryId, bytes);
    if (!edited) {
        return edited.error();
    }
    out.lists = std::move(edited->lists);
    out.newSize = edited->bytes.size();
    out.file = std::move(edited->bytes);
    return out;
}

Result<Bytes> entityCopyBytes(const EditableFile& file, Span span, const EntityCopy& copy)
{
    const std::optional<container::Record> record = container::parseRecord(file.bytes(), span);
    if (!record) {
        return Error(str::format("the bytes {} are not a record", spanText(span)));
    }
    const Entry* id = record->list.find(10);
    if (id == nullptr || id->size() != 4) {
        return Error("the entity has no four byte id in field 10");
    }
    Bytes position;
    if (!copy.position.empty()) {
        const Entry* stored = record->list.find(20);
        if (stored == nullptr || stored->size() != 12) {
            return Error("the entity has no position in field 20, so the copy cannot be placed");
        }
        FieldCodec codec;
        codec.type = FieldType::Vec3;
        Result<Bytes> encoded = encodeValue(codec, file.bytes().subspan(static_cast<size_t>(stored->offset()), 12),
                                            EditValue{copy.position});
        if (!encoded) {
            return encoded.error();
        }
        position = std::move(*encoded);
    }
    Bytes idBytes;
    store<u32>(idBytes, copy.id);
    const bool structure = record->flag[1] == 80 && record->flag[2] == 70 && record->flag[3] == 0;
    // the lambda answers with nothing to keep a field, with an empty inner
    // optional to drop it, and with bytes to replace it
    const std::optional<std::optional<Bytes>> keep;
    const std::optional<std::optional<Bytes>> drop{std::in_place};
    return rewrittenRecord(file, span, [&](const Entry& e) -> std::optional<std::optional<Bytes>> {
        switch (e.id) {
        case 10: return std::optional<Bytes>(idBytes);
        case 12: return copy.keepName ? keep : drop;
        case 20: return position.empty() ? keep : std::optional<std::optional<Bytes>>(std::optional<Bytes>(position));
        case 22:
        case 23: {
            if (position.empty() || e.size() != 4) {
                return keep;
            }
            Bytes cell;
            store<i32>(cell, navigationCell(load<f32>(position, e.id == 22 ? 0 : 8)));
            return std::optional<Bytes>(std::move(cell));
        }
        case 60: {
            // the cell of a structure piece follows its position
            if (position.empty() || e.size() != 12 || !structure) {
                return keep;
            }
            const std::array<i32, 3> cell =
                structureCell(Vec3{load<f32>(position, 0), load<f32>(position, 4), load<f32>(position, 8)});
            Bytes bytes;
            for (const i32 part : cell) {
                store<i32>(bytes, part);
            }
            return std::optional<Bytes>(std::move(bytes));
        }
        default: return keep;
        }
    });
}

Result<Bytes> recordCopyBytes(const EditableFile& file, Span span, const RecordCopy& copy)
{
    const std::optional<container::Record> record = container::parseRecord(file.bytes(), span);
    if (!record) {
        return Error(str::format("the bytes {} are not a record", spanText(span)));
    }
    const Entry* chunk = record->list.find(20);
    if (chunk == nullptr || chunk->size() < 4) {
        return Error("the record has no chunk in field 20");
    }
    if (copy.chunk.empty() || copy.chunk.find('\0') != std::string::npos) {
        return Error("the copy needs a chunk without a NUL byte");
    }
    const Entry* globalId = record->list.find(22);
    if (copy.hasGlobalId && (globalId == nullptr || globalId->size() != 4)) {
        return Error("the record carries no four byte global id in field 22 to set");
    }
    const Entry* name = record->list.find(21);
    if (!copy.name.empty() && (name == nullptr || name->size() < 4 || copy.name.find('\0') != std::string::npos)) {
        return Error("the copy takes a name without a NUL byte, in a field 21 the record carries");
    }
    const Bytes chunkBytes = countedStringLike(
        file.bytes().subspan(static_cast<size_t>(chunk->offset()), static_cast<size_t>(chunk->size())), copy.chunk);
    const Bytes nameBytes = copy.name.empty()
                                ? Bytes()
                                : countedStringLike(file.bytes().subspan(static_cast<size_t>(name->offset()),
                                                                         static_cast<size_t>(name->size())),
                                                    copy.name);
    Bytes idBytes;
    store<u32>(idBytes, copy.globalId);
    return rewrittenRecord(file, span, [&](const Entry& e) -> std::optional<std::optional<Bytes>> {
        if (e.id == 20) {
            return std::optional<Bytes>(chunkBytes);
        }
        if (e.id == 21 && !copy.name.empty()) {
            return std::optional<Bytes>(nameBytes);
        }
        if (e.id == 22 && copy.hasGlobalId) {
            return std::optional<Bytes>(idBytes);
        }
        return std::nullopt;
    });
}

Result<std::string> nextChunkBeside(const EditableFile& file, std::string_view chunk)
{
    if (file.kind != container::FileKind::ResourcePack || file.tops.empty()) {
        return Error("a chunk names a record of a pack; this file is no pack");
    }
    const std::optional<ChunkParts> parts = splitChunk(chunk);
    if (!parts) {
        return Error(str::format("{} is not a chunk of the shape [namespace]kind\\index", chunk));
    }
    // the highest index of the pair over every record of the pack: the main
    // list and the namespaces, where the chunks are unique
    std::optional<u32> highest;
    for (const Entry& item : file.tops.front().entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kEditorXml) {
            continue;
        }
        for (const container::AssetRecord& record : container::recordsInItem(file.bytes(), item)) {
            const std::optional<ChunkParts> other = splitChunk(record.chunk);
            if (other && other->prefix == parts->prefix && (!highest || other->index > *highest)) {
                highest = other->index;
            }
        }
    }
    if (!highest) {
        return Error(str::format("no record of the pack carries a chunk {}<index>", parts->prefix));
    }
    if (*highest == std::numeric_limits<u32>::max()) {
        return Error("the chunk indices of the pack are used up");
    }
    return parts->prefix + std::to_string(*highest + 1);
}

Result<NewGlobalId> nextGlobalId(const EditableFile& file)
{
    if (file.kind != container::FileKind::ResourcePack || file.tops.empty()) {
        return Error("a global id is handed out by a pack; this file is no pack");
    }
    const List& top = file.tops.front();
    const Entry* packId = top.find(container::packItem::kPackId);
    if (packId == nullptr || packId->size() != 4) {
        return Error("the pack has no four byte pack id in item 20");
    }
    const u32 pack = load<u32>(file.bytes(), static_cast<size_t>(packId->offset()));
    if (pack > 0x3FFu) {
        return Error(str::format("the pack id {} does not fit the ten high bits of a global id", pack));
    }
    NewGlobalId out;
    if (const Entry* counter = top.find(container::packItem::kTag); counter != nullptr && counter->size() == 4) {
        const i32 next = load<i32>(file.bytes(), static_cast<size_t>(counter->offset()));
        if (next < 0 || next >= 0x400000) {
            return Error(str::format("item 19 of the pack holds {}, which is no index of a global id", next));
        }
        out.fromCounter = true;
        out.counter = next;
        out.id = (pack << 22) | static_cast<u32>(next);
        return out;
    }
    // no counter: one above the highest index among the ids the pack handed
    // out itself, the records of its namespaces whose high bits are its id
    std::optional<u32> highest;
    for (const Entry& item : top.entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kEditorXml ||
            item.id == container::packItem::kRecords) {
            continue;
        }
        for (const container::AssetRecord& record : container::recordsInItem(file.bytes(), item)) {
            const Entry* globalId = record.record.list.find(22);
            if (globalId == nullptr || globalId->size() != 4) {
                continue;
            }
            const u32 id = load<u32>(file.bytes(), static_cast<size_t>(globalId->offset()));
            if ((id >> 22) == pack && (!highest || (id & 0x3FFFFFu) > *highest)) {
                highest = id & 0x3FFFFFu;
            }
        }
    }
    const u32 next = highest ? *highest + 1 : 0;
    if (next >= 0x400000) {
        return Error("the global ids of the pack are used up");
    }
    out.id = (pack << 22) | next;
    return out;
}

Result<Bytes> fieldBytes(const EditableFile& file, const FieldPlace& place)
{
    Result<std::vector<container::ChainStep>> chain = chainOf(file, place);
    if (!chain) {
        return chain.error();
    }
    const container::ChainStep& last = chain->back();
    const Entry& entry = last.list.entries[last.entry];
    if (entry.data.end > file.size() || entry.data.offset > entry.data.end) {
        return Error("the field lies outside the file");
    }
    const ByteSpan bytes = file.bytes().subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
    return Bytes(bytes.begin(), bytes.end());
}

FieldCodec codecOf(const ClassSchema& schema, const FieldEntry& field)
{
    FieldCodec codec;
    codec.type = field.type;
    if (textBlockOf(schema, field.path) != nullptr) {
        // the text blocks of the packs are the localisation spreadsheets
        codec.textBlock = true;
        codec.utf8 = true;
    }
    return codec;
}

Result<std::string> valueText(const FieldCodec& codec, ByteSpan stored)
{
    const FieldType type = codec.type;
    if (isListType(type)) {
        return Error(str::format("the field is a {}: set one of its fields instead", typeName(type)));
    }
    if (const size_t size = fixedSize(type); size != 0 && stored.size() != size) {
        return Error(str::format("the field holds {} bytes where a {} takes {}", stored.size(), typeName(type), size));
    }
    switch (type) {
    case FieldType::Byte:
    case FieldType::Bool8: return std::to_string(stored[0]);
    case FieldType::Int32: return std::to_string(load<i32>(stored, 0));
    case FieldType::UInt32:
    case FieldType::Id: return std::to_string(load<u32>(stored, 0));
    case FieldType::UInt64: return std::to_string(load<u64>(stored, 0));
    case FieldType::Ints:
    case FieldType::Floats:
    case FieldType::Float32:
    case FieldType::Vec3:
    case FieldType::Quaternion:
    case FieldType::Sphere:
    case FieldType::Box: return numbersText(type, stored);
    case FieldType::String: {
        Result<ByteSpan> text = storedText(codec, stored);
        if (!text) {
            return text.error();
        }
        return str::utf8FromFileBytes(asText(*text));
    }
    case FieldType::Color: return colorText(stored);
    default: return hexText(stored);
    }
}

Result<Bytes> encodeValue(const FieldCodec& codec, ByteSpan stored, const EditValue& value)
{
    const FieldType type = codec.type;
    if (isListType(type)) {
        return Error(str::format("the field is a {}: set one of its fields instead", typeName(type)));
    }
    if (type == FieldType::String) {
        return encodeString(codec, stored, value);
    }
    if (type == FieldType::Color && !value.fromFile && str::startsWith(trimmed(value.text), "#")) {
        return encodeColor(stored, trimmed(value.text));
    }
    if (isHexType(type)) {
        if (value.fromFile) {
            return Bytes(value.text.begin(), value.text.end());
        }
        return parseHexBytes(value.text);
    }
    const size_t size = fixedSize(type);
    if (size != 0 && stored.size() != size) {
        return Error(str::format("the field holds {} bytes where a {} takes {}; the schema does not fit this record",
                                 stored.size(), typeName(type), size));
    }
    const std::string text = trimmed(value.text);
    Bytes out;
    switch (type) {
    case FieldType::Byte:
    case FieldType::Bool8: {
        const std::string lower = str::toLower(text);
        if (type == FieldType::Bool8 && (lower == "true" || lower == "false")) {
            out.push_back(lower == "true" ? 1 : 0);
            return out;
        }
        Result<i64> number = parseInteger(text, 0, 255);
        if (!number) {
            return number.error();
        }
        out.push_back(static_cast<u8>(*number));
        return out;
    }
    case FieldType::Int32: {
        // an i32 may be typed as its bits too, 0xFFFFFFFF for -1
        Result<i64> number = parseInteger(text, std::numeric_limits<i32>::min(),
                                          isHexPrefix(text) ? i64{0xFFFFFFFF} : std::numeric_limits<i32>::max());
        if (!number) {
            return number.error();
        }
        store<u32>(out, static_cast<u32>(*number));
        return out;
    }
    case FieldType::UInt32:
    case FieldType::Id: {
        // -1 stands for 0xFFFFFFFF, the "none" of a template id
        Result<i64> number = parseInteger(text, -1, i64{0xFFFFFFFF});
        if (!number) {
            return number.error();
        }
        store<u32>(out, static_cast<u32>(*number));
        return out;
    }
    case FieldType::UInt64: {
        u64 number = 0;
        const char* end = text.data() + text.size();
        const bool hex = isHexPrefix(text);
        const char* begin = text.data() + (hex ? 2 : 0);
        const std::from_chars_result result = std::from_chars(begin, end, number, hex ? 16 : 10);
        if (begin == end || result.ec != std::errc() || result.ptr != end) {
            return Error(str::format("{} is not an unsigned whole number", text));
        }
        store<u64>(out, number);
        return out;
    }
    case FieldType::Ints:
    case FieldType::Floats:
    case FieldType::Float32:
    case FieldType::Vec3:
    case FieldType::Quaternion:
    case FieldType::Sphere:
    case FieldType::Box: return encodeNumbers(type, text);
    default: return Error(str::format("no value can be written to a field of the type {}", typeName(type)));
    }
}

std::vector<std::string> derivedFieldNotes(const FieldPlace& place)
{
    std::vector<std::string> out;
    if (place.schema == nullptr || place.field == nullptr) {
        return out;
    }
    for (const DerivedNote& note : kDerivedNotes) {
        if (place.schema->name == note.className && pathMatches(note.path, place.path)) {
            out.push_back(str::format("{} {} of {}: {}", place.path, place.field->name, place.schema->name, note.note));
        }
    }
    const FieldType type = place.field->type;
    if (out.empty() && textBlockOf(*place.schema, place.path) == nullptr &&
        (type == FieldType::Bytes || type == FieldType::Ints || type == FieldType::Floats ||
         type == FieldType::Strings || type == FieldType::Colors)) {
        out.push_back(str::format("{} {} of {} is typed {}: a count or a size of it kept in another field is not "
                                  "recomputed",
                                  place.path, place.field->name, place.schema->name, typeName(type)));
    }
    return out;
}

namespace {

/// A structure piece of a map: the game turns it by field 61, its quarter
/// turns about y, so field 21 takes such a turn and nothing else, and field
/// 61 takes 0 to 3.
Status checkPieceTurn(const FieldPlace& place, ByteSpan bytes)
{
    if (!place.inRecord || place.schema == nullptr || !isEntityClass(place.schema->name) || place.flag[1] != 80) {
        return Status::success();
    }
    if (place.path == "21" && bytes.size() == 16) {
        const Quat rotation{load<f32>(bytes, 0), load<f32>(bytes, 4), load<f32>(bytes, 8), load<f32>(bytes, 12)};
        if (!isQuarterTurn(rotation)) {
            return Error(str::format("a structure piece turns by whole quarter turns about y alone (field 61); {} is "
                                     "no such turn",
                                     rotationText(rotation)));
        }
    }
    if (place.path == "61" && bytes.size() == 4 && (load<i32>(bytes, 0) < 0 || load<i32>(bytes, 0) > 3)) {
        return Error(
            str::format("field 61 of a structure piece holds 0 to 3 quarter turns, not {}", load<i32>(bytes, 0)));
    }
    return Status::success();
}

/// A rotation asked of a structure piece that carries no field 21: the game
/// turns a piece by field 61, so the turn is written there and field 21 is not
/// put in. The values of the edit are the rotations the quarter turns before
/// and after stand for; 61 is among the recomputed fields.
Result<FieldEdit> turnPiece(const EditableFile& file, const RecordPlace& record, const FieldLookup& lookup,
                            const FieldCodec& codec, const EditValue& value)
{
    Result<Bytes> bytes = encodeValue(codec, Bytes(16, 0), value);
    if (!bytes) {
        return bytes.error();
    }
    const Quat rotation{load<f32>(*bytes, 0), load<f32>(*bytes, 4), load<f32>(*bytes, 8), load<f32>(*bytes, 12)};
    FieldPlace asked;
    asked.inRecord = true;
    asked.schema = lookup.schema;
    asked.field = lookup.field;
    asked.path = lookup.path;
    asked.flag = record.flag;
    if (Status status = checkPieceTurn(asked, *bytes); !status) {
        return status.error();
    }
    Result<FieldLookup> turns = lookupField(file, record, "61");
    if (!turns) {
        return turns.error();
    }
    if (!turns->place) {
        return Error("the structure piece carries no field 61 to hold its quarter turns");
    }
    const u32 quarter = quarterTurns(rotation);
    Result<FieldEdit> set = setField(file, *turns->place, EditValue{std::to_string(quarter)});
    if (!set) {
        return set.error();
    }
    i32 before = 0;
    const std::from_chars_result read =
        std::from_chars(set->oldValue.data(), set->oldValue.data() + set->oldValue.size(), before);
    if (read.ec != std::errc()) {
        before = 0;
    }
    set->recomputed.insert(set->recomputed.begin(), str::format("61 {} -> {}", set->oldValue, quarter));
    set->writtenAs = 61;
    set->oldValue = rotationText(map::quarterTurnRotation(before));
    set->newValue = rotationText(map::quarterTurnRotation(static_cast<i32>(quarter)));
    return set;
}

/// The derived fields that follow an edit of the field at `place` in
/// `result`, and the field read back: the size of a text block, the
/// navigation cell 22 and 23 of a placed entity, the cell 60 and the quarter
/// turns 61 of a structure piece. `stored` is what the field held before
/// (empty for a field just put in).
Result<FieldEdit> finishFieldEdit(const EditableFile& file, const FieldPlace& place, const FieldCodec& codec,
                                  const Bytes& bytes, ByteSpan stored, Bytes result, FieldEdit edit)
{
    // the size of a text block follows the text: the new size, plus whatever
    // the stored size field held beyond the stored text
    if (const TextBlockField* block = textBlockOf(*place.schema, place.path)) {
        Result<EditableFile> reopened = openEditable(std::move(result), file.extension);
        if (!reopened) {
            return Error("the edited file does not open again: " + reopened.error().message);
        }
        Result<std::vector<container::ChainStep>> textChain = chainOf(*reopened, place);
        if (!textChain) {
            return textChain.error();
        }
        const List& holder = textChain->back().list;
        const auto sizeEntry = std::find_if(holder.entries.begin(), holder.entries.end(),
                                            [block](const Entry& e) { return e.id == block->sizeId; });
        if (sizeEntry == holder.entries.end() || sizeEntry->size() != 4) {
            return Error(str::format("the text block has no four byte size field {}", block->sizeId));
        }
        // the edited file still holds the size as stored: only the text changed
        const i64 storedSize = load<i32>(reopened->bytes(), static_cast<size_t>(sizeEntry->offset()));
        const i64 newSize = storedSize + static_cast<i64>(bytes.size()) - static_cast<i64>(stored.size());
        if (newSize < 0 || newSize > std::numeric_limits<i32>::max()) {
            return Error(str::format("the size field of the text block cannot hold {}", newSize));
        }
        Bytes sizeBytes;
        store<i32>(sizeBytes, static_cast<i32>(newSize));
        Result<SiblingEdit> sized = replaceSibling(*reopened, place, block->sizeId, sizeBytes);
        if (!sized) {
            return sized.error();
        }
        const std::string sizePath = place.path.substr(0, place.path.rfind('/') + 1) + std::to_string(block->sizeId);
        edit.recomputed.push_back(str::format("{} {} -> {}", sizePath, storedSize, newSize));
        result = std::move(sized->file);
    }

    // a sibling field of the record set to new bytes when the record carries
    // it with that size; the note names the old and the new value
    const auto setSibling = [&](u32 id, size_t size, const Bytes& value, const std::string& newText,
                                const std::function<std::string(ByteSpan)>& oldText) -> Status {
        Result<EditableFile> reopened = openEditable(std::move(result), file.extension);
        if (!reopened) {
            return Error("the edited file does not open again: " + reopened.error().message);
        }
        Result<std::vector<container::ChainStep>> chain = chainOf(*reopened, place);
        if (!chain) {
            return chain.error();
        }
        const Entry* sibling = chain->back().list.find(id);
        result = Bytes(reopened->bytes().begin(), reopened->bytes().end());
        if (sibling == nullptr || sibling->size() != size) {
            return Status::success();
        }
        Result<SiblingEdit> set = replaceSibling(*reopened, place, id, value);
        if (!set) {
            return set.error();
        }
        edit.recomputed.push_back(str::format("{} {} -> {}", id, oldText(set->before), newText));
        result = std::move(set->file);
        return Status::success();
    };
    const bool entity = place.inRecord && isEntityClass(place.schema->name);
    const bool structure = entity && place.flag[1] == 80;

    // the navigation cell of a placed entity follows its position: field 22
    // is twice the x and field 23 twice the z, rounded down; an entity that
    // carries only one of the two gets that one. A structure piece keeps its
    // cell in field 60: x / 4, z / 4 and y / 3, rounded down
    if (entity && place.path == "20" && bytes.size() == 12) {
        const Vec3 position{load<f32>(bytes, 0), load<f32>(bytes, 4), load<f32>(bytes, 8)};
        const auto i32Text = [](ByteSpan before) { return std::to_string(load<i32>(before, 0)); };
        for (const auto& [id, cell] :
             {std::pair{u32{22}, navigationCell(position.x)}, std::pair{u32{23}, navigationCell(position.z)}}) {
            Bytes cellBytes;
            store<i32>(cellBytes, cell);
            if (Status status = setSibling(id, 4, cellBytes, std::to_string(cell), i32Text); !status) {
                return status.error();
            }
        }
        if (structure) {
            const std::array<i32, 3> cell = structureCell(position);
            Bytes cellBytes;
            for (const i32 part : cell) {
                store<i32>(cellBytes, part);
            }
            const auto cellText = [](ByteSpan before) {
                return str::format("{},{},{}", load<i32>(before, 0), load<i32>(before, 4), load<i32>(before, 8));
            };
            if (Status status = setSibling(60, 12, cellBytes, cellText(cellBytes), cellText); !status) {
                return status.error();
            }
        }
    }
    // the quarter turns of a structure piece, field 61, follow its rotation
    if (structure && place.path == "21" && bytes.size() == 16) {
        const Quat rotation{load<f32>(bytes, 0), load<f32>(bytes, 4), load<f32>(bytes, 8), load<f32>(bytes, 12)};
        const u32 turns = quarterTurns(rotation);
        Bytes turnBytes;
        store<u32>(turnBytes, turns);
        if (Status status = setSibling(61, 4, turnBytes, std::to_string(turns),
                                       [](ByteSpan before) { return std::to_string(load<u32>(before, 0)); });
            !status) {
            return status.error();
        }
    }
    // and the other way round: the rotation of a piece that carries one
    // follows its quarter turns
    if (structure && place.path == "61" && bytes.size() == 4) {
        const Quat rotation = map::quarterTurnRotation(load<i32>(bytes, 0));
        Bytes rotationBytes;
        for (const f32 part : {rotation.x, rotation.y, rotation.z, rotation.w}) {
            store<f32>(rotationBytes, part);
        }
        const auto quatText = [](ByteSpan before) {
            return rotationText(
                Quat{load<f32>(before, 0), load<f32>(before, 4), load<f32>(before, 8), load<f32>(before, 12)});
        };
        if (Status status = setSibling(21, 16, rotationBytes, rotationText(rotation), quatText); !status) {
            return status.error();
        }
    }

    // opened over a buffer this function still owns, so the bytes move into
    // the result once they are read back
    const auto own = std::make_shared<Bytes>(std::move(result));
    {
        Result<EditableFile> written = openEditable(std::shared_ptr<const Bytes>(own), file.extension);
        if (!written) {
            return Error("the edited file does not open again: " + written.error().message);
        }
        Result<Bytes> back = fieldBytes(*written, place);
        if (!back || *back != bytes) {
            return Error("the edited file does not read the new value back from the field");
        }
        Result<std::string> newValue = valueText(codec, *back);
        if (!newValue) {
            return newValue.error();
        }
        edit.newValue = std::move(*newValue);
    }
    edit.newSize = own->size();
    edit.file = std::move(*own);
    edit.warnings = derivedFieldNotes(place);
    return edit;
}

/// The controls of one class a search through the windows collects.
struct ControlHunt
{
    std::array<u8, 4> flag{};
    std::vector<List> found;
};

/// The lists of the records of the class the hunt names among the controls in
/// `wrapper`, a wrapped record list {1 -> records}, and below them in the
/// lists of their children, tab pages and scroll bars.
void collectControls(ByteSpan bytes, const Entry& wrapper, ControlHunt& hunt, size_t depth)
{
    const std::optional<List> outer = container::parseList(bytes, wrapper);
    const Entry* inner = outer ? outer->find(1) : nullptr;
    const std::optional<List> records =
        inner != nullptr && inner->size() > 1 ? container::parseList(bytes, *inner) : std::nullopt;
    // a window of the game nests five levels deep; the bound stops a corrupt file
    if (!records || depth > 32) {
        return;
    }
    for (const Entry& entry : records->entries) {
        const std::optional<container::Record> control = container::parseRecord(bytes, entry);
        if (!control || !ui::recordClass::isControl(control->flag)) {
            continue;
        }
        if (control->flag == hunt.flag) {
            hunt.found.push_back(control->list);
        }
        for (const u32 id : {ui::controlField::kChildren, ui::controlField::kTabPages, ui::controlField::kScrollBar}) {
            if (const Entry* below = control->list.find(id)) {
                collectControls(bytes, *below, hunt, depth + 1);
            }
        }
    }
}

/// The controls of class `flag` in every window of the pack: they are no
/// records of a namespace, they lie inside the window records of item 39.
std::vector<List> windowControls(ByteSpan bytes, const List& top, const std::array<u8, 4>& flag)
{
    ControlHunt hunt{flag, {}};
    const Entry* item = top.find(ui::kLayoutItem);
    if (item == nullptr) {
        return {};
    }
    for (const container::AssetRecord& window : container::recordsInItem(bytes, *item)) {
        const Entry* payload = window.record.list.find(ui::layoutField::kPayload);
        const std::optional<List> roots = payload != nullptr ? container::parseList(bytes, *payload) : std::nullopt;
        if (const Entry* wrapper = roots ? roots->find(ui::layoutField::kRoots) : nullptr) {
            collectControls(bytes, *wrapper, hunt, 0);
        }
    }
    return std::move(hunt.found);
}

/// Whether the record of class `flag` is a control of a window of a pack.
bool isWindowControl(const EditableFile& file, const std::array<u8, 4>& flag)
{
    return file.kind == container::FileKind::ResourcePack && !file.tops.empty() && ui::recordClass::isControl(flag);
}

/// The records of the class of `record` in `file` besides it, each as its
/// list: the records of the maps by their family, the records of a pack by
/// their four class bytes, the controls of the windows of an interface pack
/// in every window.
std::vector<List> siblingRecords(const EditableFile& file, const RecordPlace& record)
{
    std::vector<List> out;
    const ByteSpan bytes = file.bytes();
    if (file.kind == container::FileKind::MapFile && file.tops.size() >= 2) {
        for (const Entry* groups : file.tops[1].findAll(map::mapItem::kObjectGroups)) {
            map::visitObjectGroups(
                bytes, *groups, [](const container::Record&) {},
                [&](const container::Record& other, const Entry&) {
                    if (other.flag[1] == record.flag[1] && other.flag[2] == record.flag[2] &&
                        other.flag[3] == record.flag[3]) {
                        out.push_back(other.list);
                    }
                });
        }
        return out;
    }
    if (file.kind != container::FileKind::ResourcePack || file.tops.empty()) {
        return out;
    }
    if (isWindowControl(file, record.flag)) {
        return windowControls(bytes, file.tops.front(), record.flag);
    }
    for (const Entry& item : file.tops.front().entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kEditorXml) {
            continue;
        }
        for (const container::AssetRecord& other : container::recordsInItem(bytes, item)) {
            if (other.record.flag == record.flag) {
                out.push_back(other.record.list);
            }
        }
    }
    return out;
}

/// Where field `id` goes among `present`, the ids a record holds in their
/// order: in front of the first of them a sibling stores behind the field,
/// since the records of one class keep one order; none when no sibling
/// carries the field.
std::optional<size_t> indexAmongSiblings(const std::vector<u32>& present, const std::vector<List>& siblings, u32 id)
{
    size_t at = present.size();
    bool witnessed = false;
    for (const List& sibling : siblings) {
        const Entry* own = sibling.find(id);
        if (own == nullptr) {
            continue;
        }
        witnessed = true;
        const size_t ownIndex = static_cast<size_t>(own - sibling.entries.data());
        for (size_t i = 0; i < present.size() && i < at; ++i) {
            const Entry* other = sibling.find(present[i]);
            if (other != nullptr && static_cast<size_t>(other - sibling.entries.data()) > ownIndex) {
                at = i;
                break;
            }
        }
    }
    return witnessed ? std::optional<size_t>(at) : std::nullopt;
}

} // namespace

Result<FieldEdit> setField(const EditableFile& file, const FieldPlace& place, const EditValue& value)
{
    if (place.schema == nullptr || place.field == nullptr) {
        return Error("the place names no field of the schema");
    }
    const FieldCodec codec = codecOf(*place.schema, *place.field);
    Result<std::vector<container::ChainStep>> chain = chainOf(file, place);
    if (!chain) {
        return chain.error();
    }
    const Entry& entry = chain->back().list.entries[chain->back().entry];
    const ByteSpan stored =
        file.bytes().subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
    Result<std::string> oldValue = valueText(codec, stored);
    if (!oldValue) {
        return oldValue.error();
    }
    Result<Bytes> bytes = encodeValue(codec, stored, value);
    if (!bytes) {
        return bytes.error();
    }
    if (Status status = checkPieceTurn(place, *bytes); !status) {
        return status.error();
    }
    Result<container::EntryReplacement> replaced = replaceIn(file, *chain, *bytes);
    if (!replaced) {
        return replaced.error();
    }
    FieldEdit edit;
    edit.oldValue = std::move(*oldValue);
    edit.oldSize = file.size();
    edit.lists = std::move(replaced->lists);
    return finishFieldEdit(file, place, codec, *bytes, stored, std::move(replaced->bytes), std::move(edit));
}

Result<FieldEdit> insertField(const EditableFile& file, const RecordPlace& record, const FieldLookup& lookup,
                              const EditValue& value)
{
    if (lookup.schema == nullptr || lookup.field == nullptr) {
        return Error("the lookup names no field of the schema");
    }
    if (lookup.place) {
        return Error(str::format("the record carries field {} already", lookup.path));
    }
    if (lookup.path.find('/') != std::string::npos) {
        return Error(str::format("field {} lies below the record's own list; only a field of the list itself is "
                                 "put in",
                                 lookup.path));
    }
    const std::optional<u32> id = fieldId(lookup.path);
    if (!id) {
        return Error(str::format("{} is not a field path", lookup.path));
    }
    const FieldCodec codec = codecOf(*lookup.schema, *lookup.field);
    if (isListType(codec.type) || codec.textBlock) {
        return Error(str::format("field {} is a {}, which is not put in whole", lookup.path, typeName(codec.type)));
    }
    Result<List> list = recordList(file, record);
    if (!list) {
        return list.error();
    }
    // where the field goes: for an entity the sequence its family follows on
    // every map, else the order the records of the class in this file keep
    std::vector<u32> present;
    for (const Entry& e : list->entries) {
        present.push_back(e.id);
    }
    const bool entity = record.flag[2] == 70 && record.flag[3] == 0 && file.kind == container::FileKind::MapFile &&
                        isEntityClass(record.classes.front()->name);
    if (entity && record.flag[1] == 80 && *id == 21) {
        return turnPiece(file, record, lookup, codec, value);
    }
    std::optional<size_t> index;
    const Entry* layoutWitness = nullptr; // a sibling's entry of the field: the layout of a string
    List witnessList;
    if (entity) {
        index = fieldInsertIndex(entityFieldSequence(record.flag[1]), present, *id);
        if (!index) {
            return Error(str::format("no entity of the family {} on the 37 maps of the game carries field {}, so "
                                     "nothing says where it goes",
                                     static_cast<int>(record.flag[1]), *id));
        }
    }
    const std::vector<List> siblings = siblingRecords(file, record);
    if (!entity) {
        index = indexAmongSiblings(present, siblings, *id);
        if (!index) {
            return Error(str::format("no record of the class {} in the file carries field {}, so nothing says "
                                     "where it goes",
                                     container::Record{record.flag, {}}.flagText(), *id));
        }
    }
    for (const List& sibling : siblings) {
        if (const Entry* own = sibling.find(*id); own != nullptr) {
            witnessList = sibling;
            layoutWitness = witnessList.find(*id);
            break;
        }
    }
    // the bytes: a number by its size, a string laid out as the siblings
    // store it (the NUL counted when they count one; none on the entities of
    // the maps, one on the records of the packs when no sibling says)
    Bytes shape;
    if (const size_t size = fixedSize(codec.type); size != 0) {
        shape.assign(size, 0);
    } else if (codec.type == FieldType::String) {
        bool nul = file.kind == container::FileKind::ResourcePack;
        if (layoutWitness != nullptr && layoutWitness->size() >= 5) {
            nul = file.bytes()[static_cast<size_t>(layoutWitness->data.end) - 1] == 0;
        }
        store<i32>(shape, nul ? 1 : 0);
        if (nul) {
            shape.push_back(0);
        }
    }
    Result<Bytes> bytes = encodeValue(codec, shape, value);
    if (!bytes) {
        return bytes.error();
    }
    // the chain: the lists down to the record, then the record's own list
    Result<std::vector<container::ChainStep>> chain = chainOfRecord(file, record);
    if (!chain) {
        return chain.error();
    }
    chain->push_back(container::ChainStep{*list, *index});
    Result<container::EntryReplacement> edited =
        editIn(file, *chain, container::EntryEdit{container::EntryEditKind::Insert, *id, ByteSpan(*bytes)});
    if (!edited) {
        return edited.error();
    }
    FieldEdit edit;
    edit.oldValue = "none";
    edit.oldSize = file.size();
    edit.lists = std::move(edited->lists);
    edit.inserted = true;
    edit.insertIndex = *index;
    edit.insertAfter = *index == 0 ? 0 : present[*index - 1];
    // the place of the field in the edited file: the record keeps its route,
    // the field is at the index it was put in
    FieldPlace place;
    place.top = record.top;
    place.route = record.route;
    place.route.push_back(RouteStep{*index, 0});
    place.schema = lookup.schema;
    place.field = lookup.field;
    place.path = lookup.path;
    place.inRecord = true;
    place.flag = record.flag;
    return finishFieldEdit(file, place, codec, *bytes, ByteSpan(), std::move(edited->bytes), std::move(edit));
}

namespace {

/// The id of the one field of a block the game leaves at a zero byte while
/// the property is not set: the key of a reference, the number of a link.
constexpr std::string_view kBlockField = "20";

/// The place of the field of `end` once `step` leads to it from the list the
/// walk stands in.
WalkField walkedThrough(const EditableFile& file, WalkEnd end, std::initializer_list<RouteStep> steps)
{
    end.state.route.insert(end.state.route.end(), steps);
    return walkFieldOf(file, end.state, end.field, end.typeText);
}

/// The lists of the other records of the list the walk chose its record
/// from: what says where a field goes and how a string is laid out.
Result<std::vector<List>> siblingsOnWalk(const EditableFile& file, const WalkEnd& end)
{
    // a control of a window: every control of its class in the windows of
    // the pack, since the siblings of a list often all lack a left or a top
    if (isWindowControl(file, end.state.flag)) {
        return windowControls(file.bytes(), file.tops.front(), end.state.flag);
    }
    FieldPlace record;
    record.top = file.kind == container::FileKind::MapFile ? 1 : 0;
    record.route = end.state.route;
    Result<std::vector<container::ChainStep>> chain = chainOf(file, record);
    if (!chain) {
        return chain.error();
    }
    std::vector<List> out;
    for (size_t i = 0; i < chain->back().list.entries.size(); ++i) {
        const std::optional<container::Record> other =
            i == chain->back().entry ? std::nullopt
                                     : container::parseRecord(file.bytes(), chain->back().list.entries[i]);
        if (other) {
            out.push_back(other->list);
        }
    }
    return out;
}

/// The bytes a new field takes for `value`: a number by the size of its
/// type, a string laid out as `witness` stores one (the NUL counted when it
/// counts one; without a witness a pack counts it and a bare list does not).
Result<Bytes> newFieldBytes(const EditableFile& file, const FieldCodec& codec, const Entry* witness,
                            const EditValue& value)
{
    Bytes shape;
    if (const size_t size = fixedSize(codec.type); size != 0) {
        shape.assign(size, 0);
    } else if (codec.type == FieldType::String) {
        bool nul = file.kind == container::FileKind::ResourcePack;
        if (witness != nullptr && witness->size() >= 5) {
            nul = file.bytes()[static_cast<size_t>(witness->data.end) - 1] == 0;
        }
        store<i32>(shape, nul ? 1 : 0);
        if (nul) {
            shape.push_back(0);
        }
    } else {
        return Error(str::format("a {} is not put in whole", typeName(codec.type)));
    }
    return encodeValue(codec, shape, value);
}

/// A field of the record the walk entered that the record lacks, put in at
/// the place the other records of its list keep it.
Result<WalkEdit> insertOnWalk(const EditableFile& file, const WalkEnd& end, u32 id, const EditValue& value)
{
    Result<std::vector<List>> siblings = siblingsOnWalk(file, end);
    if (!siblings) {
        return siblings.error();
    }
    std::vector<u32> present;
    for (const Entry& entry : end.state.list.entries) {
        present.push_back(entry.id);
    }
    const std::optional<size_t> index = indexAmongSiblings(present, *siblings, id);
    if (!index && isWindowControl(file, end.state.flag)) {
        return Error(str::format("no control of the class {} in the windows of the pack carries field {}, so nothing "
                                 "says where it goes",
                                 container::Record{end.state.flag, {}}.flagText(), id));
    }
    if (!index) {
        return Error(str::format("no other record of {} carries field {}, so nothing says where it goes",
                                 end.state.where(), id));
    }
    const Entry* witness = nullptr;
    for (const List& sibling : *siblings) {
        witness = witness != nullptr ? witness : sibling.find(id);
    }
    const FieldCodec codec = codecOf(*end.field.schema, *end.field.field);
    Result<Bytes> bytes = newFieldBytes(file, codec, witness, value);
    if (!bytes) {
        return bytes.error();
    }
    WalkField walked = walkedThrough(file, end, {RouteStep{*index, 0}});
    FieldPlace record = walked.place;
    record.route.pop_back();
    Result<std::vector<container::ChainStep>> chain = chainOf(file, record);
    if (!chain) {
        return chain.error();
    }
    chain->push_back(container::ChainStep{end.state.list, *index});
    Result<container::EntryReplacement> edited =
        editIn(file, *chain, container::EntryEdit{container::EntryEditKind::Insert, id, ByteSpan(*bytes)});
    if (!edited) {
        return edited.error();
    }
    FieldEdit edit;
    edit.oldValue = "none";
    edit.oldSize = file.size();
    edit.lists = std::move(edited->lists);
    edit.inserted = true;
    edit.insertIndex = *index;
    edit.insertAfter = *index == 0 ? 0 : present[*index - 1];
    Result<FieldEdit> done =
        finishFieldEdit(file, walked.place, codec, *bytes, ByteSpan(), std::move(edited->bytes), std::move(edit));
    if (!done) {
        return done.error();
    }
    return WalkEdit{std::move(walked), std::move(*done)};
}

/// The one field of a block the record leaves at a zero byte, put in with its
/// block: the entry of the block takes {20 value}.
Result<WalkEdit> buildBlockOnWalk(const EditableFile& file, const WalkEnd& end, size_t blockIndex,
                                  const EditValue& value)
{
    const u32 blockId = end.state.list.entries[blockIndex].id;
    Result<std::vector<List>> siblings = siblingsOnWalk(file, end);
    if (!siblings) {
        return siblings.error();
    }
    // a sibling that carries the block says how its string is laid out
    const Entry* witness = nullptr;
    List witnessBlock;
    for (const List& sibling : *siblings) {
        const Entry* block = sibling.find(blockId);
        std::optional<List> held =
            block != nullptr && block->size() > 1 ? container::parseList(file.bytes(), *block) : std::nullopt;
        if (witness == nullptr && held && held->find(20) != nullptr) {
            witnessBlock = std::move(*held);
            witness = witnessBlock.find(20);
        }
    }
    const FieldCodec codec = codecOf(*end.field.schema, *end.field.field);
    Result<Bytes> bytes = newFieldBytes(file, codec, witness, value);
    if (!bytes) {
        return bytes.error();
    }
    // a list of one entry, its id and its offset 0 as a byte pair
    Bytes block = {1, 20, 0};
    block.insert(block.end(), bytes->begin(), bytes->end());
    WalkField walked = walkedThrough(file, end, {RouteStep{blockIndex, 0}, RouteStep{0, 0}});
    FieldPlace blockPlace = walked.place;
    blockPlace.route.pop_back();
    Result<container::EntryReplacement> replaced = replaceAt(file, blockPlace, block);
    if (!replaced) {
        return replaced.error();
    }
    FieldEdit edit;
    edit.oldValue = "none";
    edit.oldSize = file.size();
    edit.lists = std::move(replaced->lists);
    Result<FieldEdit> done =
        finishFieldEdit(file, walked.place, codec, *bytes, ByteSpan(), std::move(replaced->bytes), std::move(edit));
    if (!done) {
        return done.error();
    }
    return WalkEdit{std::move(walked), std::move(*done)};
}

Result<WalkEdit> clearBlockOnWalk(const EditableFile& file, WalkField walked);

/// A key a block of the record lacks while it holds others: the block, its
/// place in the record and the key.
struct BlockKey
{
    size_t blockIndex = 0;
    List held;
    u32 key = 0;
};

/// The block `blockId` of each of the records, where it is a list.
std::vector<List> blocksOf(const EditableFile& file, const std::vector<List>& records, u32 blockId)
{
    std::vector<List> out;
    for (const List& record : records) {
        const Entry* block = record.find(blockId);
        std::optional<List> list =
            block != nullptr && block->size() > 1 ? container::parseList(file.bytes(), *block) : std::nullopt;
        if (list) {
            out.push_back(std::move(*list));
        }
    }
    return out;
}

/// The key put into its block at the place the same block of the other
/// records keeps it (the chunk 20 of a reference in front of its name 21),
/// its string laid out as theirs.
Result<WalkEdit> insertKeyOnWalk(const EditableFile& file, const WalkEnd& end, const BlockKey& block,
                                 const EditValue& value)
{
    const u32 blockId = end.state.list.entries[block.blockIndex].id;
    Result<std::vector<List>> siblings = siblingsOnWalk(file, end);
    if (!siblings) {
        return siblings.error();
    }
    const std::vector<List> blocks = blocksOf(file, *siblings, blockId);
    std::vector<u32> present;
    for (const Entry& entry : block.held.entries) {
        present.push_back(entry.id);
    }
    const std::optional<size_t> index = indexAmongSiblings(present, blocks, block.key);
    if (!index) {
        return Error(str::format("no other record of {} carries key {} in field {}, so nothing says where it goes",
                                 end.state.where(), block.key, blockId));
    }
    const Entry* witness = nullptr;
    for (const List& other : blocks) {
        witness = witness != nullptr ? witness : other.find(block.key);
    }
    const FieldCodec codec = codecOf(*end.field.schema, *end.field.field);
    Result<Bytes> bytes = newFieldBytes(file, codec, witness, value);
    if (!bytes) {
        return bytes.error();
    }
    WalkField walked = walkedThrough(file, end, {RouteStep{block.blockIndex, 0}, RouteStep{*index, 0}});
    FieldPlace blockPlace = walked.place;
    blockPlace.route.pop_back();
    Result<std::vector<container::ChainStep>> chain = chainOf(file, blockPlace);
    if (!chain) {
        return chain.error();
    }
    chain->push_back(container::ChainStep{block.held, *index});
    Result<container::EntryReplacement> edited =
        editIn(file, *chain, container::EntryEdit{container::EntryEditKind::Insert, block.key, ByteSpan(*bytes)});
    if (!edited) {
        return edited.error();
    }
    FieldEdit edit;
    edit.oldValue = "none";
    edit.oldSize = file.size();
    edit.lists = std::move(edited->lists);
    edit.inserted = true;
    edit.insertIndex = *index;
    edit.insertAfter = *index == 0 ? 0 : present[*index - 1];
    Result<FieldEdit> done =
        finishFieldEdit(file, walked.place, codec, *bytes, ByteSpan(), std::move(edited->bytes), std::move(edit));
    if (!done) {
        return done.error();
    }
    return WalkEdit{std::move(walked), std::move(*done)};
}

/// A key the block lacks: put in, or for an empty value of the key 20 of a
/// reference that names a picture alone (21) the block back to its zero byte.
Result<WalkEdit> keyOnWalk(const EditableFile& file, const WalkEnd& end, const BlockKey& block, const EditValue& value)
{
    if (!value.text.empty() || value.fromFile) {
        return insertKeyOnWalk(file, end, block, value);
    }
    if (block.key == 20 && block.held.size() == 1 && block.held.entries.front().id == 21) {
        return clearBlockOnWalk(file, walkedThrough(file, end, {RouteStep{block.blockIndex, 0}, RouteStep{0, 0}}));
    }
    return Error(str::format("field {} of {} holds no key {} and no value is given",
                             end.state.list.entries[block.blockIndex].id, end.state.where(), block.key));
}

/// The field a walk names is not in the file: a field of the record the walk
/// entered that the record lacks, field 20 of a block it leaves at a zero
/// byte, or a key a block holding others lacks, is put in; `refusal` (what
/// placeOnWalk() said) for anything else.
Result<WalkEdit> fillOnWalk(const EditableFile& file, std::string_view path, const EditValue& value,
                            const Error& refusal)
{
    Result<WalkEnd> end = walkEnd(file, path);
    if (!end || !end->state.inRecord) {
        return refusal;
    }
    const std::vector<std::string> steps = str::split(end->field.concrete, '/');
    const std::optional<u32> first = fieldId(steps.front());
    if (!first) {
        return refusal;
    }
    const Entry* entry = end->state.list.find(*first);
    if (steps.size() == 1 && entry == nullptr && !end->field.raw) {
        return insertOnWalk(file, *end, *first, value);
    }
    if (steps.size() != 2 || entry == nullptr) {
        return refusal;
    }
    const bool emptyBlock = entry->size() == 1 && file.bytes()[static_cast<size_t>(entry->offset())] == 0;
    if (!emptyBlock) {
        const std::optional<u32> key = fieldId(steps[1]);
        std::optional<List> held = container::parseList(file.bytes(), *entry);
        if (!key || !held || held->empty() || held->find(*key) != nullptr) {
            return refusal;
        }
        return keyOnWalk(file, *end,
                         BlockKey{static_cast<size_t>(entry - end->state.list.entries.data()), std::move(*held), *key},
                         value);
    }
    if (steps[1] != kBlockField || end->field.raw) {
        return refusal;
    }
    if (value.text.empty() && !value.fromFile) {
        return Error(str::format("{} holds no value and none is given: the block stays at its zero byte", path));
    }
    return buildBlockOnWalk(file, *end, static_cast<size_t>(entry - end->state.list.entries.data()), value);
}

/// The field is field 20 of a block of a record that holds nothing else, or
/// nothing but the name 21 of a reference: an empty value takes the block out.
bool clearsBlock(const EditableFile& file, const WalkField& walked, const EditValue& value)
{
    const std::vector<std::string> steps = str::split(walked.place.path, '/');
    if (!value.text.empty() || value.fromFile || !walked.place.inRecord || steps.size() != 2 ||
        steps[1] != kBlockField) {
        return false;
    }
    const Result<std::vector<container::ChainStep>> chain = chainOf(file, walked.place);
    if (!chain) {
        return false;
    }
    const std::vector<Entry>& keys = chain->back().list.entries;
    return keys.size() == 1 || (keys.size() == 2 && keys[0].id == 20 && keys[1].id == 21);
}

/// The block of the field left at a zero byte, as the game writes a property
/// that is not set.
Result<WalkEdit> clearBlockOnWalk(const EditableFile& file, WalkField walked)
{
    Result<Bytes> stored = fieldBytes(file, walked.place);
    Result<std::string> oldValue = stored ? valueText(codecOf(*walked.place.schema, *walked.place.field), *stored)
                                          : Result<std::string>(stored.error());
    if (!oldValue) {
        return oldValue.error();
    }
    FieldPlace block = walked.place;
    block.route.pop_back();
    const Bytes zero = {0};
    Result<container::EntryReplacement> replaced = replaceAt(file, block, zero);
    if (!replaced) {
        return replaced.error();
    }
    FieldEdit edit;
    edit.oldValue = std::move(*oldValue);
    edit.newValue = "none";
    edit.oldSize = file.size();
    edit.newSize = replaced->bytes.size();
    edit.lists = std::move(replaced->lists);
    edit.file = std::move(replaced->bytes);
    return WalkEdit{std::move(walked), std::move(edit)};
}

/// An edit below the copy of the quest file in the system pack, 70/99/11:
/// field 10 beside it holds the size of the copy and follows it.
Status sizeQuestCopy(const EditableFile& file, const WalkField& walked, FieldEdit& edit)
{
    if (file.kind != container::FileKind::ResourcePack || !str::startsWith(walked.path, "70/99/11/")) {
        return Status::success();
    }
    Result<EditableFile> edited = openEditable(std::move(edit.file), file.extension);
    if (!edited) {
        return Error("the edited file does not open again: " + edited.error().message);
    }
    edit.file = Bytes(edited->bytes().begin(), edited->bytes().end());
    Result<FieldPlace> size = placeInFile(*edited, "70/99/10");
    if (!size) {
        return size.error();
    }
    Result<std::vector<container::ChainStep>> chain = chainOf(*edited, *size);
    if (!chain) {
        return chain.error();
    }
    const Entry* copy = chain->back().list.find(11);
    const Entry& stored = chain->back().list.entries[chain->back().entry];
    if (copy == nullptr || stored.size() != 4 ||
        load<i32>(edited->bytes(), static_cast<size_t>(stored.offset())) == static_cast<i32>(copy->size())) {
        return Status::success();
    }
    Bytes bytes;
    store<i32>(bytes, static_cast<i32>(copy->size()));
    Result<container::EntryReplacement> replaced = replaceAt(*edited, *size, bytes);
    if (!replaced) {
        return replaced.error();
    }
    edit.recomputed.push_back(str::format(
        "70/99/10 {} -> {}", load<i32>(edited->bytes(), static_cast<size_t>(stored.offset())), copy->size()));
    edit.file = std::move(replaced->bytes);
    edit.newSize = edit.file.size();
    return Status::success();
}

} // namespace

Result<WalkEdit> setOnWalk(const EditableFile& file, std::string_view path, const EditValue& value)
{
    Result<WalkEdit> done = Error("no edit");
    if (Result<WalkField> walked = placeOnWalk(file, path)) {
        if (clearsBlock(file, *walked, value)) {
            done = clearBlockOnWalk(file, std::move(*walked));
        } else if (Result<FieldEdit> edit = setField(file, walked->place, value)) {
            done = WalkEdit{std::move(*walked), std::move(*edit)};
        } else {
            return edit.error();
        }
    } else {
        done = fillOnWalk(file, path, value, walked.error());
    }
    if (!done) {
        return done.error();
    }
    if (Status sized = sizeQuestCopy(file, done->walked, done->edit); !sized) {
        return sized.error();
    }
    return done;
}

} // namespace th::lab
