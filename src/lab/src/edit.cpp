#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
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

/// The schema entry `text` names in one of `classes`, the first class that
/// names it winning: a path of the schema, "*" filled in, or the name of a
/// field. The concrete path goes to `path`.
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
    std::string names;
    for (const ClassSchema* schema : classes) {
        names += (names.empty() ? "" : ", ") + std::string(schema->name);
    }
    return Error(
        str::format("the schema of {} names no field {}, so nothing says how to read a value there", names, text));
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
        size_t index = list.entries.size();
        for (size_t i = 0; i < list.entries.size(); ++i) {
            if (list.entries[i].id != *id) {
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
        if (s + 1 == segments.size()) {
            route.push_back({index, 0});
            return Status::success();
        }
        bool stepped = false;
        for (const u64 prefix : {u64{0}, kRecordPrefix}) {
            if (std::optional<List> inner = listIn(file, list, RouteStep{index, prefix})) {
                route.push_back({index, prefix});
                list = std::move(*inner);
                stepped = true;
                break;
            }
        }
        if (!stepped) {
            return Error(str::format("field {} holds no list to go on into", walked));
        }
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

/// Item 28 of a pack: {10 source path, 11 size, 12 text}; field 11 equals the
/// size of field 12, its NUL counted, on all 123 blocks of the game.
constexpr TextBlockField kTextBlocks[] = {{"pack", "28/12", 11}};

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

std::string_view asText(ByteSpan bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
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
    return className == "entity" || className == "pointLight" || className == "environmentZone";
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

Result<FieldPlace> placeInRecord(const EditableFile& file, const RecordPlace& record, std::string_view path)
{
    if (record.top >= file.tops.size() || record.route.empty() || record.classes.empty()) {
        return Error("the record place names no record of the file");
    }
    // the list of the record: the route followed to its end, past the class bytes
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
    if (Status status = walkPath(file.bytes(), std::move(list), place.path, "the record", place.route); !status) {
        return status.error();
    }
    return place;
}

Result<FieldPlace> placeInFile(const EditableFile& file, std::string_view path)
{
    const ClassSchema* schema = fileSchema(file.kind, file.extension);
    if (schema == nullptr || file.tops.empty()) {
        return Error("the schema names no class for the lists of this file");
    }
    FieldPlace place;
    // the fields of a map file are those of its main list
    place.top = file.kind == container::FileKind::MapFile ? 1 : 0;
    if (place.top >= file.tops.size()) {
        return Error("the file has no main list");
    }
    Result<std::pair<const ClassSchema*, const FieldEntry*>> field = resolveField({schema}, path, place.path);
    if (!field) {
        return field.error();
    }
    place.schema = field->first;
    place.field = field->second;
    if (Status status = walkPath(file.bytes(), file.tops[place.top], place.path, "the top list", place.route);
        !status) {
        return status.error();
    }
    return place;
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
    const Bytes chunkBytes = countedStringLike(
        file.bytes().subspan(static_cast<size_t>(chunk->offset()), static_cast<size_t>(chunk->size())), copy.chunk);
    Bytes idBytes;
    store<u32>(idBytes, copy.globalId);
    return rewrittenRecord(file, span, [&](const Entry& e) -> std::optional<std::optional<Bytes>> {
        if (e.id == 20) {
            return std::optional<Bytes>(chunkBytes);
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
    case FieldType::Box: {
        if (stored.size() % 4 != 0) {
            return Error(
                str::format("the field holds {} bytes, not a whole number of four byte values", stored.size()));
        }
        std::string out;
        for (size_t at = 0; at < stored.size(); at += 4) {
            out += at == 0 ? "" : ",";
            out += type == FieldType::Ints ? std::to_string(load<i32>(stored, at)) : floatText(load<f32>(stored, at));
        }
        return out;
    }
    case FieldType::String: {
        Result<ByteSpan> text = storedText(codec, stored);
        if (!text) {
            return text.error();
        }
        return str::utf8FromFileBytes(asText(*text));
    }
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
    case FieldType::Box: {
        const std::vector<std::string> numbers = parts(text);
        if (size != 0 && numbers.size() != size / 4) {
            return Error(str::format("a {} takes {} numbers, {} were given", typeName(type), size / 4, numbers.size()));
        }
        for (const std::string& number : numbers) {
            if (isFloatType(type)) {
                Result<f32> value32 = parseFloat(number);
                if (!value32) {
                    return value32.error();
                }
                store<f32>(out, *value32);
            } else {
                Result<i64> value32 =
                    parseInteger(number, std::numeric_limits<i32>::min(), std::numeric_limits<i32>::max());
                if (!value32) {
                    return value32.error();
                }
                store<i32>(out, static_cast<i32>(*value32));
            }
        }
        return out;
    }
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
    Result<container::EntryReplacement> replaced = replaceIn(file, *chain, *bytes);
    if (!replaced) {
        return replaced.error();
    }
    FieldEdit edit;
    edit.oldValue = std::move(*oldValue);
    edit.oldSize = file.size();
    edit.lists = std::move(replaced->lists);
    Bytes result = std::move(replaced->bytes);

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
        const i64 newSize = storedSize + static_cast<i64>(bytes->size()) - static_cast<i64>(stored.size());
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

    // the navigation cell of a placed entity follows its position: field 22
    // is twice the x and field 23 twice the z, rounded down; an entity that
    // carries only one of the two gets that one
    if (place.inRecord && place.path == "20" && isEntityClass(place.schema->name) && bytes->size() == 12) {
        const f32 x = load<f32>(*bytes, 0);
        const f32 z = load<f32>(*bytes, 8);
        for (const auto& [id, cell] : {std::pair{u32{22}, navigationCell(x)}, std::pair{u32{23}, navigationCell(z)}}) {
            Result<EditableFile> reopened = openEditable(std::move(result), file.extension);
            if (!reopened) {
                return Error("the edited file does not open again: " + reopened.error().message);
            }
            Result<std::vector<container::ChainStep>> cellChain = chainOf(*reopened, place);
            if (!cellChain) {
                return cellChain.error();
            }
            const List& holder = cellChain->back().list;
            const Entry* cellEntry = holder.find(id);
            result = Bytes(reopened->bytes().begin(), reopened->bytes().end());
            if (cellEntry == nullptr || cellEntry->size() != 4) {
                continue;
            }
            Bytes cellBytes;
            store<i32>(cellBytes, cell);
            Result<SiblingEdit> set = replaceSibling(*reopened, place, id, cellBytes);
            if (!set) {
                return set.error();
            }
            edit.recomputed.push_back(str::format("{} {} -> {}", id, load<i32>(set->before, 0), cell));
            result = std::move(set->file);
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
        if (!back || *back != *bytes) {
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

} // namespace th::lab
