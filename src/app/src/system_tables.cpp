#include "system_tables.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/schema.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>
#include <set>

namespace th::app {
namespace {

using container::Entry;
using container::List;

/// Lists below an item the grid opens; the deepest field of the tables sits
/// four down (80/38/60/20).
constexpr size_t kMaxDepth = 6;
/// A text longer than this is the XML of a string table, which the
/// Localization document edits cell by cell; it is shown by its size here.
constexpr size_t kLongText = 1024;
/// Bytes shown as hex in a cell and edited as such; a longer blob is shown by
/// its size.
constexpr size_t kShortBlob = 16;
/// The first bytes of Lua byte code.
constexpr std::string_view kLuaSignature = "\x1bLua";

ByteSpan bytesOf(ByteSpan file, const Entry& entry)
{
    return file.subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
}

/// The list an entry holds; four bytes are always a number in this format.
std::optional<List> listOf(ByteSpan file, const Entry& entry)
{
    if (entry.size() == 4 || entry.size() == 0) {
        return std::nullopt;
    }
    return container::parseList(file, entry);
}

/// Four bytes a writer would store as a float: a normal number in the range
/// the tables use. Small whole numbers, colours and zero read as no float.
bool plausibleFloat(ByteSpan bytes)
{
    f32 value = 0.0f;
    std::memcpy(&value, bytes.data(), 4);
    const f32 size = std::fabs(value);
    return std::isnormal(value) && size >= 1e-6f && size <= 1e7f;
}

/// The bytes are an i32 length and that many printable characters, the last
/// of them a NUL or not.
bool countedString(ByteSpan bytes)
{
    i32 length = 0;
    if (bytes.size() < 5) {
        return false;
    }
    std::memcpy(&length, bytes.data(), 4);
    if (length <= 0 || static_cast<u64>(length) != bytes.size() - 4) {
        return false;
    }
    const ByteSpan text = bytes.subspan(4, bytes.size() - (bytes.back() == 0 ? 5 : 4));
    return std::all_of(text.begin(), text.end(), [](u8 c) { return c >= 0x20 || c == '\t' || c == '\r' || c == '\n'; });
}

/// The type the bytes of a field the schema does not name suggest, the
/// reading the Format Lab gives them: a byte, an int or a float by the look
/// of its four bytes, a counted string, floats, or bytes.
lab::FieldType suggestedType(ByteSpan bytes)
{
    if (bytes.size() == 1) {
        return lab::FieldType::Byte;
    }
    if (bytes.size() == 4) {
        return plausibleFloat(bytes) ? lab::FieldType::Float32 : lab::FieldType::Int32;
    }
    if (countedString(bytes)) {
        return lab::FieldType::String;
    }
    bool floats = bytes.size() % 4 == 0 && bytes.size() <= 64;
    for (size_t at = 0; floats && at < bytes.size(); at += 4) {
        floats = plausibleFloat(bytes.subspan(at, 4));
    }
    return floats ? lab::FieldType::Floats : lab::FieldType::Bytes;
}

bool isListType(lab::FieldType type)
{
    return type == lab::FieldType::List || type == lab::FieldType::Ref || type == lab::FieldType::Record ||
           type == lab::FieldType::Records || type == lab::FieldType::Empty;
}

/// A value as a cell shows it, and whether the cell edits it.
struct Shown
{
    std::string text;
    bool editable = false;
};

Shown leafValue(ByteSpan bytes, const lab::FieldCodec& codec)
{
    Result<std::string> text = lab::valueText(codec, bytes);
    if (!text) {
        return {"(" + text.error().message + ")", false};
    }
    if (codec.textBlock && bytes.size() > kLongText) {
        return {
            str::format("text, {} bytes; the Localization document edits its cells", str::groupDigits(bytes.size())),
            false};
    }
    const bool hex = codec.type == lab::FieldType::Bytes || codec.type == lab::FieldType::Strings ||
                     codec.type == lab::FieldType::Colors;
    if (hex && bytes.size() > kShortBlob) {
        return {str::format("{} bytes", str::groupDigits(bytes.size())), false};
    }
    return {std::move(*text), true};
}

/// The string key of a reference block: field 20 of its list. None for an
/// empty block, the gate a domain does not have.
std::optional<std::pair<std::string, const Entry*>> referenceKey(ByteSpan file, const Entry& entry)
{
    const std::optional<List> list = listOf(file, entry);
    const Entry* key = list ? list->find(20) : nullptr;
    if (key == nullptr) {
        return std::nullopt;
    }
    Result<std::string> text = lab::valueText(lab::FieldCodec{lab::FieldType::String}, bytesOf(file, *key));
    if (!text) {
        return std::nullopt;
    }
    return std::pair{std::move(*text), key};
}

/// The size of the byte code of a Lua chunk block {21 source, 22 size, 23
/// byte code}; none when the entry holds no such block.
std::optional<u64> chunkSize(ByteSpan file, const Entry& entry)
{
    const std::optional<List> list = listOf(file, entry);
    const Entry* code = list ? list->find(23) : nullptr;
    if (code == nullptr || code->size() < kLuaSignature.size() ||
        asText(bytesOf(file, *code).first(kLuaSignature.size())) != kLuaSignature) {
        return std::nullopt;
    }
    return code->size();
}

std::string fieldsText(size_t count)
{
    return count == 0 ? std::string("empty block") : str::format("block of {} fields", count);
}

/// What the walk over the tables reads and finds: the bytes, the class that
/// names the items, and the lists of records met on the way.
struct Reader
{
    ByteSpan file;
    const lab::ClassSchema* tables = nullptr;
    std::vector<SystemTable> found;

    [[nodiscard]] bool holdsTable(std::string_view path) const
    {
        return std::any_of(found.begin(), found.end(), [path](const SystemTable& t) { return t.path == path; });
    }
};

/// The name of a list of records: the name of its path, or of its field 1,
/// or the path.
std::string tableName(const Reader& reader, const std::string& path)
{
    for (const std::string& candidate : {path, path + "/1"}) {
        if (const lab::NamedField named = lab::namedField(*reader.tables, candidate); named.schema != nullptr) {
            return std::string(named.field->name);
        }
    }
    return path;
}

/// The step that names a record in a walk: its id, else its name in the
/// quote it does not hold; empty when it carries neither.
std::string recordKey(ByteSpan file, const container::Record& record)
{
    if (const std::optional<i32> id = lab::recordId(file, record)) {
        return "#" + std::to_string(*id);
    }
    const std::string name = lab::recordName(file, record, lab::Scope::Pack);
    if (name.empty() || (name.find('\'') != std::string::npos && name.find('"') != std::string::npos)) {
        return {};
    }
    const char quote = name.find('\'') == std::string::npos ? '\'' : '"';
    return "#" + std::string(1, quote) + name + std::string(1, quote);
}

/// The columns of the records: the fields of their class in the order of the
/// schema, then the fields it does not name that any record carries.
std::vector<RecordColumn> columnsOf(ByteSpan file, const lab::ClassSchema* schema,
                                    const std::vector<container::Record>& records)
{
    std::vector<RecordColumn> out;
    std::set<u32> named;
    for (const lab::FieldEntry& field : schema ? schema->fields : std::span<const lab::FieldEntry>()) {
        if (field.path.find('/') != std::string_view::npos || field.path.find('*') != std::string_view::npos) {
            continue;
        }
        RecordColumn column{std::string(field.path), std::string(field.name), lab::typeName(field.type),
                            std::string(field.meaning), lab::confidenceName(field.confidence)};
        const bool chunk = std::any_of(records.begin(), records.end(), [&](const container::Record& record) {
            const Entry* entry = record.list.find(static_cast<u32>(std::stoul(column.path)));
            return entry != nullptr && chunkSize(file, *entry);
        });
        column.kind = column.path == "1"                  ? RecordColumn::Kind::Id
                      : field.name == "name"              ? RecordColumn::Kind::Name
                      : field.type == lab::FieldType::Ref ? RecordColumn::Kind::Reference
                      : chunk                             ? RecordColumn::Kind::Chunk
                      : isListType(field.type)            ? RecordColumn::Kind::Block
                                                          : RecordColumn::Kind::Value;
        named.insert(static_cast<u32>(std::stoul(column.path)));
        out.push_back(std::move(column));
    }
    std::set<u32> unnamed;
    for (const container::Record& record : records) {
        for (const Entry& entry : record.list.entries) {
            if (named.count(entry.id) == 0) {
                unnamed.insert(entry.id);
            }
        }
    }
    for (const u32 id : unnamed) {
        out.push_back(RecordColumn{std::to_string(id), std::to_string(id), "", "No name in the schema.", ""});
    }
    return out;
}

/// The cell of a field the schema does not name: the type its bytes suggest,
/// written behind the walk.
RecordCell unnamedCell(ByteSpan file, const Entry& entry, const std::string& walk)
{
    if (std::optional<List> list = countedString(bytesOf(file, entry)) ? std::nullopt : listOf(file, entry)) {
        return RecordCell{fieldsText(list->entries.size()), {}};
    }
    const lab::FieldType type = suggestedType(bytesOf(file, entry));
    const Shown shown = leafValue(bytesOf(file, entry), lab::FieldCodec{type});
    return RecordCell{shown.text, shown.editable && !walk.empty() ? walk + ":" + lab::typeName(type) : std::string()};
}

/// The bytes of the records of a grid and the class that names their fields.
struct GridSource
{
    ByteSpan file;
    const lab::ClassSchema* schema = nullptr;
};

/// The cell of one field of one record; `walk` is the walk to the field, empty
/// when the record carries no key to name it by.
RecordCell recordCell(const GridSource& grid, const RecordColumn& column, const Entry& entry, const std::string& walk)
{
    const ByteSpan file = grid.file;
    const lab::ClassSchema* schema = grid.schema;
    const lab::FieldEntry* field = schema ? lab::fieldEntry(*schema, column.path) : nullptr;
    switch (column.kind) {
    case RecordColumn::Kind::Chunk: {
        const std::optional<u64> size = chunkSize(file, entry);
        return RecordCell{size ? str::format("chunk, {} bytes", str::groupDigits(*size)) : std::string("no chunk"), {}};
    }
    case RecordColumn::Kind::Reference: {
        const auto key = referenceKey(file, entry);
        return key ? RecordCell{key->first, walk.empty() ? std::string() : walk + "/20"} : RecordCell{"(empty)", {}};
    }
    case RecordColumn::Kind::Block: {
        const std::optional<List> list = listOf(file, entry);
        return RecordCell{fieldsText(list ? list->entries.size() : 0), {}};
    }
    default: break;
    }
    if (field == nullptr) {
        return unnamedCell(file, entry, walk);
    }
    const Shown shown = leafValue(bytesOf(file, entry), lab::codecOf(*schema, *field));
    const bool editable = shown.editable && column.kind == RecordColumn::Kind::Value;
    return RecordCell{shown.text, editable ? walk : std::string()};
}

/// The grid of the list of records at `path`.
SystemTable recordTable(const Reader& reader, const std::string& path, const List& list)
{
    SystemTable table;
    table.path = path;
    table.name = tableName(reader, path);
    table.records = true;
    table.count = list.entries.size();
    std::vector<container::Record> records;
    for (const Entry& entry : list.entries) {
        if (std::optional<container::Record> record = container::parseRecord(reader.file, entry)) {
            records.push_back(std::move(*record));
        }
    }
    const lab::ClassSchema* schema = records.empty() ? nullptr : lab::classSchema(records.front().flag);
    table.className = schema ? std::string(schema->name)
                             : (records.empty() ? std::string() : lab::ClassFlag(records.front().flag).text());
    table.columns = columnsOf(reader.file, schema, records);
    for (const container::Record& record : records) {
        RecordRow row;
        row.key = recordKey(reader.file, record);
        for (const RecordColumn& column : table.columns) {
            const Entry* entry = record.list.find(static_cast<u32>(std::stoul(column.path)));
            const std::string walk = row.key.empty() ? std::string() : path + "/" + row.key + "/" + column.path;
            row.cells.push_back(entry ? recordCell(GridSource{reader.file, schema}, column, *entry, walk)
                                      : RecordCell{});
        }
        table.recordRows.push_back(std::move(row));
    }
    return table;
}

/// A row of a field the schema names: its value by the schema type, a block
/// for a list, the key of a reference block.
void describeNamed(ByteSpan file, const Entry& entry, const lab::NamedField& named, TableRow& row)
{
    row.name = std::string(named.field->name);
    row.type = lab::typeName(named.field->type);
    row.confidence = lab::confidenceName(named.field->confidence);
    row.meaning = std::string(named.field->meaning);
    if (named.field->type == lab::FieldType::Ref) {
        const auto key = referenceKey(file, entry);
        row.value = key ? key->first : std::string("(empty)");
        row.walk = key ? row.path + "/20" : std::string();
        return;
    }
    if (isListType(named.field->type)) {
        const std::optional<List> list = listOf(file, entry);
        row.block = list && !list->empty();
        row.value = fieldsText(list ? list->entries.size() : 0);
        return;
    }
    const Shown shown = leafValue(bytesOf(file, entry), lab::codecOf(*named.schema, *named.field));
    row.value = shown.text;
    row.walk = shown.editable ? row.path : std::string();
}

/// A row of a field the schema does not name: a block when its bytes are a
/// list, else the type its bytes suggest.
void describeUnnamed(ByteSpan file, const Entry& entry, TableRow& row)
{
    const ByteSpan bytes = bytesOf(file, entry);
    const std::optional<List> list = countedString(bytes) || bytes.size() == 1 ? std::nullopt : listOf(file, entry);
    if (list) {
        row.type = "list?";
        row.block = !list->empty();
        row.value = fieldsText(list->entries.size());
        return;
    }
    const lab::FieldType type = suggestedType(bytes);
    const Shown shown = leafValue(bytes, lab::FieldCodec{type});
    row.type = std::string(lab::typeName(type)) + "?";
    row.value = shown.text;
    row.walk = shown.editable ? row.path + ":" + lab::typeName(type) : std::string();
}

void addRows(Reader& reader, const List& list, const std::string& parent, std::vector<TableRow>& rows);

/// The row of a block and the rows of its fields one deeper. A list of
/// records it holds, itself or in its field 1, is a table of its own, which
/// the row names; field 1 of such a block says how many records it holds.
void addBlock(Reader& reader, const Entry& entry, TableRow row, std::vector<TableRow>& rows)
{
    const std::optional<List> list = listOf(reader.file, entry);
    const size_t depth = static_cast<size_t>(std::count(row.path.begin(), row.path.end(), '/'));
    const std::optional<lab::RecordList> records =
        list && depth < kMaxDepth ? lab::recordListAt(reader.file, *list) : std::nullopt;
    const std::string parent = row.path.substr(0, row.path.rfind('/'));
    if (records && !records->field1 && row.id == 1 && reader.holdsTable(parent)) {
        row.table = parent;
        row.value = str::format("{} records", records->records.entries.size());
        row.block = false;
        rows.push_back(std::move(row));
        return;
    }
    if (records) {
        row.table = row.path;
        row.value = str::format("{} records", records->records.entries.size());
        reader.found.push_back(recordTable(reader, row.path, records->records));
    }
    // a block of fields beside its records, or none, opens below its row
    row.block = list && depth < kMaxDepth && (!records || records->field1);
    const std::string path = row.path;
    const bool open = row.block;
    rows.push_back(std::move(row));
    if (open) {
        addRows(reader, *list, path, rows);
    }
}

void addRows(Reader& reader, const List& list, const std::string& parent, std::vector<TableRow>& rows)
{
    for (const Entry& entry : list.entries) {
        TableRow row;
        row.path = parent + "/" + std::to_string(entry.id);
        row.id = entry.id;
        row.depth = static_cast<int>(std::count(row.path.begin(), row.path.end(), '/')) - 1;
        if (const lab::NamedField named = lab::namedField(*reader.tables, row.path); named.schema != nullptr) {
            describeNamed(reader.file, entry, named, row);
        } else {
            describeUnnamed(reader.file, entry, row);
        }
        if (row.block) {
            addBlock(reader, entry, std::move(row), rows);
        } else {
            rows.push_back(std::move(row));
        }
    }
}

} // namespace

Result<std::vector<SystemTable>> readSystemTables(ByteSpan pack)
{
    if (pack.size() <= container::PackHeader::kSize) {
        return Error("the file is too small to be a pack");
    }
    const std::optional<List> top =
        container::parseList(pack, Span{container::PackHeader::kSize, container::listsEnd(pack)});
    const lab::ClassSchema* tables = lab::classSchema("systemTables");
    if (!top || tables == nullptr) {
        return Error("the top list of the pack is malformed");
    }
    std::vector<SystemTable> out;
    for (const Entry& entry : top->entries) {
        if (entry.id < 60 || entry.id > 91) {
            continue;
        }
        Reader reader{pack, tables, {}};
        SystemTable item;
        item.path = std::to_string(entry.id);
        const lab::NamedField named = lab::namedField(*tables, item.path);
        item.name = named.schema != nullptr ? std::string(named.field->name) : item.path;
        if (const std::optional<List> list = listOf(pack, entry)) {
            item.count = list->entries.size();
            addRows(reader, *list, item.path, item.rows);
        }
        out.push_back(std::move(item));
        out.insert(out.end(), std::make_move_iterator(reader.found.begin()),
                   std::make_move_iterator(reader.found.end()));
    }
    if (out.empty()) {
        return Error("the pack holds no item 60 to 91: it is not System.psp");
    }
    return out;
}

const SystemTable* findSystemTable(const std::vector<SystemTable>& tables, std::string_view wanted)
{
    const std::string key = str::trim(wanted);
    for (const SystemTable& table : tables) {
        if (table.path == key) {
            return &table;
        }
    }
    for (const SystemTable& table : tables) {
        if (str::iequals(table.name, key)) {
            return &table;
        }
    }
    return nullptr;
}

bool holdsEditUnder(const lab::EditSession& session, std::string_view path)
{
    const std::string prefix = std::string(path) + "/";
    const auto under = [&prefix](const lab::SessionEdit& edit) {
        return edit.request.kind == lab::EditRequest::Kind::Set &&
               edit.request.locator.kind == lab::EditLocator::Kind::Walk &&
               str::startsWith(edit.request.locator.path, prefix);
    };
    return std::any_of(session.edits().begin(), session.edits().end(), [&](const lab::SessionEdit& edit) {
        return under(edit) || std::any_of(edit.parts.begin(), edit.parts.end(), under);
    });
}

lab::EditRequest cellRequest(std::string_view walk, std::string value)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Set;
    request.locator = lab::EditLocator::walk(std::string(walk));
    request.value.text = std::move(value);
    return request;
}

} // namespace th::app
