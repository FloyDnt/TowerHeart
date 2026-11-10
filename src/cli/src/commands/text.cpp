#include "commands.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

namespace th::cli {

namespace {

/// Row of a table as one JSON object: where it stands and every language.
json::Value stringRowJson(const text::StringTable& table, const text::StringRow& row)
{
    json::Value item = json::Value::object();
    item.set("key", table.tag + "@" + row.scene + "@" + row.id);
    item.set("table", table.tag);
    item.set("source", table.source);
    item.set("scene", row.scene);
    item.set("textId", row.id);
    item.set("actor", row.actor);
    for (size_t i = 0; i < text::kLanguageCount; ++i) {
        const auto language = static_cast<text::Language>(i);
        item.set(std::string(text::languageName(language)), row.in(language));
    }
    return item;
}

bool matchesSearch(const std::string& needle, std::string_view text)
{
    return needle.empty() || str::toLower(text).find(needle) != std::string::npos;
}

/// The table a row was handed out of, for the source line of --key.
const text::StringTable* tableOf(const text::LocalizationIndex& index, const text::StringRow* row)
{
    for (const text::StringTable& table : index.tables()) {
        if (!table.lines.empty() && row >= table.lines.data() && row < table.lines.data() + table.lines.size()) {
            return &table;
        }
    }
    return nullptr;
}

} // namespace

namespace {

constexpr Argument kTextRootArguments[] = {
    {.name = "game root", .kind = Kind::GameRoot, .meaning = "the folder of the installation"},
};
constexpr Argument kTextFileArguments[] = {
    {.name = "pack|file.8ld", .kind = Kind::File, .meaning = "a pack or a Language/*.8ld file, an edited copy too"},
};
constexpr Option kTextOptions[] = {
    {.name = "table", .kind = Kind::Text, .placeholder = "<tag>", .meaning = "rows of the string table with this tag"},
    {.name = "key",
     .kind = Kind::Text,
     .placeholder = "<key>",
     .meaning = "the row named by TAG@SCENE ID@TEXT ID, in every language"},
    {.name = "search",
     .kind = Kind::Text,
     .placeholder = "<text>",
     .meaning = "the rows whose text in the language holds this, case aside"},
    {.name = "lang",
     .kind = Kind::Choice,
     .placeholder = "<language>",
     .choices = kLanguageNames,
     .meaning = "language column to read"},
    kJsonOption,
};
constexpr Form kTextForms[] = {
    {.id = "text.root",
     .usage = "thcli text <game root> [--table <tag>] [--key <key>] [--search <text>] [--lang <language>] [--json]",
     .description = "string tables of the installation and their rows; --key looks TAG@SCENE ID@TEXT ID up in every "
                    "language, --search matches the text of the chosen language",
     .arguments = kTextRootArguments,
     .options = kTextOptions},
    {.id = "text.file",
     .usage = "thcli text <pack|file.8ld> [--table <tag>] [--key <key>] [--search <text>] [--lang <language>] "
              "[--json]",
     .description = "the same over the tables of one file, an edited copy among them (English unless --lang names "
                    "another)",
     .arguments = kTextFileArguments,
     .options = kTextOptions},
};

} // namespace

const Description kTextDescription{.summary = "string tables of the installation and their rows", .forms = kTextForms};

namespace {

/// The tables of one file (a pack or a .8ld) or of a whole installation.
Result<text::LocalizationIndex> loadTextIndex(const std::filesystem::path& root,
                                              const std::optional<text::Language>& wanted)
{
    std::error_code error;
    if (std::filesystem::is_regular_file(root, error)) {
        // the tables of one file, a pack or a .8ld, an edited copy among them;
        // its name tells System.psp and the cipher of a .8ld
        Result<Bytes> data = file::readAll(root);
        if (!data) {
            return data.error();
        }
        Result<std::vector<text::StringTable>> tables = text::readStringTables(*data, root.filename(), root);
        if (!tables) {
            return tables.error();
        }
        return text::LocalizationIndex::fromTables(std::move(*tables), wanted.value_or(text::Language::English));
    }
    return text::LocalizationIndex::build(root, wanted);
}

/// The loaded tables and what the options ask of them.
struct TextQuery
{
    const text::LocalizationIndex& index;
    text::Language language;
    std::string search; // lower case
    bool asJson;
};

/// Prints the row of --key in every language; returns the exit code of the command.
int printKey(const Args& args, const TextQuery& query)
{
    const std::string key = args.get("key");
    const text::StringRow* row = query.index.find(key);
    const text::StringTable* owner = row ? tableOf(query.index, row) : nullptr;
    if (!row || !owner) {
        return fail("no table carries the key " + key);
    }
    if (query.asJson) {
        printJson(stringRowJson(*owner, *row));
        return 0;
    }
    line("key        : {}", key);
    line("table      : {}  ({})", owner->tag, owner->source);
    line("row        : scene {}, text id {}{}", row->scene, row->id,
         row->actor.empty() ? std::string() : ", actor " + row->actor);
    for (size_t i = 0; i < text::kLanguageCount; ++i) {
        const auto other = static_cast<text::Language>(i);
        line("{}: {}", pad(std::string(text::languageName(other)), 11), row->in(other));
    }
    return 0;
}

/// Prints the rows of the tables of --table that match --search; returns the exit code of the command.
int printTable(const Args& args, const TextQuery& query)
{
    const std::vector<const text::StringTable*> tables = query.index.tablesOf(args.get("table"));
    if (tables.empty()) {
        return fail("no table carries the tag " + args.get("table"));
    }
    json::Value rows = json::Value::array();
    for (const text::StringTable* table : tables) {
        if (!query.asJson) {
            line("{} - {}, {} rows on the sheet, {} with a key", table->tag, table->source, table->sheet.rows.size(),
                 table->lines.size());
        }
        for (const text::StringRow& row : table->lines) {
            if (!matchesSearch(query.search, row.in(query.language))) {
                continue;
            }
            if (query.asJson) {
                rows.push(stringRowJson(*table, row));
            } else {
                line("  {} {} {}", pad(row.scene, 24), pad(row.id, 14), row.in(query.language));
            }
        }
    }
    if (query.asJson) {
        json::Value out = json::Value::object();
        out.set("language", text::languageName(query.language));
        out.set("rows", std::move(rows));
        printJson(out);
    }
    return 0;
}

/// Prints every row of every table that matches --search, and their count.
void printSearch(const Args& args, const TextQuery& query)
{
    json::Value rows = json::Value::array();
    size_t found = 0;
    for (const text::StringTable& table : query.index.tables()) {
        for (const text::StringRow& row : table.lines) {
            if (!matchesSearch(query.search, row.in(query.language))) {
                continue;
            }
            ++found;
            if (query.asJson) {
                rows.push(stringRowJson(table, row));
            } else {
                line("{} {}", pad(table.tag + "@" + row.scene + "@" + row.id, 44), row.in(query.language));
            }
        }
    }
    if (query.asJson) {
        json::Value out = json::Value::object();
        out.set("language", text::languageName(query.language));
        out.set("rows", std::move(rows));
        printJson(out);
    } else {
        line("{} rows carry \"{}\" in {}", found, args.get("search"), text::languageName(query.language));
    }
}

/// Prints every table with its sheet and counts, and the number of rows with a key, as one JSON object.
void printTablesJson(const std::filesystem::path& root, const TextQuery& query)
{
    size_t lines = 0;
    json::Value tables = json::Value::array();
    for (const text::StringTable& table : query.index.tables()) {
        lines += table.lines.size();
        json::Value item = json::Value::object();
        item.set("tag", table.tag);
        item.set("source", table.source);
        item.set("sheet", table.sheet.name);
        item.set("rows", table.sheet.rows.size());
        item.set("lines", table.lines.size());
        tables.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("root", file::toUtf8(root));
    out.set("language", text::languageName(query.language));
    out.set("tables", std::move(tables));
    out.set("lines", lines);
    printJson(out);
}

/// Prints the totals of the tables and one line for every table with a key.
void printTablesText(const std::filesystem::path& root, const TextQuery& query)
{
    size_t packTables = 0;
    size_t lines = 0;
    size_t empty = 0;
    for (const text::StringTable& table : query.index.tables()) {
        packTables += table.item != 0 ? 1 : 0;
        lines += table.lines.size();
        empty += table.lines.empty() ? 1 : 0;
    }
    line("installation : {}", file::toUtf8(root));
    line("language     : {}", text::languageName(query.language));
    line("tables       : {} ({} in the packs, {} encrypted), {} rows with a key", query.index.tables().size(),
         packTables, query.index.tables().size() - packTables, str::groupDigits(lines));
    for (const text::StringTable& table : query.index.tables()) {
        if (table.lines.empty()) {
            continue;
        }
        line("  {} {} {}", pad(table.tag, 26), pad(std::to_string(table.lines.size()), 6), table.source);
    }
    line("  and {} tables without a key (the empty templates of the packs and the credits)", empty);
}

} // namespace

int runText(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli text <game root|pack|file.8ld> [--table <tag>] [--key <key>] [--search <text>]"
                    " [--lang <language>] [--json]");
    }
    bool badLanguage = false;
    const std::optional<text::Language> wanted = languageOption(args, badLanguage);
    if (badLanguage) {
        return fail("unknown language: " + args.get("lang") + " (ENGLISH, FRENCH, GERMAN, SPANISH, ITALIAN)");
    }
    const std::filesystem::path root = file::fromUtf8(args.positional[0]);
    const Result<text::LocalizationIndex> index = loadTextIndex(root, wanted);
    if (!index) {
        return fail(index.error().message);
    }
    const TextQuery query{*index, index->language(), str::toLower(args.get("search")), args.has("json")};

    if (args.has("key")) {
        return printKey(args, query);
    }
    if (args.has("table")) {
        return printTable(args, query);
    }
    if (!query.search.empty()) {
        printSearch(args, query);
        return 0;
    }
    if (query.asJson) {
        printTablesJson(root, query);
        return 0;
    }
    printTablesText(root, query);
    return 0;
}

} // namespace th::cli
