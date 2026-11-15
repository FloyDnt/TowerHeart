// The format research bench: statistics over a record class, record diffs,
// hex dumps with field marks and value search. The [game] cases hold the
// numbers the format notes were written from; the [.sweep] one takes the
// census of a field over every class of a kind.

#include "mini_pack.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/job_system.hpp>
#include <th/core/strings.hpp>
#include <th/lab/address.hpp>
#include <th/lab/diff.hpp>
#include <th/lab/find.hpp>
#include <th/lab/hex.hpp>
#include <th/lab/hex_layout.hpp>
#include <th/lab/report.hpp>
#include <th/lab/request.hpp>
#include <th/lab/schema.hpp>
#include <th/lab/stats.hpp>
#include <th/lab/values.hpp>
#include <th/map/map.hpp>
#include <th/project/catalog.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

constexpr std::array<u8, 4> kTestClass{7, 0, 65, 0};

/// A record as the files spell it: four class bytes and a list.
Bytes makeRecord(const std::array<u8, 4>& flag, const ListBuilder& list)
{
    ByteWriter writer;
    for (u8 byte : flag) {
        writer.u8v(byte);
    }
    writer.bytes(list.build());
    return writer.take();
}

Bytes floatBytes(f32 value)
{
    ByteWriter writer;
    writer.f32v(value);
    return writer.take();
}

/// One catalog for every [game] case of this file: building it costs seconds
/// and no case changes it.
const project::Catalog* gameCatalog()
{
    static std::optional<project::Catalog> catalog;
    static bool attempted = false;
    if (!attempted) {
        attempted = true;
        const std::filesystem::path root = gameRoot();
        if (!root.empty()) {
            Result<project::Catalog> built = project::Catalog::build(ContentRoot(root));
            if (built) {
                catalog = std::move(*built);
            }
        }
    }
    return catalog ? &*catalog : nullptr;
}

const lab::FieldStats* fieldOf(const lab::ClassStats& stats, u32 id)
{
    for (const lab::FieldStats& field : stats.fields) {
        if (field.id == id) {
            return &field;
        }
    }
    return nullptr;
}

/// The whole range of a buffer.
Span whole(const Bytes& data)
{
    return Span{0, data.size()};
}

} // namespace

TEST_CASE("a class survey counts presence, sizes, kinds and the frequent values", "[lab]")
{
    const Bytes a = makeRecord(kTestClass, ListBuilder()
                                               .add(20, "[NS]MAT\\0")
                                               .add(21, "Alpha")
                                               .add(30, ByteSpan(floatBytes(1.0f)))
                                               .add(40, ByteSpan(Bytes{0x00}))
                                               .addList(50, ListBuilder().add(20, "slot").add(21, "name")));
    const Bytes b = makeRecord(kTestClass, ListBuilder()
                                               .add(20, "[NS]MAT\\1")
                                               .add(21, "Beta")
                                               .add(30, ByteSpan(floatBytes(2.0f)))
                                               .add(40, ByteSpan(Bytes{0x01})));
    const Bytes c = makeRecord(kTestClass, ListBuilder()
                                               .add(20, "[NS]MAT\\2")
                                               .add(21, "Alpha")
                                               .add(30, ByteSpan(floatBytes(1.0f)))
                                               .add(40, ByteSpan(Bytes{0x06})));
    const Bytes d =
        makeRecord(kTestClass, ListBuilder().add(20, "[NS]MAT\\3").add(21, "Delta").add(40, ByteSpan(Bytes{0x7f})));

    lab::StatsCollector collector;
    collector.noteFile();
    for (const Bytes* record : {&a, &b, &c, &d}) {
        collector.addRecord(*record, whole(*record));
    }
    const lab::ClassStats stats = collector.build();

    CHECK(stats.flagText == "(7,0,65,0)");
    CHECK(stats.records == 4);
    CHECK(stats.surveyed == 4);
    CHECK(stats.files == 1);

    const lab::FieldStats* chunk = fieldOf(stats, 20);
    REQUIRE(chunk != nullptr);
    CHECK(chunk->present == 4);
    CHECK(chunk->share == Approx(1.0));
    CHECK(chunk->strings == 4);

    const lab::FieldStats* name = fieldOf(stats, 21);
    REQUIRE(name != nullptr);
    REQUIRE_FALSE(name->topStrings.empty());
    CHECK(name->topStrings.front().first == "Alpha");
    CHECK(name->topStrings.front().second == 2);

    const lab::FieldStats* number = fieldOf(stats, 30);
    REQUIRE(number != nullptr);
    CHECK(number->present == 3);
    CHECK(number->share == Approx(0.75));
    CHECK(number->minSize == 4);
    CHECK(number->maxSize == 4);
    CHECK(number->words == 3);
    CHECK(number->plausibleF32 == 3);
    CHECK(number->minF32 == Approx(1.0f));
    CHECK(number->maxF32 == Approx(2.0f));
    REQUIRE_FALSE(number->topF32.empty());
    CHECK(number->topF32.front().first == Approx(1.0f));
    CHECK(number->topF32.front().second == 2);
    REQUIRE_FALSE(number->kinds.empty());
    CHECK(number->kinds.front().first == container::NodeKind::Int32);
    CHECK(number->kinds.front().second == 3);

    const lab::FieldStats* flags = fieldOf(stats, 40);
    REQUIRE(flags != nullptr);
    CHECK(flags->present == 4);
    CHECK(flags->bytes == 4);
    CHECK(flags->distinctBytes == 4);
    REQUIRE(flags->byteValues.size() == 4);
    std::set<u8> values;
    for (const auto& [value, count] : flags->byteValues) {
        values.insert(value);
        CHECK(count == 1);
    }
    CHECK(values == std::set<u8>{0x00, 0x01, 0x06, 0x7f});

    const lab::FieldStats* nested = fieldOf(stats, 50);
    REQUIRE(nested != nullptr);
    CHECK(nested->present == 1);
    CHECK(nested->lists == 1);
    CHECK(nested->minElements == 2);
    CHECK(nested->maxElements == 2);
}

TEST_CASE("a field path surveys the list nested in a field instead of the record", "[lab]")
{
    const Bytes a = makeRecord(
        kTestClass, ListBuilder().add(20, "one").addList(1, ListBuilder().add(16, ByteSpan(floatBytes(3.0f)))));
    const Bytes b = makeRecord(
        kTestClass, ListBuilder().add(20, "two").addList(1, ListBuilder().add(16, ByteSpan(floatBytes(4.0f)))));

    lab::StatsCollector collector(std::vector<u32>{1});
    collector.addRecord(a, whole(a));
    collector.addRecord(b, whole(b));
    const lab::ClassStats stats = collector.build();

    CHECK(stats.records == 2);
    CHECK(stats.surveyed == 2);
    CHECK(fieldOf(stats, 20) == nullptr);
    const lab::FieldStats* box = fieldOf(stats, 16);
    REQUIRE(box != nullptr);
    CHECK(box->present == 2);
    CHECK(box->minF32 == Approx(3.0f));
    CHECK(box->maxF32 == Approx(4.0f));
}

TEST_CASE("a record diff names the first byte that differs", "[lab]")
{
    const Bytes a = makeRecord(
        kTestClass,
        ListBuilder().add(20, "Alpha").add(30, ByteSpan(Bytes{1, 2, 3, 4, 5, 6, 7, 8})).add(31, ByteSpan(Bytes{9})));
    const Bytes b = makeRecord(
        kTestClass,
        ListBuilder().add(20, "Alpha").add(30, ByteSpan(Bytes{1, 2, 77, 4, 5, 6, 7, 8})).add(32, ByteSpan(Bytes{9})));

    Result<lab::RecordDiff> diff =
        lab::recordDiff(lab::RecordView{a, whole(a), "A"}, lab::RecordView{b, whole(b), "B"});
    REQUIRE(diff);
    CHECK_FALSE(diff->flagsDiffer);
    CHECK(diff->same == 1);
    CHECK(diff->different == 1);
    CHECK(diff->onlyA == 1);
    CHECK(diff->onlyB == 1);
    REQUIRE(diff->fields.size() == 4);

    std::map<u32, lab::FieldDiff> byId;
    for (const lab::FieldDiff& field : diff->fields) {
        byId[field.id] = field;
    }
    CHECK(byId[20].state == lab::DiffState::Same);
    CHECK(byId[30].state == lab::DiffState::Different);
    CHECK(byId[30].firstDifference == 2);
    CHECK_FALSE(byId[30].sizeDiffers);
    CHECK(byId[31].state == lab::DiffState::OnlyA);
    CHECK(byId[32].state == lab::DiffState::OnlyB);

    // a record of another class is reported as such, the fields still compare
    const Bytes other = makeRecord({8, 0, 65, 0}, ListBuilder().add(20, "Alpha"));
    Result<lab::RecordDiff> classes =
        lab::recordDiff(lab::RecordView{a, whole(a), "A"}, lab::RecordView{other, whole(other), "C"});
    REQUIRE(classes);
    CHECK(classes->flagsDiffer);
    CHECK(classes->flagA == "(7,0,65,0)");
    CHECK(classes->flagB == "(8,0,65,0)");
}

TEST_CASE("a hex dump marks the line where a field of the record starts", "[lab]")
{
    const Bytes data = makeRecord(kTestClass, ListBuilder().add(20, "Alpha").add(30, ByteSpan(floatBytes(16.0f))));
    std::optional<container::Record> record = container::parseRecord(data, whole(data));
    REQUIRE(record);

    const std::vector<lab::FieldBound> bounds = lab::fieldBounds(data, record->list, 0);
    REQUIRE(bounds.size() == 2);
    CHECK(bounds[0].id == 20);
    CHECK(bounds[1].id == 30);
    CHECK(bounds[0].span.offset < bounds[1].span.offset);
    CHECK(bounds[1].span.size() == 4);

    lab::HexOptions options;
    options.width = 8;
    const lab::HexDump dump = lab::hexDump(data, whole(data), bounds, options);
    CHECK(dump.span.offset == 0);
    CHECK(dump.span.end == data.size());
    REQUIRE_FALSE(dump.lines.empty());

    size_t marks = 0;
    bool markedTheFloat = false;
    for (const lab::HexLine& line : dump.lines) {
        marks += line.marks.size();
        for (const std::string& mark : line.marks) {
            if (mark.find("[30] @" + std::to_string(bounds[1].span.offset)) != std::string::npos) {
                markedTheFloat = true;
                CHECK(line.offset <= bounds[1].span.offset);
                CHECK(line.offset + options.width > bounds[1].span.offset);
            }
        }
    }
    CHECK(marks == 2);
    CHECK(markedTheFloat);

    // the text rendering carries the offset, the bytes and the ASCII column;
    // the name straddles two lines of eight bytes, so only its head is whole
    const std::string text = lab::renderHex(dump);
    CHECK(text.find("Alp") != std::string::npos);
    CHECK(text.find("41 6c 70") != std::string::npos);
    CHECK(text.find("[30] @") != std::string::npos);
}

TEST_CASE("a value search finds a float and a string at their own offsets", "[lab]")
{
    const Bytes data = makeRecord(kTestClass, ListBuilder()
                                                  .add(21, "Cliff3")
                                                  .add(36, ByteSpan(floatBytes(16.0f)))
                                                  .add(37, ByteSpan(Bytes{0x4f, 0x4e, 0x00, 0x01, 0x02})));
    std::optional<container::Record> record = container::parseRecord(data, whole(data));
    REQUIRE(record);
    const container::Entry* name = record->list.find(21);
    const container::Entry* level = record->list.find(36);
    REQUIRE(name != nullptr);
    REQUIRE(level != nullptr);

    lab::FindQuery floats;
    floats.mode = lab::FindQuery::Mode::F32Range;
    floats.low = 16.0f;
    floats.high = 16.0f;
    Result<lab::FindResult> byValue = lab::findValues(data, whole(data), floats);
    REQUIRE(byValue);
    REQUIRE(byValue->total == 1);
    CHECK(byValue->hits.front().offset == level->offset());
    CHECK(byValue->hits.front().asF32 == Approx(16.0f));

    // the same search over the list tree names the field the value sits in
    floats.fieldsOnly = true;
    Result<lab::FindResult> byField = lab::findValues(data, whole(data), floats);
    REQUIRE(byField);
    REQUIRE(byField->total == 1);
    CHECK(byField->hits.front().fieldId == 36);
    CHECK(byField->hits.front().fieldPath == "36");
    CHECK(byField->perPath.at("36") == 1);

    lab::FindQuery text;
    text.mode = lab::FindQuery::Mode::Text;
    text.text = "Cliff3";
    Result<lab::FindResult> byText = lab::findValues(data, whole(data), text);
    REQUIRE(byText);
    REQUIRE(byText->total == 1);
    CHECK(byText->hits.front().offset == name->offset() + 4); // past the length prefix
    CHECK(byText->hits.front().text == "Cliff3");

    text.text = "cliff3";
    CHECK(lab::findValues(data, whole(data), text)->total == 0);
    text.caseSensitive = false;
    CHECK(lab::findValues(data, whole(data), text)->total == 1);

    lab::FindQuery pattern;
    pattern.mode = lab::FindQuery::Mode::ByteString;
    REQUIRE(lab::parseHexBytes("4f4e", pattern.pattern));
    Result<lab::FindResult> byBytes = lab::findValues(data, whole(data), pattern);
    REQUIRE(byBytes);
    CHECK(byBytes->total == 1);
    CHECK(byBytes->hits.front().offset == record->list.find(37)->offset());

    lab::FindQuery integers;
    integers.mode = lab::FindQuery::Mode::I32Equal;
    integers.value = 6; // the length prefix of "Cliff3"
    Result<lab::FindResult> byInt = lab::findValues(data, whole(data), integers);
    REQUIRE(byInt);
    CHECK(byInt->total >= 1);
}

TEST_CASE("the search only reports every fourth offset when alignment is asked for", "[lab]")
{
    ByteWriter writer;
    writer.u8v(0);
    writer.f32v(1.5f); // a float that starts one byte off the grid
    const Bytes data = writer.take();

    lab::FindQuery query;
    query.mode = lab::FindQuery::Mode::F32Range;
    query.low = 1.5f;
    query.high = 1.5f;
    Result<lab::FindResult> loose = lab::findValues(data, whole(data), query);
    REQUIRE(loose);
    REQUIRE(loose->total == 1);
    CHECK(loose->hits.front().offset == 1);

    query.alignedOnly = true;
    Result<lab::FindResult> aligned = lab::findValues(data, whole(data), query);
    REQUIRE(aligned);
    CHECK(aligned->total == 0);
}

TEST_CASE("the argument spellings of the bench are read back", "[lab]")
{
    const std::optional<std::array<u8, 4>> flag = lab::parseClassFlag("53,0,65,0");
    REQUIRE(flag);
    CHECK(*flag == std::array<u8, 4>{53, 0, 65, 0});
    CHECK_FALSE(lab::parseClassFlag("53,0,65"));
    CHECK_FALSE(lab::parseClassFlag("mesh"));
    CHECK_FALSE(lab::parseClassFlag("53,0,300,0"));

    const std::optional<std::vector<u32>> path = lab::parseFieldPath("1.16");
    REQUIRE(path);
    CHECK(*path == std::vector<u32>{1, 16});
    CHECK(lab::parseFieldPath("1/16") == path);
    CHECK(lab::parseFieldPath("")->empty());
    CHECK_FALSE(lab::parseFieldPath("1.x"));

    f32 low = 0.0f;
    f32 high = 0.0f;
    REQUIRE(lab::parseFloatRange("16", low, high));
    CHECK(low == Approx(16.0f));
    CHECK(high == Approx(16.0f));
    REQUIRE(lab::parseFloatRange("1000:0.0001", low, high));
    CHECK(low == Approx(0.0001f));
    CHECK(high == Approx(1000.0f));
    CHECK_FALSE(lab::parseFloatRange("sixteen", low, high));

    Bytes pattern;
    REQUIRE(lab::parseHexBytes("4f 4e", pattern));
    CHECK(pattern == Bytes{0x4f, 0x4e});
    CHECK_FALSE(lab::parseHexBytes("4f4", pattern));
    CHECK_FALSE(lab::parseHexBytes("zz", pattern));
}

TEST_CASE("the bench addresses a record by its asset key", "[lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (!catalog) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const AssetRef ref = AssetRef::fromString("Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\\10");
    Result<lab::RecordAddress> address = lab::addressOf(*catalog, ref);
    REQUIRE(address);
    CHECK(address->chunk == ref.chunk);
    CHECK(address->span.size() > 0);

    // the catalog and the pack's own main list agree on where the record is
    Result<lab::Target> byKey = lab::openKey(gameRoot(), ref.toString());
    REQUIRE(byKey);
    CHECK(byKey->span.offset == address->span.offset);
    CHECK(byKey->span.end == address->span.end);
    REQUIRE(byKey->record);
    CHECK(byKey->record->flagText() == "(75,0,65,0)");

    Result<lab::Target> byAddress = lab::open(*address);
    REQUIRE(byAddress);
    REQUIRE(byAddress->record);
    CHECK(byAddress->record->flagText() == byKey->record->flagText());
    CHECK(byAddress->record->list.size() == byKey->record->list.size());
}

TEST_CASE("the columns of a survey and a diff start at one place whatever the length of a name", "[lab]")
{
    // a class of three fields, one of them named with 30 characters
    static constexpr lab::FieldEntry kFields[] = {
        {"1", "aNameOfThirtyCharactersInTotal"},
        {"19", "endMarker"},
    };
    lab::ClassSchema schema;
    schema.name = "madeClass";
    schema.fields = kFields;
    lab::ClassStats stats;
    stats.flagText = "(8,6,65,0)";
    stats.records = 721;
    stats.files = 117;
    for (const u32 id : {1u, 19u, 20u}) {
        lab::FieldStats field;
        field.id = id;
        field.present = 721;
        field.share = 1.0;
        stats.fields.push_back(field);
    }
    // the count of every row of the table stands at one column, a blank behind
    // the longest name
    const auto countColumns = [](const std::string& text, const std::string& value) {
        std::set<size_t> at;
        for (const std::string& line : str::split(text, '\n')) {
            if (line.rfind("  [", 0) == 0) {
                at.insert(line.find(" " + value) + 1);
            }
        }
        return at;
    };
    const std::string table = lab::renderStats(stats, std::nullopt, &schema);
    INFO(table);
    CHECK(countColumns(table, "721") == std::set<size_t>{9 + 31});

    lab::RecordDiff diff;
    for (const u32 id : {1u, 19u, 20u}) {
        lab::FieldDiff field;
        field.id = id;
        field.state = lab::DiffState::Same;
        diff.fields.push_back(field);
    }
    const std::string sides = lab::renderDiff(diff, &schema);
    INFO(sides);
    CHECK(countColumns(sides, "same") == std::set<size_t>{9 + 31});

    // short names keep the column of 20
    stats.fields.erase(stats.fields.begin());
    CHECK(countColumns(lab::renderStats(stats, std::nullopt, &schema), "721") == std::set<size_t>{9 + 20});
}

TEST_CASE("a class survey cancelled before or during its sweep answers cancelled with no table", "[lab]")
{
    const std::filesystem::path root = scratchInstallation("th_lab_survey_cancel");
    for (const char* name : {"A.prp", "B.prp", "C.prp"}) {
        REQUIRE(file::writeAll(root / "Resources" / name, test::miniPack()));
    }
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    lab::StatsRequest request;
    request.flag = {53, 0, 65, 0}; // the mesh of the mini pack

    const Result<lab::ClassStats> whole = lab::fieldStats(*catalog, request);
    REQUIRE(whole);
    CHECK(whole->files == 3);
    CHECK(whole->records == 3);

    CancelToken before;
    before.cancel();
    const Result<lab::ClassStats> early = lab::fieldStats(*catalog, request, {}, &before);
    REQUIRE_FALSE(early);
    CHECK(early.error().message == "cancelled");

    // taken back once the first pack was read: the two read are not reported
    CancelToken during;
    size_t reports = 0;
    const lab::Progress progress = [&](size_t done, size_t, const std::string&) {
        ++reports;
        if (done == 1) {
            during.cancel();
        }
    };
    const Result<lab::ClassStats> halfway = lab::fieldStats(*catalog, request, progress, &during);
    REQUIRE_FALSE(halfway);
    CHECK(halfway.error().message == "cancelled");
    CHECK(reports == 2);
    std::filesystem::remove_all(root);
}

TEST_CASE("a record of a namespace named by a number is found with and without a catalog", "[lab][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const AssetRef ref = AssetRef::fromString("Resources/Env Dwarf - Gold Mine.prp|[2957]0\\0");
    Result<container::Pack> pack = container::Pack::open(root / ref.file);
    REQUIRE(pack);
    // the main list alone, which the Format Lab asked while no catalog was
    // built, does not carry it
    CHECK(pack->findRecord(ref.chunk) == nullptr);

    // without a catalog: the namespaces of the pack, as the command line reads them
    const std::optional<container::AssetRecord> record = lab::recordByChunk(pack->bytes(), pack->topList(), ref.chunk);
    REQUIRE(record);
    CHECK(record->name == "Dwarf_Indoor_Goldmine");
    CHECK(record->span.offset == 8'511);
    CHECK(record->span.size() == 513);
    Result<lab::Target> byKey = lab::openKey(root, ref.toString());
    REQUIRE(byKey);
    CHECK(byKey->span.offset == record->span.offset);
    CHECK(byKey->span.end == record->span.end);

    // with one: the catalog stores the same range
    const project::Catalog* catalog = gameCatalog();
    REQUIRE(catalog != nullptr);
    Result<lab::RecordAddress> address = lab::addressOf(*catalog, ref);
    REQUIRE(address);
    CHECK(address->span.offset == record->span.offset);
    CHECK(address->span.end == record->span.end);
}

TEST_CASE("a script key of the system pack names its record by its path, with or without a catalog", "[lab][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(pack);
    // a record of the campaign item, in neither the main list nor a namespace
    const std::string key = "Resources/System.psp|script:70/92/1/0";
    const AssetRef ref = AssetRef::fromString(key);
    CHECK_FALSE(lab::recordByChunk(pack->bytes(), pack->topList(), ref.chunk));
    const std::optional<container::AssetRecord> record = lab::recordOfKey(*pack, ref.chunk);
    REQUIRE(record);
    CHECK(record->span.offset == 4'677'476);
    CHECK(record->span.size() == 775);
    CHECK(record->record.flagText() == "(191,0,70,0)");

    Result<lab::Target> byKey = lab::openKey(root, key);
    REQUIRE(byKey);
    CHECK(byKey->span.offset == record->span.offset);
    CHECK(byKey->span.end == record->span.end);
    REQUIRE(byKey->record);
    CHECK(byKey->record->flagText() == "(191,0,70,0)");

    // the catalog stores the same range for the key
    const project::Catalog* catalog = gameCatalog();
    REQUIRE(catalog != nullptr);
    Result<lab::RecordAddress> address = lab::addressOf(*catalog, ref);
    REQUIRE(address);
    CHECK(address->span.offset == record->span.offset);
    CHECK(address->span.end == record->span.end);

    // every other chunk as before; a path that leads nowhere names nothing
    CHECK_FALSE(lab::recordOfKey(*pack, "script:70/92/1/99999").has_value());
    CHECK_FALSE(lab::openKey(root, "Resources/System.psp|script:70/92/1/99999"));
    Result<container::Pack> goldMine = container::Pack::open(root / "Resources" / "Env Dwarf - Gold Mine.prp");
    REQUIRE(goldMine);
    const std::optional<container::AssetRecord> preset = lab::recordOfKey(*goldMine, "[2957]0\\0");
    REQUIRE(preset);
    CHECK(preset->span.offset == 8'511);
}

TEST_CASE("the byte of material field 40 takes its four values in the unlit class", "[lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (!catalog) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // two classes of few files stand for the census of the sweep: the unlit
    // one writes every value the byte takes, the Overlord one never writes it
    lab::StatsRequest request;
    request.flag = {32, 6, 65, 0};
    Result<lab::ClassStats> unlit = lab::fieldStats(*catalog, request);
    REQUIRE(unlit);
    CHECK(unlit->records == 28);
    const lab::FieldStats* field = fieldOf(*unlit, 40);
    REQUIRE(field != nullptr);
    CHECK(field->present == 28);
    CHECK(field->minSize == 1);
    CHECK(field->maxSize == 1);
    // most frequent first
    CHECK(field->byteValues == std::vector<std::pair<u8, size_t>>{{0x00, 19}, {0x7f, 4}, {0x01, 3}, {0x06, 2}});

    request.flag = {54, 6, 65, 0};
    Result<lab::ClassStats> overlord = lab::fieldStats(*catalog, request);
    REQUIRE(overlord);
    CHECK(overlord->records == 24);
    CHECK(fieldOf(*overlord, 40) == nullptr);
}

TEST_CASE("the byte of material field 40 has four values across 2117 records", "[.sweep][lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (!catalog) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<std::array<u8, 4>> classes = lab::classesOfKind(*catalog, AssetKind::Material);
    REQUIRE_FALSE(classes.empty());

    size_t materials = 0;
    size_t withField = 0;
    std::map<u8, size_t> values;
    for (const std::array<u8, 4>& flag : classes) {
        lab::StatsRequest request;
        request.flag = flag;
        Result<lab::ClassStats> stats = lab::fieldStats(*catalog, request);
        REQUIRE(stats);
        CHECK(flag[1] == 6); // every material class is (shader,6,65,0)
        CHECK(flag[2] == 65);
        materials += stats->records;
        const lab::FieldStats* field = fieldOf(*stats, 40);
        if (!field) {
            continue;
        }
        CHECK(field->minSize == 1);
        CHECK(field->maxSize == 1);
        withField += field->present;
        for (const auto& [value, count] : field->byteValues) {
            values[value] += count;
        }
    }

    CHECK(materials == 2969);
    CHECK(withField == 2117);
    REQUIRE(values.size() == 4);
    CHECK(values[0x00] == 1263);
    CHECK(values[0x01] == 203);
    CHECK(values[0x06] == 60);
    CHECK(values[0x7f] == 591);
}

TEST_CASE("the mesh class holds 26666 records and every one carries the box of field 16", "[lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (!catalog) {
        SKIP("TH_GAME_ROOT is not set");
    }
    lab::StatsRequest request;
    request.flag = {53, 0, 65, 0};
    Result<lab::ClassStats> top = lab::fieldStats(*catalog, request);
    REQUIRE(top);
    CHECK(top->records == 26666);
    CHECK(top->files == 163);

    // the record itself carries {1, 19, 20, 21, 50, 51}; the geometry lives in
    // the list of field 1, and the box of field 16 with it
    std::vector<u32> ids;
    for (const lab::FieldStats& field : top->fields) {
        ids.push_back(field.id);
        CHECK(field.present == 26666);
    }
    CHECK(ids == std::vector<u32>{1, 19, 20, 21, 50, 51});

    request.path = {1};
    Result<lab::ClassStats> geometry = lab::fieldStats(*catalog, request);
    REQUIRE(geometry);
    CHECK(geometry->records == 26666);
    CHECK(geometry->surveyed == 26666);
    const lab::FieldStats* box = fieldOf(*geometry, 16);
    REQUIRE(box != nullptr);
    CHECK(box->present == 26666);
    CHECK(box->minSize == 60);
    CHECK(box->maxSize == 60);
    // field 17 is the one that is not everywhere
    const lab::FieldStats* marker = fieldOf(*geometry, 17);
    REQUIRE(marker != nullptr);
    CHECK(marker->present == 20299);
    CHECK(marker->distinctBytes == 1);
    CHECK(marker->byteValues.front().first == 1);
}

TEST_CASE("the sound effect class holds 6383 records outside the expansion", "[lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (!catalog) {
        SKIP("TH_GAME_ROOT is not set");
    }
    lab::StatsRequest request;
    request.flag = {0, 0, 161, 0};
    Result<lab::ClassStats> stats = lab::fieldStats(*catalog, request);
    REQUIRE(stats);

    size_t base = 0;
    size_t expansion = 0;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.flag == request.flag && !asset.chunk.empty()) {
            (asset.expansion ? expansion : base) += 1;
        }
    }
    CHECK(base == 6383);
    CHECK(stats->records == base + expansion);
    CHECK(stats->records == 6515);

    // 20 chunk, 21 name and 100 the source file name are on every record
    for (u32 id : {20u, 21u, 100u}) {
        const lab::FieldStats* field = fieldOf(*stats, id);
        REQUIRE(field != nullptr);
        CHECK(field->present == stats->records);
        CHECK(field->strings == stats->records);
    }
}

TEST_CASE("the water level of a map is the float of terrain field 36", "[lab][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path slaveCamp = root / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp";
    const std::filesystem::path halfling = root / "Maps/domain_01/Main Domain/HalflingMain.omp";
    if (!std::filesystem::exists(slaveCamp) || !std::filesystem::exists(halfling)) {
        SKIP("the maps of the first domain are not installed");
    }

    lab::FindQuery query;
    query.mode = lab::FindQuery::Mode::F32Range;
    query.low = 16.0f;
    query.high = 16.0f;
    query.fieldsOnly = true;

    Result<lab::Target> camp = lab::openFile(slaveCamp, std::nullopt, std::nullopt);
    REQUIRE(camp);
    Result<u64> campList = map::mainListOffset(camp->data);
    REQUIRE(campList);
    Result<lab::FindResult> level = lab::findValues(camp->bytes(), Span{*campList, camp->data.size()}, query);
    REQUIRE(level);
    CHECK(level->perPath.count("20/36") == 1);

    // the same search over HalflingMain finds nothing in the terrain element:
    // the map has water in the game and no level anywhere in the file
    query.low = 0.0001f;
    query.high = 1000.0f;
    Result<lab::Target> main = lab::openFile(halfling, std::nullopt, std::nullopt);
    REQUIRE(main);
    Result<u64> mainList = map::mainListOffset(main->data);
    REQUIRE(mainList);
    Result<lab::FindResult> anywhere = lab::findValues(main->bytes(), Span{*mainList, main->data.size()}, query);
    REQUIRE(anywhere);
    CHECK(anywhere->total > 0); // entities, cutscenes and presets hold plenty
    for (const auto& [where, count] : anywhere->perPath) {
        INFO(where << " x" << count);
        CHECK(where.rfind("20/", 0) != 0); // nothing of the kind inside the terrain element
    }
}

TEST_CASE("the cursor readings name what the bytes under it could be", "[lab]")
{
    ByteWriter writer;
    writer.f32v(16.0f); // 0
    writer.i32v(5);     // 4: an int32 length and five characters make a string
    writer.bytes(asBytes("Alpha"));
    writer.f32v(0.0f); // 13: a unit quaternion, x y z w
    writer.f32v(0.0f);
    writer.f32v(0.0f);
    writer.f32v(1.0f);
    for (int i = 0; i < 16; ++i) {
        writer.u8v(static_cast<u8>(0xf0 + i)); // 29: neither a float nor a rotation
    }
    const Bytes data = writer.take();

    const lab::CursorValues number = lab::interpretAt(data, 0);
    CHECK(number.offset == 0);
    CHECK(number.available == data.size());
    const lab::Reading* single = number.of(lab::ValueKind::F32);
    REQUIRE(single != nullptr);
    CHECK(single->text == "16");
    CHECK(single->size == 4);
    CHECK(single->plausible);
    const lab::Reading* byte = number.of(lab::ValueKind::U8);
    REQUIRE(byte != nullptr);
    CHECK(byte->text == "0 (0x00)");

    const lab::CursorValues text = lab::interpretAt(data, 4);
    const lab::Reading* string = text.of(lab::ValueKind::String);
    REQUIRE(string != nullptr);
    CHECK(string->text == "\"Alpha\" (5)");
    CHECK(string->size == 9);
    CHECK(string->plausible);

    const lab::CursorValues rotation = lab::interpretAt(data, 13);
    const lab::Reading* quaternion = rotation.of(lab::ValueKind::Quaternion);
    REQUIRE(quaternion != nullptr);
    CHECK(quaternion->size == 16);
    CHECK(quaternion->text == "0, 0, 0, 1");
    CHECK(quaternion->plausible);

    const lab::CursorValues rubbish = lab::interpretAt(data, 29);
    REQUIRE(rubbish.of(lab::ValueKind::F32) != nullptr);
    CHECK_FALSE(rubbish.of(lab::ValueKind::F32)->plausible); // -1.9e29
    REQUIRE(rubbish.of(lab::ValueKind::Quaternion) != nullptr);
    CHECK_FALSE(rubbish.of(lab::ValueKind::Quaternion)->plausible);
    CHECK(rubbish.of(lab::ValueKind::String) == nullptr); // the length runs past the end
    REQUIRE(rubbish.of(lab::ValueKind::Color) != nullptr);
    CHECK(rubbish.of(lab::ValueKind::Color)->text == "#f0f1f2, a=243");

    // the last byte of a buffer carries the one byte readings and nothing else
    const lab::CursorValues edge = lab::interpretAt(data, data.size() - 1);
    CHECK(edge.available == 1);
    CHECK(edge.of(lab::ValueKind::I8) != nullptr);
    CHECK(edge.of(lab::ValueKind::I16) == nullptr);
    CHECK(lab::interpretAt(data, data.size()).readings.empty());
}

TEST_CASE("the hex layout turns an offset into a row and a column and back", "[lab]")
{
    const lab::HexLayout wide{Span{1000, 1040}, 16};
    CHECK(wide.rows() == 3); // 16 + 16 + 8
    CHECK(wide.rowOf(1000) == 0);
    CHECK(wide.columnOf(1000) == 0);
    CHECK(wide.rowOf(1015) == 0);
    CHECK(wide.columnOf(1015) == 15);
    CHECK(wide.rowOf(1016) == 1);
    CHECK(wide.columnOf(1016) == 0);
    CHECK(wide.rowOf(1039) == 2);
    CHECK(wide.columnOf(1039) == 7);
    CHECK(wide.offsetAt(1, 4) == 1020);
    CHECK(wide.bytesOnRow(0) == 16);
    CHECK(wide.bytesOnRow(2) == 8);
    CHECK(wide.bytesOnRow(3) == 0);
    // an offset outside the range comes back as the nearest byte inside it
    CHECK(wide.offsetAt(99, 0) == 1039);
    CHECK(wide.rowOf(0) == 0);
    CHECK(wide.rowOf(5000) == 2);
    CHECK_FALSE(wide.contains(1040));

    const lab::HexLayout narrow{Span{1000, 1040}, 8};
    CHECK(narrow.rows() == 5);
    CHECK(narrow.rowOf(1016) == 2);
    CHECK(narrow.columnOf(1016) == 0);
    CHECK(narrow.rowOf(1015) == 1);
    CHECK(narrow.columnOf(1015) == 7);
    CHECK(narrow.offsetAt(3, 2) == 1026);

    // a range that starts inside one line and ends inside the next
    const Span selection{1014, 1019};
    lab::HexLayout::Cells first = wide.rowCells(0, selection);
    CHECK(first.first == 14);
    CHECK(first.last == 16);
    lab::HexLayout::Cells second = wide.rowCells(1, selection);
    CHECK(second.first == 0);
    CHECK(second.last == 3);
    CHECK(wide.rowCells(2, selection).empty());
    CHECK(wide.rowCells(0, Span{}).empty());
    // the last line is short, so a range past its end is cut to the bytes drawn
    CHECK(wide.rowCells(2, Span{1030, 1100}).count() == 8);
}

TEST_CASE("the bench switch is read back field by field", "[lab]")
{
    const Result<lab::LabRequest> full = lab::parseLabSwitch(
        "Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\\10,view=hex,select=1/16,find=f32:16:16,offset=1048981");
    REQUIRE(full);
    CHECK(full->key == "Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\\10");
    CHECK(full->view == lab::LabView::Hex);
    CHECK(full->select == "1/16");
    CHECK(full->offset == 1048981);
    REQUIRE(full->find);
    CHECK(full->find->mode == lab::FindQuery::Mode::F32Range);
    CHECK(full->find->low == Approx(16.0f));
    CHECK(full->find->high == Approx(16.0f));

    const Result<lab::LabRequest> bare = lab::parseLabSwitch("Maps/domain_01/Main Domain/HalflingMain.omp");
    REQUIRE(bare);
    CHECK(bare->key == "Maps/domain_01/Main Domain/HalflingMain.omp");
    CHECK(bare->view == lab::LabView::Tree);
    CHECK(bare->select.empty());
    CHECK_FALSE(bare->find);
    CHECK_FALSE(bare->offset);

    const Result<lab::LabRequest> text = lab::parseLabSwitch("a.prp|x,find=text:OUTDOORSET,view=find");
    REQUIRE(text);
    CHECK(text->view == lab::LabView::Find);
    REQUIRE(text->find);
    CHECK(text->find->mode == lab::FindQuery::Mode::Text);
    CHECK(text->find->text == "OUTDOORSET");

    const Result<lab::LabRequest> bytes = lab::parseLabSwitch("a.prp|x,find=bytes:4f4e");
    REQUIRE(bytes);
    REQUIRE(bytes->find);
    CHECK(bytes->find->pattern == Bytes{0x4f, 0x4e});

    const Result<lab::LabRequest> whole = lab::parseLabSwitch("a.prp|x,find=i32:-1,view=stats");
    REQUIRE(whole);
    CHECK(whole->view == lab::LabView::Stats);
    REQUIRE(whole->find);
    CHECK(whole->find->value == -1);

    CHECK_FALSE(lab::parseLabSwitch("a.prp|x,zoom=2"));
    CHECK_FALSE(lab::parseLabSwitch("a.prp|x,view=raw"));
    CHECK_FALSE(lab::parseLabSwitch("a.prp|x,find=f32:sixteen"));
    CHECK_FALSE(lab::parseLabSwitch("a.prp|x,find=none"));
    CHECK_FALSE(lab::parseLabSwitch("a.prp|x,offset=start"));
    CHECK_FALSE(lab::parseLabSwitch("a.prp|x,select"));
    CHECK_FALSE(lab::parseLabSwitch(""));
    CHECK_FALSE(lab::parseLabSwitch("   "));
}

TEST_CASE("no asset key of the installation carries a comma", "[lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (catalog == nullptr) {
        SKIP("TH_GAME_ROOT is not set or the catalog could not be built");
    }
    // the --lab switch puts the key in front of comma separated fields, which
    // holds only while no key of the game carries a comma of its own
    size_t checked = 0;
    for (const project::AssetEntry& asset : catalog->assets()) {
        const std::string key = catalog->refOf(asset).toString();
        if (key.find(',') != std::string::npos) {
            INFO(key);
            FAIL("an asset key carries a comma");
        }
        ++checked;
    }
    CHECK(checked == catalog->assets().size());
    CHECK(checked > 60000);
}
