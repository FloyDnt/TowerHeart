// The text exporter: the string tables of an installation as a CSV and a JSON
// of the same shape, the XML block as the pack stores it, the quests with
// their strings resolved. The synthetic cases build their table with the
// reader of th_text and read the written CSV back with a reader of their own,
// so the escaping is held against something other than the writer that made
// it; the [game] cases run over the installation and are skipped unless
// TH_GAME_ROOT is set.

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/text_exporter.hpp>
#include <th/project/pack_cache.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace th;
using namespace th::exporter;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::filesystem::path makeOutputDir(const std::string& name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::error_code error;
    std::filesystem::remove_all(dir, error);
    std::filesystem::create_directories(dir);
    return dir;
}

void removeTree(const std::filesystem::path& dir)
{
    std::error_code error;
    std::filesystem::remove_all(dir, error);
}

std::string textOf(const std::filesystem::path& file)
{
    const Result<Bytes> bytes = file::readAll(file);
    REQUIRE(bytes);
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
}

/// Reads a comma separated file back the way RFC 4180 spells it, which is
/// what the exporter promises: a quoted field carries commas and line breaks,
/// a doubled quote is one quote.
std::vector<std::vector<std::string>> parseCsv(std::string_view text)
{
    if (text.starts_with("\xef\xbb\xbf")) {
        text.remove_prefix(3);
    }
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c != '"') {
                field += c;
            } else if (i + 1 < text.size() && text[i + 1] == '"') {
                field += '"';
                ++i;
            } else {
                quoted = false;
            }
            continue;
        }
        switch (c) {
        case '"': quoted = true; break;
        case ',':
            row.push_back(field);
            field.clear();
            break;
        case '\r': break; // a line ends on CR LF; a lone CR sits inside a quoted field
        case '\n':
            row.push_back(field);
            field.clear();
            rows.push_back(row);
            row.clear();
            break;
        default: field += c;
        }
    }
    if (!field.empty() || !row.empty()) {
        row.push_back(field);
        rows.push_back(row);
    }
    return rows;
}

/// A workbook in the layout of the game around the rows given, so that the
/// reader of th_text hands the exporter the table a test wrote.
std::string workbook(std::string_view tag, const std::vector<std::vector<std::string>>& rows)
{
    const auto escape = [](std::string_view value) {
        std::string out;
        for (const char c : value) {
            switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            default: out += c;
            }
        }
        return out;
    };
    std::string xml = "<?xml version=\"1.0\"?>\r\n"
                      "<Workbook xmlns=\"urn:schemas-microsoft-com:office:spreadsheet\"\r\n"
                      " xmlns:ss=\"urn:schemas-microsoft-com:office:spreadsheet\">\r\n"
                      " <Worksheet ss:Name=\"Script\">\r\n  <Table>\r\n";
    const auto addRow = [&xml, &escape](const std::vector<std::string>& row) {
        xml += "   <Row>\r\n";
        for (const std::string& cell : row) {
            xml += "    <Cell><Data ss:Type=\"String\">" + escape(cell) + "</Data></Cell>\r\n";
        }
        xml += "   </Row>\r\n";
    };
    addRow({std::string(tag)});
    addRow({"ORDER", "SCENE ID", "TEXT ID", "ACTOR", "TEXT / SPEECH", "FRENCH", "GERMAN", "SPANISH", "ITALIAN"});
    for (const std::vector<std::string>& row : rows) {
        addRow(row);
    }
    xml += "  </Table>\r\n </Worksheet>\r\n</Workbook>\r\n";
    return xml;
}

text::StringTable tableOf(std::string_view tag, const std::vector<std::vector<std::string>>& rows)
{
    Result<text::StringTable> table = text::parseStringTable(workbook(tag, rows));
    REQUIRE(table);
    return std::move(*table);
}

} // namespace

TEST_CASE("the text exporter takes the keys the text of an installation goes out under", "[text][export]")
{
    const TextExporter exporter;
    CHECK(exporter.accepts(AssetKind::Text));
    CHECK_FALSE(exporter.accepts(AssetKind::Texture));
    CHECK_FALSE(exporter.accepts(AssetKind::Map));

    const auto asset = [](std::string chunk, std::string file = "Resources/System.psp") {
        AssetRef ref;
        ref.kind = AssetKind::Text;
        ref.file = file::fromUtf8(file);
        ref.chunk = std::move(chunk);
        return ref;
    };
    CHECK(exporter.accepts(asset("text")));
    CHECK(exporter.accepts(asset("text:82")));
    CHECK(exporter.accepts(asset("text:quests", "Resources/System_Quests.spf")));
    // a file of the installation is another asset than the text read out of
    // it, and no business of this exporter
    CHECK_FALSE(exporter.accepts(asset("", "Language.dat")));
    CHECK_FALSE(exporter.accepts(asset("xml:82")));
    CHECK_FALSE(exporter.accepts(asset("text:")));
}

TEST_CASE("a written table escapes what a comma separated file cannot carry plainly", "[text][export]")
{
    // a comma, a quote, a line break and empty translations, which is what
    // the tables of the game hold between them
    const text::StringTable table =
        tableOf("D1_TEST", {{"1", "100", "10", "GNARL", "Remember, Sire, never trust anything", "Rappelez-vous, Sire",
                             "Denkt daran", "Recuerde", "Si ricordi"},
                            {"2", "100", "20", "GNARL", "He said \"no\" twice", "Il a dit \"non\"", "", "", ""},
                            {"3", "200", "10", "", "First line\nsecond line", "", "", "", ""}});
    REQUIRE(table.lines.size() == 3);

    const std::vector<std::vector<std::string>> read = parseCsv(tableToCsv(table));
    REQUIRE(read.size() == 4); // the header and the three rows
    CHECK(read[0] ==
          std::vector<std::string>{"SCENE ID", "TEXT ID", "TEXT / SPEECH", "FRENCH", "GERMAN", "SPANISH", "ITALIAN"});
    CHECK(read[1] == std::vector<std::string>{"100", "10", "Remember, Sire, never trust anything",
                                              "Rappelez-vous, Sire", "Denkt daran", "Recuerde", "Si ricordi"});
    CHECK(read[2] == std::vector<std::string>{"100", "20", "He said \"no\" twice", "Il a dit \"non\"", "", "", ""});
    CHECK(read[3] == std::vector<std::string>{"200", "10", "First line\nsecond line", "", "", "", ""});

    // a spreadsheet reads the file as UTF-8 because it opens on the mark, and
    // as one row per line because the lines end the way it expects
    const std::string csv = tableToCsv(table);
    CHECK(csv.starts_with("\xef\xbb\xbf"));
    CHECK(csv.ends_with("\r\n"));
}

TEST_CASE("a written table comes back through the JSON reader row for row", "[text][export]")
{
    const text::StringTable table =
        tableOf("D1_TEST", {{"1", "100", "10", "GNARL", "One, two", "Un", "Eins", "Uno", "Uno"},
                            {"2", "100", "20", "", "Quote \"here\"", "", "", "", ""}});
    REQUIRE(table.lines.size() == 2);

    const Result<json::Value> back = json::parse(json::stringify(tableToJson(table)));
    REQUIRE(back);
    CHECK(back->get("tag").asString() == "D1_TEST");
    const json::Value::Array& columns = back->get("columns").asArray();
    REQUIRE(columns.size() == 7);
    CHECK(columns[2].asString() == "TEXT / SPEECH");
    const json::Value::Array& rows = back->get("rows").asArray();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].get("scene").asString() == "100");
    CHECK(rows[0].get("id").asString() == "10");
    CHECK(rows[0].get("ENGLISH").asString() == "One, two");
    CHECK(rows[0].get("GERMAN").asString() == "Eins");
    CHECK(rows[1].get("ENGLISH").asString() == "Quote \"here\"");
    CHECK(rows[1].get("FRENCH").asString().empty());
}

TEST_CASE("the text of the installation goes out as tables, blocks and quests", "[text][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;

    const Result<std::vector<AssetRef>> assets = textAssets(context);
    REQUIRE(assets);
    // 123 tables in the packs (item 28 of 118 of them and the five extra
    // items of the system pack), 42 enciphered Language files, and the quests
    REQUIRE(assets->size() == 165 + 1);

    const std::filesystem::path out = makeOutputDir("th_text_all");
    ExportRequest request;
    request.assets = *assets;
    request.options.outputDir = out;
    ExporterRegistry registry;
    registry.add(std::make_unique<TextExporter>());

    const Result<ExportReport> report = exportAssets(request, registry, context);
    REQUIRE(report);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.skipped == 0);
    CHECK(report->totals.ok == 166);

    std::map<std::string, size_t> byExtension;
    for (const ExportEntry& entry : report->entries) {
        for (const std::string& written : entry.files) {
            const size_t dot = written.find_last_of('.');
            REQUIRE(dot != std::string::npos);
            ++byExtension[written.substr(dot + 1)];
        }
    }
    // a table apiece as CSV and as JSON, the stored block of every table a
    // pack carries, and quests.json
    CHECK(byExtension["csv"] == 165);
    CHECK(byExtension["json"] == 166);
    CHECK(byExtension["xml"] == 123);
    CHECK(report->totals.files == 454);

    // every row of every table is in the files, counted the way task 9.5
    // counted them: 1 363 in the packs, 2 310 in the Language files
    size_t inPacks = 0;
    size_t inLanguageFiles = 0;
    for (const ExportEntry& entry : report->entries) {
        const std::string csv = entry.files.empty() ? std::string() : entry.files.front();
        if (!csv.ends_with(".csv")) {
            continue;
        }
        const std::vector<std::vector<std::string>> rows = parseCsv(textOf(out / file::fromUtf8(csv)));
        REQUIRE_FALSE(rows.empty());
        const size_t lines = rows.size() - 1; // the header
        if (entry.asset.chunk == "text") {
            inLanguageFiles += lines;
        } else {
            inPacks += lines;
        }
        for (const std::vector<std::string>& row : rows) {
            CHECK(row.size() == 7);
        }
    }
    CHECK(inPacks == 1363);
    CHECK(inLanguageFiles == 2310);

    // the stored blocks are the XML the editor wrote, ending on the closing
    // tag rather than on the NUL the size field counts
    const std::string block = textOf(out / "System.psp" / "text" / "System_Quests.xml");
    CHECK(block.starts_with("<?xml version=\"1.0\"?>"));
    CHECK(block.ends_with("</Workbook>\r\n"));

    // the quests with their strings resolved: 82 records, 158 keys, and the
    // one file of the run that is not a table
    const Result<json::Value> quests = json::parse(textOf(out / "System_Quests.spf" / "text" / "quests.json"));
    REQUIRE(quests);
    const json::Value::Array& records = quests->get("quests").asArray();
    REQUIRE(records.size() == 82);
    size_t keys = 0;
    size_t resolved = 0;
    for (const json::Value& record : records) {
        for (const char* which : {"description", "done", "doneEvil"}) {
            const json::Value& value = record.get(which);
            if (value.get("key").asString().empty()) {
                continue;
            }
            ++keys;
            resolved += value.get("resolved").asBool() ? 1 : 0;
            // five languages on a key that resolves, English among them
            if (value.get("resolved").asBool()) {
                CHECK_FALSE(value.get("ENGLISH").asString().empty());
            }
        }
    }
    CHECK(keys == 158);
    CHECK(resolved == 158);
    CHECK(records[0].get("name").asString() == "D1_WORLDSTONE");
    CHECK(records[0].get("description").get("GERMAN").asString() == "Findet das Turmherz.");

    removeTree(out);
}

TEST_CASE("the two blocks of one tag land on two files of their own", "[text][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    ExportContext context;
    context.gameRoot = root;
    const Result<std::vector<AssetRef>> assets = textAssets(context);
    REQUIRE(assets);

    // the mouse and the gamepad tutorial tables share the tag
    // TUTORIALMESSAGES_RPK, so the tag alone would put them on one name; the
    // file the block records itself under is what tells them apart
    std::vector<std::string> tutorial;
    for (const AssetRef& asset : *assets) {
        if (asset.name.starts_with("TutorialMessages")) {
            tutorial.push_back(asset.name);
        }
    }
    std::sort(tutorial.begin(), tutorial.end());
    CHECK(tutorial == std::vector<std::string>{"TutorialMessages_Gamepad", "TutorialMessages_Mouse"});

    // and no two assets of the run share a folder and a name, so the plan
    // finds nothing to rename
    ExportRequest request;
    request.assets = *assets;
    request.options.outputDir = file::fromUtf8("D:/out");
    const ExportPlan plan = planExport(request, context);
    CHECK(plan.entries.size() == assets->size());
    CHECK(plan.collisions == 0);
}
