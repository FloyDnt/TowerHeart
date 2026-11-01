// The identity writer: lists and files written back byte for byte from what
// the parsers hold. The synthetic cases cover both header forms, the two
// sections interleaved, entries that share an offset, the mini pack, a pack
// through the console compressor, a map (whole, and with one entry of either
// list replaced, the edit primitive of a map) and a bare list. The [game] case
// writes every list based file of the installation back, descends every list
// the schema names below the records and checks the rule of the two sections
// on every entry it meets.

#include "lzx_builders.hpp"
#include "map_builders.hpp"
#include "mini_pack.hpp"
#include "test_env.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/writer.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/schema.hpp>
#include <th/map/map_file.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

Bytes roundTrip(const Bytes& data)
{
    std::optional<container::List> list = container::parseList(data, Span{0, data.size()});
    REQUIRE(list);
    Result<Bytes> written = container::writeList(*list, data);
    REQUIRE(written);
    return *written;
}

/// The sections the parser read, in the order of `entries`.
std::vector<bool> sections(const Bytes& data)
{
    std::optional<container::List> list = container::parseList(data, Span{0, data.size()});
    REQUIRE(list);
    std::vector<bool> out;
    for (const container::Entry& e : list->entries) {
        out.push_back(e.wide);
    }
    return out;
}

const Bytes kTail = {0xEF, 0xBE, 0xAD, 0xDE, 0xAF, 0xDE, 0xED, 0xFE, 0, 0, 0, 0, 0x0C, 0x01, 0, 0};

/// A pack as the game writes one: the header with the payload size set to
/// the size of the top list, the list, the tail.
Bytes packWithTail(const Bytes& topList, std::string_view title)
{
    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(7);
    w.u32v(static_cast<u32>(topList.size()));
    w.fixedString(title, container::PackHeader::kTitleSize);
    w.bytes(topList);
    w.bytes(kTail);
    return w.take();
}

Bytes withPayloadSize(Bytes pack, u32 payload)
{
    std::memcpy(pack.data() + 12, &payload, sizeof(payload));
    return pack;
}

/// A map whose main list holds four entries, its name (34) last, with the
/// tail of a real file.
Bytes tailedMap()
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::wrapped({maps::record(9, 0, ListBuilder().add(31, "BASE"))}));
    main.add(22, maps::vec3Bytes(1.0f, 2.0f, 3.0f));
    main.add(34, "D1_TEST");
    Bytes map = maps::mapFileOf(main);
    map.insert(map.end(), kTail.begin(), kTail.end());
    return map;
}

Bytes entryData(const Bytes& file, const container::Entry& entry)
{
    return Bytes(file.begin() + static_cast<std::ptrdiff_t>(entry.data.offset),
                 file.begin() + static_cast<std::ptrdiff_t>(entry.data.end));
}

Bytes lengthString(std::string_view text)
{
    ByteWriter w;
    w.lengthString(text);
    return w.take();
}

} // namespace

TEST_CASE("a small list and a big list come back from their entries", "[container][writer]")
{
    const Bytes small = ListBuilder().add(20, "alpha").add(21, "beta").add(1, Bytes{0}).build();
    CHECK(roundTrip(small) == small);
    CHECK(sections(small) == std::vector<bool>{false, false, false});

    // ListBuilder takes the big form once an id needs more than a byte and
    // stores every entry of it as a wide pair, fitting or not
    const Bytes big = ListBuilder().add(300, "alpha").add(21, "beta").build();
    REQUIRE(big[0] == 128);
    CHECK(roundTrip(big) == big);
    CHECK(sections(big) == std::vector<bool>{true, true});

    const Bytes filler(300, 'x');
    const Bytes far = ListBuilder().add(1, filler).add(2, "tail").build();
    CHECK(roundTrip(far) == far);
    CHECK(sections(far) == std::vector<bool>{true, true});
}

TEST_CASE("the two sections of a big list are laid out again as stored", "[container][writer]")
{
    // byte pairs 20 at 0 and 21 at 8, one i32 pair 300 at 4: the wide entry
    // sits between the two byte entries in the data
    ByteWriter w;
    w.u8v(130);
    w.i32v(1);
    w.u8v(20);
    w.u8v(0);
    w.u8v(21);
    w.u8v(8);
    w.i32v(300);
    w.i32v(4);
    w.i32v(1111);
    w.i32v(2222);
    w.i32v(3333);
    const Bytes data = w.take();
    CHECK(sections(data) == std::vector<bool>{false, true, false});
    CHECK(roundTrip(data) == data);

    // the game's rule: an id of 128 or more, or an offset of 256 or more,
    // goes to the i32 pairs; a writer of new lists follows it
    CHECK(container::fitsBytePair(127, 255));
    CHECK_FALSE(container::fitsBytePair(128, 0));
    CHECK_FALSE(container::fitsBytePair(0, 256));
}

TEST_CASE("entries that share an offset keep their order in each section", "[container][writer]")
{
    // three empty entries at offset 4, two of them wide, around the byte entry
    // 21: the stored order inside each section comes back, the parser merges
    // the sections with the byte pairs first on a tie
    ByteWriter w;
    w.u8v(131);
    w.i32v(2);
    w.u8v(20);
    w.u8v(0);
    w.u8v(23);
    w.u8v(4);
    w.u8v(21);
    w.u8v(4);
    w.i32v(301);
    w.i32v(4);
    w.i32v(300);
    w.i32v(4);
    w.i32v(5);
    const Bytes data = w.take();
    std::optional<container::List> list = container::parseList(data, Span{0, data.size()});
    REQUIRE(list);
    REQUIRE(list->size() == 5);
    CHECK(list->entries[0].id == 20);
    CHECK(list->entries[1].id == 23);
    CHECK(list->entries[2].id == 21);
    CHECK(list->entries[3].id == 301);
    CHECK(list->entries[4].id == 300);
    for (size_t i = 1; i < 5; ++i) {
        CHECK(list->entries[i].size() == 0);
    }
    Result<Bytes> written = container::writeList(*list, data);
    REQUIRE(written);
    CHECK(*written == data);
}

TEST_CASE("an empty list and a big list without wide entries come back", "[container][writer]")
{
    const Bytes empty{0};
    CHECK(roundTrip(empty) == empty);

    // no file of the game stores a big list whose i32 count is zero; a list
    // built that way still comes back as it was
    ByteWriter w;
    w.u8v(130);
    w.i32v(0);
    w.u8v(20);
    w.u8v(0);
    w.u8v(21);
    w.u8v(4);
    w.i32v(1);
    w.i32v(2);
    const Bytes data = w.take();
    CHECK(sections(data) == std::vector<bool>{false, false});
    CHECK(roundTrip(data) == data);
}

TEST_CASE("a list that does not fit the form its type byte names is refused", "[container][writer]")
{
    const Bytes data = ListBuilder().add(20, "alpha").add(21, "beta").build();
    std::optional<container::List> parsed = container::parseList(data, Span{0, data.size()});
    REQUIRE(parsed);

    container::List wideInSmall = *parsed;
    wideInSmall.entries[0].wide = true;
    CHECK_FALSE(container::writeList(wideInSmall, data));

    container::List idTooLarge = *parsed;
    idTooLarge.entries[1].id = 300;
    CHECK_FALSE(container::writeList(idTooLarge, data));

    container::List countOff = *parsed;
    countOff.type = 3;
    CHECK_FALSE(container::writeList(countOff, data));

    container::List outside = *parsed;
    outside.bounds.end = data.size() + 1;
    CHECK_FALSE(container::writeList(outside, data));

    // a bare list has to be the whole file
    std::optional<container::List> inner = container::parseList(data, parsed->entries[0]);
    REQUIRE_FALSE(inner); // a length string is no list
    CHECK_FALSE(container::writeBareList(*parsed, ByteSpan(data).first(data.size() - 1)));
    Result<Bytes> whole = container::writeBareList(*parsed, data);
    REQUIRE(whole);
    CHECK(*whole == data);
}

TEST_CASE("the mini pack comes back with its payload size recomputed", "[container][writer]")
{
    // the builders write a payload size of zero; the writer sets the size of
    // the top list, which is what every pack of the game stores
    const Bytes original = miniPack();
    Result<container::Pack> pack = container::Pack::fromMemory(original);
    REQUIRE(pack);
    REQUIRE_FALSE(container::hasFileTail(original));
    Result<Bytes> written = container::writePack(*pack);
    REQUIRE(written);
    CHECK(*written == withPayloadSize(original, static_cast<u32>(original.size() - container::PackHeader::kSize)));

    // with the tail of a real file the round trip is exact
    const Bytes topList(original.begin() + static_cast<std::ptrdiff_t>(container::PackHeader::kSize), original.end());
    const Bytes real = packWithTail(topList, "Mini Pack");
    REQUIRE(container::hasFileTail(real));
    Result<container::Pack> realPack = container::Pack::fromMemory(real);
    REQUIRE(realPack);
    CHECK(realPack->topList().bounds.end == real.size() - container::FileTail::kSize);
    CHECK(realPack->assetRecords().size() == pack->assetRecords().size());
    Result<Bytes> realWritten = container::writePack(*realPack);
    REQUIRE(realWritten);
    CHECK(*realWritten == real);
}

TEST_CASE("a pack through the console compressor comes back as its unpacked image", "[container][writer]")
{
    ListBuilder top;
    top.add(container::kConsoleMarkerItem, Bytes{1});
    top.add(container::packItem::kTitle, "Lightset");
    top.addList(container::packItem::kRecords, ListBuilder().addList(1, ListBuilder()));
    const Bytes plain = packWithTail(top.build(), "Lightset");
    const Bytes body(plain.begin(), plain.end() - static_cast<std::ptrdiff_t>(container::FileTail::kSize));
    const Bytes tail(plain.end() - static_cast<std::ptrdiff_t>(container::FileTail::kSize), plain.end());
    const Bytes packed = lzx::packedPack(body, 64, tail);
    REQUIRE(container::isPackedPack(packed));

    Result<container::Pack> pack = container::Pack::fromMemory(packed);
    REQUIRE(pack);
    Result<Bytes> written = container::writePack(*pack);
    REQUIRE(written);
    CHECK(*written == plain);
    Result<Bytes> image = container::unpackPack(packed);
    REQUIRE(image);
    CHECK(*written == *image);
}

TEST_CASE("a map comes back from its two lists with the head and the tail copied", "[container][writer][map]")
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::wrapped({maps::record(9, 0, ListBuilder().add(31, "BASE"))}));
    main.add(22, maps::vec3Bytes(1.0f, 2.0f, 3.0f));
    main.add(34, "D1_TEST");
    const Bytes plain = maps::mapFileOf(main);
    Result<map::MapFileLayout> layout = map::readMapFileLayout(plain);
    REQUIRE(layout);
    CHECK(layout->header.headerOffset == map::kMapHeadSize);
    CHECK(layout->header.bounds.end == layout->main.headerOffset);
    CHECK(layout->main.bounds.end == plain.size());
    CHECK(layout->tail == plain.size());
    Result<Bytes> written = map::writeMapFile(*layout, plain);
    REQUIRE(written);
    CHECK(*written == plain);

    Bytes withTail = plain;
    withTail.insert(withTail.end(), kTail.begin(), kTail.end());
    Result<map::MapFileLayout> tailed = map::readMapFileLayout(withTail);
    REQUIRE(tailed);
    CHECK(tailed->tail == plain.size());
    CHECK(tailed->main.bounds.end == plain.size());
    CHECK(tailed->main.entries.back().data.end == plain.size());
    Result<Bytes> tailedWritten = map::writeMapFile(*tailed, withTail);
    REQUIRE(tailedWritten);
    CHECK(*tailedWritten == withTail);

    // a layout whose lists run past the file is refused
    CHECK_FALSE(map::writeMapFile(*tailed, ByteSpan(withTail).first(withTail.size() - 20)));
}

TEST_CASE("an entry of the main list of a map is replaced with the head and the tail copied",
          "[container][writer][map]")
{
    const Bytes original = tailedMap();
    Result<map::MapFileLayout> layout = map::readMapFileLayout(original);
    REQUIRE(layout);
    REQUIRE(layout->main.size() == 4);
    REQUIRE(layout->main.entries[3].id == 34);
    const auto mainHead = static_cast<std::ptrdiff_t>(layout->main.headerOffset);

    // the last entry of the main list takes a longer name
    const std::vector<container::ChainStep> inMain{{layout->main, 3}};
    Result<container::EntryReplacement> replaced =
        map::replaceEntryInMapFile(original, inMain, lengthString("D1_TEST_LONGER"));
    REQUIRE(replaced);
    REQUIRE(replaced->lists.size() == 1);
    CHECK(replaced->lists[0].newSize == replaced->lists[0].oldSize + 7);
    const Bytes& edited = replaced->bytes;
    REQUIRE(edited.size() == original.size() + 7);
    CHECK(std::equal(original.begin(), original.begin() + mainHead, edited.begin()));
    CHECK(std::equal(kTail.begin(), kTail.end(), edited.end() - static_cast<std::ptrdiff_t>(kTail.size())));
    Result<map::MapFileLayout> again = map::readMapFileLayout(edited);
    REQUIRE(again);
    CHECK(again->main.headerOffset == layout->main.headerOffset);
    CHECK(again->tail == layout->tail + 7);
    REQUIRE(again->main.size() == 4);
    CHECK(container::readLengthString(edited, again->main.entries[3]) == "D1_TEST_LONGER");
    for (size_t k = 0; k < 3; ++k) {
        INFO(k);
        CHECK(entryData(edited, again->main.entries[k]) == entryData(original, layout->main.entries[k]));
    }

    // the old bytes put back give the file back
    const std::vector<container::ChainStep> back{{again->main, 3}};
    Result<container::EntryReplacement> restored =
        map::replaceEntryInMapFile(edited, back, entryData(original, layout->main.entries[3]));
    REQUIRE(restored);
    CHECK(restored->bytes == original);
}

TEST_CASE("an entry of the header list of a map is replaced with the main list written back",
          "[container][writer][map]")
{
    const Bytes original = tailedMap();
    Result<map::MapFileLayout> layout = map::readMapFileLayout(original);
    REQUIRE(layout);
    REQUIRE(layout->header.entries.back().id == 30);
    const auto mainHead = static_cast<std::ptrdiff_t>(layout->main.headerOffset);

    // the title, the last entry of the header list, grows by four characters
    const std::vector<container::ChainStep> inHeader{{layout->header, layout->header.size() - 1}};
    Result<container::EntryReplacement> retitled =
        map::replaceEntryInMapFile(original, inHeader, lengthString("Test Map Two"));
    REQUIRE(retitled);
    REQUIRE(retitled->bytes.size() == original.size() + 4);
    CHECK(std::equal(original.begin(), original.begin() + static_cast<std::ptrdiff_t>(map::kMapHeadSize),
                     retitled->bytes.begin()));
    CHECK(std::equal(original.begin() + mainHead, original.end(), retitled->bytes.begin() + mainHead + 4));
    Result<map::MapFileLayout> header = map::readMapFileLayout(retitled->bytes);
    REQUIRE(header);
    CHECK(container::readLengthString(retitled->bytes, header->header.entries.back()) == "Test Map Two");
}

TEST_CASE("a map edit whose chain starts below the two lists is refused", "[container][writer][map]")
{
    const Bytes original = tailedMap();
    Result<map::MapFileLayout> layout = map::readMapFileLayout(original);
    REQUIRE(layout);
    std::optional<container::List> terrain = container::parseList(original, layout->main.entries[0]);
    REQUIRE(terrain);
    const std::vector<container::ChainStep> nested{{*terrain, 0}};
    Result<container::EntryReplacement> refused = map::replaceEntryInMapFile(original, nested, Bytes{1, 0, 0, 0});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("header list or at its main list") != std::string::npos);
}

TEST_CASE("a bare list comes back whole", "[container][writer]")
{
    ListBuilder fields;
    fields.add(3020, maps::f32Bytes(40.0f));
    fields.add(3021, maps::f32Bytes(60.0f));
    fields.add(3022, Bytes{40, 60, 80, 0});
    const Bytes data = fields.build();
    REQUIRE(data[0] == 128);
    std::optional<container::List> list = container::parseList(data, Span{0, data.size()});
    REQUIRE(list);
    Result<Bytes> written = container::writeBareList(*list, data);
    REQUIRE(written);
    CHECK(*written == data);
}

namespace {

/// Every list of a file the descent reaches, written back and compared.
/// A list is checked once however many paths reach it; its bytes are
/// compared whole up to one megabyte and by header above that, where the
/// data is a copy by construction and the file itself is compared whole.
class RoundTripCensus
{
public:
    struct Totals
    {
        size_t files = 0;
        size_t lists = 0;
        size_t mismatches = 0;
        size_t entries = 0;
        size_t byteEntries = 0;
        size_t wideEntries = 0;
        size_t ruleBreaks = 0; // entries whose section contradicts fitsBytePair
        size_t formBreaks = 0; // big lists without a wide entry
        size_t emptyLists = 0;
        size_t bigLists = 0;
        size_t maxBytePairs = 0;    // the fullest byte section met
        size_t offsetTies = 0;      // lists with two entries at one offset
        size_t repeatedIds = 0;     // lists with an id twice
        size_t gapsAfterHeader = 0; // lists whose first entry does not start at offset 0
        size_t typedNotList = 0;    // fields the schema types as a list that are none
        size_t recordsNoSchema = 0; // records of a class the schema does not name
        u64 fileBytes = 0;
        u64 headerBytes = 0;
        u64 typedLeafBytes = 0;
        std::map<size_t, size_t> listsByDepth;
        std::map<std::string, size_t> notListByField; // "class.path" of the typed fields that are none
        std::map<std::string, size_t> noSchemaByClass;
    };

    void beginFile(const std::filesystem::path& path, ByteSpan file)
    {
        m_path = path;
        m_file = file;
        m_seenLists.clear();
        m_seenLeaves.clear();
        m_spans.clear();
        ++m_totals.files;
        m_totals.fileBytes += file.size();
    }

    /// The nesting of the checked lists, counted once the file is done: the
    /// depth of a list is the number of checked lists around it.
    void endFile()
    {
        std::sort(m_spans.begin(), m_spans.end(), [](const Span& a, const Span& b) {
            return a.offset != b.offset ? a.offset < b.offset : a.end > b.end;
        });
        std::vector<u64> open;
        for (const Span& span : m_spans) {
            while (!open.empty() && open.back() <= span.offset) {
                open.pop_back();
            }
            ++m_totals.listsByDepth[open.size()];
            open.push_back(span.end);
        }
    }

    void check(const container::List& list)
    {
        if (!m_seenLists.insert(list.headerOffset).second) {
            return;
        }
        ++m_totals.lists;
        m_spans.push_back(Span{list.headerOffset, list.bounds.end});
        m_totals.headerBytes += list.dataBase - list.headerOffset;
        m_totals.entries += list.entries.size();
        bool anyWide = false;
        size_t bytePairs = 0;
        bool ties = false;
        bool repeated = false;
        std::set<u32> ids;
        for (size_t i = 0; i < list.entries.size(); ++i) {
            const container::Entry& e = list.entries[i];
            anyWide = anyWide || e.wide;
            bytePairs += e.wide ? 0 : 1;
            m_totals.byteEntries += e.wide ? 0 : 1;
            m_totals.wideEntries += e.wide ? 1 : 0;
            if (e.wide == container::fitsBytePair(e.id, e.offset() - list.dataBase)) {
                ++m_totals.ruleBreaks;
                note("rule", list, e.id);
            }
            ties = ties || (i > 0 && e.offset() == list.entries[i - 1].offset());
            repeated = repeated || !ids.insert(e.id).second;
        }
        m_totals.maxBytePairs = std::max(m_totals.maxBytePairs, bytePairs);
        if (ties) {
            ++m_totals.offsetTies;
            note("tie", list, 0);
        }
        if (repeated) {
            ++m_totals.repeatedIds;
            note("repeated", list, 0);
        }
        if (!list.entries.empty() && list.entries.front().offset() != list.dataBase) {
            ++m_totals.gapsAfterHeader;
            note("gap", list, 0);
        }
        if (list.type == 0) {
            ++m_totals.emptyLists;
        }
        if (list.type >= 128) {
            ++m_totals.bigLists;
            if (!anyWide) {
                ++m_totals.formBreaks;
                note("form", list, 0);
            }
        }
        const u64 size = list.bounds.end - list.headerOffset;
        Result<Bytes> written =
            size <= (1u << 20) ? container::writeList(list, m_file) : container::listHeaderBytes(list);
        const u64 compared = size <= (1u << 20) ? size : list.dataBase - list.headerOffset;
        if (!written || written->size() != compared ||
            std::memcmp(written->data(), m_file.data() + list.headerOffset, static_cast<size_t>(compared)) != 0) {
            ++m_totals.mismatches;
            note("mismatch", list, 0);
        }
    }

    /// A record reached below `owner` by the field `where`: its list, then
    /// the fields of its class unless the walk of the owner already visits
    /// the class.
    void record(const container::Record& record, const lab::ClassSchema& owner, const std::string& where)
    {
        const lab::ClassSchema* schema = lab::classSchema(record.flag, owner.scope);
        if (schema == nullptr) {
            ++m_totals.recordsNoSchema;
            ++m_totals.noSchemaByClass[record.flagText() + " in " + where];
            check(record.list);
            return;
        }
        if (schema->outer == owner.name) {
            return;
        }
        descend(*schema, record.list);
    }

    /// The lists the schema knows below `list` read as `schema`: every list on
    /// the way to a named field, the fields typed as lists, the wrapped
    /// records of the Records fields and the records nested by class.
    void descend(const lab::ClassSchema& schema, const container::List& list)
    {
        lab::visitSchema(
            m_file, schema, list,
            [&](const lab::ClassSchema& owner, const lab::FieldEntry& field, const container::Entry& entry) {
                switch (field.type) {
                case lab::FieldType::List:
                case lab::FieldType::Ref:
                case lab::FieldType::Empty: typedList(entry, owner, field); break;
                case lab::FieldType::Record: typedRecord(entry, owner, field); break;
                case lab::FieldType::Records: typedRecords(entry, owner, field); break;
                default:
                    if (m_seenLeaves.insert(entry.offset()).second) {
                        m_totals.typedLeafBytes += entry.size();
                    }
                    break;
                }
            },
            [&](const lab::ClassSchema&, const container::List& inner) { check(inner); });
    }

    /// `list { 1 -> list of records }`: the wrapper, the record list, the records.
    void wrappedRecords(const container::List& wrapper, const lab::ClassSchema& owner, const std::string& where)
    {
        check(wrapper);
        for (const container::Entry& inner : wrapper.entries) {
            std::optional<container::List> records = container::parseList(m_file, inner);
            if (!records) {
                notList(where + "/" + std::to_string(inner.id));
                continue;
            }
            recordList(*records, owner, where + "/" + std::to_string(inner.id));
        }
    }

    /// A list whose entries are records.
    void recordList(const container::List& records, const lab::ClassSchema& owner, const std::string& where)
    {
        check(records);
        for (const container::Entry& e : records.entries) {
            std::optional<container::Record> parsed = container::parseRecord(m_file, e);
            if (!parsed) {
                notList(where + "/*");
                continue;
            }
            record(*parsed, owner, where);
        }
    }

    void leaf(const container::Entry& entry)
    {
        if (m_seenLeaves.insert(entry.offset()).second) {
            m_totals.typedLeafBytes += entry.size();
        }
    }

    [[nodiscard]] const Totals& totals() const { return m_totals; }
    [[nodiscard]] const std::vector<std::string>& notes() const { return m_notes; }

private:
    static std::string fieldKey(const lab::ClassSchema& owner, const lab::FieldEntry& field)
    {
        return std::string(owner.name) + "." + std::string(field.path);
    }

    void notList(const std::string& key)
    {
        ++m_totals.typedNotList;
        ++m_totals.notListByField[key];
    }

    void typedList(const container::Entry& entry, const lab::ClassSchema& owner, const lab::FieldEntry& field)
    {
        if (std::optional<container::List> inner = container::parseList(m_file, entry)) {
            check(*inner);
        } else {
            notList(fieldKey(owner, field));
        }
    }

    void typedRecord(const container::Entry& entry, const lab::ClassSchema& owner, const lab::FieldEntry& field)
    {
        if (std::optional<container::Record> parsed = container::parseRecord(m_file, entry)) {
            record(*parsed, owner, fieldKey(owner, field));
        } else {
            notList(fieldKey(owner, field));
        }
    }

    /// A Records field names the wrapper `{1 -> records}`, or the record
    /// list itself when the schema path ends on the 1 (the events of an
    /// action, the types of an effect, the quests of the quest file).
    void typedRecords(const container::Entry& entry, const lab::ClassSchema& owner, const lab::FieldEntry& field)
    {
        std::optional<container::List> list = container::parseList(m_file, entry);
        if (!list) {
            notList(fieldKey(owner, field));
            return;
        }
        const std::string_view path = field.path;
        if (path == "1" || (path.size() > 2 && path.substr(path.size() - 2) == "/1")) {
            recordList(*list, owner, fieldKey(owner, field));
        } else {
            wrappedRecords(*list, owner, fieldKey(owner, field));
        }
    }

    void note(const char* what, const container::List& list, u32 id)
    {
        if (m_notes.size() < 40) {
            m_notes.push_back(std::string(what) + " " + file::toUtf8(m_path.filename()) + " @" +
                              std::to_string(list.headerOffset) + " type " + std::to_string(list.type) + " id " +
                              std::to_string(id));
        }
    }

    std::filesystem::path m_path;
    ByteSpan m_file;
    std::unordered_set<u64> m_seenLists;
    std::unordered_set<u64> m_seenLeaves;
    std::vector<Span> m_spans;
    Totals m_totals;
    std::vector<std::string> m_notes;
};

/// The top level of a pack as the sheet lays it out: the items with a fixed
/// meaning, the namespaces, and on the system pack the data tables.
void descendPack(RoundTripCensus& census, const container::Pack& pack, bool systemPack)
{
    const ByteSpan file = pack.bytes();
    const lab::ClassSchema& packSchema = *lab::classSchema("pack");
    const lab::ClassSchema& namespaceSchema = *lab::classSchema("packNamespace");
    const container::List& top = pack.topList();
    census.check(top);
    for (const container::Entry& item : top.entries) {
        switch (item.id) {
        case container::packItem::kRecords:
            if (std::optional<container::List> wrapper = container::parseList(file, item)) {
                census.wrappedRecords(*wrapper, packSchema, "pack.26");
            }
            break;
        case container::packItem::kEditorXml:
            if (std::optional<container::List> xml = container::parseList(file, item)) {
                census.check(*xml);
                for (const container::Entry& field : xml->entries) {
                    census.leaf(field);
                }
            }
            break;
        case 18:
        case container::packItem::kTag:
        case container::packItem::kPackId:
        case 21:
        case container::packItem::kTitle:
        case 27:
        case container::kConsoleMarkerItem: census.leaf(item); break;
        default:
            if (systemPack && item.id >= 60 && item.id <= 91) {
                break; // the data tables, walked below with their own schema
            }
            if (std::optional<container::List> ns = container::parseList(file, item)) {
                census.descend(namespaceSchema, *ns);
            }
            break;
        }
    }
    if (systemPack) {
        census.descend(*lab::classSchema("systemTables"), top);
    }
}

} // namespace

TEST_CASE("every list-based file of the installation round-trips byte for byte", "[container][writer][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::vector<std::filesystem::path> packs;
    std::vector<std::filesystem::path> maps;
    std::vector<std::filesystem::path> bareLists;
    std::set<std::filesystem::path> consolePacks;
    for (const auto& item : std::filesystem::recursive_directory_iterator(root)) {
        if (!item.is_regular_file()) {
            continue;
        }
        Bytes head(512);
        std::ifstream in(item.path(), std::ios::binary);
        in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
        head.resize(static_cast<size_t>(in.gcount()));
        switch (container::detectFileKind(head, item.file_size())) {
        case container::FileKind::ResourcePack: packs.push_back(item.path()); break;
        case container::FileKind::PackedPack:
            packs.push_back(item.path());
            consolePacks.insert(item.path());
            break;
        case container::FileKind::MapFile: maps.push_back(item.path()); break;
        case container::FileKind::BareList: bareLists.push_back(item.path()); break;
        default: break;
        }
    }
    std::sort(packs.begin(), packs.end());
    std::sort(maps.begin(), maps.end());
    CHECK(packs.size() == 204); // 192 packs, the five diffuse2..6.clr stubs, seven console packs
    CHECK(consolePacks.size() == 7);
    CHECK(maps.size() == 37);
    CHECK(bareLists.size() == 2);

    RoundTripCensus census;
    size_t wholeFileMismatches = 0;
    size_t packsWithTail = 0;
    for (const std::filesystem::path& path : packs) {
        INFO(file::toUtf8(path));
        Result<container::Pack> pack = container::Pack::open(path);
        REQUIRE(pack);
        const ByteSpan bytes = pack->bytes();
        packsWithTail += container::hasFileTail(bytes) ? 1 : 0;
        CHECK(pack->topList().bounds.end == bytes.size() - container::FileTail::kSize);
        // the payload size of every pack is the size of its top list
        CHECK(pack->header().payloadSize == bytes.size() - container::PackHeader::kSize - container::FileTail::kSize);
        Result<Bytes> written = container::writePack(*pack);
        REQUIRE(written);
        if (written->size() != bytes.size() || std::memcmp(written->data(), bytes.data(), bytes.size()) != 0) {
            ++wholeFileMismatches;
            CHECK(file::toUtf8(path.filename()) == "round-trips");
        }
        census.beginFile(path, bytes);
        descendPack(census, *pack, path.filename() == "System.psp");
        census.endFile();
    }
    CHECK(packsWithTail == packs.size());

    size_t mapsWithTail = 0;
    size_t headsOfTheCommonForm = 0;
    size_t headerListsEndingAtTheMainList = 0;
    for (const std::filesystem::path& path : maps) {
        INFO(file::toUtf8(path));
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        REQUIRE(layout);
        mapsWithTail += container::hasFileTail(bytes) ? 1 : 0;
        CHECK(layout->tail == container::listsEnd(bytes));
        // the head: the common form on every map but the player map
        static const u8 kCommonHead[] = {1, 0, 0, 0x11, 0, 0x46, 0};
        headsOfTheCommonForm += std::memcmp(bytes.data() + 0x24, kCommonHead, sizeof(kCommonHead)) == 0 ? 1 : 0;
        // the last entry of the header list ends where the main list starts:
        // the display name string, or the four bytes of the height on a sub map
        const container::Entry& last = layout->header.entries.back();
        u64 naturalEnd = last.offset() + 4;
        if (last.id == 30) {
            naturalEnd += static_cast<u64>(container::readI32(bytes, last));
        }
        headerListsEndingAtTheMainList += naturalEnd == layout->main.headerOffset ? 1 : 0;
        Result<Bytes> written = map::writeMapFile(*layout, bytes);
        REQUIRE(written);
        if (*written != *data) {
            ++wholeFileMismatches;
            CHECK(file::toUtf8(path.filename()) == "round-trips");
        }
        census.beginFile(path, bytes);
        census.descend(*lab::classSchema("mapHeader"), layout->header);
        census.descend(*lab::classSchema("map"), layout->main);
        census.endFile();
    }
    CHECK(mapsWithTail == 36);
    CHECK(headsOfTheCommonForm == 36);
    CHECK(headerListsEndingAtTheMainList == 37);

    for (const std::filesystem::path& path : bareLists) {
        INFO(file::toUtf8(path));
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        CHECK_FALSE(container::hasFileTail(bytes));
        std::optional<container::List> list = container::parseList(bytes, Span{0, bytes.size()});
        REQUIRE(list);
        Result<Bytes> written = container::writeBareList(*list, bytes);
        REQUIRE(written);
        if (*written != *data) {
            ++wholeFileMismatches;
            CHECK(file::toUtf8(path.filename()) == "round-trips");
        }
        const lab::ClassSchema* schema = lab::fileSchema(container::FileKind::BareList, file::extension(path));
        REQUIRE(schema != nullptr);
        census.beginFile(path, bytes);
        census.descend(*schema, *list);
        census.endFile();
    }

    const RoundTripCensus::Totals& t = census.totals();
    for (const std::string& note : census.notes()) {
        UNSCOPED_INFO(note);
    }
    if (const char* out = std::getenv("TH_WRITER_OUT")) {
        std::ofstream report(out, std::ios::binary);
        report << "files " << t.files << " bytes " << t.fileBytes << "\n"
               << "lists " << t.lists << " mismatches " << t.mismatches << " header bytes " << t.headerBytes
               << " typed leaf bytes " << t.typedLeafBytes << "\n"
               << "entries " << t.entries << " byte " << t.byteEntries << " wide " << t.wideEntries << " rule breaks "
               << t.ruleBreaks << "\n"
               << "big lists " << t.bigLists << " form breaks " << t.formBreaks << " empty lists " << t.emptyLists
               << " max byte pairs " << t.maxBytePairs << "\n"
               << "offset ties " << t.offsetTies << " repeated ids " << t.repeatedIds << " gaps after a header "
               << t.gapsAfterHeader << "\n"
               << "typed as a list but none " << t.typedNotList << " records without a schema " << t.recordsNoSchema
               << "\n";
        for (const auto& [depth, count] : t.listsByDepth) {
            report << "depth " << depth << ": " << count << "\n";
        }
        for (const auto& [key, count] : t.notListByField) {
            report << "not a list: " << key << " " << count << "\n";
        }
        for (const auto& [key, count] : t.noSchemaByClass) {
            report << "no schema: " << key << " " << count << "\n";
        }
        for (const std::string& note : census.notes()) {
            report << note << "\n";
        }
    }
    CHECK(wholeFileMismatches == 0);
    CHECK(t.files == 243);
    CHECK(t.mismatches == 0);
    CHECK(t.ruleBreaks == 0);
    CHECK(t.formBreaks == 0);
    CHECK(t.gapsAfterHeader == 0);
    CHECK(t.maxBytePairs < 127);
    CHECK(t.lists > 1900000);
    CHECK(t.entries > 7000000);
}
