#include <th/container/list.hpp>
#include <th/core/file.hpp>
#include <th/image/zlib.hpp>
#include <th/save/slot.hpp>

#include <optional>
#include <string_view>

namespace th::save {

namespace {

constexpr std::string_view kMagic{"OSG\0", 4};
constexpr size_t kRecordAt = 8; // the class bytes of the record, after the version and the magic

/// A slot inflates to 1 to 4 KB on the profiles of the game: a table of some
/// ninety names and the state of the creatures. A length past this is no slot;
/// it bounds what a made up stream of empty names can take, a string per four
/// bytes.
constexpr u32 kLargestSlot = 1u << 20;

namespace field {
inline constexpr u32 kGame = 20;   // of the record: the state of the game
inline constexpr u32 kMeta = 20;   // of that list: the meta table
inline constexpr u32 kNames = 20;  // of the table: the names
inline constexpr u32 kValues = 22; // of the table: {22 count, 23 values}
inline constexpr u32 kCount = 22;
inline constexpr u32 kArray = 23;
} // namespace field

/// A big endian u32 at `at`, bounds checked by the caller.
u32 bigU32(ByteSpan bytes, u64 at)
{
    return (u32{bytes[at]} << 24) | (u32{bytes[at + 1]} << 16) | (u32{bytes[at + 2]} << 8) | u32{bytes[at + 3]};
}

std::optional<container::List> listIn(ByteSpan bytes, const container::List& list, u32 id)
{
    const container::Entry* entry = list.find(id);
    return entry != nullptr ? container::parseList(bytes, *entry) : std::nullopt;
}

/// The names of the table: a count, then each name as a length and its bytes.
Result<std::vector<std::string>> readNames(ByteSpan bytes, const container::Entry& entry)
{
    const u64 end = entry.data.end;
    u64 at = entry.data.offset;
    if (end - at < 4) {
        return Error("the slot keeps no count of the meta names");
    }
    const u32 count = bigU32(bytes, at);
    at += 4;
    std::vector<std::string> names;
    for (u32 i = 0; i < count; ++i) {
        if (end - at < 4 || end - at - 4 < bigU32(bytes, at)) {
            return Error("meta name " + std::to_string(i) + " of the slot runs past its field");
        }
        const u32 length = bigU32(bytes, at);
        names.emplace_back(asText(bytes.subspan(at + 4, length)));
        at += 4 + length;
    }
    return names;
}

/// The values of the table: {22 count, 23 the values}, each a big endian i32.
Result<std::vector<i32>> readValues(ByteSpan bytes, const container::List& table)
{
    const std::optional<container::List> values = listIn(bytes, table, field::kValues);
    const container::Entry* count = values ? values->find(field::kCount) : nullptr;
    const container::Entry* array = values ? values->find(field::kArray) : nullptr;
    if (count == nullptr || array == nullptr || count->size() != 4) {
        return Error("the slot keeps no meta values");
    }
    const u32 n = bigU32(bytes, count->data.offset);
    if (array->size() / 4 < n) {
        return Error("the slot keeps fewer meta values than it counts");
    }
    std::vector<i32> out;
    out.reserve(n);
    for (u32 i = 0; i < n; ++i) {
        out.push_back(static_cast<i32>(bigU32(bytes, array->data.offset + 4ull * i)));
    }
    return out;
}

/// The meta table of the inflated bytes of a slot.
Result<Slot> readTable(ByteSpan bytes)
{
    if (bytes.size() < kRecordAt + 4 || bigU32(bytes, 0) != 1 || asText(bytes.subspan(4, 4)) != kMagic) {
        return Error("the slot does not start with version 1 and OSG");
    }
    const std::optional<container::Record> record =
        container::parseRecord(bytes, Span{kRecordAt, static_cast<u64>(bytes.size())});
    const std::optional<container::List> game = record ? listIn(bytes, record->list, field::kGame) : std::nullopt;
    const std::optional<container::List> table = game ? listIn(bytes, *game, field::kMeta) : std::nullopt;
    const container::Entry* names = table ? table->find(field::kNames) : nullptr;
    if (names == nullptr) {
        return Error("the slot keeps no meta table");
    }
    Result<std::vector<std::string>> read = readNames(bytes, *names);
    if (!read) {
        return read.error();
    }
    Result<std::vector<i32>> values = readValues(bytes, *table);
    if (!values) {
        return values.error();
    }
    if (values->size() != read->size()) {
        return Error("the slot keeps " + std::to_string(read->size()) + " meta names and " +
                     std::to_string(values->size()) + " values");
    }
    Slot slot;
    for (size_t i = 0; i < read->size(); ++i) {
        slot.meta.push_back(MetaValue{std::move((*read)[i]), (*values)[i]});
    }
    return slot;
}

} // namespace

std::map<std::string, i32> Slot::metaInts() const
{
    std::map<std::string, i32> out;
    for (const MetaValue& value : meta) {
        out[value.name] = value.value;
    }
    return out;
}

Result<Slot> readSlot(ByteSpan file)
{
    if (file.size() < 4) {
        return Error("a save slot starts with the length of its bytes");
    }
    const u32 length = static_cast<u32>(file[0]) | (static_cast<u32>(file[1]) << 8) |
                       (static_cast<u32>(file[2]) << 16) | (static_cast<u32>(file[3]) << 24);
    if (length > kLargestSlot) {
        return Error("the slot states " + std::to_string(length) + " bytes, more than a slot holds");
    }
    Result<Bytes> bytes = image::inflateZlib(file.subspan(4), length);
    if (!bytes) {
        return Error("the slot does not inflate: " + bytes.error().message);
    }
    return readTable(*bytes);
}

Result<map::MetaInts> metaIntsOf(const std::filesystem::path& slot, std::string_view pairs)
{
    map::MetaInts out;
    if (!slot.empty()) {
        Result<Slot> read = readSlotFile(slot);
        if (!read) {
            return read.error();
        }
        out = read->metaInts();
    }
    Result<map::MetaInts> given = map::parseMetaInts(pairs);
    if (!given) {
        return given.error();
    }
    for (const auto& [name, value] : *given) {
        out[name] = value;
    }
    return out;
}

Result<Slot> readSlotFile(const std::filesystem::path& path)
{
    Result<Bytes> bytes = file::readAll(path);
    if (!bytes) {
        return bytes.error();
    }
    Result<Slot> slot = readSlot(*bytes);
    if (!slot) {
        return Error(file::toUtf8(path.filename()) + ": " + slot.error().message);
    }
    return slot;
}

} // namespace th::save
