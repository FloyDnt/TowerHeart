// The data tables of System.psp edited field by field: a walk into a record of
// a list of records by its id, the schema of the items 60 to 91, the grids of
// the System tables document and the gate of the buyables. The synthetic cases
// build a system pack of two items whose lists follow the rule of the game's
// writer; the [game] cases read the installed System.psp.

#include "cell_text.hpp"
#include "edit_builders.hpp"
#include "geometry_builders.hpp"
#include "system_tables.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/schema.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

/// A buyable of the tower: (191,0,70,0) {1 id, 2 name, 40 the key of its menu
/// entry, 44 cost}.
Bytes buyable(i32 id, const std::string& name, i32 cost)
{
    RuleList key;
    key.add(20, nulString("SYSTEM_RPK@BUYABLE_MENU_NAME@" + name));
    RuleList fields;
    fields.add(1, i32Bytes(id));
    fields.add(2, nulString(name));
    fields.addList(40, key);
    fields.add(44, i32Bytes(cost));
    return recordOf({191, 0, 70, 0}, fields);
}

/// A system pack of two items: 60 the minion settings {35 a morale level, 44
/// max morale points}, 70 the campaign {92 three buyables behind their next
/// id, 93 a record of a class no schema knows}.
Bytes systemPack()
{
    RuleList level;
    level.add(20, i32Bytes(10)).add(21, Bytes{10}).add(22, Bytes{20}).add(23, i32Bytes(1));
    RuleList minions;
    minions.addList(35, level).add(44, i32Bytes(400));
    RuleList records;
    records.add(0, buyable(2, "Banner A", 10)).add(1, buyable(7, "Banner B", 500)).add(2, buyable(9, "Block", 1500));
    RuleList buyables;
    buyables.add(10, i32Bytes(10)).addList(1, records);
    RuleList strangeFields;
    strangeFields.add(1, i32Bytes(1));
    RuleList strangeRecords;
    strangeRecords.add(0, recordOf({250, 0, 99, 0}, strangeFields));
    RuleList strange;
    strange.addList(1, strangeRecords);
    RuleList campaign;
    campaign.addList(92, buyables).addList(93, strange);
    RuleList top;
    top.add(19, i32Bytes(1)).add(22, nulString("System")).addList(60, minions).addList(70, campaign);
    return packBytes(top, "System");
}

lab::EditableFile openPack(const Bytes& data)
{
    Result<lab::EditableFile> file = lab::openEditable(data, "psp");
    REQUIRE(file);
    return std::move(*file);
}

lab::WalkField walked(const lab::EditableFile& file, std::string_view path)
{
    Result<lab::WalkField> place = lab::placeOnWalk(file, path);
    INFO(path << ": " << (place ? std::string() : place.error().message));
    REQUIRE(place);
    return std::move(*place);
}

/// The value the field a walk names holds, as the edit reads it.
std::string valueAt(const Bytes& data, std::string_view path)
{
    const lab::EditableFile file = openPack(data);
    const lab::WalkField field = walked(file, path);
    Result<Bytes> stored = lab::fieldBytes(file, field.place);
    REQUIRE(stored);
    Result<std::string> text = lab::valueText(lab::codecOf(*field.place.schema, *field.place.field), *stored);
    REQUIRE(text);
    return *text;
}

std::string refusal(const Bytes& data, std::string_view path)
{
    Result<lab::WalkField> place = lab::placeOnWalk(openPack(data), path);
    REQUIRE_FALSE(place);
    return place.error().message;
}

lab::EditRequest walkRequest(std::string path, std::string value)
{
    return app::cellRequest(path, std::move(value));
}

} // namespace

TEST_CASE("a walk names a record of a list of records by its id, past its four class bytes", "[lab][edit][walk]")
{
    const Bytes original = systemPack();
    const lab::EditableFile file = openPack(original);
    const lab::WalkField cost = walked(file, "70/92/#7/44");
    CHECK(cost.path == "70/92/#7/44");
    CHECK(cost.names == "buyables/#7/cost");
    CHECK(cost.fieldName == "cost");
    CHECK(cost.subject == "Banner B");
    CHECK(cost.place.inRecord);
    CHECK(cost.place.flag == std::array<u8, 4>{191, 0, 70, 0});
    CHECK(cost.place.schema->name == "towerBuyable");
    // the schema names the same field by its names
    CHECK(walked(file, "buyables/#7/cost").path == "70/92/#7/44");
    // the list of records itself takes the step as well as the block around it
    CHECK(walked(file, "70/92/1/#7/44").path == "70/92/1/#7/44");
    CHECK(valueAt(original, "70/92/#9/44") == "1500");

    Result<lab::FieldEdit> edit = lab::setField(file, cost.place, lab::EditValue{"1234"});
    REQUIRE(edit);
    CHECK(edit->oldValue == "500");
    CHECK(edit->newValue == "1234");
    CHECK(edit->file.size() == original.size());
    CHECK(valueAt(edit->file, "70/92/#7/44") == "1234");
    CHECK(valueAt(edit->file, "70/92/#2/44") == "10");
    CHECK(valueAt(edit->file, "70/92/#9/44") == "1500");
    // four bytes of the one field changed, nothing else
    size_t differing = 0;
    for (size_t i = 0; i < original.size(); ++i) {
        differing += original[i] != edit->file[i] ? 1 : 0;
    }
    CHECK(differing == 2); // 500 -> 1234: 0x01F4 -> 0x04D2
}

TEST_CASE("a walk refuses an id no record carries, a list of no records and a class the schema does not know",
          "[lab][edit][walk]")
{
    const Bytes original = systemPack();
    CHECK(refusal(original, "70/92/#8/44")
              .find("no record of 70/92 carries the id 8: 3 of its 3 records carry one, "
                    "2 to 9") != std::string::npos);
    CHECK(refusal(original, "60/#7/44").find("60 is no list of records") != std::string::npos);
    CHECK(refusal(original, "70/93/#1/1").find("which the schema does not know") != std::string::npos);
    CHECK(refusal(original, "70/92/#7").find("names a record, not a field of it") != std::string::npos);
    CHECK(refusal(original, "70/92/#seven/44").find("names no record") != std::string::npos);
    CHECK(refusal(original, "70/92/#'Banner C'/44").find("no record of 70/92 carries the name Banner C") !=
          std::string::npos);
    CHECK(refusal(original, "70/92/#7/45").find("the record holds no field 45") != std::string::npos);
    CHECK(refusal(original, "70/92/#7/46").find("46:int32") != std::string::npos);
    CHECK(refusal(original, "70/92/#'Banner B/44").find("does not close") != std::string::npos);
}

TEST_CASE("a walk names a record by its name, a reference block by its key and an unnamed field by its type",
          "[lab][edit][walk]")
{
    const Bytes original = systemPack();
    const lab::EditableFile file = openPack(original);
    CHECK(walked(file, "70/92/#'Banner B'/44").subject == "Banner B");
    CHECK(valueAt(original, "70/92/#\"Banner B\"/44") == "500");
    // the key of the menu entry: the reference block is reached through
    const lab::WalkField key = walked(file, "70/92/#7/40");
    CHECK(key.path == "70/92/#7/40/20");
    CHECK(key.fieldName == "nameKey");
    CHECK(key.names == "buyables/#7/nameKey");
    CHECK(walked(file, "70/92/#7/40/20").path == "70/92/#7/40/20");
    CHECK(valueAt(original, "70/92/#7/40") == "SYSTEM_RPK@BUYABLE_MENU_NAME@Banner B");
    // a field the schema does not name is typed by the walk
    const lab::WalkField raw = walked(file, "70/92/#7/44:int32");
    CHECK(raw.place.field->name == "cost"); // the schema types it int32 as well
    CHECK(lab::placeOnWalk(file, "70/92/#7/44:float32").error().message.find("types 44 int32") != std::string::npos);
    const lab::WalkField typed = walked(file, "70/93/1/0/1:int32");
    CHECK(typed.path == "70/93/1/0/1:int32");
    CHECK(typed.names == "70/93/1/0/1:int32");
    CHECK(typed.place.field->type == lab::FieldType::Int32);
    // a field of a block the schema names by a class of its own
    const lab::WalkField points = walked(file, "60/35/20");
    CHECK(points.place.schema->name == "moraleLevel");
    CHECK(points.fieldName == "requiredPoints");
    CHECK(points.names == "requiredPoints");
    CHECK(points.subject == "moraleLevel1");
    CHECK(walked(file, "60/44").subject == "minionSettings");
}

TEST_CASE("a longer name of a record moves the records behind it, and the walk still finds them by id",
          "[lab][edit][walk][session]")
{
    const Bytes original = systemPack();
    lab::EditSession session = sessionOf(original, "Resources/System.psp");
    Result<lab::SessionEdit> renamed =
        session.apply(walkRequest("70/92/#2/2", "Banner A, the first banner of the tower"));
    REQUIRE(renamed);
    CHECK(renamed->label() == "name of Banner A");
    // 31 bytes of name, and the entries of a list whose offsets passed 255 go to the i32 pairs
    CHECK(renamed->result.newSize >= original.size() + 31);
    Result<lab::SessionEdit> cost = session.apply(walkRequest("70/92/#9/44", "1234"));
    REQUIRE(cost);
    CHECK(cost->label() == "cost of Block");
    CHECK(cost->request.locator.path == "70/92/#9/44");
    CHECK(cost->result.oldValue == "1500");
    CHECK(valueAt(bytesOf(session), "70/92/#7/44") == "500");
    CHECK(valueAt(bytesOf(session), "70/92/#9/44") == "1234");
    CHECK(valueAt(bytesOf(session), "70/92/#2/2") == "Banner A, the first banner of the tower");
    // the walk resolves on the bytes of the session, wherever the record went
    Result<lab::SessionEdit> undone = session.undo();
    REQUIRE(undone);
    CHECK(undone->label() == "cost of Block");
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == original);
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    CHECK(valueAt(bytesOf(session), "70/92/#9/44") == "1234");
}

TEST_CASE("an edit line keeps a quoted record name as one word, and a recipe replays walks into records",
          "[lab][edit][walk][cli]")
{
    Result<lab::EditRequest> line = lab::parseEditRequest("walk=70/52/42/#'SlaveCamp - Halfling'/40 domain_01 x.omp");
    REQUIRE(line);
    CHECK(line->locator.path == "70/52/42/#'SlaveCamp - Halfling'/40");
    CHECK(line->value.text == "domain_01 x.omp");
    Result<lab::EditRequest> name = lab::parseEditRequest("walk=70/92/#\"Banner B\"/44 77");
    REQUIRE(name);
    CHECK(name->locator.path == "70/92/#\"Banner B\"/44");
    // what thcli mod recipe does with --set lines and --batch
    const Bytes original = systemPack();
    lab::EditSession session = sessionOf(original, "Resources/System.psp");
    std::vector<lab::EditRequest> requests;
    for (const char* text : {"walk=70/92/#2/44 1234", "walk=70/92/#7/44 1234", "walk=buyables/#9/cost 1234"}) {
        Result<lab::EditRequest> parsed = lab::parseEditRequest(text);
        REQUIRE(parsed);
        requests.push_back(std::move(*parsed));
    }
    Result<lab::SessionEdit> batch = session.applyBatch("all prices", requests);
    REQUIRE(batch);
    CHECK(batch->parts[2].request.locator.path == "70/92/#9/44");
    const std::filesystem::path scratch = scratchFolder("th_tables_recipe");
    const std::filesystem::path game = gameWith(scratch / "game", "Resources/System.psp", original);
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", game);
    REQUIRE(saved);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
    for (const char* path : {"70/92/#2/44", "70/92/#7/44", "70/92/#9/44"}) {
        CHECK(valueAt(bytesOf(*replayed), path) == "1234");
    }
}

TEST_CASE("a cell shows a path with its backslashes and every string comes back from the editor", "[app][tables]")
{
    CHECK(app::shownCellText(R"(domain_01\Main Domain\HalflingMain.omp)") ==
          R"(domain_01\Main Domain\HalflingMain.omp)");
    CHECK(app::shownCellText("mpMaps\\2P_PartyCrashers.omp\r\nmpMaps\\new") ==
          R"(mpMaps\2P_PartyCrashers.omp\r\nmpMaps\\new)");
    for (const char* text : {"plain", "a\nb", R"(a\nb)", R"(a\\b)", R"(end\)", "a\\\nb", R"(c:\r\x)", "\r\n\\", ""}) {
        INFO(text);
        CHECK(app::typedCellText(app::shownCellText(text)) == text);
    }
    CHECK(app::typedCellText(R"(a\qb)") == R"(a\qb)"); // a backslash before anything else is itself
}

TEST_CASE("a colour reads as #RRGGBB or #AARRGGBB, red the first byte, and writes back", "[lab][edit]")
{
    const lab::FieldCodec codec{lab::FieldType::Color};
    const Bytes plain{0xFF, 0x37, 0x37, 0x00};
    const Bytes alpha{0x1E, 0x1E, 0x22, 0xFF};
    CHECK(lab::valueText(codec, plain).value() == "#FF3737");
    CHECK(lab::valueText(codec, alpha).value() == "#FF1E1E22");
    CHECK(lab::valueText(codec, Bytes{1, 2, 3}).value() == "#010203");
    CHECK(lab::encodeValue(codec, plain, lab::EditValue{"#FF3737"}).value() == plain);
    CHECK(lab::encodeValue(codec, plain, lab::EditValue{"#00ff00"}).value() == Bytes{0, 0xFF, 0, 0});
    CHECK(lab::encodeValue(codec, plain, lab::EditValue{"#FF1E1E22"}).value() == alpha);
    // #RRGGBB keeps the alpha the field holds; #AARRGGBB sets it, to 0 as well
    CHECK(lab::encodeValue(codec, alpha, lab::EditValue{"#102030"}).value() == Bytes{0x10, 0x20, 0x30, 0xFF});
    CHECK(lab::encodeValue(codec, alpha, lab::EditValue{"#00102030"}).value() == Bytes{0x10, 0x20, 0x30, 0x00});
    // the bytes as hex, the form before the colour had one of its own
    CHECK(lab::encodeValue(codec, plain, lab::EditValue{"0080ff00"}).value() == Bytes{0, 0x80, 0xFF, 0});
    CHECK_FALSE(lab::encodeValue(codec, Bytes{1, 2, 3}, lab::EditValue{"#FF010203"}));
    CHECK_FALSE(lab::encodeValue(codec, plain, lab::EditValue{"#FF37"}));
}

TEST_CASE("the System tables of a pack: the rows of an item, the grid of its records, the request of a cell",
          "[app][tables]")
{
    Result<std::vector<app::SystemTable>> tables = app::readSystemTables(systemPack());
    REQUIRE(tables);
    REQUIRE(tables->size() == 4); // 60, 70, the buyables and the list of 70/93 behind it
    const app::SystemTable* minions = app::findSystemTable(*tables, "60");
    REQUIRE(minions != nullptr);
    CHECK(minions->name == "minionSettings");
    CHECK(minions->count == 2);
    REQUIRE(minions->rows.size() == 6); // the level, its four fields, 44
    CHECK(minions->rows[0].block);
    CHECK(minions->rows[1].path == "60/35/20");
    CHECK(minions->rows[1].name == "requiredPoints");
    CHECK(minions->rows[1].depth == 1);
    CHECK(minions->rows[1].walk == "60/35/20");
    CHECK(minions->rows[5].value == "400");
    const app::SystemTable* buyables = app::findSystemTable(*tables, "BUYABLES");
    REQUIRE(buyables != nullptr);
    CHECK(buyables->path == "70/92");
    CHECK(buyables->className == "towerBuyable");
    REQUIRE(buyables->recordRows.size() == 3);
    const auto column = [&](std::string_view path) {
        const auto found = std::find_if(buyables->columns.begin(), buyables->columns.end(),
                                        [path](const app::RecordColumn& c) { return c.path == path; });
        REQUIRE(found != buyables->columns.end());
        return static_cast<size_t>(found - buyables->columns.begin());
    };
    const app::RecordRow& banner = buyables->recordRows[1];
    CHECK(banner.key == "#7");
    CHECK(banner.cells[column("44")].value == "500");
    CHECK(banner.cells[column("44")].walk == "70/92/#7/44");
    CHECK(banner.cells[column("1")].walk.empty());
    CHECK(banner.cells[column("2")].walk.empty());
    CHECK(banner.cells[column("40")].walk == "70/92/#7/40/20");
    CHECK(banner.cells[column("42")].value.empty()); // a chunk the record does not carry
    // the item 70 lists the table of its buyables in its row
    const app::SystemTable* campaign = app::findSystemTable(*tables, "70");
    REQUIRE(campaign != nullptr);
    CHECK(campaign->rows[0].table == "70/92");
    const lab::EditRequest request = app::cellRequest(banner.cells[column("44")].walk, "1234");
    CHECK(request.locator.text() == "walk=70/92/#7/44");
    lab::EditSession session = sessionOf(systemPack(), "Resources/System.psp");
    REQUIRE(session.apply(request));
    CHECK(app::holdsEditUnder(session, "70/92"));
    CHECK_FALSE(app::holdsEditUnder(session, "60"));
}

namespace {

/// The installed System.psp, read whole.
Bytes installedSystemPack()
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<Bytes> bytes = file::readAll(root / "Resources/System.psp");
    REQUIRE(bytes);
    return std::move(*bytes);
}

const app::SystemTable& tableOf(const std::vector<app::SystemTable>& tables, std::string_view wanted)
{
    const app::SystemTable* table = app::findSystemTable(tables, wanted);
    INFO(wanted);
    REQUIRE(table != nullptr);
    return *table;
}

/// The column of a grid by the path of its field.
size_t columnOf(const app::SystemTable& table, std::string_view path)
{
    const auto found = std::find_if(table.columns.begin(), table.columns.end(),
                                    [path](const app::RecordColumn& column) { return column.path == path; });
    REQUIRE(found != table.columns.end());
    return static_cast<size_t>(found - table.columns.begin());
}

/// A cell of the document walks to the bytes it shows: the walk resolves on
/// the file, the value read there is the one shown, and it writes back to
/// the same bytes.
void checkCell(const lab::EditableFile& file, const std::string& walk, const std::string& shown)
{
    INFO(walk);
    Result<lab::WalkField> place = lab::placeOnWalk(file, walk);
    REQUIRE(place);
    Result<Bytes> stored = lab::fieldBytes(file, place->place);
    REQUIRE(stored);
    const lab::FieldCodec codec = lab::codecOf(*place->place.schema, *place->place.field);
    Result<std::string> text = lab::valueText(codec, *stored);
    REQUIRE(text);
    CHECK(*text == shown);
    Result<Bytes> back = lab::encodeValue(codec, *stored, lab::EditValue{*text});
    REQUIRE(back);
    CHECK(*back == *stored);
}

/// The bytes of every field the schema names in the system tables and the
/// classes nested in them, read by its type and written back.
struct SchemaCensus
{
    ByteSpan file;
    std::set<std::string> classes;
    size_t values = 0;
    size_t lists = 0;

    void read(const lab::ClassSchema& schema, const lab::FieldEntry& field, const container::Entry& entry)
    {
        classes.insert(std::string(schema.name));
        const lab::FieldCodec codec = lab::codecOf(schema, field);
        const ByteSpan stored = file.subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
        Result<std::string> text = lab::valueText(codec, stored);
        if (!text && text.error().message.find("set one of its fields") != std::string::npos) {
            ++lists; // a list: its fields are visited themselves
            return;
        }
        INFO(schema.name << " " << field.path << " " << field.name);
        REQUIRE(text);
        Result<Bytes> back = lab::encodeValue(codec, stored, lab::EditValue{*text});
        REQUIRE(back);
        CHECK(back->size() == stored.size());
        CHECK(std::equal(back->begin(), back->end(), stored.begin()));
        ++values;
    }
};

} // namespace

TEST_CASE("every field the schema names in the system tables reads with its type on the installed file",
          "[lab][tables][game]")
{
    const Bytes data = installedSystemPack();
    Result<container::Pack> pack = container::Pack::fromMemory(data);
    REQUIRE(pack);
    SchemaCensus census{pack->bytes()};
    lab::visitFields(pack->bytes(), *lab::classSchema("systemTables"), pack->topList(),
                     [&](const lab::ClassSchema& schema, const lab::FieldEntry& field, const container::Entry& entry) {
                         census.read(schema, field, entry);
                     });
    for (const char* name : {"systemTables", "moraleLevel", "detailPreset", "cameraShake", "campaignDomain",
                             "cameraBlock", "lightingBlock", "subMap", "corruptionTitle", "dungeonEnemyType",
                             "targetPrioritySet", "storyInt", "storyBool"}) {
        CHECK(census.classes.count(name) == 1);
    }
    WARN("system tables: " << census.values << " values of " << census.classes.size()
                           << " classes read and written back, " << census.lists << " lists");
    CHECK(census.values > 1000);
}

TEST_CASE("a walk of the installed file names the field it resolves by the name the schema gives it",
          "[lab][tables][game]")
{
    const Bytes data = installedSystemPack();
    const lab::EditableFile file = openPack(data);
    // a field the schema names by a path with a star, by a class nested at
    // several places, a reference block, a field of a record of a list
    CHECK(walked(file, "66/41").names == "scalar");
    CHECK(walked(file, "60/37/20").names == "requiredPoints");
    CHECK(walked(file, "70/92/#7/40").names == "buyables/#7/nameKey");
    CHECK(walked(file, "70/92/#7/44").names == "buyables/#7/cost");
    CHECK(walked(file, "60/44").names == "maxMoralePoints");
    CHECK(walked(file, "80/38/45").names == "red");
    // a field the walk types itself keeps its ids and its type
    CHECK(walked(file, "70/48:int32").names == "70/48:int32");
}

TEST_CASE("the System tables of the installed file: the tables, and every cell walks to its own bytes and back",
          "[app][tables][game]")
{
    const Bytes data = installedSystemPack();
    Result<std::vector<app::SystemTable>> tables = app::readSystemTables(data);
    REQUIRE(tables);
    CHECK(tableOf(*tables, "buyables").count == 45);
    CHECK(tableOf(*tables, "corruptionTitles").count == 35);
    CHECK(tableOf(*tables, "dungeonEnemyTypes").count == 34);
    CHECK(tableOf(*tables, "debugCommands").count == 62);
    CHECK(tableOf(*tables, "71/45").count == 7);
    CHECK(tableOf(*tables, "objectTargetPriorities").count == 34);
    CHECK(tableOf(*tables, "70/52/42").count == 6);
    CHECK(tableOf(*tables, "storyVariables").count == 12);
    CHECK(tableOf(*tables, "questFile").count == 82);
    const app::SystemTable& buyables = tableOf(*tables, "70/92");
    CHECK(buyables.recordRows[6].key == "#7");
    CHECK(buyables.recordRows[6].cells[columnOf(buyables, "44")].walk == "70/92/#7/44");
    CHECK(buyables.recordRows[6].cells[columnOf(buyables, "42")].value.find("chunk, ") == 0);
    const lab::EditableFile file = openPack(data);
    size_t cells = 0;
    for (const app::SystemTable& table : *tables) {
        for (const app::TableRow& row : table.rows) {
            if (!row.walk.empty()) {
                checkCell(file, row.walk, row.value);
                ++cells;
            }
        }
        for (const app::RecordRow& row : table.recordRows) {
            for (const app::RecordCell& cell : row.cells) {
                if (!cell.walk.empty()) {
                    checkCell(file, cell.walk, cell.value);
                    ++cells;
                }
            }
        }
    }
    WARN("System tables: " << tables->size() << " tables, " << cells << " editable cells walked to their bytes");
    CHECK(cells > 1000);
}

namespace {

/// The spans of the fields the requests set, in the file before them.
std::vector<Span> fieldSpans(const Bytes& data, const std::vector<lab::EditRequest>& requests)
{
    std::vector<Span> out;
    const lab::EditableFile file = openPack(data);
    for (const lab::EditRequest& request : requests) {
        Result<std::vector<container::ChainStep>> chain = lab::chainOf(file, walked(file, request.locator.path).place);
        REQUIRE(chain);
        out.push_back(chain->back().list.entries[chain->back().entry].data);
    }
    return out;
}

/// How many bytes differ, every one of them inside one of the spans.
size_t differingInside(const Bytes& before, const Bytes& after, const std::vector<Span>& spans)
{
    REQUIRE(before.size() == after.size());
    size_t differing = 0;
    for (size_t i = 0; i < before.size(); ++i) {
        if (before[i] != after[i]) {
            ++differing;
            CHECK(std::any_of(spans.begin(), spans.end(), [i](Span span) { return i >= span.offset && i < span.end; }));
        }
    }
    return differing;
}

} // namespace

TEST_CASE("the cost of every buyable set to 1234 as one batch, replayed from the recipe, every other byte kept",
          "[lab][tables][batch][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Bytes original = installedSystemPack();
    Result<std::vector<app::SystemTable>> tables = app::readSystemTables(original);
    REQUIRE(tables);
    const app::SystemTable& buyables = tableOf(*tables, "buyables");
    const size_t cost = columnOf(buyables, "44");
    std::vector<lab::EditRequest> requests;
    for (const app::RecordRow& row : buyables.recordRows) {
        if (!row.cells[cost].walk.empty()) {
            requests.push_back(app::cellRequest(row.cells[cost].walk, "1234"));
        }
    }
    REQUIRE(requests.size() == 44); // the broken starting banner carries no cost
    lab::EditSession session = sessionOf(original, "Resources/System.psp");
    Result<lab::SessionEdit> batch = session.applyBatch("all prices", requests);
    REQUIRE(batch);
    CHECK(batch->parts[0].label() == "cost of Banner 02 R 01");
    const Bytes edited = bytesOf(session);
    CHECK(differingInside(original, edited, fieldSpans(original, requests)) > 0);
    Result<std::vector<app::SystemTable>> after = app::readSystemTables(edited);
    REQUIRE(after);
    for (const app::RecordRow& row : tableOf(*after, "buyables").recordRows) {
        CHECK((row.cells[cost].walk.empty() || row.cells[cost].value == "1234"));
    }
    const std::filesystem::path scratch = scratchFolder("th_tables_gate");
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", root);
    REQUIRE(saved);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, root);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == edited);
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == original);
}
