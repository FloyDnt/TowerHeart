#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/text_exporter.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::exporter {

namespace {

using text::Language;
using text::StringTable;

/// Which of the two the key of a text asset names.
enum class TextPart
{
    Table, // one string table: its rows, and the block itself where a pack holds it
    Quests // every quest record with its strings resolved
};

struct TextKey
{
    TextPart part = TextPart::Table;
    u32 item = 0; // pack item the table sits in, 0 for a Language file
};

/// Reads the chunk of a text asset: `text` for the table of a Language file,
/// `text:<item>` for the one a pack keeps in that item, `text:quests` for the
/// quests.
std::optional<TextKey> parseTextChunk(std::string_view chunk)
{
    TextKey key;
    if (chunk == "text") {
        return key;
    }
    if (chunk == kQuestsChunk) {
        key.part = TextPart::Quests;
        return key;
    }
    constexpr std::string_view prefix = "text:";
    if (!chunk.starts_with(prefix)) {
        return std::nullopt;
    }
    const std::string_view item = chunk.substr(prefix.size());
    if (item.empty() || item.find_first_not_of("0123456789") != std::string_view::npos) {
        return std::nullopt;
    }
    for (const char c : item) {
        key.item = key.item * 10 + static_cast<u32>(c - '0');
    }
    return key;
}

std::string chunkOf(const TextKey& key)
{
    if (key.part == TextPart::Quests) {
        return kQuestsChunk;
    }
    return key.item == 0 ? "text" : "text:" + std::to_string(key.item);
}

/// The name a table goes out under: the file the block itself records
/// (`D:\...\System_Quests.xml` in field 10), which is the only thing telling
/// apart the two tutorial blocks of the system pack, since they share a tag.
/// A Language file records none and is named after itself.
std::string tableName(const StringTable& table)
{
    if (!table.storedPath.empty()) {
        const size_t slash = table.storedPath.find_last_of("\\/");
        const std::string name = slash == std::string::npos ? table.storedPath : table.storedPath.substr(slash + 1);
        const std::filesystem::path stem = file::fromUtf8(name).stem();
        if (!stem.empty()) {
            return file::toUtf8(stem);
        }
    }
    const std::string stem = file::toUtf8(table.path.stem());
    if (!stem.empty()) {
        return table.item == 0 ? stem : stem + "_" + std::to_string(table.item);
    }
    return table.tag.empty() ? "text" : table.tag;
}

/// The table of an asset key: the file it came from and the item it sat in
/// name exactly one of them.
const StringTable* tableOf(const text::LocalizationIndex& index, const std::filesystem::path& file, u32 item,
                           const std::filesystem::path& gameRoot)
{
    for (const StringTable& table : index.tables()) {
        if (table.item == item && file::toUtf8(table.path.lexically_relative(gameRoot)) == file::toUtf8(file)) {
            return &table;
        }
    }
    return nullptr;
}

/// One field of a comma separated line: quoted when it carries a comma, a
/// quote or a line break, with every quote doubled, which is the one escaping
/// every spreadsheet reads back.
void appendCsvField(std::string& out, std::string_view value)
{
    if (value.find_first_of(",\"\r\n") == std::string_view::npos) {
        out += value;
        return;
    }
    out += '"';
    for (const char c : value) {
        if (c == '"') {
            out += '"';
        }
        out += c;
    }
    out += '"';
}

void appendCsvRow(std::string& out, const std::vector<std::string_view>& fields)
{
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) {
            out += ',';
        }
        appendCsvField(out, fields[i]);
    }
    out += "\r\n"; // the line ending of the tables themselves, and of every spreadsheet
}

/// The columns of a written table: the two ids and the five languages under
/// the headers the game itself gives them.
std::vector<std::string_view> textColumns()
{
    std::vector<std::string_view> columns{"SCENE ID", "TEXT ID"};
    for (size_t i = 0; i < text::kLanguageCount; ++i) {
        columns.push_back(text::languageColumn(static_cast<Language>(i)));
    }
    return columns;
}

} // namespace

std::string tableToCsv(const StringTable& table)
{
    // a byte order mark: without it a spreadsheet reads the accented text of
    // the four translated columns in whatever encoding the machine defaults to
    std::string out = "\xef\xbb\xbf";
    appendCsvRow(out, textColumns());
    for (const text::StringRow& row : table.lines) {
        std::vector<std::string_view> fields{row.scene, row.id};
        for (const std::string& value : row.text) {
            fields.push_back(value);
        }
        appendCsvRow(out, fields);
    }
    return out;
}

json::Value tableToJson(const StringTable& table)
{
    json::Value columns = json::Value::array();
    for (const std::string_view column : textColumns()) {
        columns.push(std::string(column));
    }
    json::Value rows = json::Value::array();
    for (const text::StringRow& row : table.lines) {
        json::Value item = json::Value::object();
        item.set("scene", row.scene);
        item.set("id", row.id);
        for (size_t i = 0; i < text::kLanguageCount; ++i) {
            item.set(std::string(text::languageName(static_cast<Language>(i))), row.text[i]);
        }
        rows.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("tag", table.tag);
    out.set("source", table.source);
    out.set("sheet", table.sheet.name);
    out.set("columns", std::move(columns));
    out.set("rows", std::move(rows));
    return out;
}

namespace {

/// A key of a quest record with the row it names, in every language.
json::Value keyToJson(const text::LocalizationIndex& index, const std::string& key)
{
    json::Value out = json::Value::object();
    out.set("key", key);
    if (key.empty()) {
        return out;
    }
    const text::StringRow* row = index.find(key);
    if (row == nullptr) {
        out.set("resolved", false);
        return out;
    }
    out.set("resolved", true);
    for (size_t i = 0; i < text::kLanguageCount; ++i) {
        out.set(std::string(text::languageName(static_cast<Language>(i))), row->text[i]);
    }
    return out;
}

const char* valueKindName(quest::ValueKind kind)
{
    switch (kind) {
    case quest::ValueKind::Byte: return "byte";
    case quest::ValueKind::Number: return "number";
    case quest::ValueKind::Text: return "text";
    case quest::ValueKind::Key: return "key";
    case quest::ValueKind::Count: return "count";
    case quest::ValueKind::Script: return "script";
    case quest::ValueKind::Raw: return "raw";
    }
    return "raw";
}

json::Value questsToJson(const std::vector<quest::Quest>& quests, const text::LocalizationIndex& index,
                         const std::string& source)
{
    json::Value records = json::Value::array();
    for (const quest::Quest& record : quests) {
        json::Value fields = json::Value::array();
        for (const quest::Field& field : record.fields) {
            json::Value item = json::Value::object();
            item.set("id", field.id);
            if (!field.name.empty()) {
                item.set("name", field.name);
            }
            item.set("kind", valueKindName(field.kind));
            switch (field.kind) {
            case quest::ValueKind::Byte:
            case quest::ValueKind::Number:
            case quest::ValueKind::Count: item.set("number", field.number); break;
            case quest::ValueKind::Text:
            case quest::ValueKind::Key: item.set("text", field.text); break;
            // the byte code itself is what the script exporter writes; here
            // only its size, so that a reader knows the field carries one
            case quest::ValueKind::Script: item.set("bytes", field.number); break;
            case quest::ValueKind::Raw: item.set("bytes", static_cast<i32>(field.data.size())); break;
            }
            fields.push(std::move(item));
        }
        json::Value item = json::Value::object();
        item.set("id", record.id);
        item.set("name", record.name);
        item.set("description", keyToJson(index, record.descriptionKey));
        item.set("done", keyToJson(index, record.doneKey));
        item.set("doneEvil", keyToJson(index, record.doneEvilKey));
        item.set("fields", std::move(fields));
        records.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("source", source);
    out.set("quests", std::move(records));
    return out;
}

Status writeFile(const std::filesystem::path& out, ByteSpan data, const ExportOptions& options, ExportOutput& output)
{
    if (!options.overwrite && std::filesystem::exists(out)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
        return {};
    }
    if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
        return status;
    }
    if (const Status status = file::writeAll(out, data); !status) {
        return status;
    }
    output.written.push_back(out);
    output.bytes += data.size();
    return {};
}

Status writeText(const std::filesystem::path& out, std::string_view text, const ExportOptions& options,
                 ExportOutput& output)
{
    return writeFile(out, ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size()), options, output);
}

/// The file of the installation the quests are read out of. The same records
/// sit in the system pack as item 70.99, but the loose file is the one an
/// asset key can name.
std::filesystem::path questFile(const std::filesystem::path& gameRoot)
{
    return gameRoot / "Resources" / "System_Quests.spf";
}

} // namespace

bool TextExporter::accepts(const AssetRef& asset) const
{
    return asset.kind == AssetKind::Text && parseTextChunk(asset.chunk).has_value();
}

Result<std::vector<AssetRef>> textAssets(const ExportContext& context)
{
    const Result<std::shared_ptr<const text::LocalizationIndex>> index = context.localizationIndex();
    if (!index) {
        return index.error();
    }
    std::vector<AssetRef> assets;
    const auto add = [&assets, &context](const std::filesystem::path& file, const TextKey& key, std::string name) {
        assets.push_back(AssetRef::makeRef(AssetKind::Text, file, chunkOf(key), std::move(name), context.gameRoot));
    };
    for (const StringTable& table : (*index)->tables()) {
        add(table.path, TextKey{TextPart::Table, table.item}, tableName(table));
    }
    const std::filesystem::path quests = questFile(context.gameRoot);
    std::error_code error;
    if (std::filesystem::is_regular_file(quests, error)) {
        add(quests, TextKey{TextPart::Quests, 0}, kQuestsName);
    }
    return assets;
}

Result<ExportOutput> TextExporter::run(const AssetRef& asset, const ExportTarget& target, const ExportOptions& options,
                                       const ExportContext& context, const ProgressCallback& progress,
                                       const CancelToken& cancel)
{
    const std::optional<TextKey> key = parseTextChunk(asset.chunk);
    if (!key) {
        return Error("no text of an installation is addressed as " + asset.toString());
    }
    ExportOutput output;
    progress({0.1f, "reading the text of the installation"});
    const Result<std::shared_ptr<const text::LocalizationIndex>> index = context.localizationIndex();
    if (!index) {
        return index.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }

    if (key->part == TextPart::Quests) {
        const std::filesystem::path source = context.resolve(asset);
        const Result<std::vector<quest::Quest>> quests = quest::loadQuests(source);
        if (!quests) {
            return quests.error();
        }
        progress({0.6f, "writing"});
        const std::string text = json::stringify(questsToJson(*quests, **index, file::toUtf8(asset.file))) + "\n";
        if (const Status status = writeText(target.file("json"), text, options, output); !status) {
            return status.error();
        }
        return output;
    }

    const StringTable* table = tableOf(**index, asset.file, key->item, context.gameRoot);
    if (table == nullptr) {
        return Error("no string table of the installation is addressed as " + asset.toString());
    }
    progress({0.6f, "writing"});
    if (const Status status = writeText(target.file("csv"), tableToCsv(*table), options, output); !status) {
        return status.error();
    }
    if (const Status status =
            writeText(target.file("json"), json::stringify(tableToJson(*table)) + "\n", options, output);
        !status) {
        return status.error();
    }
    // a table a pack holds goes out as the pack stores it as well: the block
    // of item 28, or of one of the extra items of the system pack, is the XML
    // the editor wrote - its formatting, its developer comments and all. A
    // Language file is a file of its own, which the raw exporter copies
    // enciphered as it lies
    if (table->item != 0) {
        const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(context.resolve(asset));
        if (!pack) {
            return pack.error();
        }
        const std::optional<text::StoredText> block = text::storedTextBlock(**pack, table->item);
        if (!block) {
            return Error("item " + std::to_string(table->item) + " of " + file::toUtf8(asset.file) +
                         " holds no text block");
        }
        // the size field counts the NUL that closes the text; a file ending on
        // one is a file an XML reader stumbles over, so the block goes out as
        // stored up to that byte
        ByteSpan bytes = block->text;
        while (!bytes.empty() && bytes.back() == 0) {
            bytes = bytes.first(bytes.size() - 1);
        }
        if (const Status status = writeFile(target.file("xml"), bytes, options, output); !status) {
            return status.error();
        }
    }
    if (table->lines.empty()) {
        // 116 of the 123 blocks in the packs are the empty template the
        // editor writes into every pack; the credits carry rows without a
        // TEXT ID, which is no dictionary either
        output.warnings.push_back("this table carries no addressable row, so both files hold their header alone");
    }
    return output;
}

} // namespace th::exporter
