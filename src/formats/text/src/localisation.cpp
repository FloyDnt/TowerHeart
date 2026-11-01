#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/text/localisation.hpp>

#include <algorithm>
#include <array>
#include <map>

namespace th::text {
namespace {

constexpr std::string_view kMagic8ld = "M8LD";

/// Column headers the dictionary is read from.
constexpr const char* kSceneColumn = "SCENE ID";
constexpr const char* kTextColumn = "TEXT ID";
constexpr const char* kActorColumn = "ACTOR";

struct LanguageNames
{
    std::string_view name;
    std::string_view column;
};

constexpr std::array<LanguageNames, kLanguageCount> kLanguages{{
    {"ENGLISH", "TEXT / SPEECH"},
    {"FRENCH", "FRENCH"},
    {"GERMAN", "GERMAN"},
    {"SPANISH", "SPANISH"},
    {"ITALIAN", "ITALIAN"},
}};

const std::string& emptyText()
{
    static const std::string empty;
    return empty;
}

std::string_view asText(ByteSpan bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::vector<std::filesystem::path> encryptedTextFiles(const std::filesystem::path& root)
{
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (const std::filesystem::path& dir : {root / "Language", root / "Language" / "Apps"}) {
        if (!std::filesystem::is_directory(dir, error)) {
            continue;
        }
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir, error)) {
            if (entry.is_regular_file(error) && str::iequals(file::extension(entry.path()), "8ld")) {
                files.push_back(entry.path());
            }
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::string relativeTo(const std::filesystem::path& root, const std::filesystem::path& path)
{
    std::error_code error;
    const std::filesystem::path relative = std::filesystem::relative(path, root, error);
    return file::toUtf8(relative.empty() ? path : relative);
}

} // namespace

std::string_view languageName(Language language)
{
    return kLanguages[static_cast<size_t>(language)].name;
}

std::string_view languageColumn(Language language)
{
    return kLanguages[static_cast<size_t>(language)].column;
}

std::optional<Language> languageFromName(std::string_view name)
{
    const std::string trimmed = str::trim(name);
    for (size_t i = 0; i < kLanguages.size(); ++i) {
        if (str::iequals(trimmed, kLanguages[i].name)) {
            return static_cast<Language>(i);
        }
    }
    return std::nullopt;
}

Result<Language> languageOf(const std::filesystem::path& file)
{
    Result<Bytes> data = file::readAll(file);
    if (!data) {
        return data.error();
    }
    const std::string_view text = asText(ByteSpan(data->data(), data->size()));
    if (!str::endsWith(text, "\r\n")) {
        return Error("not a Language.dat: " + file::toUtf8(file));
    }
    const std::optional<Language> language = languageFromName(text.substr(0, text.size() - 2));
    if (!language) {
        return Error("unknown language in " + file::toUtf8(file) + ": " + std::string(text.substr(0, text.size() - 2)));
    }
    return *language;
}

Result<Bytes> decrypt8ld(ByteSpan data)
{
    if (data.size() < kMagic8ld.size() + 1 || asText(data.subspan(0, kMagic8ld.size())) != kMagic8ld) {
        return Error("not an encrypted text file: the magic is missing");
    }
    const size_t seed = data[kMagic8ld.size()];
    Bytes out(data.size() - kMagic8ld.size() - 1);
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] =
            static_cast<u8>(data[kMagic8ld.size() + 1 + i] ^ kEncryptedTextKey[(seed + i) % kEncryptedTextKey.size()]);
    }
    return out;
}

Result<u8> seedOf8ld(ByteSpan data)
{
    if (data.size() < kMagic8ld.size() + 1 || asText(data.subspan(0, kMagic8ld.size())) != kMagic8ld) {
        return Error("not an encrypted text file: the magic is missing");
    }
    return data[kMagic8ld.size()];
}

Bytes encrypt8ld(ByteSpan text, u8 seed)
{
    Bytes out;
    out.reserve(kMagic8ld.size() + 1 + text.size());
    out.insert(out.end(), kMagic8ld.begin(), kMagic8ld.end());
    out.push_back(seed);
    for (size_t i = 0; i < text.size(); ++i) {
        out.push_back(static_cast<u8>(text[i] ^ kEncryptedTextKey[(seed + i) % kEncryptedTextKey.size()]));
    }
    return out;
}

Result<KeyParts> splitKey(std::string_view key)
{
    const std::string trimmed = str::trim(key);
    const size_t first = trimmed.find('@');
    const size_t last = trimmed.rfind('@');
    if (first == std::string::npos || first == last) {
        return Error(str::format("{} is no key: a key is TAG@SCENE ID@TEXT ID", trimmed));
    }
    KeyParts parts;
    parts.tag = str::trim(std::string_view(trimmed).substr(0, first));
    parts.scene = str::trim(std::string_view(trimmed).substr(first + 1, last - first - 1));
    parts.id = str::trim(std::string_view(trimmed).substr(last + 1));
    if (parts.tag.empty() || parts.scene.empty() || parts.id.empty()) {
        return Error(str::format("{} is no key: the tag, the scene and the text id are all needed", trimmed));
    }
    return parts;
}

std::string normalisedKey(std::string_view key)
{
    std::string out = str::toLower(str::trim(key));
    const size_t at = out.find('@');
    for (size_t i = 0; i < (at == std::string::npos ? out.size() : at);) {
        if (out[i] == ' ') {
            out.erase(i, 1);
        } else {
            ++i;
        }
    }
    return out;
}

const StringRow* StringTable::find(std::string_view scene, std::string_view id) const
{
    for (const StringRow& line : lines) {
        if (str::iequals(line.scene, scene) && str::iequals(line.id, id)) {
            return &line;
        }
    }
    return nullptr;
}

std::optional<size_t> StringTable::columnOf(Language language) const
{
    const std::string_view wanted = languageColumn(language);
    for (size_t i = 0; i < header.size(); ++i) {
        if (header[i] == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

Result<StringTable> parseStringTable(std::string_view xml)
{
    Result<Sheet> sheet = parseSheet(xml);
    if (!sheet) {
        return sheet.error();
    }
    StringTable table;
    table.sheet = std::move(*sheet);
    table.tag = str::trim(table.sheet.cell(0, 0));

    // the header is the first row that names a SCENE ID column; the rows above
    // it hold the tag and the notes of the writers
    bool found = false;
    for (size_t i = 0; i < table.sheet.rows.size() && !found; ++i) {
        for (const std::string& cell : table.sheet.rows[i]) {
            if (str::trim(cell) == kSceneColumn) {
                table.headerRow = i;
                found = true;
                break;
            }
        }
    }
    if (!found) {
        return table; // a table without a dictionary, as the credits are
    }

    table.header.reserve(table.sheet.rows[table.headerRow].size());
    std::map<std::string, size_t> columns;
    for (const std::string& cell : table.sheet.rows[table.headerRow]) {
        table.header.push_back(str::trim(cell));
        if (!table.header.back().empty()) {
            columns[table.header.back()] = table.header.size() - 1;
        }
    }
    const auto column = [&columns](const std::vector<std::string>& row, std::string_view name) {
        const auto found = columns.find(std::string(name));
        if (found == columns.end() || found->second >= row.size()) {
            return std::string();
        }
        return str::trim(row[found->second]);
    };
    for (size_t i = table.headerRow + 1; i < table.sheet.rows.size(); ++i) {
        const std::vector<std::string>& row = table.sheet.rows[i];
        StringRow line;
        line.scene = column(row, kSceneColumn);
        line.id = column(row, kTextColumn);
        if (line.scene.empty() || line.id.empty()) {
            continue;
        }
        line.actor = column(row, kActorColumn);
        for (size_t l = 0; l < kLanguageCount; ++l) {
            line.text[l] = column(row, kLanguages[l].column);
        }
        line.sheetRow = i;
        table.lines.push_back(std::move(line));
    }
    return table;
}

Result<StringChange> setString(std::string_view xml, std::string_view key, Language language, std::string_view text)
{
    Result<KeyParts> parts = splitKey(key);
    if (!parts) {
        return parts.error();
    }
    Result<StringTable> table = parseStringTable(xml);
    if (!table) {
        return table.error();
    }
    if (normalisedKey(table->tag) != normalisedKey(parts->tag)) {
        return Error(str::format("the table carries the tag {}, not {}", table->tag, parts->tag));
    }
    const StringRow* row = table->find(parts->scene, parts->id);
    if (row == nullptr) {
        return Error(str::format("the table {} has no row with the scene {} and the text id {}", table->tag,
                                 parts->scene, parts->id));
    }
    const std::optional<size_t> column = table->columnOf(language);
    if (!column) {
        return Error(str::format("the table {} has no column {}", table->tag, languageColumn(language)));
    }
    Result<CellRewrite> rewritten = rewriteCell(xml, row->sheetRow, *column, text);
    if (!rewritten) {
        return rewritten.error();
    }
    StringChange out;
    out.xml = std::move(rewritten->xml);
    out.change = rewritten->change;
    out.key = table->tag + "@" + row->scene + "@" + row->id;
    out.oldText = std::move(rewritten->oldText);
    out.newText = std::string(text);
    out.row = row->sheetRow;
    out.column = *column;
    return out;
}

std::optional<StoredText> storedTextBlock(const container::Pack& pack, u32 item)
{
    return storedTextBlock(pack.bytes(), pack.topList(), item);
}

std::optional<StoredText> storedTextBlock(ByteSpan pack, const container::List& top, u32 item)
{
    const container::Entry* entry = top.find(item);
    if (!entry) {
        return std::nullopt;
    }
    const std::optional<container::List> list = container::parseList(pack, *entry);
    if (!list || list->size() != 3 || list->entries[0].id != 10 || list->entries[1].id != 11 ||
        list->entries[2].id != 12) {
        return std::nullopt;
    }
    const container::Entry& text = list->entries[2];
    StoredText block;
    try {
        block.path = container::readLengthString(pack, list->entries[0]);
    } catch (const ReadError&) {
        return std::nullopt; // the path runs past its field
    }
    block.text = pack.subspan(static_cast<size_t>(text.offset()), static_cast<size_t>(text.size()));
    return block;
}

std::vector<u32> textItemsOf(std::string_view packFileName)
{
    std::vector<u32> items{container::packItem::kEditorXml};
    if (str::iequals(packFileName, "System.psp")) {
        items.insert(items.end(), kSystemTextItems.begin(), kSystemTextItems.end());
    }
    return items;
}

Result<std::vector<StringTable>> readStringTables(ByteSpan bytes, const std::filesystem::path& relative,
                                                  const std::filesystem::path& path)
{
    const std::string source = file::toUtf8(relative.lexically_normal());
    std::vector<StringTable> tables;
    const auto add = [&](std::string_view text, u32 item, std::string storedPath, const std::string& from) -> Status {
        Result<StringTable> table = parseStringTable(str::utf8FromFileBytes(text));
        if (!table) {
            return Error(from + ": " + table.error().message);
        }
        table->source = from;
        table->path = path;
        table->item = item;
        table->storedPath = std::move(storedPath);
        tables.push_back(std::move(*table));
        return Status::success();
    };
    if (str::iequals(file::extension(relative), "8ld")) {
        Result<Bytes> plain = decrypt8ld(bytes);
        if (!plain) {
            return Error(source + ": " + plain.error().message);
        }
        if (Status status = add(asText(ByteSpan(plain->data(), plain->size())), 0, {}, source); !status) {
            return status.error();
        }
        return tables;
    }
    if (bytes.size() < container::PackHeader::kSize || asText(bytes.subspan(0, 4)) != std::string_view("RPK\0", 4)) {
        return Error(source + ": neither a pack nor a .8ld file");
    }
    const std::optional<container::List> top =
        container::parseList(bytes, Span{container::PackHeader::kSize, container::listsEnd(bytes)});
    if (!top) {
        return Error(source + ": the top level list of the pack is malformed");
    }
    for (const u32 item : textItemsOf(file::toUtf8(relative.filename()))) {
        const std::optional<StoredText> block = storedTextBlock(bytes, *top, item);
        if (!block) {
            continue;
        }
        if (Status status = add(asText(block->text), item, block->path, source + " item " + std::to_string(item));
            !status) {
            return status.error();
        }
    }
    return tables;
}

Result<LocalizationIndex> LocalizationIndex::build(const std::filesystem::path& gameRoot,
                                                   std::optional<Language> language, const Progress& progress)
{
    LocalizationIndex index;
    if (language) {
        index.m_language = *language;
    } else {
        Result<Language> found = languageOf(gameRoot / "Language.dat");
        if (!found) {
            return found.error();
        }
        index.m_language = *found;
    }

    std::vector<std::filesystem::path> packs;
    for (const ContentFile& content : ContentRoot(gameRoot).scan()) {
        if (content.kind == ContentKind::ResourcePack) {
            packs.push_back(content.path);
        }
    }
    std::sort(packs.begin(), packs.end());
    const std::vector<std::filesystem::path> encrypted = encryptedTextFiles(gameRoot);

    const size_t total = packs.size() + encrypted.size();
    size_t done = 0;
    const auto step = [&](const std::filesystem::path& path) {
        if (progress) {
            progress(total ? static_cast<float>(done) / static_cast<float>(total) : 1.0f,
                     file::toUtf8(path.filename()));
        }
        ++done;
    };

    const auto add = [&index](Result<std::vector<StringTable>> tables) -> Status {
        if (!tables) {
            return tables.error();
        }
        for (StringTable& table : *tables) {
            index.m_tables.push_back(std::move(table));
        }
        return Status::success();
    };

    for (const std::filesystem::path& path : packs) {
        step(path);
        Result<container::Pack> pack = container::Pack::open(path);
        if (!pack) {
            return pack.error();
        }
        if (Status status = add(readStringTables(pack->bytes(), file::fromUtf8(relativeTo(gameRoot, path)), path));
            !status) {
            return status.error();
        }
    }

    for (const std::filesystem::path& path : encrypted) {
        step(path);
        Result<Bytes> data = file::readAll(path);
        if (!data) {
            return data.error();
        }
        if (Status status = add(readStringTables(ByteSpan(data->data(), data->size()),
                                                 file::fromUtf8(relativeTo(gameRoot, path)), path));
            !status) {
            return status.error();
        }
    }

    index.indexKeys();
    if (progress) {
        progress(1.0f, "done");
    }
    return index;
}

LocalizationIndex LocalizationIndex::fromTables(std::vector<StringTable> tables, Language language)
{
    LocalizationIndex index;
    index.m_tables = std::move(tables);
    index.m_language = language;
    index.indexKeys();
    return index;
}

void LocalizationIndex::replaceTables(const std::filesystem::path& path, std::vector<StringTable> tables)
{
    const std::string wanted = file::toUtf8(path.lexically_normal());
    const auto from = [&wanted](const StringTable& table) {
        return str::iequals(file::toUtf8(table.path.lexically_normal()), wanted);
    };
    const auto first = std::find_if(m_tables.begin(), m_tables.end(), from);
    const size_t at = static_cast<size_t>(first - m_tables.begin());
    std::erase_if(m_tables, from);
    m_tables.insert(m_tables.begin() + static_cast<std::ptrdiff_t>(std::min(at, m_tables.size())),
                    std::make_move_iterator(tables.begin()), std::make_move_iterator(tables.end()));
    indexKeys();
}

void LocalizationIndex::indexKeys()
{
    m_keys.clear();
    for (size_t t = 0; t < m_tables.size(); ++t) {
        const StringTable& table = m_tables[t];
        for (size_t l = 0; l < table.lines.size(); ++l) {
            const StringRow& line = table.lines[l];
            // the first table that answers a key keeps it: two rows of the
            // interface patch repeat one, and two files share a tag
            m_keys.emplace(normalisedKey(table.tag + "@" + line.scene + "@" + line.id), std::pair(t, l));
        }
    }
}

size_t LocalizationIndex::lineCount() const
{
    size_t count = 0;
    for (const StringTable& table : m_tables) {
        count += table.lines.size();
    }
    return count;
}

const StringRow* LocalizationIndex::find(std::string_view key) const
{
    const auto found = m_keys.find(normalisedKey(key));
    if (found == m_keys.end()) {
        return nullptr;
    }
    return &m_tables[found->second.first].lines[found->second.second];
}

const StringTable* LocalizationIndex::tableOf(std::string_view key) const
{
    const auto found = m_keys.find(normalisedKey(key));
    return found == m_keys.end() ? nullptr : &m_tables[found->second.first];
}

const std::string& LocalizationIndex::text(std::string_view key) const
{
    const StringRow* row = find(key);
    return row ? row->in(m_language) : emptyText();
}

std::vector<const StringTable*> LocalizationIndex::tablesOf(std::string_view tag) const
{
    const std::string wanted = normalisedKey(tag);
    std::vector<const StringTable*> found;
    for (const StringTable& table : m_tables) {
        if (normalisedKey(table.tag) == wanted) {
            found.push_back(&table);
        }
    }
    return found;
}

} // namespace th::text
