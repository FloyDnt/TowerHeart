// The text module: the SpreadsheetML reader, the cipher of the Language files,
// the dictionary over the tables of an installation and the quest records. The
// synthetic cases build a workbook and a quest file by hand; the [game] ones
// hold the module to the numbers of the installation, which the inline tests
// of localization_tests.cpp pin independently of it.

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>
#include <th/script/lua50.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>
#include <th/text/spreadsheet.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// A workbook around the rows of one table, written the way the game does:
/// CR LF, one worksheet, the table inside it.
std::string workbook(std::string_view rows, std::string_view extraSheets = {})
{
    std::string xml = "<?xml version=\"1.0\"?>\r\n<?mso-application progid=\"Excel.Sheet\"?>\r\n";
    xml += "<Workbook xmlns=\"urn:schemas-microsoft-com:office:spreadsheet\"\r\n";
    xml += " xmlns:ss=\"urn:schemas-microsoft-com:office:spreadsheet\">\r\n";
    xml += " <Worksheet ss:Name=\"Script\">\r\n  <Table ss:ExpandedColumnCount=\"16\">\r\n";
    xml += rows;
    xml += "  </Table>\r\n </Worksheet>\r\n";
    xml += extraSheets;
    xml += "</Workbook>\r\n";
    return xml;
}

std::string cell(std::string_view text, std::string_view type = "String")
{
    return "<Cell><Data ss:Type=\"" + std::string(type) + "\">" + std::string(text) + "</Data></Cell>";
}

/// A row of plain string cells.
std::string row(const std::vector<std::string>& cells)
{
    std::string out = "   <Row>";
    for (const std::string& text : cells) {
        out += cell(text);
    }
    return out + "</Row>\r\n";
}

std::vector<std::string> cellsOf(const text::Sheet& sheet, size_t index)
{
    return index < sheet.rows.size() ? sheet.rows[index] : std::vector<std::string>();
}

/// The cipher of the Language files, written out: the tests decrypt what this
/// wrote, which is the only direction the module offers.
Bytes encrypt8ld(std::string_view text, u8 seed)
{
    Bytes out;
    out.reserve(text.size() + 5);
    for (const char c : std::string_view("M8LD")) {
        out.push_back(static_cast<u8>(c));
    }
    out.push_back(seed);
    for (size_t i = 0; i < text.size(); ++i) {
        out.push_back(static_cast<u8>(text[i] ^ text::kEncryptedTextKey[(seed + i) % text::kEncryptedTextKey.size()]));
    }
    return out;
}

std::string_view asText(const Bytes& bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/// The header row and one data row of a dictionary table.
std::string dictionaryRows()
{
    std::string out = row({"D1_MAIN"});
    out += row({"ORDER", "SCENE ID", "TEXT ID", "ACTOR", "TEXT / SPEECH", "FRENCH", "GERMAN", "SPANISH", "ITALIAN"});
    out += row({"1", "100", "10", "GNARL", "Ah, you made it", "Ah", "Ah!", "Ah,", "Ah."});
    out += row({"2", "100", "", "GNARL", "no text id, no key"});
    out += row({"3", "200", "20", "", "Second line"});
    return out;
}

// --- the quest file, built by hand ---

Bytes i32Bytes(i32 value)
{
    ByteWriter w;
    w.i32v(value);
    return w.buffer();
}

Bytes questFile()
{
    ListBuilder first;
    first.add(1, i32Bytes(9));
    first.add(2, std::string_view("D1_WORLDSTONE"));
    first.add(43, ListBuilder().add(20, std::string_view("SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DESCRIPTION")).build());
    first.add(44, ListBuilder().add(20, std::string_view("SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DONE")).build());
    first.add(45, ListBuilder().add(20, i32Bytes(1)).build());
    first.add(46, Bytes{0});
    first.add(50, i32Bytes(4));
    first.add(52, Bytes{0});

    ListBuilder second;
    second.add(1, i32Bytes(98));
    second.add(2, std::string_view("BAR_FIGHT"));
    second.add(43, Bytes{0});
    second.add(52, ListBuilder().add(20, std::string_view("SYSTEM_QUESTS_RPK@BAR_FIGHT@DONE_EVIL")).build());
    second.add(54, Bytes{1});

    const auto record = [](const ListBuilder& fields) {
        ByteWriter w;
        for (const u8 byte : th::quest::kQuestRecordFlag) {
            w.u8v(byte);
        }
        w.bytes(fields.build());
        return w.buffer();
    };

    ListBuilder array;
    array.add(0, record(first));
    array.add(1, record(second));
    return ListBuilder().add(10, i32Bytes(99)).addList(1, array).build();
}

// --- the installation, read once for the whole file ---

const text::LocalizationIndex& index()
{
    static const text::LocalizationIndex built = [] {
        Result<text::LocalizationIndex> result = text::LocalizationIndex::build(gameRoot());
        if (!result) {
            FAIL(result.error().message);
        }
        return std::move(*result);
    }();
    return built;
}

/// Files of the installation with any of these extensions, sorted.
std::vector<std::filesystem::path> filesUnder(const std::filesystem::path& root,
                                              const std::vector<std::string>& extensions)
{
    std::vector<std::filesystem::path> out;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() &&
            std::find(extensions.begin(), extensions.end(), file::extension(entry.path())) != extensions.end()) {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

/// What a register holds after a straight line pass over the byte code.
struct Register
{
    enum class Kind
    {
        Unknown,
        Constant,
        Global,
    };
    Kind kind = Kind::Unknown;
    const script::LuaConstant* value = nullptr;
};

/// Calls of the two functions that speak a line, and the keys they name.
/// LOADK and GETGLOBAL leave a value in a register, CALL reads the function
/// and its first argument from there; anything else forgets the register it
/// writes.
void addSpokenKeys(const script::LuaFunction& function, std::set<std::string>& keys, size_t& calls)
{
    std::array<Register, 256> regs{};
    const auto constant = [&function](u32 index) -> const script::LuaConstant* {
        return index < function.constants.size() ? &function.constants[index] : nullptr;
    };
    const auto stringOf = [](const Register& reg, Register::Kind kind) -> std::string {
        return reg.kind == kind && reg.value != nullptr && reg.value->type == script::LuaType::String
                   ? reg.value->string
                   : std::string();
    };
    for (const u32 word : function.code) {
        const script::Instruction in = script::decodeInstruction(word);
        if (!in.known()) {
            continue;
        }
        switch (in.op()) {
        case script::OpCode::Move: regs[in.a] = in.b < regs.size() ? regs[in.b] : Register{}; break;
        case script::OpCode::LoadK: regs[in.a] = {Register::Kind::Constant, constant(in.bx)}; break;
        case script::OpCode::GetGlobal: regs[in.a] = {Register::Kind::Global, constant(in.bx)}; break;
        case script::OpCode::Jmp:
        case script::OpCode::Eq:
        case script::OpCode::Lt:
        case script::OpCode::Le:
        case script::OpCode::Test: break;
        case script::OpCode::Return: regs.fill({}); break;
        case script::OpCode::Call: {
            const std::string name = stringOf(regs[in.a], Register::Kind::Global);
            if (name == "ShowMinionMasterText" || name == "ShowMistressText") {
                ++calls;
                const std::string key =
                    in.a + 1 < regs.size() ? stringOf(regs[in.a + 1], Register::Kind::Constant) : std::string();
                if (!key.empty()) {
                    keys.insert(key);
                }
            }
            for (size_t i = in.a; i < regs.size(); ++i) {
                regs[i] = {};
            }
            break;
        }
        default: regs[in.a] = {}; break;
        }
    }
    for (const script::LuaFunction& child : function.children) {
        addSpokenKeys(child, keys, calls);
    }
}

} // namespace

TEST_CASE("a workbook is read cell by cell", "[text]")
{
    SECTION("cells are placed by their index and empty cells are written out")
    {
        const std::string xml = workbook("   <Row><Cell><Data ss:Type=\"String\">TAG</Data></Cell>"
                                         "<Cell ss:Index=\"4\"><Data ss:Type=\"String\">note</Data></Cell>"
                                         "<Cell ss:StyleID=\"s28\"/></Row>\r\n");
        Result<text::Sheet> sheet = text::parseSheet(xml);
        REQUIRE(sheet);
        CHECK(sheet->name == "Script");
        CHECK(cellsOf(*sheet, 0) == std::vector<std::string>{"TAG", "", "", "note", ""});
        CHECK(sheet->cell(0, 3) == "note");
        CHECK(sheet->cell(0, 9).empty());
        CHECK(sheet->cell(4, 0).empty());
    }

    SECTION("the rows stand as they are written, whatever their index says")
    {
        // the empty templates of the packs end on a formatting row at 65536,
        // and nothing addresses a row by where it sits on the sheet
        const std::string xml = workbook(row({"one"}) + "   <Row ss:Index=\"65536\">" + cell("last") + "</Row>\r\n");
        Result<text::Sheet> sheet = text::parseSheet(xml);
        REQUIRE(sheet);
        REQUIRE(sheet->rows.size() == 2);
        CHECK(cellsOf(*sheet, 0) == std::vector<std::string>{"one"});
        CHECK(cellsOf(*sheet, 1) == std::vector<std::string>{"last"});
    }

    SECTION("numbers, booleans and empty rows")
    {
        const std::string xml = workbook("   <Row>" + cell("10", "Number") + cell("1", "Boolean") + "</Row>\r\n" +
                                         "   <Row/>\r\n" + row({"tail"}));
        Result<text::Sheet> sheet = text::parseSheet(xml);
        REQUIRE(sheet);
        REQUIRE(sheet->rows.size() == 3);
        CHECK(cellsOf(*sheet, 0) == std::vector<std::string>{"10", "1"});
        CHECK(cellsOf(*sheet, 1).empty());
        CHECK(cellsOf(*sheet, 2) == std::vector<std::string>{"tail"});
    }

    SECTION("entities, formatted text and the comment of a header cell")
    {
        const std::string xml =
            workbook("   <Row><Cell><ss:Data ss:Type=\"String\"\r\n"
                     "      xmlns=\"http://www.w3.org/TR/REC-html40\">Hold <I>SHIFT</I><Font> now</Font>"
                     "</ss:Data></Cell>"
                     "<Cell><Data ss:Type=\"String\">&lt;I=5&gt; &amp; &quot;this&quot; &#65;</Data>"
                     "<Comment><ss:Data ss:Type=\"String\">a note of the writers</ss:Data></Comment></Cell>"
                     "</Row>\r\n");
        Result<text::Sheet> sheet = text::parseSheet(xml);
        REQUIRE(sheet);
        CHECK(cellsOf(*sheet, 0) == std::vector<std::string>{"Hold SHIFT now", "<I=5> & \"this\" A"});
    }

    SECTION("the NUL of a pack copy and a sheet without a table are accepted")
    {
        std::string xml = workbook(row({"tag"}), " <Worksheet ss:Name=\"Sheet2\">\r\n </Worksheet>\r\n");
        xml.push_back('\0');
        Result<text::Sheet> sheet = text::parseSheet(xml);
        REQUIRE(sheet);
        CHECK(sheet->name == "Script");
        CHECK(cellsOf(*sheet, 0) == std::vector<std::string>{"tag"});
    }
}

TEST_CASE("anything that is not the workbook layout of the game is an error", "[text]")
{
    CHECK_FALSE(text::parseSheet("<Workbook><Worksheet><Table/></Worksheet></Workbook>").ok());
    CHECK_FALSE(text::parseSheet("").ok());
    CHECK_FALSE(text::parseSheet("<?xml version=\"1.0\"?>\r\n<amBX>\r\n</amBX>\r\n").ok());
    CHECK(text::parseSheet(workbook("")).ok()); // an empty table is still a table
    CHECK_FALSE(text::parseSheet(workbook(row({"a"}), " <Worksheet ss:Name=\"Second\">\r\n  <Table>\r\n"
                                                      "  </Table>\r\n </Worksheet>\r\n"))
                    .ok());
    CHECK_FALSE(text::parseSheet(workbook("   <Row>" + cell("1", "DateTime") + "</Row>\r\n")).ok());
    CHECK_FALSE(text::parseSheet(workbook("   <Row><Cell><Data ss:Type=\"String\">x</Data></Cell>\r\n")).ok());
    CHECK_FALSE(text::parseSheet(workbook("   <Row" + std::string("<Cell/></Row>\r\n"))).ok());
    CHECK_FALSE(text::parseSheet(workbook("   <Row>" + cell("a") + "<Cell ss:Index=\"1\"/></Row>\r\n")).ok());
    CHECK_FALSE(text::parseSheet(workbook(row({"a"}) + "   <Row ss:Index=\"1\"/>\r\n")).ok());
}

TEST_CASE("the dictionary is laid over the sheet", "[text]")
{
    Result<text::StringTable> table = text::parseStringTable(workbook(dictionaryRows()));
    REQUIRE(table);
    CHECK(table->tag == "D1_MAIN");
    CHECK(table->headerRow == 1);
    CHECK(table->header.size() == 9);
    CHECK(table->sheet.rows.size() == 5);
    REQUIRE(table->lines.size() == 2); // the row without a TEXT ID carries no key
    const text::StringRow* line = table->find("100", "10");
    REQUIRE(line);
    CHECK(line->actor == "GNARL");
    CHECK(line->in(text::Language::English) == "Ah, you made it");
    CHECK(line->in(text::Language::German) == "Ah!");
    CHECK(line->in(text::Language::Italian) == "Ah.");
    CHECK(table->find("100", "99") == nullptr);
    CHECK(table->lines[1].scene == "200");

    // a sheet that names no SCENE ID column is a table without a dictionary,
    // which is what the credits are
    Result<text::StringTable> credits = text::parseStringTable(workbook(row({"FE_CREDITS"}) + row({"CREDITS", ""})));
    REQUIRE(credits);
    CHECK(credits->tag == "FE_CREDITS");
    CHECK(credits->lines.empty());
    CHECK(credits->sheet.rows.size() == 2);
}

TEST_CASE("the cipher of the Language files reads back whatever the seed", "[text]")
{
    const std::string xml = workbook(dictionaryRows());
    for (const int seed : {0, 1, 6, 7, 42, 185, 254, 255}) {
        const Bytes encrypted = encrypt8ld(xml, static_cast<u8>(seed));
        CHECK(encrypted.size() == xml.size() + 5);
        Result<Bytes> plain = text::decrypt8ld(ByteSpan(encrypted.data(), encrypted.size()));
        REQUIRE(plain);
        CHECK(asText(*plain) == xml);
        Result<text::StringTable> table = text::parseStringTable(asText(*plain));
        REQUIRE(table);
        CHECK(table->lines.size() == 2);
    }
    const Bytes empty = encrypt8ld("", 3);
    Result<Bytes> nothing = text::decrypt8ld(ByteSpan(empty.data(), empty.size()));
    REQUIRE(nothing);
    CHECK(nothing->empty());
    const Bytes foreign{'R', 'P', 'K', 0, 1, 2};
    CHECK_FALSE(text::decrypt8ld(ByteSpan(foreign.data(), foreign.size())).ok());
    CHECK_FALSE(text::decrypt8ld(ByteSpan(empty.data(), 3)).ok());
}

TEST_CASE("keys, languages and their columns", "[text]")
{
    CHECK(text::languageName(text::Language::English) == "ENGLISH");
    CHECK(text::languageColumn(text::Language::English) == "TEXT / SPEECH");
    CHECK(text::languageColumn(text::Language::Spanish) == "SPANISH");
    CHECK(text::languageFromName("italian") == text::Language::Italian);
    CHECK(text::languageFromName(" FRENCH ") == text::Language::French);
    CHECK_FALSE(text::languageFromName("POLISH").has_value());
    // the tag is matched without its spaces: one scene spells its own tag with
    // a space its table leaves out
    CHECK(text::normalisedKey("D1_SD4_Castle Spree@304@10") == "d1_sd4_castlespree@304@10");
    CHECK(text::normalisedKey("SYSTEM_RPK@GENERIC_STRINGS@GOLD") == "system_rpk@generic_strings@gold");
}

TEST_CASE("a quest record is read field by field", "[text]")
{
    const Bytes data = questFile();
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(ByteSpan(data.data(), data.size()));
    REQUIRE(quests);
    REQUIRE(quests->size() == 2);

    const quest::Quest& first = quests->front();
    CHECK(first.id == 9);
    CHECK(first.name == "D1_WORLDSTONE");
    CHECK(first.descriptionKey == "SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DESCRIPTION");
    CHECK(first.doneKey == "SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DONE");
    CHECK(first.doneEvilKey.empty());
    REQUIRE(first.field(45));
    CHECK(first.field(45)->name == "Domain");
    CHECK(first.field(45)->kind == quest::ValueKind::Count);
    CHECK(first.field(45)->number == 1);
    REQUIRE(first.field(50));
    CHECK(first.field(50)->kind == quest::ValueKind::Number);
    CHECK(first.field(50)->number == 4);
    REQUIRE(first.field(46));
    CHECK(first.field(46)->kind == quest::ValueKind::Byte);
    CHECK(first.field(46)->number == 0);
    CHECK(first.field(46)->name == "Subdomain");
    CHECK(first.field(99) == nullptr);

    const quest::Quest& second = quests->at(1);
    CHECK(second.id == 98);
    CHECK(second.doneEvilKey == "SYSTEM_QUESTS_RPK@BAR_FIGHT@DONE_EVIL");
    CHECK(second.descriptionKey.empty());
    REQUIRE(second.field(54));
    CHECK(second.field(54)->number == 1);
    CHECK(second.field(54)->name == "ShowCorruption");

    CHECK_FALSE(quest::parseQuests(ByteSpan(data.data(), 4)).ok());
    const Bytes notAList{0x00};
    CHECK_FALSE(quest::parseQuests(ByteSpan(notAList.data(), notAList.size())).ok());
}

TEST_CASE("the installation names its language", "[text][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<text::Language> language = text::languageOf(root / "Language.dat");
    REQUIRE(language);
    CHECK(*language == text::Language::English);
    for (const char* name : {"ENGLISH", "FRENCH", "GERMAN", "ITALIAN", "SPANISH"}) {
        const std::filesystem::path path =
            root / "Expansion" / "SplitScreenPack" / "CONFIG_FILES" / name / "Language.dat";
        Result<text::Language> other = text::languageOf(path);
        REQUIRE(other);
        CHECK(text::languageName(*other) == name);
    }
    CHECK_FALSE(text::languageOf(root / "Overlord.exe").ok());
}

TEST_CASE("every string table of the installation is read through the module", "[text][game]")
{
    if (gameRoot().empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const text::LocalizationIndex& tables = index();
    CHECK(tables.language() == text::Language::English);

    size_t packTables = 0, packLines = 0, encryptedTables = 0, encryptedLines = 0;
    size_t withLines = 0;
    for (const text::StringTable& table : tables.tables()) {
        INFO(table.source);
        CHECK_FALSE(table.tag.empty());
        if (table.item != 0) {
            ++packTables;
            packLines += table.lines.size();
        } else {
            ++encryptedTables;
            encryptedLines += table.lines.size();
        }
        withLines += table.lines.empty() ? 0 : 1;
    }
    CHECK(packTables == 123);
    CHECK(encryptedTables == 42);
    CHECK(packLines == 1363);
    CHECK(encryptedLines == 2310);
    CHECK(withLines == 7 + 42);
    CHECK(tables.lineCount() == 1363 + 2310);
    // 1 361 + 2 310 keys: two rows of the interface patch repeat a key, and
    // the tower messages are stored twice over
    CHECK(tables.tablesOf("SYSTEM_RPK").size() == 2);            // the interface and the system table
    CHECK(tables.tablesOf("Tower_GeneralMessages").size() == 2); // a pack item and a Language file

    const text::StringRow* gold = tables.find("system_rpk@generic_strings@gold");
    REQUIRE(gold);
    CHECK(gold->in(text::Language::English) == "Gold");
    CHECK(gold->in(text::Language::French) == "Or");
    CHECK(tables.text("SYSTEM_RPK@GENERIC_STRINGS@GOLD") == "Gold");

    const text::StringRow* gnarl = tables.find("D1_MAIN@603@10");
    REQUIRE(gnarl);
    CHECK(gnarl->actor == "GNARL");
    CHECK(str::startsWith(gnarl->in(text::Language::English), "Well, well, well it appears Melvin"));
    CHECK(str::startsWith(gnarl->in(text::Language::French), "Eh bien, ce Melvin semble avoir grandi"));
    CHECK(tables.find("D1_MAIN@603@11") == nullptr);
    CHECK(tables.text("D1_MAIN@603@11").empty());

    // the mouse and the gamepad tables carry the same key with a different
    // text; the merged dictionary answers with the first of them
    const text::StringRow* pod = tables.find("TUTORIALMESSAGES_RPK@500@20");
    REQUIRE(pod);
    CHECK(str::startsWith(pod->in(text::Language::English), "Hold"));
    CHECK(tables.tablesOf("TUTORIALMESSAGES_RPK").size() == 2);

    // the credits are a table without a dictionary
    const std::vector<const text::StringTable*> credits = tables.tablesOf("FE_CREDITS");
    REQUIRE(credits.size() == 1);
    CHECK(credits[0]->lines.empty());
    CHECK(credits[0]->item == 90);
    size_t creditRows = 0;
    for (const std::vector<std::string>& sheetRow : credits[0]->sheet.rows) {
        creditRows += sheetRow.size() > 1 && sheetRow[1] == "CREDITS" ? 1 : 0;
    }
    CHECK(creditRows == 348);

    // a language is a column of the same row, not a file of its own
    Result<text::LocalizationIndex> german = text::LocalizationIndex::build(gameRoot(), text::Language::German);
    REQUIRE(german);
    CHECK(german->language() == text::Language::German);
    CHECK(german->text("SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DESCRIPTION") == "Findet das Turmherz.");
    german->setLanguage(text::Language::English);
    CHECK(german->text("SYSTEM_QUESTS_RPK@D1_WORLDSTONE@DESCRIPTION") == "Retrieve the Tower Heart");
}

TEST_CASE("every quest names strings the tables answer", "[text][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<std::vector<quest::Quest>> quests = quest::loadQuests(root / "Resources" / "System_Quests.spf");
    REQUIRE(quests);
    CHECK(quests->size() == 82);

    const text::LocalizationIndex& tables = index();
    std::set<std::string> keys;
    std::set<i32> ids;
    size_t descriptions = 0, done = 0, doneEvil = 0, scripts = 0, domains = 0, counters = 0;
    for (const quest::Quest& item : *quests) {
        INFO(item.name);
        ids.insert(item.id);
        for (const std::string& key : {item.descriptionKey, item.doneKey, item.doneEvilKey}) {
            if (key.empty()) {
                continue;
            }
            keys.insert(text::normalisedKey(key));
            INFO(key);
            CHECK(tables.find(key) != nullptr);
            const std::string kind = str::toLower(str::split(key, '@').back());
            descriptions += kind == "description" ? 1 : 0;
            done += kind == "done" ? 1 : 0;
            doneEvil += kind == "done_evil" ? 1 : 0;
        }
        const quest::Field* script = item.field(48);
        scripts += script && script->kind == quest::ValueKind::Script ? 1 : 0;
        const quest::Field* domain = item.field(45);
        domains += domain && domain->kind == quest::ValueKind::Count ? 1 : 0;
        const quest::Field* counter = item.field(50);
        counters += counter && counter->kind == quest::ValueKind::Number ? 1 : 0;
    }
    CHECK(keys.size() == 158);
    CHECK(ids.size() == 82);
    CHECK(*ids.begin() == 8);
    CHECK(*ids.rbegin() == 98);
    CHECK(descriptions == 69);
    CHECK(done == 69); // one quest names its evil ending with the plain DONE key
    CHECK(doneEvil == 20);
    CHECK(scripts == 28);
    CHECK(domains == 65);
    CHECK(counters == 8);

    // the quest table holds one row per key and nothing else
    const std::vector<const text::StringTable*> table = tables.tablesOf("SYSTEM_QUESTS_RPK");
    REQUIRE(table.size() == 1);
    CHECK(table[0]->lines.size() == 158);

    const quest::Quest& first = quests->front();
    CHECK(first.name == "D1_WORLDSTONE");
    CHECK(first.id == 9);
    CHECK(tables.text(first.descriptionKey) == "Retrieve the Tower Heart");
    CHECK(tables.text(first.doneKey) == "You have retrieved the Tower Heart.");
}

namespace {

/// Every string constant of a function and of the functions inside it.
void stringConstants(const script::LuaFunction& function, std::set<std::string>& out)
{
    for (const script::LuaConstant& constant : function.constants) {
        if (constant.type == script::LuaType::String) {
            out.insert(constant.string);
        }
    }
    for (const script::LuaFunction& child : function.children) {
        stringConstants(child, out);
    }
}

/// The paths of the sub maps of the five domains of the campaign: items 52 to
/// 56 of item 70 of the system pack, each with {10 count, 1 -> records} in
/// field 42 and the path of a sub map in field 40 of its record.
std::vector<std::vector<std::string>> subMapPaths(const std::filesystem::path& root)
{
    std::vector<std::vector<std::string>> out;
    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(pack);
    const ByteSpan bytes = pack->bytes();
    const container::Entry* campaign = pack->topList().find(70);
    REQUIRE(campaign != nullptr);
    const std::optional<container::List> items = container::parseList(bytes, *campaign);
    REQUIRE(items);
    for (u32 id = 52; id <= 56; ++id) {
        std::vector<std::string>& paths = out.emplace_back();
        const container::Entry* domain = items->find(id);
        REQUIRE(domain != nullptr);
        const std::optional<container::List> fields = container::parseList(bytes, *domain);
        REQUIRE(fields);
        const container::Entry* subMaps = fields->find(42);
        REQUIRE(subMaps != nullptr);
        const std::optional<container::List> wrapper = container::parseList(bytes, *subMaps);
        REQUIRE(wrapper);
        const container::Entry* records = wrapper->find(1);
        REQUIRE(records != nullptr);
        if (records->size() <= 1) {
            continue;
        }
        const std::optional<container::List> list = container::parseList(bytes, *records);
        REQUIRE(list);
        for (const container::Entry& entry : list->entries) {
            const std::optional<container::Record> record = container::parseRecord(bytes, entry);
            REQUIRE(record);
            const container::Entry* path = record->list.find(40);
            REQUIRE(path != nullptr);
            paths.push_back(container::readLengthString(bytes, *path));
        }
    }
    return out;
}

} // namespace

TEST_CASE("the domain, sub map, counter and corruption fields of the quests hold what their names say", "[text][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<Bytes> data = file::readAll(root / "Resources" / "System_Quests.spf");
    REQUIRE(data);
    const ByteSpan bytes(data->data(), data->size());
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(bytes);
    REQUIRE(quests);
    REQUIRE(quests->size() == 82);

    const std::vector<std::vector<std::string>> domains = subMapPaths(root);
    REQUIRE(domains.size() == 5);
    CHECK(domains[0].size() == 6);
    CHECK(domains[1].size() == 3);
    CHECK(domains[4].empty());

    size_t withDomain = 0;
    size_t withSubMap = 0;
    size_t subFolders = 0;
    size_t corrupting = 0;
    size_t redeeming = 0;
    size_t value51 = 0;
    std::map<std::string, i32> counters;
    for (const quest::Quest& item : *quests) {
        INFO(item.name);
        // every record writes the three script fields, two of them always empty
        for (const u32 id : {47u, 48u, 49u}) {
            REQUIRE(item.field(id) != nullptr);
        }
        CHECK(item.field(47)->kind == quest::ValueKind::Byte);
        CHECK(item.field(49)->kind == quest::ValueKind::Byte);

        // the domain is the D<n> the name starts with
        const quest::Field* domain = item.field(45);
        REQUIRE(domain != nullptr);
        if (domain->kind == quest::ValueKind::Count) {
            ++withDomain;
            CHECK(str::startsWith(item.name, "D" + std::to_string(domain->number)));
        }
        // the sub map is a place in the list of its domain, and its folder is
        // the Sub 0<m> of a name spelled D<n>S<m>
        const quest::Field* subMap = item.field(46);
        REQUIRE(subMap != nullptr);
        if (subMap->kind == quest::ValueKind::Count) {
            ++withSubMap;
            REQUIRE(domain->kind == quest::ValueKind::Count);
            const std::vector<std::string>& paths = domains.at(static_cast<size_t>(domain->number - 1));
            REQUIRE(static_cast<size_t>(subMap->number) < paths.size());
            const std::string& path = paths[static_cast<size_t>(subMap->number)];
            INFO(path);
            if (item.name.size() > 3 && item.name[2] == 'S') {
                CHECK(path.find(std::string("Sub 0") + item.name[3]) != std::string::npos);
                ++subFolders;
            }
        }

        // ShowCorruption and Redemption follow what the completion script does
        std::set<std::string> strings;
        if (const quest::Field* script = item.field(48); script->kind == quest::ValueKind::Script) {
            Result<script::LuaChunk> chunk =
                script::parseChunk(bytes.subspan(script->data.offset, script->data.size()));
            REQUIRE(chunk);
            stringConstants(chunk->main, strings);
        }
        const bool activates = strings.count("ActivateCorruptionTitle") != 0;
        const bool redeems = std::any_of(strings.begin(), strings.end(),
                                         [](const std::string& text) { return str::endsWith(text, "_GOOD"); });
        CHECK((item.field(54) != nullptr) == activates);
        CHECK((item.field(55) != nullptr) == redeems);
        corrupting += activates ? 1 : 0;
        redeeming += redeems ? 1 : 0;

        if (const quest::Field* field = item.field(51)) {
            CHECK(field->kind == quest::ValueKind::Number);
            CHECK(field->number == 1);
            CHECK(field->name.empty());
            ++value51;
        }
        if (const quest::Field* counter = item.field(50)) {
            counters[item.name] = counter->number;
        }
    }
    CHECK(withDomain == 65);
    CHECK(withSubMap == 13);
    CHECK(subFolders == 12); // D3_SUCCUBUS names no sub map, its 4 is the Red Light Inn
    CHECK(corrupting == 20);
    CHECK(redeeming == 6);
    CHECK(value51 == 11);
    // the counts the quest texts speak of: ten servants, four keys, four carts,
    // four hives, six root nodes, two spokes twice and two unicorns
    CHECK(counters == std::map<std::string, i32>{{"D1_SERVANTS", 10},
                                                 {"D1S2_WHEELSPOKES", 2},
                                                 {"D2_ROOTNODES", 6},
                                                 {"D2_UNICORN", 2},
                                                 {"D2S3_KEYS", 4},
                                                 {"D4S1_MINECARTS", 4},
                                                 {"D4S3_SPOKES", 2},
                                                 {"TOWER_MINIONS", 4}});
}

TEST_CASE("the keys the scripts speak resolve through the module", "[text][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    std::vector<std::filesystem::path> files = filesUnder(root, {"omp", "prp", "psp", "pvp", "debug-vpk", "luac"});
    files.push_back(root / "Resources" / "System_Quests.spf");

    std::set<std::string> keys;
    size_t calls = 0;
    for (const std::filesystem::path& path : files) {
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        const ByteSpan bytes(data->data(), data->size());
        for (const Span& span : script::findChunks(bytes)) {
            Result<script::LuaChunk> chunk =
                script::parseChunk(bytes.subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size())));
            REQUIRE(chunk);
            addSpokenKeys(chunk->main, keys, calls);
        }
    }
    CHECK(calls == 602); // 576 minion master lines and 26 of the mistress
    CHECK(keys.size() == 394);

    const text::LocalizationIndex& tables = index();
    std::set<std::string> unresolved;
    for (const std::string& key : keys) {
        if (tables.find(key) == nullptr) {
            unresolved.insert(key);
        }
    }
    // six keys are typing mistakes of the writers and name no row at all
    CHECK(keys.size() - unresolved.size() == 388);
    CHECK(unresolved.count("D3@504@10") == 1);
}

TEST_CASE("every dialogue file is named by a key the module resolves", "[text][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const text::LocalizationIndex& tables = index();
    std::set<std::string> spoken; // keys of the tables of the scene folders
    std::set<std::string> recorded;
    size_t folders = 0;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator(root / "Language" / "ENGLISH")) {
        if (!entry.is_directory()) {
            continue;
        }
        ++folders;
        const std::string folder = file::toUtf8(entry.path().filename());
        INFO(folder);
        const std::vector<const text::StringTable*> scene = tables.tablesOf(folder);
        REQUIRE_FALSE(scene.empty());
        for (const text::StringTable* table : scene) {
            for (const text::StringRow& line : table->lines) {
                spoken.insert(text::normalisedKey(table->tag + "@" + line.scene + "@" + line.id));
            }
        }
        for (const std::filesystem::directory_entry& audio : std::filesystem::directory_iterator(entry.path())) {
            if (audio.is_regular_file() && str::iequals(file::extension(audio.path()), "mp3")) {
                const std::string key = file::toUtf8(audio.path().stem());
                recorded.insert(text::normalisedKey(key));
                CHECK(tables.find(key) != nullptr);
            }
        }
    }
    CHECK(folders == 39);
    CHECK(recorded.size() == 1964);
    CHECK(spoken == recorded);
}

TEST_CASE("the lines and faces of the cutscene bodies name keys the tables answer", "[text][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const text::LocalizationIndex& tables = index();
    size_t lines = 0;
    size_t linesResolved = 0;
    size_t linesRecorded = 0;
    std::set<std::string> deadTags;
    size_t faces = 0;
    size_t facesResolved = 0;
    for (const std::filesystem::path& path : filesUnder(root, {"omp"})) {
        const Result<map::Map> m = map::loadMap(path);
        REQUIRE(m);
        for (const map::CutsceneBody& body : m->cutsceneBodies) {
            for (const map::CutsceneTrack& track : body.tracks) {
                for (const map::CutsceneEvent& ev : track.events) {
                    if (ev.recordClass == map::cutsceneEvent::kDialogue && !ev.subject.empty()) {
                        ++lines;
                        if (tables.find(ev.subject) != nullptr) {
                            ++linesResolved;
                            // the voice of a line is the file named by its key
                            const std::string tag = ev.subject.substr(0, ev.subject.find('@'));
                            linesRecorded +=
                                std::filesystem::exists(root / "Language" / "ENGLISH" / tag / (ev.subject + ".mp3"))
                                    ? 1
                                    : 0;
                        } else {
                            deadTags.insert(ev.subject.substr(0, ev.subject.find('@')));
                        }
                    }
                    if (ev.recordClass == map::cutsceneEvent::kFace && !ev.subject.empty()) {
                        ++faces;
                        facesResolved += tables.find(ev.subject) != nullptr ? 1 : 0;
                    }
                }
            }
        }
    }
    // 455 spoken lines; the four that do not resolve name two dictionaries no
    // table of the installation carries, the same two the placed speech lines
    // of the maps point at
    CHECK(lines == 455);
    CHECK(linesResolved == 451);
    CHECK(linesRecorded == 451);
    CHECK(deadTags == std::set<std::string>{"D0_TUT_MM", "ELF_TEMP"});
    // a face clip is named by the key of the line it mouths
    CHECK(faces == 226);
    CHECK(facesResolved == 193);
}
