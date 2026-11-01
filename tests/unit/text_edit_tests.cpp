// One string of a string table changed in the text of its workbook: the cell
// rewritten in place with every other byte kept, the cipher of the .8ld files
// written back, and a session over a .8ld file with its recipe. The [game]
// cases rewrite every language cell of every table of the installation with
// its own text, encipher the 110 .8ld files again, and set the strings of the
// fourth in-game check.

#include "text_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/lab/edit_session.hpp>
#include <th/text/localisation.hpp>
#include <th/text/spreadsheet.hpp>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::filesystem::path scratchFolder(std::string_view name)
{
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / std::string(name);
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    return folder;
}

std::string_view asText(ByteSpan bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

ByteSpan asBytes(std::string_view text)
{
    return {reinterpret_cast<const u8*>(text.data()), text.size()};
}

Bytes bytesOf(const lab::EditSession& session)
{
    return Bytes(session.bytes().begin(), session.bytes().end());
}

/// A table laid out the way the scene tables of the game are: one cell per
/// line, four spaces in, a row index, a formula in ORDER, a styled empty
/// cell, a column left out, an index on the cell behind a gap and a
/// formatted cell.
const std::string kTable = texts::workbook(
    "   <Row>\r\n    <Cell><Data ss:Type=\"String\">D1_TEST</Data></Cell>\r\n   </Row>\r\n"
    "   <Row>\r\n"
    "    <Cell><Data ss:Type=\"String\">ORDER</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">SCENE ID</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">TEXT ID</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">ACTOR</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">TEXT / SPEECH</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">FRENCH</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">GERMAN</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">SPANISH</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">ITALIAN</Data></Cell>\r\n"
    "   </Row>\r\n"
    "   <Row ss:Index=\"5\">\r\n"
    "    <Cell ss:Formula=\"=ROW()\"><Data ss:Type=\"Number\">5</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">100</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">10</Data></Cell>\r\n"
    "    <Cell ss:StyleID=\"s21\"/>\r\n"
    "    <Cell><Data ss:Type=\"String\">Rock &amp; roll &#45;&#45;- it's &quot;on&quot;&#10;now</Data></Cell>\r\n"
    "    <Cell ss:Index=\"7\"><Data ss:Type=\"String\">Hallo</Data></Cell>\r\n"
    "    <Cell ss:StyleID=\"s30\"/>\r\n"
    "    <Cell><ss:Data ss:Type=\"String\" xmlns=\"http://www.w3.org/TR/REC-html40\"><B>Ciao</B></ss:Data></Cell>\r\n"
    "   </Row>\r\n"
    "   <Row>\r\n"
    "    <Cell><Data ss:Type=\"String\">6</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">200</Data></Cell>\r\n"
    "    <Cell><Data ss:Type=\"String\">20</Data></Cell>\r\n"
    "    <Cell ss:Index=\"5\"><Data ss:Type=\"String\">Second</Data></Cell>\r\n"
    "    <Cell ss:Index=\"9\"><Data ss:Type=\"String\">Secondo</Data></Cell>\r\n"
    "   </Row>\r\n");

/// The sheet rows of kTable: the tag, the header, the two data rows.
constexpr size_t kFirstRow = 2;
constexpr size_t kSecondRow = 3;

size_t count(std::string_view text, std::string_view what)
{
    size_t found = 0;
    for (size_t at = text.find(what); at != std::string_view::npos; at = text.find(what, at + what.size())) {
        ++found;
    }
    return found;
}

text::Sheet sheetOf(std::string_view xml)
{
    Result<text::Sheet> sheet = text::parseSheet(xml);
    REQUIRE(sheet);
    return std::move(*sheet);
}

} // namespace

TEST_CASE("the text of a cell is written the way the sheets of the game write it", "[text][edit]")
{
    CHECK(text::escapeCellText("plain") == "plain");
    CHECK(text::escapeCellText("a & b < c > d \"e\" it's") == "a &amp; b &lt; c &gt; d &quot;e&quot; it's");
    CHECK(text::escapeCellText("one\ntwo") == "one&#10;two");
    CHECK(text::escapeCellText("a-b") == "a-b");
    CHECK(text::escapeCellText("a--b") == "a&#45;-b");
    CHECK(text::escapeCellText("---") == "&#45;&#45;-");
    CHECK(text::escapeCellText("no\xC2\xA0"
                               "break") == "no&#160;break");
    CHECK(text::escapeCellText("caf\xC3\xA9") == "caf\xC3\xA9");
}

TEST_CASE("a cell of a sheet is rewritten with every other byte kept, and written back", "[text][edit]")
{
    const text::Sheet before = sheetOf(kTable);
    REQUIRE(before.cell(kFirstRow, 4) == "Rock & roll --- it's \"on\"\nnow");

    SECTION("a plain cell takes the new text, entities escaped, and the change back gives the bytes back")
    {
        Result<text::CellRewrite> changed = text::rewriteCell(kTable, kFirstRow, 4, "New & <text>\nwith -- \"quotes\"");
        REQUIRE(changed);
        CHECK(changed->change == text::CellChange::Replaced);
        CHECK(changed->oldText == before.cell(kFirstRow, 4));
        CHECK(changed->xml.find("<Data ss:Type=\"String\">New &amp; &lt;text&gt;&#10;with &#45;- &quot;quotes&quot;"
                                "</Data>") != std::string::npos);
        CHECK(count(changed->xml, "\r\n") == count(kTable, "\r\n"));
        CHECK(changed->xml.starts_with("<?xml version=\"1.0\"?>\r\n"));
        const text::Sheet after = sheetOf(changed->xml);
        CHECK(after.cell(kFirstRow, 4) == "New & <text>\nwith -- \"quotes\"");
        for (size_t column = 0; column < 9; ++column) {
            if (column != 4) {
                CHECK(after.cell(kFirstRow, column) == before.cell(kFirstRow, column));
            }
        }
        Result<text::CellRewrite> back = text::rewriteCell(changed->xml, kFirstRow, 4, changed->oldText);
        REQUIRE(back);
        CHECK(back->xml == kTable);
    }
    SECTION("an absent cell goes in behind the one before it, on a line of its own, and goes again")
    {
        // FRENCH, column 5, follows the English cell: no index is needed
        Result<text::CellRewrite> inserted = text::rewriteCell(kTable, kFirstRow, 5, "Bonjour");
        REQUIRE(inserted);
        CHECK(inserted->change == text::CellChange::Inserted);
        CHECK(inserted->oldText.empty());
        CHECK(inserted->xml.find("now</Data></Cell>\r\n    <Cell><Data ss:Type=\"String\">Bonjour</Data></Cell>\r\n"
                                 "    <Cell ss:Index=\"7\">") != std::string::npos);
        const text::Sheet after = sheetOf(inserted->xml);
        CHECK(after.cell(kFirstRow, 5) == "Bonjour");
        CHECK(after.cell(kFirstRow, 6) == "Hallo");
        CHECK(after.cell(kFirstRow, 8) == "Ciao");
        Result<text::CellRewrite> removed = text::rewriteCell(inserted->xml, kFirstRow, 5, "");
        REQUIRE(removed);
        CHECK(removed->change == text::CellChange::Removed);
        CHECK(removed->xml == kTable);
    }
    SECTION("a cell put into a gap carries the index that keeps the cells behind it where they are")
    {
        Result<text::CellRewrite> inserted = text::rewriteCell(kTable, kSecondRow, 6, "Zweite");
        REQUIRE(inserted);
        CHECK(inserted->xml.find("<Cell ss:Index=\"7\"><Data ss:Type=\"String\">Zweite</Data></Cell>") !=
              std::string::npos);
        const text::Sheet after = sheetOf(inserted->xml);
        CHECK(after.cell(kSecondRow, 4) == "Second");
        CHECK(after.cell(kSecondRow, 6) == "Zweite");
        CHECK(after.cell(kSecondRow, 8) == "Secondo");
        Result<text::CellRewrite> removed = text::rewriteCell(inserted->xml, kSecondRow, 6, "");
        REQUIRE(removed);
        CHECK(removed->xml == kTable);
    }
    SECTION("a styled empty cell is given a Data element, and an empty text takes it out again")
    {
        Result<text::CellRewrite> written = text::rewriteCell(kTable, kFirstRow, 7, "Hola");
        REQUIRE(written);
        CHECK(written->change == text::CellChange::Written);
        CHECK(written->xml.find("<Cell ss:StyleID=\"s30\"><Data ss:Type=\"String\">Hola</Data></Cell>") !=
              std::string::npos);
        CHECK(sheetOf(written->xml).cell(kFirstRow, 7) == "Hola");
        Result<text::CellRewrite> emptied = text::rewriteCell(written->xml, kFirstRow, 7, "");
        REQUIRE(emptied);
        CHECK(emptied->change == text::CellChange::Emptied);
        CHECK(emptied->xml == kTable);
    }
    SECTION("an emptied cell with nothing but its column goes, and the text back puts it in as it was")
    {
        Result<text::CellRewrite> removed = text::rewriteCell(kTable, kFirstRow, 4, "");
        REQUIRE(removed);
        CHECK(removed->change == text::CellChange::Removed);
        CHECK(sheetOf(removed->xml).cell(kFirstRow, 4).empty());
        CHECK(sheetOf(removed->xml).cell(kFirstRow, 6) == "Hallo");
        Result<text::CellRewrite> back = text::rewriteCell(removed->xml, kFirstRow, 4, removed->oldText);
        REQUIRE(back);
        CHECK(back->change == text::CellChange::Inserted);
        CHECK(back->xml == kTable);
    }
    SECTION("a formatted cell becomes a plain String cell")
    {
        Result<text::CellRewrite> plain = text::rewriteCell(kTable, kFirstRow, 8, "Ciao!");
        REQUIRE(plain);
        CHECK(plain->change == text::CellChange::Plain);
        CHECK(plain->oldText == "Ciao");
        CHECK(plain->xml.find("<Cell><Data ss:Type=\"String\">Ciao!</Data></Cell>") != std::string::npos);
        CHECK(plain->xml.find("html40") == std::string::npos);
        CHECK(sheetOf(plain->xml).cell(kFirstRow, 8) == "Ciao!");
    }
    SECTION("an empty text for an empty cell changes nothing")
    {
        Result<text::CellRewrite> same = text::rewriteCell(kTable, kFirstRow, 5, "");
        REQUIRE(same);
        CHECK(same->change == text::CellChange::Unchanged);
        CHECK(same->xml == kTable);
    }
    SECTION("a NUL behind the text, as the pack copies keep it, stays")
    {
        const std::string stored = kTable + '\0';
        Result<text::CellRewrite> changed = text::rewriteCell(stored, kFirstRow, 6, "Tag");
        REQUIRE(changed);
        CHECK(changed->xml.back() == '\0');
        CHECK(changed->xml.size() == stored.size() - 2);
    }
    SECTION("refused: a formula, a control character, a carriage return, no UTF-8, a row past the table")
    {
        CHECK_FALSE(text::rewriteCell(kTable, kFirstRow, 0, "7"));
        CHECK_FALSE(text::rewriteCell(kTable, kFirstRow, 4,
                                      std::string("a\x01"
                                                  "b")));
        CHECK_FALSE(text::rewriteCell(kTable, kFirstRow, 4, "a\r\nb"));
        CHECK_FALSE(text::rewriteCell(kTable, kFirstRow, 4, "\xC3"));
        CHECK_FALSE(text::rewriteCell(kTable, 9, 4, "x"));
    }
}

TEST_CASE("a string is set by its key and language in the text of its table", "[text][edit]")
{
    Result<text::StringChange> change = text::setString(kTable, "d1_test@100@10", text::Language::German, "Moin");
    REQUIRE(change);
    CHECK(change->key == "D1_TEST@100@10");
    CHECK(change->oldText == "Hallo");
    CHECK(change->newText == "Moin");
    CHECK(change->row == kFirstRow);
    CHECK(change->column == 6);
    Result<text::StringTable> table = text::parseStringTable(change->xml);
    REQUIRE(table);
    REQUIRE(table->find("100", "10") != nullptr);
    CHECK(table->find("100", "10")->in(text::Language::German) == "Moin");

    CHECK_FALSE(text::setString(kTable, "D1_OTHER@100@10", text::Language::German, "x"));
    CHECK_FALSE(text::setString(kTable, "D1_TEST@100@99", text::Language::German, "x"));
    CHECK_FALSE(text::setString(kTable, "D1_TEST@100", text::Language::German, "x"));
    // a table without a column for the language
    const std::string noFrench =
        texts::workbook(texts::row({"D1_TEST"}) + texts::row({"ORDER", "SCENE ID", "TEXT ID", "TEXT / SPEECH"}) +
                        texts::row({"1", "100", "10", "Hello"}));
    CHECK_FALSE(text::setString(noFrench, "D1_TEST@100@10", text::Language::French, "x"));
    CHECK(text::setString(noFrench, "D1_TEST@100@10", text::Language::English, "Hi"));

    Result<text::KeyParts> parts = text::splitKey(" D1_SD4_Castle Spree@304@10 ");
    REQUIRE(parts);
    CHECK(parts->tag == "D1_SD4_Castle Spree");
    CHECK(parts->scene == "304");
    CHECK(parts->id == "10");
}

TEST_CASE("the cipher of the .8ld files is written back with the seed of the file", "[text][edit]")
{
    const std::string xml = texts::workbook(texts::dictionaryRows());
    const Bytes stored = texts::encrypt8ld(xml, 200);
    Result<u8> seed = text::seedOf8ld(stored);
    REQUIRE(seed);
    CHECK(*seed == 200);
    CHECK(text::encrypt8ld(asBytes(xml), 200) == stored);
    Result<Bytes> plain = text::decrypt8ld(text::encrypt8ld(asBytes(xml), 3));
    REQUIRE(plain);
    CHECK(asText(*plain) == xml);
    CHECK_FALSE(text::seedOf8ld(Bytes{'M', '8', 'L'}));
}

TEST_CASE("a text line names the key, the language and the string", "[text][edit][lab]")
{
    Result<lab::EditRequest> line = lab::parseEditRequest("text=D1_MAIN@100@10 french Salut tout le monde");
    REQUIRE(line);
    CHECK(line->kind == lab::EditRequest::Kind::Text);
    CHECK(line->key == "D1_MAIN@100@10");
    CHECK(line->language == "french");
    CHECK(line->value.text == "Salut tout le monde");
    // a tag with spaces runs to the word that names a language
    line = lab::parseEditRequest("text=Minion General Speech@ignore@X ENGLISH  two spaces");
    REQUIRE(line);
    CHECK(line->key == "Minion General Speech@ignore@X");
    CHECK(line->language == "english");
    CHECK(line->value.text == " two spaces");
    line = lab::parseEditRequest("text=D1_MAIN@100@10 english");
    REQUIRE(line);
    CHECK(line->value.text.empty());
    CHECK_FALSE(lab::parseEditRequest("text=D1_MAIN@100@10 klingon x"));
    CHECK_FALSE(lab::parseEditRequest("text= english x"));
}

TEST_CASE("a session over a .8ld file sets a string, undoes it and replays its recipe", "[text][edit][lab][session]")
{
    const std::string xml = texts::workbook(texts::dictionaryRows());
    const Bytes original = texts::encrypt8ld(xml, 200);
    const std::filesystem::path scratch = scratchFolder("th_text_edit_8ld");
    const std::filesystem::path game = scratch / "game";
    const std::filesystem::path relative = "Language/D1_MAIN.8ld";
    std::filesystem::create_directories(game / "Language");
    REQUIRE(file::writeAll(game / relative, original));
    // the mod commands want an installation
    std::filesystem::create_directories(game / "Resources");
    std::filesystem::create_directories(game / "Maps");

    Result<lab::EditSession> session = lab::EditSession::open(original, relative);
    REQUIRE(session);
    Result<lab::EditRequest> request = lab::parseEditRequest("text=d1_main@100@10 french Salut");
    REQUIRE(request);
    Result<lab::SessionEdit> edit = session->apply(*request);
    REQUIRE(edit);
    CHECK(edit->label() == "text D1_MAIN@100@10 french");
    CHECK(edit->result.oldValue == "Ah");
    CHECK(edit->result.newValue == "Salut");
    REQUIRE(edit->fields.size() == 1);
    CHECK(edit->fields[0].find("column 6 (FRENCH), replaced") != std::string::npos);
    const Bytes edited = bytesOf(*session);
    REQUIRE(edited.size() == original.size() + 3);
    CHECK(asText(ByteSpan(edited).first(4)) == "M8LD");
    CHECK(edited[4] == 200);
    Result<std::vector<text::StringTable>> tables = text::readStringTables(edited, relative, game / relative);
    REQUIRE(tables);
    REQUIRE(tables->size() == 1);
    CHECK(tables->front().find("100", "10")->in(text::Language::French) == "Salut");
    CHECK(tables->front().find("100", "10")->in(text::Language::English) == "Ah, you made it");

    // refused: a field of a list, a key the table does not carry
    CHECK_FALSE(session->apply(lab::EditRequest{lab::EditLocator::walk("28/12"), "", lab::EditValue{"x"}}));
    Result<lab::EditRequest> other = lab::parseEditRequest("text=D2_MAIN@100@10 french x");
    REQUIRE(other);
    CHECK_FALSE(session->apply(*other));
    CHECK(session->edits().size() == 1);

    Result<lab::SessionEdit> undone = session->undo();
    REQUIRE(undone);
    CHECK(bytesOf(*session) == original);
    REQUIRE(session->redo());
    CHECK(bytesOf(*session) == edited);

    // the recipe carries the request as given and names the file below the root
    Result<json::Value> recipe = lab::recipeOf(*session);
    REQUIRE(recipe);
    CHECK(recipe->get("file").asString() == "Language/D1_MAIN.8ld");
    const json::Value& first = recipe->get("edits").asArray().at(0);
    CHECK(first.get("text").asString() == "d1_main@100@10");
    CHECK(first.get("language").asString() == "french");
    CHECK(first.get("value").asString() == "Salut");
    Result<lab::SavedMod> saved = lab::saveAsMod(*session, scratch / "mod", game);
    REQUIRE(saved);
    CHECK(saved->file == scratch / "mod" / relative);
    Result<Bytes> written = file::readAll(saved->file);
    REQUIRE(written);
    CHECK(*written == edited);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == edited);
    REQUIRE(replayed->edits().size() == 1);
    CHECK(replayed->edits()[0].label() == "text D1_MAIN@100@10 french");
}

TEST_CASE("every language cell of every string table is rewritten with its own text to the same bytes",
          "[text][edit][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // the raw texts, as a session reads them: the blocks of the packs and the
    // deciphered .8ld files
    std::vector<std::pair<std::string, std::string>> texts;
    for (const ContentFile& content : ContentRoot(root).scan()) {
        if (content.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(content.path);
        REQUIRE(pack);
        for (const u32 item : text::textItemsOf(file::toUtf8(content.path.filename()))) {
            if (const std::optional<text::StoredText> block = text::storedTextBlock(*pack, item)) {
                texts.emplace_back(file::toUtf8(content.path.filename()) + " " + std::to_string(item),
                                   std::string(asText(block->text)));
            }
        }
    }
    for (const char* folder : {"Language", "Language/Apps"}) {
        for (const auto& entry : std::filesystem::directory_iterator(root / folder)) {
            if (entry.path().extension() == ".8ld") {
                Result<Bytes> data = file::readAll(entry.path());
                REQUIRE(data);
                Result<Bytes> plain = text::decrypt8ld(*data);
                REQUIRE(plain);
                texts.emplace_back(file::toUtf8(entry.path().filename()), std::string(asText(*plain)));
            }
        }
    }
    CHECK(texts.size() == 165);

    const auto started = std::chrono::steady_clock::now();
    std::map<text::CellChange, size_t> changes;
    size_t rows = 0;
    size_t cells = 0;
    for (const auto& [name, xml] : texts) {
        INFO(name);
        Result<text::StringTable> table = text::parseStringTable(xml);
        REQUIRE(table);
        for (const text::StringRow& line : table->lines) {
            ++rows;
            for (size_t l = 0; l < text::kLanguageCount; ++l) {
                const std::optional<size_t> column = table->columnOf(static_cast<text::Language>(l));
                if (!column) {
                    continue;
                }
                ++cells;
                const std::string own(table->sheet.cell(line.sheetRow, *column));
                Result<text::CellRewrite> same = text::rewriteCell(xml, line.sheetRow, *column, own);
                REQUIRE(same);
                ++changes[same->change];
                if (same->change != text::CellChange::Plain) {
                    INFO(line.scene << "@" << line.id << " column " << *column);
                    CHECK(same->xml == xml);
                }
            }
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    UNSCOPED_INFO("rows " << rows << ", cells " << cells << ", replaced " << changes[text::CellChange::Replaced]
                          << ", unchanged " << changes[text::CellChange::Unchanged] << ", formatted or numeric "
                          << changes[text::CellChange::Plain] << ", in " << seconds << " s");
    // 3 673 rows with a key, five languages each: the plain String cells come
    // back as they were, the empty ones are left, and the formatted or numeric
    // ones are the cells an edit makes plain
    CHECK(rows == 3673);
    CHECK(cells == 18365);
    CHECK(changes[text::CellChange::Replaced] == 17838);
    CHECK(changes[text::CellChange::Unchanged] == 384);
    CHECK(changes[text::CellChange::Plain] == 143);
    CHECK(changes[text::CellChange::Inserted] == 0);
    CHECK(changes[text::CellChange::Written] == 0);
    CHECK(changes[text::CellChange::Removed] == 0);
    CHECK(changes[text::CellChange::Replaced] + changes[text::CellChange::Unchanged] +
              changes[text::CellChange::Plain] ==
          cells);
}

TEST_CASE("all 110 .8ld files of the installation decipher and encipher back to their bytes", "[text][edit][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t files = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".8ld") {
            continue;
        }
        INFO(file::toUtf8(entry.path()));
        Result<Bytes> data = file::readAll(entry.path());
        REQUIRE(data);
        Result<u8> seed = text::seedOf8ld(*data);
        Result<Bytes> plain = text::decrypt8ld(*data);
        REQUIRE(seed);
        REQUIRE(plain);
        CHECK(text::encrypt8ld(*plain, *seed) == *data);
        ++files;
    }
    CHECK(files == 110);
}

TEST_CASE("the first subtitle of the intro set in Language/D1_MAIN.8ld, read back, replayed and undone",
          "[text][edit][lab][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path relative = "Language/D1_MAIN.8ld";
    Result<Bytes> original = file::readAll(root / relative);
    REQUIRE(original);
    Result<lab::EditSession> session = lab::EditSession::open(*original, relative);
    REQUIRE(session);
    Result<lab::EditRequest> request =
        lab::parseEditRequest("text=D1_MAIN@603@10 english (TowerHeart) Well, well, well...");
    REQUIRE(request);
    Result<lab::SessionEdit> edit = session->apply(*request);
    REQUIRE(edit);
    CHECK(edit->subject == "D1_MAIN@603@10");
    CHECK(edit->result.oldValue.starts_with("Well, well, well it appears Melvin"));
    Result<std::vector<text::StringTable>> tables = text::readStringTables(session->bytes(), relative, root / relative);
    REQUIRE(tables);
    const text::LocalizationIndex index = text::LocalizationIndex::fromTables(*tables, text::Language::English);
    REQUIRE(index.find("D1_MAIN@603@10") != nullptr);
    CHECK(index.text("D1_MAIN@603@10") == "(TowerHeart) Well, well, well...");
    CHECK(index.find("D1_MAIN@603@10")->actor == "GNARL");
    CHECK(index.find("D1_MAIN@603@10")->in(text::Language::French).starts_with("Eh bien"));
    CHECK(index.lineCount() == 199);

    const std::filesystem::path scratch = scratchFolder("th_text_edit_d1");
    Result<lab::SavedMod> saved = lab::saveAsMod(*session, scratch, root);
    REQUIRE(saved);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, root);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(*session));
    REQUIRE(session->undo());
    CHECK(bytesOf(*session) == *original);
}

TEST_CASE("a tower message set in System.psp item 83, its size recomputed, read back and replayed",
          "[text][edit][lab][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path relative = "Resources/System.psp";
    Result<Bytes> original = file::readAll(root / relative);
    REQUIRE(original);
    Result<lab::EditSession> session = lab::EditSession::open(*original, relative);
    REQUIRE(session);
    Result<lab::EditRequest> request = lab::parseEditRequest("text=Tower_GeneralMessages@1400@10 english A");
    REQUIRE(request);
    Result<lab::SessionEdit> edit = session->apply(*request);
    REQUIRE(edit);
    CHECK(edit->result.oldValue == "Your Minions are getting restless.");
    REQUIRE(edit->fields.size() == 1);
    CHECK(edit->fields[0].starts_with("item 83 (Tower_GeneralMessages)"));
    // the block shrank by 33 bytes, and so did its size field and the pack
    REQUIRE(edit->result.recomputed.size() == 1);
    CHECK(edit->result.recomputed[0].starts_with("83/11 "));
    CHECK(edit->result.newSize + 33 == edit->result.oldSize);
    Result<std::vector<text::StringTable>> tables = text::readStringTables(session->bytes(), relative, root / relative);
    REQUIRE(tables);
    REQUIRE(tables->size() == 6);
    const text::LocalizationIndex index = text::LocalizationIndex::fromTables(*tables, text::Language::English);
    CHECK(index.text("Tower_GeneralMessages@1400@10") == "A");
    CHECK(index.text("Tower_GeneralMessages@1400@20") == "There\xE2\x80\x99s work to be done, Master.");
    // the pack opens again with its payload size, and the other tables read as installed
    Result<container::Pack> pack = container::Pack::fromMemory(bytesOf(*session));
    REQUIRE(pack);
    CHECK(pack->header().payloadSize + 192 == session->bytes().size());

    const std::filesystem::path scratch = scratchFolder("th_text_edit_83");
    Result<lab::SavedMod> saved = lab::saveAsMod(*session, scratch, root);
    REQUIRE(saved);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, root);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(*session));
    // the change back gives the pack back: the cell is a plain one
    Result<lab::EditRequest> back =
        lab::parseEditRequest("text=Tower_GeneralMessages@1400@10 english Your Minions are getting restless.");
    REQUIRE(back);
    REQUIRE(session->apply(*back));
    CHECK(bytesOf(*session) == *original);
}
