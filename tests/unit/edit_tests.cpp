// The edit primitive: one entry of a file replaced and every list above it
// laid out again, and `lab set` on top of it, which finds a field by its
// schema path and reads the value by its schema type. The synthetic cases
// build a pack and a map whose lists follow the rule of the game's writer, so
// an edit that is undone gives the file back byte for byte; the [game] cases
// write the three files of the in-game checks from the installation and read
// them back.

#include "effect_builders.hpp"
#include "lzx_builders.hpp"
#include "map_builders.hpp"
#include "mini_pack.hpp"
#include "text_builders.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/writer.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/geometry/loader.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/schema.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/references.hpp>
#include <th/text/localisation.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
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

/// A list laid out by the rule of the game's writer: a byte pair for every
/// entry whose id is below 128 and whose offset is below 256, an i32 pair for
/// the rest, and the big header exactly when one entry needs an i32 pair. The
/// ListBuilder of the other tests puts every entry of a big list in the i32
/// pairs, which no file of the game does.
class RuleList
{
public:
    RuleList& add(u32 id, ByteSpan bytes)
    {
        m_entries.push_back({id, Bytes(bytes.begin(), bytes.end())});
        return *this;
    }
    RuleList& add(u32 id, const Bytes& bytes) { return add(id, ByteSpan(bytes)); }
    RuleList& addList(u32 id, const RuleList& nested) { return add(id, nested.build()); }

    [[nodiscard]] Bytes build() const
    {
        std::vector<std::pair<u32, u64>> narrow;
        std::vector<std::pair<u32, u64>> wide;
        u64 offset = 0;
        for (const Item& e : m_entries) {
            (e.id < 128 && offset < 256 ? narrow : wide).emplace_back(e.id, offset);
            offset += e.bytes.size();
        }
        REQUIRE(narrow.size() <= 127);
        ByteWriter w;
        if (wide.empty()) {
            w.u8v(static_cast<u8>(narrow.size()));
        } else {
            w.u8v(static_cast<u8>(128 + narrow.size()));
            w.i32v(static_cast<i32>(wide.size()));
        }
        for (const auto& [id, at] : narrow) {
            w.u8v(static_cast<u8>(id));
            w.u8v(static_cast<u8>(at));
        }
        for (const auto& [id, at] : wide) {
            w.i32v(static_cast<i32>(id));
            w.i32v(static_cast<i32>(at));
        }
        for (const Item& e : m_entries) {
            w.bytes(e.bytes);
        }
        return w.take();
    }

private:
    struct Item
    {
        u32 id;
        Bytes bytes;
    };
    std::vector<Item> m_entries;
};

/// A string the way most of the game's strings are stored: the i32 length
/// counts the NUL that closes the text.
Bytes nulString(std::string_view text)
{
    ByteWriter w;
    w.i32v(static_cast<i32>(text.size() + 1));
    w.bytes(text.data(), text.size());
    w.u8v(0);
    return w.take();
}

Bytes f32Of(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

Bytes recordOf(const std::array<u8, 4>& flag, const RuleList& fields)
{
    Bytes out(flag.begin(), flag.end());
    const Bytes list = fields.build();
    out.insert(out.end(), list.begin(), list.end());
    return out;
}

/// An object template of kind 70 the way a namespace keeps one.
Bytes templateRecord(std::string_view chunk, std::string_view name, u32 globalId, f32 minScale, f32 maxScale)
{
    RuleList model;
    model.add(20, nulString("[]OBJ\\0"));
    model.add(21, nulString("Oak"));
    RuleList fields;
    fields.add(20, nulString(chunk));
    fields.add(21, nulString(name));
    fields.add(22, i32Bytes(static_cast<i32>(globalId)));
    fields.addList(31, model);
    fields.add(33, f32Of(200.0f));
    fields.add(36, f32Of(minScale));
    fields.add(37, f32Of(maxScale));
    fields.add(19, i32Bytes(-1));
    fields.add(1, Bytes{0});
    return recordOf({11, 70, 70, 0}, fields);
}

/// `list { 1 -> list of records }`, laid out by the rule.
RuleList wrappedRule(const std::vector<Bytes>& records)
{
    RuleList inner;
    for (size_t i = 0; i < records.size(); ++i) {
        inner.add(static_cast<u32>(i), records[i]);
    }
    RuleList outer;
    outer.addList(1, inner);
    return outer;
}

const std::string kSheetText = texts::workbook(texts::dictionaryRows());

/// Item 28: {10 source path, 11 size, 12 the text and its NUL}.
RuleList textBlock(std::string_view text)
{
    Bytes body(text.begin(), text.end());
    body.push_back(0);
    RuleList block;
    block.add(10, nulString("D:\\Text\\Edit.xml"));
    block.add(11, i32Bytes(static_cast<i32>(body.size())));
    block.add(12, body);
    return block;
}

const Bytes kTail = {0xEF, 0xBE, 0xAD, 0xDE, 0xAF, 0xDE, 0xED, 0xFE, 0x44, 0x33, 0x22, 0x11, 0x0C, 0x01, 0, 0};

/// A pack the way the game writes one: the header with the payload size of
/// its top list, the top list, the tail. The items: 19, 20, the title, two
/// templates in namespace 23, the records of the mini pack in item 26 and a
/// text block in item 28; every list on the way to a template or the text
/// follows the rule of the game's writer.
Bytes editPack()
{
    RuleList ns;
    ns.add(20, nulString("15"));
    ns.addList(21, wrappedRule({templateRecord("[15]0\\0", "Oak A - Brown", 0x00400000u, 0.9f, 1.1f),
                                templateRecord("[15]0\\1", "Oak B - Brown", 0x00400001u, 0.8f, 1.2f)}));
    RuleList top;
    top.add(19, i32Bytes(2));
    top.add(20, i32Bytes(1));
    top.add(22, nulString("Edit Pack"));
    top.addList(23, ns);
    top.addList(26, wrappedRule({skinMeshRecord(), diffuseTextureRecord(), materialRecord(diffuseMaterial()),
                                 modelRecordBytes(), clipAnimationRecord()}));
    top.addList(28, textBlock(kSheetText));
    const Bytes list = top.build();

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(1);
    w.u32v(static_cast<u32>(list.size()));
    w.fixedString("Edit Pack", container::PackHeader::kTitleSize);
    w.bytes(list);
    w.bytes(kTail);
    return w.take();
}

/// A map with two entities in BASE and one in a second group, and the tail.
Bytes editMap()
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock({{"BASE",
                                     {maps::entityRecord(70, 11, Vec3{10.0f, 1.0f, 20.0f}, 0),
                                      maps::zoneRecord(12, 0x04400083u, "PQ_BLOCKER_01", Vec3{30.0f, 2.0f, 40.0f})}},
                                    {"CS1_ON", {maps::entityRecord(70, 13, Vec3{5.0f, 1.0f, 5.0f}, 0)}}}));
    maps::addStartCamera(main);
    Bytes file = maps::mapFileOf(main);
    file.insert(file.end(), kTail.begin(), kTail.end());
    return file;
}

lab::EditableFile open(const Bytes& data, std::string_view extension)
{
    Result<lab::EditableFile> file = lab::openEditable(data, extension);
    INFO((file ? std::string() : file.error().message));
    REQUIRE(file);
    return std::move(*file);
}

const container::AssetRecord* recordByChunk(const container::Pack& pack, std::string_view chunk)
{
    for (const container::Entry& item : pack.topList().entries) {
        for (const container::AssetRecord& record : pack.recordsOf(item.id)) {
            if (record.chunk == chunk) {
                return &record;
            }
        }
    }
    return nullptr;
}

Span spanOfChunk(const Bytes& data, std::string_view chunk)
{
    Result<container::Pack> pack = container::Pack::fromMemory(data);
    REQUIRE(pack);
    const container::AssetRecord* record = recordByChunk(*pack, chunk);
    REQUIRE(record != nullptr);
    return record->span;
}

lab::RecordPlace recordAt(const lab::EditableFile& file, Span record, lab::Scope scope)
{
    Result<lab::RecordPlace> found = lab::findRecord(file, record, scope);
    INFO((found ? std::string() : found.error().message));
    REQUIRE(found);
    return std::move(*found);
}

lab::FieldPlace placeOf(const lab::EditableFile& file, Span record, lab::Scope scope, std::string_view path)
{
    Result<lab::FieldPlace> place = lab::placeInRecord(file, recordAt(file, record, scope), path);
    INFO((place ? std::string() : place.error().message));
    REQUIRE(place);
    return std::move(*place);
}

lab::FieldEdit set(const lab::EditableFile& file, const lab::FieldPlace& place, std::string text, bool fromFile = false)
{
    Result<lab::FieldEdit> edit = lab::setField(file, place, lab::EditValue{std::move(text), fromFile});
    INFO((edit ? std::string() : edit.error().message));
    REQUIRE(edit);
    return std::move(*edit);
}

ByteSpan bytesOf(ByteSpan file, const container::Entry& entry)
{
    return file.subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
}

bool sameBytes(ByteSpan a, ByteSpan b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
}

/// What the edit promises about the bytes: along the route of the field every
/// entry but the one the route goes on through holds what it held (`alsoChanged`
/// names the ids of the last list that may differ as well, a size field), the
/// bytes in front of every list are the same, a list whose offsets moved obeys
/// the rule of the two sections and every other list keeps its header.
void checkOnlyTheRouteChanged(const lab::EditableFile& before, const lab::EditableFile& after,
                              const lab::FieldPlace& place, const std::vector<container::ListChange>& lists,
                              const std::vector<u32>& alsoChanged = {})
{
    Result<std::vector<container::ChainStep>> a = lab::chainOf(before, place);
    Result<std::vector<container::ChainStep>> b = lab::chainOf(after, place);
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(a->size() == b->size());
    REQUIRE(lists.size() == a->size());
    for (size_t k = 0; k < a->size(); ++k) {
        const container::List& old = (*a)[k].list;
        const container::List& now = (*b)[k].list;
        REQUIRE(old.entries.size() == now.entries.size());
        for (size_t i = 0; i < old.entries.size(); ++i) {
            CHECK(old.entries[i].id == now.entries[i].id);
            const bool last = k + 1 == a->size();
            if (i == (*a)[k].entry ||
                (last && std::find(alsoChanged.begin(), alsoChanged.end(), old.entries[i].id) != alsoChanged.end())) {
                continue;
            }
            CHECK(sameBytes(bytesOf(before.bytes(), old.entries[i]), bytesOf(after.bytes(), now.entries[i])));
        }
        if (k > 0) {
            const container::Entry& oldHolder = (*a)[k - 1].list.entries[(*a)[k - 1].entry];
            const container::Entry& newHolder = (*b)[k - 1].list.entries[(*b)[k - 1].entry];
            CHECK(sameBytes(before.bytes().subspan(static_cast<size_t>(oldHolder.offset()),
                                                   static_cast<size_t>(old.headerOffset - oldHolder.offset())),
                            after.bytes().subspan(static_cast<size_t>(newHolder.offset()),
                                                  static_cast<size_t>(now.headerOffset - newHolder.offset()))));
        }
        if (lists[k].relaid) {
            for (const container::Entry& e : now.entries) {
                CHECK(e.wide == !container::fitsBytePair(e.id, e.offset() - now.dataBase));
            }
        } else {
            CHECK(sameBytes(before.bytes().subspan(static_cast<size_t>(old.headerOffset),
                                                   static_cast<size_t>(old.dataBase - old.headerOffset)),
                            after.bytes().subspan(static_cast<size_t>(now.headerOffset),
                                                  static_cast<size_t>(now.dataBase - now.headerOffset))));
        }
        CHECK(lists[k].newSize == now.bounds.end - now.headerOffset);
        CHECK(lists[k].oldSize == old.bounds.end - old.headerOffset);
    }
}

/// The pack around the top list: the header but its payload size, which is
/// the size of the top list, and the tail.
void checkPackFrame(const Bytes& before, const Bytes& after)
{
    REQUIRE(after.size() > container::PackHeader::kSize + container::FileTail::kSize);
    CHECK(std::equal(before.begin(), before.begin() + 12, after.begin()));
    CHECK(std::equal(before.begin() + 16, before.begin() + 176, after.begin() + 16));
    CHECK(std::equal(before.end() - 16, before.end(), after.end() - 16));
    u32 payload = 0;
    std::memcpy(&payload, after.data() + 12, 4);
    CHECK(payload == after.size() - container::PackHeader::kSize - container::FileTail::kSize);
}

/// Every record of the pack but `edited` holds the same bytes in both.
void checkOtherRecordsUnchanged(const Bytes& before, const Bytes& after, std::string_view edited)
{
    Result<container::Pack> a = container::Pack::fromMemory(before);
    Result<container::Pack> b = container::Pack::fromMemory(after);
    REQUIRE(a);
    REQUIRE(b);
    size_t compared = 0;
    for (const container::Entry& item : a->topList().entries) {
        const std::vector<container::AssetRecord>& old = a->recordsOf(item.id);
        const std::vector<container::AssetRecord>& now = b->recordsOf(item.id);
        REQUIRE(old.size() == now.size());
        for (size_t i = 0; i < old.size(); ++i) {
            CHECK(old[i].chunk == now[i].chunk);
            if (old[i].chunk != edited) {
                CHECK(sameBytes(a->recordBytes(old[i]), b->recordBytes(now[i])));
                ++compared;
            }
        }
    }
    CHECK(compared > 0);
}

f32 f32At(const lab::EditableFile& editable, const lab::FieldPlace& place)
{
    Result<Bytes> bytes = lab::fieldBytes(editable, place);
    REQUIRE(bytes);
    REQUIRE(bytes->size() == 4);
    f32 value = 0.0f;
    std::memcpy(&value, bytes->data(), 4);
    return value;
}

} // namespace

TEST_CASE("a string of a template made longer and shorter lays out every list above it", "[lab][edit]")
{
    const Bytes original = editPack();
    const lab::EditableFile file = open(original, "prp");
    const lab::FieldPlace place = placeOf(file, spanOfChunk(original, "[15]0\\0"), lab::Scope::Pack, "21");
    CHECK(place.schema->name == "objectTemplate");
    CHECK(std::string(place.field->name) == "name");

    for (const std::string& name : {std::string("Oak A - Brown (TowerHeart, a longer name)"), std::string("Oak")}) {
        INFO(name);
        const lab::FieldEdit edit = set(file, place, name);
        CHECK(edit.oldValue == "Oak A - Brown");
        CHECK(edit.newValue == name);
        // the top list, the namespace, its wrapper, the record list, the record
        REQUIRE(edit.lists.size() == 5);
        const i64 delta = static_cast<i64>(name.size()) - static_cast<i64>(std::string_view("Oak A - Brown").size());
        CHECK(static_cast<i64>(edit.lists.back().newSize) - static_cast<i64>(edit.lists.back().oldSize) == delta);
        CHECK(static_cast<i64>(edit.newSize) - static_cast<i64>(original.size()) ==
              static_cast<i64>(edit.lists[0].newSize) - static_cast<i64>(edit.lists[0].oldSize));
        // item 26 lies behind the namespace: the longer name pushes it past
        // byte 255 of the top list, so it takes an i32 pair, six bytes more
        CHECK(edit.lists[0].relaid);
        CHECK(edit.lists[0].formChanged == (delta > 0));

        const lab::EditableFile written = open(edit.file, "prp");
        checkOnlyTheRouteChanged(file, written, place, edit.lists);
        checkPackFrame(original, edit.file);
        checkOtherRecordsUnchanged(original, edit.file, "[15]0\\0");

        // the length counts the NUL, as the stored one did
        Result<Bytes> stored = lab::fieldBytes(written, place);
        REQUIRE(stored);
        CHECK(*stored == nulString(name));
        Result<container::Pack> pack = container::Pack::fromMemory(edit.file);
        REQUIRE(pack);
        const container::AssetRecord* record = recordByChunk(*pack, "[15]0\\0");
        REQUIRE(record != nullptr);
        CHECK(record->name == name);
        CHECK(recordByChunk(*pack, "[15]0\\1")->name == "Oak B - Brown");
    }
}

TEST_CASE("a float of a template and a vec3 of a map entity are written in place", "[lab][edit]")
{
    const Bytes pack = editPack();
    const lab::EditableFile packFile = open(pack, "prp");
    const lab::FieldPlace scale = placeOf(packFile, spanOfChunk(pack, "[15]0\\1"), lab::Scope::Pack, "maxScale");
    CHECK(scale.path == "37");
    const lab::FieldEdit doubled = set(packFile, scale, "2.4");
    CHECK(doubled.oldValue == "1.20000005");
    CHECK(doubled.newSize == pack.size());
    CHECK(std::none_of(doubled.lists.begin(), doubled.lists.end(),
                       [](const container::ListChange& c) { return c.relaid || c.formChanged; }));
    const lab::EditableFile scaled = open(doubled.file, "prp");
    CHECK(f32At(scaled, scale) == 2.4f);
    size_t differing = 0;
    for (size_t i = 0; i < pack.size(); ++i) {
        differing += pack[i] != doubled.file[i] ? 1 : 0;
    }
    CHECK(differing > 0);
    CHECK(differing <= 4);
    CHECK(doubled.warnings.empty());

    const Bytes map = editMap();
    const lab::EditableFile mapFile = open(map, "omp");
    Result<map::Map> parsed = map::parseMap(map);
    REQUIRE(parsed);
    REQUIRE(parsed->groups.size() == 2);
    const map::Entity& blocker = parsed->groups[0].entities[1];
    REQUIRE(blocker.id == 12);
    const lab::FieldPlace position = placeOf(mapFile, blocker.span, lab::Scope::Map, "20");
    CHECK(position.schema->name == "environmentZone");
    const lab::FieldEdit moved = set(mapFile, position, "34, 2, 40");
    CHECK(moved.oldValue == "30,2,40");
    CHECK(moved.newValue == "34,2,40");
    CHECK(moved.newSize == map.size());
    // the zone carries no navigation cell, so there is none to bring along
    // and nothing to warn about
    CHECK(moved.warnings.empty());
    CHECK(moved.recomputed.empty());

    Result<map::Map> reread = map::parseMap(moved.file);
    REQUIRE(reread);
    REQUIRE(reread->groups.size() == 2);
    for (size_t g = 0; g < 2; ++g) {
        REQUIRE(reread->groups[g].entities.size() == parsed->groups[g].entities.size());
        for (size_t e = 0; e < parsed->groups[g].entities.size(); ++e) {
            const map::Entity& old = parsed->groups[g].entities[e];
            const map::Entity& now = reread->groups[g].entities[e];
            CHECK(old.id == now.id);
            if (old.id == 12) {
                CHECK(now.position.x == 34.0f);
                CHECK(now.position.y == 2.0f);
                CHECK(now.scriptName == "PQ_BLOCKER_01");
            } else {
                CHECK(sameBytes(
                    ByteSpan(map).subspan(static_cast<size_t>(old.span.offset), static_cast<size_t>(old.span.size())),
                    ByteSpan(moved.file)
                        .subspan(static_cast<size_t>(now.span.offset), static_cast<size_t>(now.span.size()))));
            }
        }
    }
    const lab::EditableFile movedFile = open(moved.file, "omp");
    checkOnlyTheRouteChanged(mapFile, movedFile, position, moved.lists);
    // the head, the header list and the tail of the map
    CHECK(std::equal(map.begin(), map.begin() + static_cast<std::ptrdiff_t>(mapFile.tops[1].headerOffset),
                     moved.file.begin()));
    CHECK(std::equal(map.end() - 16, map.end(), moved.file.end() - 16));
}

TEST_CASE("a longer text in item 28 moves the size field with it", "[lab][edit]")
{
    const Bytes original = editPack();
    const lab::EditableFile file = open(original, "prp");
    Result<lab::FieldPlace> place = lab::placeInFile(file, "28/12");
    REQUIRE(place);
    const lab::FieldCodec codec = lab::codecOf(*place->schema, *place->field);
    CHECK(codec.textBlock);
    CHECK(codec.utf8);

    std::string longer = kSheetText;
    const size_t at = longer.find(">Second line<");
    REQUIRE(at != std::string::npos);
    longer.replace(at, 13, ">Second line, now with a caf\xC3\xA9 and \xE2\x80\x99 in UTF-8<");
    const lab::FieldEdit edit = set(file, *place, longer, true);
    CHECK(edit.oldValue == kSheetText);
    CHECK(edit.newValue == longer);
    REQUIRE(edit.recomputed.size() == 1);
    CHECK(edit.recomputed[0] == str::format("28/11 {} -> {}", kSheetText.size() + 1, longer.size() + 1));
    CHECK(edit.warnings.empty());

    const lab::EditableFile written = open(edit.file, "prp");
    checkOnlyTheRouteChanged(file, written, *place, edit.lists, {11});
    checkPackFrame(original, edit.file);
    checkOtherRecordsUnchanged(original, edit.file, "");
    Result<container::Pack> pack = container::Pack::fromMemory(edit.file);
    REQUIRE(pack);
    const std::optional<text::StoredText> block = text::storedTextBlock(*pack, container::packItem::kEditorXml);
    REQUIRE(block);
    REQUIRE(block->text.size() == longer.size() + 1);
    CHECK(block->text.back() == 0);
    Result<lab::FieldPlace> size = lab::placeInFile(written, "28/11");
    REQUIRE(size);
    Result<Bytes> sizeBytes = lab::fieldBytes(written, *size);
    REQUIRE(sizeBytes);
    CHECK(*sizeBytes == i32Bytes(static_cast<i32>(longer.size() + 1)));
    Result<text::StringTable> table =
        text::parseStringTable(std::string_view(reinterpret_cast<const char*>(block->text.data()), longer.size()));
    REQUIRE(table);
    const text::StringRow* row = table->find("200", "20");
    REQUIRE(row != nullptr);
    CHECK(row->in(text::Language::English) == "Second line, now with a caf\xC3\xA9 and \xE2\x80\x99 in UTF-8");
}

TEST_CASE("an offset pushed past 255 moves the entries behind it to the i32 pairs, and back", "[lab][edit]")
{
    const Bytes original = editPack();
    const lab::EditableFile file = open(original, "prp");
    const Span span = spanOfChunk(original, "[15]0\\0");
    const lab::FieldPlace place = placeOf(file, span, lab::Scope::Pack, "21");
    {
        Result<std::vector<container::ChainStep>> chain = lab::chainOf(file, place);
        REQUIRE(chain);
        const container::List& fields = chain->back().list;
        REQUIRE(fields.type < 128); // the record list starts small
    }

    const std::string longName(300, 'N');
    const lab::FieldEdit grown = set(file, place, longName);
    const container::ListChange& record = grown.lists.back();
    CHECK(record.relaid);
    CHECK(record.formChanged);
    CHECK(record.oldType < 128);
    CHECK(record.newType >= 128);
    CHECK(record.oldWide == 0);
    CHECK(record.newWide == 7); // 22, 31, 33, 36, 37, 19 and 1 lie past byte 255 now
    const lab::EditableFile big = open(grown.file, "prp");
    checkOnlyTheRouteChanged(file, big, place, grown.lists);
    checkOtherRecordsUnchanged(original, grown.file, "[15]0\\0");
    {
        Result<container::Pack> pack = container::Pack::fromMemory(grown.file);
        REQUIRE(pack);
        const container::AssetRecord* edited = recordByChunk(*pack, "[15]0\\0");
        REQUIRE(edited != nullptr);
        CHECK(edited->name == longName);
        CHECK(edited->record.list.type == 128 + 2);
        const container::Entry* maxScale = edited->record.list.find(37);
        REQUIRE(maxScale != nullptr);
        CHECK(container::readF32(grown.file, *maxScale) == 1.1f);
    }

    // the old name back: every list returns to the form it had, byte for byte
    const lab::FieldEdit back = set(big, place, "Oak A - Brown");
    CHECK(back.lists.back().formChanged);
    CHECK(back.lists.back().newType == record.oldType);
    CHECK(back.lists.back().newWide == 0);
    CHECK(back.file == original);
}

TEST_CASE("an edit three lists down a record of the main list lays out every list above it", "[container][edit]")
{
    // the material reference of the mesh: the top list, item 26, its record
    // list, the mesh record behind its class bytes, its payload 1, the
    // reference block 18 and its chunk 20
    const Bytes original = editPack();
    const lab::EditableFile file = open(original, "prp");
    lab::FieldPlace place;
    container::List list = file.tops[0];
    const auto step = [&](u32 id, u64 prefix, bool descend) {
        const auto at = std::find_if(list.entries.begin(), list.entries.end(),
                                     [id](const container::Entry& e) { return e.id == id; });
        REQUIRE(at != list.entries.end());
        place.route.push_back({static_cast<size_t>(at - list.entries.begin()), prefix});
        if (descend) {
            std::optional<container::List> inner =
                container::parseList(file.bytes(), Span{at->offset() + prefix, at->data.end});
            REQUIRE(inner);
            list = std::move(*inner);
        }
    };
    step(26, 0, true);
    step(1, 0, true);
    step(0, 4, true);
    step(1, 0, true);
    step(18, 0, true);
    step(20, 0, false);
    Result<std::vector<container::ChainStep>> chain = lab::chainOf(file, place);
    REQUIRE(chain);
    REQUIRE(chain->size() == 6);

    ByteWriter longer;
    longer.lengthString("[]MAT\\0 named at some length so that the entries behind it move");
    const u64 grown = longer.buffer().size() - 11; // the stored chunk is an i32 and seven bytes
    Result<container::EntryReplacement> replaced = container::replaceEntryInPack(file.bytes(), *chain, longer.buffer());
    INFO((replaced ? std::string() : replaced.error().message));
    REQUIRE(replaced);
    REQUIRE(replaced->lists.size() == 6);
    CHECK(replaced->bytes.size() == original.size() + replaced->lists[0].newSize - replaced->lists[0].oldSize);
    CHECK(replaced->lists.back().newSize == replaced->lists.back().oldSize + grown);
    // the lists with an entry behind the edited one move their offsets: the
    // reference block (21 behind 20), the record list (four records behind
    // the mesh) and the top list (28 behind 26); the wrapper, the record and
    // its payload hold the edited entry last and keep their headers
    const std::vector<bool> relaid{true, false, true, false, false, true};
    for (size_t k = 0; k < relaid.size(); ++k) {
        INFO(k);
        CHECK(replaced->lists[k].relaid == relaid[k]);
    }
    const lab::EditableFile written = open(replaced->bytes, "prp");
    checkOnlyTheRouteChanged(file, written, place, replaced->lists);
    checkPackFrame(original, replaced->bytes);
    checkOtherRecordsUnchanged(original, replaced->bytes, "[TEST]MESH\\1");

    // the mesh still loads: its vertices, its triangle and its material
    Result<container::Pack> edited = container::Pack::fromMemory(replaced->bytes);
    REQUIRE(edited);
    const geometry::GeometryLoader loader(*edited);
    Result<geometry::Mesh> loaded = loader.loadMesh("[TEST]MESH\\1");
    INFO((loaded ? std::string() : loaded.error().message));
    REQUIRE(loaded);
    CHECK(loaded->vertices.size() == 3);
    CHECK(loaded->indices.size() == 3);
    CHECK(loaded->materialName == "Material");
    const container::AssetRecord* record = edited->findRecord("[TEST]MESH\\1");
    REQUIRE(record != nullptr);
    const container::Entry* editedPayload = record->record.list.find(1);
    REQUIRE(editedPayload != nullptr);
    std::optional<container::List> geometry = container::parseList(edited->bytes(), *editedPayload);
    REQUIRE(geometry);
    std::optional<container::List> material = container::parseList(edited->bytes(), *geometry->find(18));
    REQUIRE(material);
    CHECK(container::readLengthString(edited->bytes(), *material->find(20)) ==
          "[]MAT\\0 named at some length so that the entries behind it move");
    CHECK(container::readLengthString(edited->bytes(), *material->find(21)) == "Material");
}

TEST_CASE("an edit the format cannot hold is refused", "[container][lab][edit]")
{
    SECTION("more than 127 entries that fit a byte pair")
    {
        // 128 one byte entries behind one of 200: the entries from offset 256
        // on are wide; with the first one cut to a byte all 128 fit a pair
        RuleList list;
        list.add(0, Bytes(200, u8{7}));
        for (u32 id = 1; id < 128; ++id) {
            list.add(id, Bytes{static_cast<u8>(id)});
        }
        const Bytes data = list.build();
        std::optional<container::List> parsed = container::parseList(data, Span{0, data.size()});
        REQUIRE(parsed);
        const std::vector<container::ChainStep> chain{{*parsed, 0}};
        Result<container::EntryReplacement> replaced = container::replaceEntryInBareList(data, chain, Bytes{1});
        REQUIRE_FALSE(replaced);
        CHECK(replaced.error().message.find("127") != std::string::npos);
        // a size that keeps one entry wide is fine
        Result<container::EntryReplacement> kept = container::replaceEntryInBareList(data, chain, Bytes(130, u8{1}));
        REQUIRE(kept);
        std::optional<container::List> again = container::parseList(kept->bytes, Span{0, kept->bytes.size()});
        REQUIRE(again);
        CHECK(again->size() == 128);
    }
    SECTION("a chain whose lists do not nest")
    {
        const Bytes data = ListBuilder().add(20, "alpha").add(21, "beta").build();
        std::optional<container::List> parsed = container::parseList(data, Span{0, data.size()});
        REQUIRE(parsed);
        std::vector<container::ChainStep> chain{{*parsed, 5}};
        CHECK_FALSE(container::replaceEntry(data, chain, Bytes{1}));
        chain = {{*parsed, 0}, {*parsed, 1}};
        CHECK_FALSE(container::replaceEntry(data, chain, Bytes{1}));
        CHECK_FALSE(container::replaceEntry(data, {}, Bytes{1}));
        container::List outside = *parsed;
        outside.bounds.end = data.size() + 4;
        chain = {{outside, 0}};
        CHECK_FALSE(container::replaceEntry(data, chain, Bytes{1}));
        // a pack edit has to start at the top list
        chain = {{*parsed, 0}};
        CHECK_FALSE(container::replaceEntryInPack(editPack(), chain, Bytes{1}));
    }
    SECTION("a console pack, which has no compressor")
    {
        ListBuilder top;
        top.add(container::kConsoleMarkerItem, Bytes{1});
        top.add(container::packItem::kTitle, "Lightset");
        ByteWriter w;
        w.fixedString("RPK", 4);
        w.u16v(6);
        w.u16v(70);
        w.u32v(7);
        w.u32v(0);
        w.fixedString("Lightset", container::PackHeader::kTitleSize);
        w.bytes(top.build());
        const Bytes packed = lzx::packedPack(w.buffer(), 64, kTail);
        Result<lab::EditableFile> file = lab::openEditable(packed, "dta");
        REQUIRE_FALSE(file);
        CHECK(file.error().message.find("compressor") != std::string::npos);
    }
    SECTION("values the type of the field does not take")
    {
        const Bytes original = editPack();
        const lab::EditableFile file = open(original, "prp");
        const Span span = spanOfChunk(original, "[15]0\\0");
        const lab::FieldPlace name = placeOf(file, span, lab::Scope::Pack, "name");
        const lab::FieldPlace scale = placeOf(file, span, lab::Scope::Pack, "36");
        const lab::FieldPlace id = placeOf(file, span, lab::Scope::Pack, "globalId");
        CHECK_FALSE(lab::setField(file, name, lab::EditValue{"\xE6\x97\xA5\xE6\x9C\xAC", false}));
        CHECK_FALSE(lab::setField(file, name, lab::EditValue{"\xC3", false}));
        CHECK_FALSE(lab::setField(file, name, lab::EditValue{std::string("a\0b", 3), false}));
        CHECK_FALSE(lab::setField(file, scale, lab::EditValue{"one", false}));
        CHECK_FALSE(lab::setField(file, scale, lab::EditValue{"1,2", false}));
        CHECK_FALSE(lab::setField(file, id, lab::EditValue{"4294967296", false}));
        CHECK(lab::setField(file, id, lab::EditValue{"-1", false}));
        CHECK(lab::setField(file, id, lab::EditValue{"0x00400005", false}));
        // a list is not a value, nor is a field the schema does not name
        CHECK_FALSE(lab::setField(file, placeOf(file, span, lab::Scope::Pack, "31"), lab::EditValue{"00", false}));
        const lab::RecordPlace record = recordAt(file, span, lab::Scope::Pack);
        CHECK(record.classes.front()->name == "objectTemplate");
        CHECK_FALSE(lab::placeInRecord(file, record, "77"));
        CHECK_FALSE(lab::placeInRecord(file, record, "noSuchField"));
        CHECK_FALSE(lab::placeInRecord(file, record, "1/x"));
        // a field the class names that this record does not carry
        CHECK_FALSE(lab::placeInRecord(file, record, "34"));
        // bytes that are not a record of the file, and a class the schema
        // does not name in the other scope
        CHECK_FALSE(lab::findRecord(file, Span{span.offset + 1, span.end}, lab::Scope::Pack));
        CHECK_FALSE(lab::findRecord(file, Span{span.offset, span.end + 1}, lab::Scope::Pack));
        Result<lab::RecordPlace> mesh = lab::findRecord(file, spanOfChunk(original, "[TEST]MESH\\1"), lab::Scope::Map);
        CHECK_FALSE(mesh);
    }
}

TEST_CASE("a field set to the value it holds gives the file back byte for byte", "[lab][edit]")
{
    const Bytes pack = editPack();
    const lab::EditableFile packFile = open(pack, "prp");
    const Span span = spanOfChunk(pack, "[15]0\\1");
    for (const char* path : {"20", "21", "22", "33", "36", "37", "19"}) {
        INFO(path);
        const lab::FieldPlace place = placeOf(packFile, span, lab::Scope::Pack, path);
        Result<Bytes> stored = lab::fieldBytes(packFile, place);
        REQUIRE(stored);
        Result<std::string> text = lab::valueText(lab::codecOf(*place.schema, *place.field), *stored);
        REQUIRE(text);
        CHECK(set(packFile, place, *text).file == pack);
    }
    Result<lab::FieldPlace> sheet = lab::placeInFile(packFile, "28/12");
    REQUIRE(sheet);
    CHECK(set(packFile, *sheet, kSheetText, true).file == pack);
    Result<lab::FieldPlace> title = lab::placeInFile(packFile, "22");
    REQUIRE(title);
    CHECK(set(packFile, *title, "Edit Pack").file == pack);

    const Bytes map = editMap();
    const lab::EditableFile mapFile = open(map, "omp");
    Result<map::Map> parsed = map::parseMap(map);
    REQUIRE(parsed);
    for (const map::EntityGroup& group : parsed->groups) {
        for (const map::Entity& entity : group.entities) {
            for (const char* path : {"10", "11", "20"}) {
                INFO(entity.id << " " << path);
                const lab::FieldPlace place = placeOf(mapFile, entity.span, lab::Scope::Map, path);
                Result<Bytes> stored = lab::fieldBytes(mapFile, place);
                REQUIRE(stored);
                Result<std::string> text = lab::valueText(lab::codecOf(*place.schema, *place.field), *stored);
                REQUIRE(text);
                CHECK(set(mapFile, place, *text).file == map);
            }
        }
    }
}

TEST_CASE("the value codec writes back what it reads, nine digits bringing a float back", "[lab][edit]")
{
    lab::FieldCodec codec;
    codec.type = lab::FieldType::Float32;
    for (const f32 value : {0.9f, 1.1f, -0.0f, 1e-40f, 3.4e38f, 304.541779f, 1.0f / 3.0f}) {
        INFO(value);
        const Bytes stored = f32Of(value);
        Result<std::string> text = lab::valueText(codec, stored);
        REQUIRE(text);
        Result<Bytes> back = lab::encodeValue(codec, stored, lab::EditValue{*text, false});
        REQUIRE(back);
        CHECK(*back == stored);
    }
    // a float that is no number goes out as its bits, and comes back from them
    const Bytes nan{0x01, 0x00, 0xC0, 0x7F};
    Result<std::string> nanText = lab::valueText(codec, nan);
    REQUIRE(nanText);
    CHECK(*nanText == "0x7FC00001");
    Result<Bytes> nanBack = lab::encodeValue(codec, nan, lab::EditValue{*nanText, false});
    REQUIRE(nanBack);
    CHECK(*nanBack == nan);

    codec.type = lab::FieldType::String;
    const Bytes windows{5, 0, 0, 0, 'O', 0x92, 's', '!', 0};
    Result<std::string> text = lab::valueText(codec, windows);
    REQUIRE(text);
    CHECK(*text == "O\xE2\x80\x99s!");
    Result<Bytes> back = lab::encodeValue(codec, windows, lab::EditValue{*text, false});
    REQUIRE(back);
    CHECK(*back == windows);
    // a string stored without its NUL stays without one
    const Bytes bare{3, 0, 0, 0, 'a', 'b', 'c'};
    Result<Bytes> longer = lab::encodeValue(codec, bare, lab::EditValue{"abcd", false});
    REQUIRE(longer);
    CHECK(*longer == Bytes{4, 0, 0, 0, 'a', 'b', 'c', 'd'});
    // a length that does not match the field is no counted string
    CHECK_FALSE(lab::valueText(codec, Bytes{9, 0, 0, 0, 'a'}));
    CHECK_FALSE(lab::encodeValue(codec, Bytes{9, 0, 0, 0, 'a'}, lab::EditValue{"a", false}));

    codec.type = lab::FieldType::Bytes;
    Result<Bytes> hex = lab::encodeValue(codec, Bytes{}, lab::EditValue{"0x 01 ab FF", false});
    REQUIRE(hex);
    CHECK(*hex == Bytes{0x01, 0xAB, 0xFF});
    CHECK_FALSE(lab::encodeValue(codec, Bytes{}, lab::EditValue{"abc", false}));

    codec.type = lab::FieldType::Vec3;
    CHECK_FALSE(lab::encodeValue(codec, Bytes(8, 0), lab::EditValue{"1,2,3", false}));
}

TEST_CASE("every derived field note names a field of its class", "[lab][edit]")
{
    // the notes travel with the schema: a class or a path that is renamed
    // leaves a note that never fires (the position of an entity has no note
    // any more: its navigation cell is recomputed)
    for (const char* className :
         {"mesh", "model", "boneMap", "track", "mipLevel", "vertexShader", "pixelShader", "map", "mapState"}) {
        INFO(className);
        const lab::ClassSchema* schema = lab::classSchema(className);
        REQUIRE(schema != nullptr);
        bool any = false;
        for (const lab::FieldEntry& field : schema->fields) {
            lab::FieldPlace place;
            place.schema = schema;
            place.field = &field;
            place.path = std::string(field.path);
            for (const std::string& note : lab::derivedFieldNotes(place)) {
                any = any || note.find("keep") != std::string::npos;
            }
        }
        CHECK(any);
    }
}

// --- the edit session and the recipe ---

namespace {

lab::EditSession sessionOf(const Bytes& data, const char* relative)
{
    Result<lab::EditSession> session = lab::EditSession::open(data, file::fromUtf8(relative));
    INFO((session ? std::string() : session.error().message));
    REQUIRE(session);
    return std::move(*session);
}

lab::EditRequest request(lab::EditLocator locator, std::string field, std::string value, bool fromFile = false)
{
    return lab::EditRequest{std::move(locator), std::move(field), lab::EditValue{std::move(value), fromFile}};
}

lab::SessionEdit applied(lab::EditSession& session, const lab::EditRequest& request)
{
    Result<lab::SessionEdit> edit = session.apply(request);
    INFO((edit ? std::string() : edit.error().message));
    REQUIRE(edit);
    return std::move(*edit);
}

Bytes bytesOf(const lab::EditSession& session)
{
    return Bytes(session.bytes().begin(), session.bytes().end());
}

std::filesystem::path scratchFolder(const char* name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

/// A game folder holding `data` at `relative`, for a recipe to be replayed on.
std::filesystem::path gameWith(const std::filesystem::path& root, const char* relative, const Bytes& data)
{
    const std::filesystem::path path = root / file::fromUtf8(relative);
    std::filesystem::create_directories(path.parent_path());
    REQUIRE(file::writeAll(path, data));
    return root;
}

} // namespace

TEST_CASE("an edit session applies, undoes and redoes the edits of a pack", "[lab][edit][session]")
{
    const Bytes original = editPack();
    lab::EditSession session = sessionOf(original, "Resources/Edit Pack.prp");
    CHECK_FALSE(session.dirty());
    CHECK_FALSE(session.canUndo());
    CHECK_FALSE(session.canRedo());
    const Span second = spanOfChunk(original, "[15]0\\1");

    // a longer name of the first template moves the second one behind it
    const lab::SessionEdit name =
        applied(session, request(lab::EditLocator::record("[15]0\\0"), "name", "Oak A - Brown, a longer name"));
    CHECK(name.request.field == "21");
    CHECK(name.fieldName == "name");
    CHECK(name.className == "objectTemplate");
    CHECK(name.subject == "Oak A - Brown");
    CHECK(name.label() == "name of Oak A - Brown");
    CHECK(name.result.oldValue == "Oak A - Brown");
    CHECK(name.result.newSize > original.size());
    CHECK(name.result.file.empty());
    const Bytes afterName = bytesOf(session);
    CHECK(afterName.size() == name.result.newSize);
    const Span shifted = spanOfChunk(afterName, "[15]0\\1");
    CHECK(shifted.offset >= second.offset + 15);
    CHECK(session.dirty());

    // the second edit finds its record by chunk in the bytes the first left,
    // not at the offset the original had
    const lab::SessionEdit scale = applied(session, request(lab::EditLocator::record("[15]0\\1"), "maxScale", "2.5"));
    CHECK(scale.request.field == "37");
    CHECK(scale.result.oldValue == "1.20000005");
    CHECK(scale.label() == "maxScale of Oak B - Brown");
    const Bytes afterScale = bytesOf(session);
    {
        Result<container::AssetRecord> moved = session.record("[15]0\\1");
        REQUIRE(moved);
        CHECK(moved->span.offset == shifted.offset);
        CHECK(container::readF32(afterScale, *moved->record.list.find(37)) == 2.5f);
    }
    REQUIRE(session.edits().size() == 2);

    Result<lab::SessionEdit> undone = session.undo();
    REQUIRE(undone);
    CHECK(undone->label() == "maxScale of Oak B - Brown");
    CHECK(bytesOf(session) == afterName);
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == original);
    CHECK_FALSE(session.canUndo());
    CHECK(session.undone().size() == 2);
    CHECK_FALSE(session.dirty()); // back at the original, which nobody has to save

    Result<lab::SessionEdit> redone = session.redo();
    REQUIRE(redone);
    CHECK(redone->label() == "name of Oak A - Brown");
    CHECK(bytesOf(session) == afterName);
    REQUIRE(session.redo());
    CHECK(bytesOf(session) == afterScale);
    CHECK_FALSE(session.canRedo());
    CHECK_FALSE(session.redo());

    // a request that fails changes nothing, the undone edits included
    REQUIRE(session.undo());
    const Bytes before = bytesOf(session);
    CHECK_FALSE(session.apply(request(lab::EditLocator::record("[15]0\\1"), "maxScale", "one")));
    CHECK_FALSE(session.apply(request(lab::EditLocator::record("[15]0\\9"), "maxScale", "1")));
    CHECK_FALSE(session.apply(request(lab::EditLocator::ofEntity(12), "position", "1,2,3")));
    CHECK_FALSE(session.apply(request(lab::EditLocator::record("[15]0\\1"), "noSuchField", "1")));
    CHECK(bytesOf(session) == before);
    CHECK(session.edits().size() == 1);
    CHECK(session.undone().size() == 1);
    CHECK(session.canRedo());

    // a new edit drops the undone one
    applied(session, request(lab::EditLocator::record("[15]0\\1"), "37", "1.25"));
    CHECK_FALSE(session.canRedo());
    CHECK(session.edits().size() == 2);
}

TEST_CASE("an edit session finds an entity by its id behind a size-changing edit", "[lab][edit][session]")
{
    const Bytes original = editMap();
    lab::EditSession session = sessionOf(original, "Maps/Test/Edit.omp");
    const lab::SessionEdit renamed = applied(
        session, request(lab::EditLocator::ofEntity(12), "scriptName", "PQ_BLOCKER_01 with a longer script name"));
    CHECK(renamed.subject == "PQ_BLOCKER_01");
    CHECK(renamed.result.newSize > original.size());
    const lab::SessionEdit moved = applied(session, request(lab::EditLocator::ofEntity(13), "position", "6, 1, 7"));
    CHECK(moved.request.field == "20");
    CHECK(moved.subject == "entity 13");
    CHECK(moved.label() == "position of entity 13");
    CHECK(moved.result.oldValue == "5,1,5");
    const lab::SessionEdit blocker = applied(session, request(lab::EditLocator::ofEntity(12), "20", "34,2,40"));
    CHECK(blocker.label() == "position of PQ_BLOCKER_01 with a longer script name");
    CHECK(blocker.result.warnings.empty());

    Result<map::Map> parsed = map::parseMap(session.bytes());
    REQUIRE(parsed);
    REQUIRE(parsed->groups.size() == 2);
    CHECK(parsed->groups[0].entities[1].position.x == 34.0f);
    CHECK(parsed->groups[0].entities[1].scriptName == "PQ_BLOCKER_01 with a longer script name");
    CHECK(parsed->groups[1].entities[0].position.x == 6.0f);
    Result<Span> span = session.entity(13);
    REQUIRE(span);
    CHECK(span->offset == parsed->groups[1].entities[0].span.offset);
    CHECK(span->end == parsed->groups[1].entities[0].span.end);
    CHECK_FALSE(session.entity(99));
    CHECK_FALSE(session.record("[15]0\\0")); // a map holds no records by chunk

    // the main list of the synthetic map is not laid out by the game's rule,
    // so an edit set back would not give the file back; the undo replays from
    // the original and does
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == original);
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    Result<map::Map> again = map::parseMap(session.bytes());
    REQUIRE(again);
    CHECK(again->groups[1].entities[0].position.x == 6.0f);
}

TEST_CASE("the dirty mark of a session follows the state last saved", "[lab][edit][session]")
{
    lab::EditSession session = sessionOf(editPack(), "Resources/Edit Pack.prp");
    const lab::EditRequest first = request(lab::EditLocator::record("[15]0\\0"), "36", "0.5");
    const lab::EditRequest second = request(lab::EditLocator::record("[15]0\\0"), "37", "1.5");
    applied(session, first);
    applied(session, second);
    CHECK(session.dirty());
    session.markSaved();
    CHECK_FALSE(session.dirty());
    REQUIRE(session.undo());
    CHECK(session.dirty());
    REQUIRE(session.redo());
    CHECK_FALSE(session.dirty());
    // the saved state among the undone edits is gone once another edit comes
    REQUIRE(session.undo());
    applied(session, request(lab::EditLocator::record("[15]0\\0"), "37", "1.75"));
    CHECK(session.dirty());
    REQUIRE(session.undo());
    CHECK(session.dirty());
    // the original again, but the mod folder holds the two edits: still dirty
    REQUIRE(session.undo());
    CHECK(session.dirty());
    session.markSaved();
    CHECK_FALSE(session.dirty());
}

TEST_CASE("a recipe replays the edits of a session on the original", "[lab][edit][session]")
{
    const std::filesystem::path scratch = scratchFolder("th_edit_session_recipe");
    const Bytes pack = editPack();
    const Bytes map = editMap();
    const std::filesystem::path game = gameWith(scratch / "game", "Resources/Edit Pack.prp", pack);
    gameWith(game, "Maps/Test/Edit.omp", map);
    const std::filesystem::path mod = scratch / "mod";

    // a pack: a record by chunk, a text block from a file by its path
    lab::EditSession packSession = sessionOf(pack, "Resources/Edit Pack.prp");
    std::string longer = kSheetText;
    longer.replace(longer.find(">Second line<"), 13, ">Second line, caf\xC3\xA9, \r\n\t \"quoted\" \\ <");
    applied(packSession, request(lab::EditLocator::record("[15]0\\0"), "name", "Oak A, renamed"));
    applied(packSession, request(lab::EditLocator::walk("28/12"), "", longer, true));
    applied(packSession, request(lab::EditLocator::record("[15]0\\1"), "minScale", "-0"));
    Result<lab::SavedMod> saved = lab::saveAsMod(packSession, mod, game);
    INFO((saved ? std::string() : saved.error().message));
    REQUIRE(saved);
    CHECK(saved->file == mod / "Resources" / "Edit Pack.prp");
    CHECK(saved->recipe == mod / "Resources" / "Edit Pack.prp.recipe.json");
    Result<Bytes> written = file::readAll(saved->file);
    REQUIRE(written);
    CHECK(*written == bytesOf(packSession));

    Result<Bytes> recipeText = file::readAll(saved->recipe);
    REQUIRE(recipeText);
    Result<json::Value> recipe =
        json::parse(std::string_view(reinterpret_cast<const char*>(recipeText->data()), recipeText->size()));
    REQUIRE(recipe);
    CHECK(recipe->get("file").asString() == "Resources/Edit Pack.prp");
    CHECK(recipe->get("size").asInt() == static_cast<long long>(pack.size()));
    CHECK(recipe->get("head").asString().size() == 32);
    REQUIRE(recipe->get("edits").size() == 3);
    const json::Value& text = recipe->get("edits").asArray()[1];
    CHECK(text.get("walk").asString() == "28/12");
    CHECK(text.get("file").asString() == "text");
    CHECK_FALSE(text.has("field"));
    CHECK(text.get("value").asString() == longer);
    CHECK(recipe->get("edits").asArray()[0].get("field").asString() == "21");

    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    INFO((replayed ? std::string() : replayed.error().message));
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(packSession));
    CHECK(replayed->edits().size() == 3);
    CHECK(replayed->dirty());

    // a map: entities by id, and bytes from a file that are not UTF-8 by hex
    lab::EditSession mapSession = sessionOf(map, "Maps/Test/Edit.omp");
    applied(mapSession, request(lab::EditLocator::ofEntity(12), "position", "34,2,40"));
    std::string cells(8 * 8 * 4, '\x01');
    cells[3] = '\xFF';
    applied(mapSession, request(lab::EditLocator::walk("20/33"), "", cells, true));
    Result<lab::SavedMod> savedMap = lab::saveAsMod(mapSession, mod, game);
    REQUIRE(savedMap);
    Result<lab::EditSession> mapAgain = lab::applyRecipeFile(savedMap->recipe, game);
    INFO((mapAgain ? std::string() : mapAgain.error().message));
    REQUIRE(mapAgain);
    CHECK(bytesOf(*mapAgain) == bytesOf(mapSession));
    Result<json::Value> mapRecipe = lab::recipeOf(mapSession);
    REQUIRE(mapRecipe);
    const json::Value& hex = mapRecipe->get("edits").asArray()[1];
    CHECK(hex.get("file").asString() == "hex");
    CHECK(hex.get("value").asString().substr(0, 8) == "010101ff");
    CHECK(mapRecipe->get("edits").asArray()[0].get("entity").asInt() == 12);
}

TEST_CASE("a mod folder is never the game, and a recipe meets only its own file", "[lab][edit][session]")
{
    const std::filesystem::path scratch = scratchFolder("th_edit_session_refusals");
    const Bytes pack = editPack();
    const std::filesystem::path game = gameWith(scratch / "game", "Resources/Edit Pack.prp", pack);
    lab::EditSession session = sessionOf(pack, "Resources/Edit Pack.prp");
    applied(session, request(lab::EditLocator::record("[15]0\\0"), "36", "0.5"));

    CHECK_FALSE(lab::saveAsMod(session, game, game));
    CHECK_FALSE(lab::saveAsMod(session, game / "Mods", game));
    CHECK_FALSE(lab::saveAsMod(session, game / "resources", game)); // the game ignores case
    CHECK_FALSE(lab::saveAsMod(session, scratch / "mod", {}));
    CHECK_FALSE(std::filesystem::exists(game / "Mods"));
    Result<Bytes> untouched = file::readAll(game / "Resources" / "Edit Pack.prp");
    REQUIRE(untouched);
    CHECK(*untouched == pack);

    Result<json::Value> recipe = lab::recipeOf(session);
    REQUIRE(recipe);
    CHECK(lab::applyRecipe(*recipe, game));

    // the file of another installation: one byte more, or other bytes at the ends
    {
        Bytes longer = pack;
        longer.push_back(0);
        const std::filesystem::path other = gameWith(scratch / "longer", "Resources/Edit Pack.prp", longer);
        Result<lab::EditSession> refused = lab::applyRecipe(*recipe, other);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message.find("bytes") != std::string::npos);
    }
    {
        Bytes changed = pack;
        changed[13] ^= 1;
        const std::filesystem::path other = gameWith(scratch / "changed", "Resources/Edit Pack.prp", changed);
        CHECK_FALSE(lab::applyRecipe(*recipe, other));
    }
    // a path out of the game, a version this build does not read, an edit
    // that names no place or does not apply
    for (const auto& [key, value] : std::vector<std::pair<std::string, json::Value>>{
             {"file", json::Value("../Edit Pack.prp")},
             {"file", json::Value("D:/Edit Pack.prp")},
             {"version", json::Value(2)},
         }) {
        json::Value bad = *recipe;
        bad.set(key, value);
        CHECK_FALSE(lab::applyRecipe(bad, game));
    }
    {
        json::Value bad = *recipe;
        json::Value edit = json::Value::object();
        edit.set("record", "[15]0\\0");
        edit.set("entity", 12);
        edit.set("field", "36");
        edit.set("value", "1");
        bad.set("edits", json::Value(json::Value::Array{edit}));
        CHECK_FALSE(lab::applyRecipe(bad, game));
        json::Value missing = json::Value::object();
        missing.set("record", "[15]0\\7");
        missing.set("field", "36");
        missing.set("value", "1");
        bad.set("edits", json::Value(json::Value::Array{missing}));
        Result<lab::EditSession> refused = lab::applyRecipe(bad, game);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message.find("edit 1") != std::string::npos);
    }
}

TEST_CASE("an edit locator reads back the text it writes", "[lab][edit][session]")
{
    for (const lab::EditLocator& locator : {lab::EditLocator::record("[2196]0\\0"),
                                            lab::EditLocator::ofEntity(33554756), lab::EditLocator::walk("28/12")}) {
        Result<lab::EditLocator> back = lab::EditLocator::parse(locator.text());
        REQUIRE(back);
        CHECK(*back == locator);
    }
    CHECK(lab::EditLocator::record("[2196]0\\0").text() == "record=[2196]0\\0");
    CHECK(lab::EditLocator::ofEntity(33554756).text() == "entity=33554756");
    CHECK_FALSE(lab::EditLocator::parse("entity=x"));
    CHECK_FALSE(lab::EditLocator::parse("entity=4294967296"));
    CHECK_FALSE(lab::EditLocator::parse("record="));
    CHECK_FALSE(lab::EditLocator::parse("chunk=[1]0"));
    CHECK(lab::gameRelativePath("Maps/Tower/Tower.omp"));
    CHECK_FALSE(lab::gameRelativePath("Maps/../../Tower.omp"));
    CHECK_FALSE(lab::gameRelativePath("/Maps/Tower.omp"));
    CHECK_FALSE(lab::gameRelativePath(""));
    CHECK_FALSE(lab::gameRelativePath("Maps/\xFF.omp"));
}

TEST_CASE("an edit on one line names the place, the field and the rest of the line as the value",
          "[lab][edit][session]")
{
    Result<lab::EditRequest> moved = lab::parseEditRequest("entity=33554756 position 308.5, 168.08, 255.35");
    REQUIRE(moved);
    CHECK(moved->locator == lab::EditLocator::ofEntity(33554756));
    CHECK(moved->field == "position");
    CHECK(moved->value.text == "308.5, 168.08, 255.35");
    CHECK_FALSE(moved->value.fromFile);

    Result<lab::EditRequest> walked = lab::parseEditRequest("walk=28/12 a text with  two spaces");
    REQUIRE(walked);
    CHECK(walked->locator == lab::EditLocator::walk("28/12"));
    CHECK(walked->field.empty());
    CHECK(walked->value.text == "a text with  two spaces");

    Result<lab::EditRequest> at = lab::parseEditRequest("record=[2196]0\\0 21 @@home");
    REQUIRE(at);
    CHECK(at->locator == lab::EditLocator::record("[2196]0\\0"));
    CHECK(at->value.text == "@home");
    Result<lab::EditRequest> empty = lab::parseEditRequest("record=[2196]0\\0 21");
    REQUIRE(empty);
    CHECK(empty->value.text.empty());

    const std::filesystem::path value = scratchFolder("th_edit_session_line") / "value.bin";
    REQUIRE(file::writeAll(value, Bytes{0x00, 0xFF, 0x20}));
    Result<lab::EditRequest> fromFile = lab::parseEditRequest("walk=20/33 @" + file::toUtf8(value));
    REQUIRE(fromFile);
    CHECK(fromFile->value.fromFile);
    CHECK(fromFile->value.text == std::string("\x00\xFF\x20", 3));

    CHECK_FALSE(lab::parseEditRequest("record=[2196]0\\0"));
    CHECK_FALSE(lab::parseEditRequest("chunk=[2196]0\\0 21 x"));
    CHECK_FALSE(lab::parseEditRequest("walk=28/12 @" + file::toUtf8(value) + ".missing"));
}

// --- the installation ---

namespace {

/// The pack, the map and the template of the three in-game checks.
constexpr const char* kInterface = "Resources/Interface.prp";
constexpr const char* kEnvHalfling = "Resources/Env Halfling.prp";
constexpr const char* kTower = "Maps/Tower/Tower.omp";
constexpr const char* kOakChunk = "[2196]0\\0"; // Oak A - Brown, 211 times on the Mellow Hills
constexpr u32 kRubbleId = 33554756;             // Stair Rubble PQ_BLOCKER_01 of BASE, in front of the throne

Bytes readGame(const std::filesystem::path& root, const char* relative)
{
    Result<Bytes> data = file::readAll(root / file::fromUtf8(relative));
    REQUIRE(data);
    return std::move(*data);
}

std::string interfaceTextWithLongerLabel(const Bytes& pack, size_t& replaced)
{
    Result<container::Pack> opened = container::Pack::fromMemory(pack);
    REQUIRE(opened);
    const std::optional<text::StoredText> block = text::storedTextBlock(*opened, container::packItem::kEditorXml);
    REQUIRE(block);
    std::string text(reinterpret_cast<const char*>(block->text.data()), block->text.size());
    REQUIRE(text.back() == '\0');
    text.pop_back();
    replaced = text.find(">New Game<");
    REQUIRE(replaced != std::string::npos);
    text.replace(replaced, 10, ">New Game (TowerHeart)<");
    return text;
}

} // namespace

TEST_CASE("the three files of the in-game checks are written from the installation and read back", "[lab][edit][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    SECTION("13-4: a longer label of the main menu in Interface.prp")
    {
        const Bytes original = readGame(root, kInterface);
        const lab::EditableFile file = open(original, "prp");
        Result<lab::FieldPlace> place = lab::placeInFile(file, "28/12");
        REQUIRE(place);
        size_t at = 0;
        const std::string text = interfaceTextWithLongerLabel(original, at);
        const lab::FieldEdit edit = set(file, *place, text, true);
        CHECK(edit.newSize == original.size() + 13);
        REQUIRE(edit.recomputed.size() == 1);
        CHECK(edit.recomputed[0] == "28/11 519570 -> 519583");
        const lab::EditableFile written = open(edit.file, "prp");
        checkOnlyTheRouteChanged(file, written, *place, edit.lists, {11});
        checkPackFrame(original, edit.file);
        checkOtherRecordsUnchanged(original, edit.file, "");

        Result<container::Pack> pack = container::Pack::fromMemory(edit.file);
        REQUIRE(pack);
        const std::optional<text::StoredText> block = text::storedTextBlock(*pack, container::packItem::kEditorXml);
        REQUIRE(block);
        CHECK(block->text.size() == text.size() + 1);
        Result<text::StringTable> table = text::parseStringTable(
            std::string_view(reinterpret_cast<const char*>(block->text.data()), block->text.size()));
        REQUIRE(table);
        CHECK(table->tag == "SYSTEM_RPK");
        const text::StringRow* row = table->find("MAINMENU", "NEW_GAME");
        REQUIRE(row != nullptr);
        CHECK(row->in(text::Language::English) == "New Game (TowerHeart)");
        CHECK(row->in(text::Language::French) == "Nouvelle partie");
        CHECK(table->lines.size() == 503);
        // the window layouts of item 39 come through untouched
        CHECK(pack->topList().find(39)->size() == container::Pack::fromMemory(original)->topList().find(39)->size());
    }

    SECTION("13-5: one prop of Tower.omp moved four units along x")
    {
        const Bytes original = readGame(root, kTower);
        Result<map::Map> parsed = map::parseMap(original);
        REQUIRE(parsed);
        const map::Entity* rubble = nullptr;
        size_t entities = 0;
        for (const map::EntityGroup& group : parsed->groups) {
            for (const map::Entity& entity : group.entities) {
                ++entities;
                if (entity.id == kRubbleId) {
                    rubble = &entity;
                    CHECK(group.name == "BASE");
                }
            }
        }
        REQUIRE(rubble != nullptr);
        CHECK(rubble->scriptName == "PQ_BLOCKER_01");
        CHECK(rubble->templateId == 503316513u);
        const lab::EditableFile file = open(original, "omp");
        const lab::FieldPlace place = placeOf(file, rubble->span, lab::Scope::Map, "20");
        const lab::FieldEdit edit = set(file, place, "308.541779,168.083282,255.352905");
        CHECK(edit.oldValue == "304.541779,168.083282,255.352905");
        CHECK(edit.newSize == original.size());
        const lab::EditableFile written = open(edit.file, "omp");
        checkOnlyTheRouteChanged(file, written, place, edit.lists, {22, 23});

        Result<map::Map> reread = map::parseMap(edit.file);
        REQUIRE(reread);
        size_t same = 0;
        REQUIRE(reread->groups.size() == parsed->groups.size());
        for (size_t g = 0; g < parsed->groups.size(); ++g) {
            REQUIRE(reread->groups[g].entities.size() == parsed->groups[g].entities.size());
            for (size_t e = 0; e < parsed->groups[g].entities.size(); ++e) {
                const map::Entity& old = parsed->groups[g].entities[e];
                const map::Entity& now = reread->groups[g].entities[e];
                if (old.id == kRubbleId) {
                    CHECK(now.position.x == 308.541779f);
                    CHECK(now.position.y == old.position.y);
                    CHECK(now.position.z == old.position.z);
                    continue;
                }
                same += sameBytes(ByteSpan(original).subspan(static_cast<size_t>(old.span.offset),
                                                             static_cast<size_t>(old.span.size())),
                                  ByteSpan(edit.file).subspan(static_cast<size_t>(now.span.offset),
                                                              static_cast<size_t>(now.span.size())))
                            ? 1
                            : 0;
            }
        }
        CHECK(same == entities - 1);
        size_t differing = 0;
        for (size_t i = 0; i < original.size(); ++i) {
            differing += original[i] != edit.file[i] ? 1 : 0;
        }
        CHECK(differing >= 1);
        CHECK(differing <= 12);
    }

    SECTION("13-6: the random scale range of an oak of Env Halfling.prp doubled")
    {
        const Bytes original = readGame(root, kEnvHalfling);
        const lab::EditableFile file = open(original, "prp");
        const Span span = spanOfChunk(original, kOakChunk);
        const lab::FieldPlace minScale = placeOf(file, span, lab::Scope::Pack, "36");
        const lab::FieldPlace maxScale = placeOf(file, span, lab::Scope::Pack, "37");
        const lab::FieldEdit low = set(file, minScale, "1.8");
        CHECK(low.oldValue == "0.899999976");
        const lab::EditableFile half = open(low.file, "prp");
        const lab::FieldEdit high = set(half, maxScale, "2.2");
        CHECK(high.oldValue == "1.10000002");
        CHECK(high.newSize == original.size());
        checkPackFrame(original, high.file);
        checkOtherRecordsUnchanged(original, high.file, kOakChunk);

        Result<container::Pack> pack = container::Pack::fromMemory(high.file);
        REQUIRE(pack);
        const container::AssetRecord* oak = recordByChunk(*pack, kOakChunk);
        REQUIRE(oak != nullptr);
        CHECK(oak->name == "Oak A - Brown");
        CHECK(container::readF32(pack->bytes(), *oak->record.list.find(36)) == 1.8f);
        CHECK(container::readF32(pack->bytes(), *oak->record.list.find(37)) == 2.2f);
        size_t differing = 0;
        for (size_t i = 0; i < original.size(); ++i) {
            differing += original[i] != high.file[i] ? 1 : 0;
        }
        CHECK(differing >= 2);
        CHECK(differing <= 8);
    }
}

TEST_CASE("fields of a pack and a map of the installation set to their own value give the file back",
          "[lab][edit][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Bytes pack = readGame(root, kEnvHalfling);
    const lab::EditableFile packFile = open(pack, "prp");
    const Span oak = spanOfChunk(pack, kOakChunk);
    for (const char* path : {"20", "21", "22", "33", "34", "36", "37", "19"}) {
        INFO(path);
        const lab::FieldPlace place = placeOf(packFile, oak, lab::Scope::Pack, path);
        Result<Bytes> stored = lab::fieldBytes(packFile, place);
        REQUIRE(stored);
        Result<std::string> text = lab::valueText(lab::codecOf(*place.schema, *place.field), *stored);
        REQUIRE(text);
        CHECK(set(packFile, place, *text).file == pack);
    }

    const Bytes map = readGame(root, kTower);
    const lab::EditableFile mapFile = open(map, "omp");
    Result<map::Map> parsed = map::parseMap(map);
    REQUIRE(parsed);
    size_t checked = 0;
    for (const map::Entity& entity : parsed->groups.front().entities) {
        if (checked == 8) {
            break;
        }
        const lab::RecordPlace record = recordAt(mapFile, entity.span, lab::Scope::Map);
        for (const char* path : {"10", "12", "20", "21"}) {
            Result<lab::FieldPlace> place = lab::placeInRecord(mapFile, record, path);
            if (!place) {
                continue; // a logical entity has no position, a nameless one no script name
            }
            INFO(entity.id << " " << path);
            Result<Bytes> stored = lab::fieldBytes(mapFile, *place);
            REQUIRE(stored);
            Result<std::string> text = lab::valueText(lab::codecOf(*place->schema, *place->field), *stored);
            REQUIRE(text);
            CHECK(set(mapFile, *place, *text).file == map);
            ++checked;
        }
    }
    CHECK(checked == 8);

    const Bytes interface = readGame(root, kInterface);
    const lab::EditableFile interfaceFile = open(interface, "prp");
    Result<lab::FieldPlace> sheet = lab::placeInFile(interfaceFile, "28/12");
    REQUIRE(sheet);
    Result<Bytes> stored = lab::fieldBytes(interfaceFile, *sheet);
    REQUIRE(stored);
    CHECK(set(interfaceFile, *sheet, std::string(stored->begin(), stored->end() - 1), true).file == interface);
}

TEST_CASE("every record of a pack and every entity of a map is reached by one reading of the lists",
          "[lab][edit][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // the records the catalog indexes: the main list and the namespaces
    const Bytes pack = readGame(root, kEnvHalfling);
    const lab::EditableFile packFile = open(pack, "prp");
    Result<container::Pack> opened = container::Pack::fromMemory(pack);
    REQUIRE(opened);
    size_t records = 0;
    size_t reached = 0;
    size_t codecFields = 0;
    size_t codecLists = 0;
    size_t codecRefused = 0;
    std::map<std::string, size_t> misshapen;
    const ByteSpan bytes = packFile.bytes();
    for (const container::Entry& item : opened->topList().entries) {
        for (const container::AssetRecord& record : opened->recordsOf(item.id)) {
            ++records;
            Result<lab::RecordPlace> found = lab::findRecord(packFile, record.span, lab::Scope::Pack);
            INFO(record.chunk << ": " << (found ? std::string() : found.error().message));
            CHECK(found);
            if (!found) {
                continue;
            }
            Result<lab::FieldPlace> chunk = lab::placeInRecord(packFile, *found, "20");
            REQUIRE(chunk);
            Result<Bytes> stored = lab::fieldBytes(packFile, *chunk);
            REQUIRE(stored);
            CHECK(container::readLengthString(*stored, container::Entry{20, Span{0, stored->size()}, false}) ==
                  record.chunk);
            ++reached;
            // every field the schema names in the record and in the records
            // nested in it reads as text and writes back to the same bytes
            lab::visitFields(
                bytes, *found->classes.front(), record.record.list,
                [&](const lab::ClassSchema& schema, const lab::FieldEntry& field, const container::Entry& entry) {
                    const lab::FieldCodec codec = lab::codecOf(schema, field);
                    const ByteSpan value = bytesOf(bytes, entry);
                    Result<std::string> text = lab::valueText(codec, value);
                    if (!text) {
                        const lab::FieldType type = field.type;
                        const bool list = type == lab::FieldType::List || type == lab::FieldType::Ref ||
                                          type == lab::FieldType::Record || type == lab::FieldType::Records ||
                                          type == lab::FieldType::Empty;
                        ++(list ? codecLists : codecRefused);
                        if (!list) {
                            ++misshapen[std::string(schema.name) + " " + std::string(field.path)];
                        }
                        return;
                    }
                    Result<Bytes> back = lab::encodeValue(codec, value, lab::EditValue{*text, false});
                    INFO(schema.name << " " << field.path << " " << *text);
                    REQUIRE(back);
                    CHECK(sameBytes(*back, value));
                    ++codecFields;
                });
        }
    }
    CHECK(records > 1000);
    CHECK(reached == records);
    CHECK(codecFields > 10000);
    std::string shapes;
    for (const auto& [key, count] : misshapen) {
        shapes += " " + key + ": " + std::to_string(count) + ";";
    }
    UNSCOPED_INFO("records " << records << ", fields read and written back " << codecFields << ", lists " << codecLists
                             << ", fields without the shape of their type " << codecRefused << shapes);

    const Bytes map = readGame(root, kTower);
    const lab::EditableFile mapFile = open(map, "omp");
    Result<map::Map> parsed = map::parseMap(map);
    REQUIRE(parsed);
    size_t entities = 0;
    size_t found = 0;
    for (const map::EntityGroup& group : parsed->groups) {
        for (const map::Entity& entity : group.entities) {
            ++entities;
            Result<lab::RecordPlace> place = lab::findRecord(mapFile, entity.span, lab::Scope::Map);
            INFO(entity.id << ": " << (place ? std::string() : place.error().message));
            CHECK(place);
            if (place) {
                Result<lab::FieldPlace> id = lab::placeInRecord(mapFile, *place, "10");
                REQUIRE(id);
                Result<Bytes> stored = lab::fieldBytes(mapFile, *id);
                REQUIRE(stored);
                CHECK(*stored == maps::u32Bytes(entity.id));
                ++found;
            }
        }
    }
    CHECK(entities == 1042);
    CHECK(found == entities);
}

TEST_CASE("the edits of the in-game checks saved as a mod and replayed from their recipes give the same files",
          "[lab][edit][session][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path mod = scratchFolder("th_edit_session_game");
    const auto differing = [](const Bytes& a, const Bytes& b) {
        size_t count = 0;
        for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
            count += a[i] != b[i] ? 1 : 0;
        }
        return count;
    };
    // the session written out and its recipe replayed on the installation
    const auto replay = [&](const lab::EditSession& session) {
        CHECK_FALSE(lab::saveAsMod(session, root / "Mods", root));
        CHECK_FALSE(lab::saveAsMod(session, root, root));
        Result<lab::SavedMod> saved = lab::saveAsMod(session, mod, root);
        INFO((saved ? std::string() : saved.error().message));
        REQUIRE(saved);
        Result<Bytes> written = file::readAll(saved->file);
        REQUIRE(written);
        CHECK(*written == bytesOf(session));
        Result<lab::EditSession> again = lab::applyRecipeFile(saved->recipe, root);
        INFO((again ? std::string() : again.error().message));
        REQUIRE(again);
        return bytesOf(*again);
    };

    SECTION("13-4: the longer label of Interface.prp")
    {
        const Bytes original = readGame(root, kInterface);
        size_t at = 0;
        const std::string text = interfaceTextWithLongerLabel(original, at);
        const lab::EditableFile file = open(original, "prp");
        Result<lab::FieldPlace> place = lab::placeInFile(file, "28/12");
        REQUIRE(place);
        const Bytes direct = set(file, *place, text, true).file;

        lab::EditSession session = sessionOf(original, kInterface);
        const lab::SessionEdit edit = applied(session, request(lab::EditLocator::walk("28/12"), "", text, true));
        CHECK(edit.label() == "text of Interface.prp");
        CHECK(edit.result.recomputed == std::vector<std::string>{"28/11 519570 -> 519583"});
        CHECK(bytesOf(session) == direct);
        CHECK(session.bytes().size() == 10'374'910);
        CHECK(replay(session) == direct);
    }

    SECTION("13-5: Stair Rubble of Tower.omp moved four units")
    {
        const Bytes original = readGame(root, kTower);
        lab::EditSession session = sessionOf(original, kTower);
        const lab::SessionEdit edit = applied(
            session, request(lab::EditLocator::ofEntity(kRubbleId), "position", "308.541779,168.083282,255.352905"));
        CHECK(edit.label() == "position of PQ_BLOCKER_01");
        CHECK(edit.result.oldValue == "304.541779,168.083282,255.352905");
        const Bytes edited = bytesOf(session);
        CHECK(edited.size() == 2'165'278);
        UNSCOPED_INFO(str::format("recomputed {}", edit.result.recomputed.size()));
        CHECK(differing(original, edited) == 2);
        CHECK(replay(session) == edited);
        REQUIRE(session.undo());
        CHECK(bytesOf(session) == original);
    }

    SECTION("13-6: the scale range of Oak A - Brown of Env Halfling.prp doubled")
    {
        const Bytes original = readGame(root, kEnvHalfling);
        const lab::EditableFile file = open(original, "prp");
        const Span span = spanOfChunk(original, kOakChunk);
        const Bytes half = set(file, placeOf(file, span, lab::Scope::Pack, "36"), "1.8").file;
        const lab::EditableFile halfFile = open(half, "prp");
        const Bytes direct = set(halfFile, placeOf(halfFile, span, lab::Scope::Pack, "37"), "2.2").file;

        lab::EditSession session = sessionOf(original, kEnvHalfling);
        applied(session, request(lab::EditLocator::record(kOakChunk), "36", "1.8"));
        const lab::SessionEdit edit = applied(session, request(lab::EditLocator::record(kOakChunk), "maxScale", "2.2"));
        CHECK(edit.label() == "maxScale of Oak A - Brown");
        const Bytes edited = bytesOf(session);
        CHECK(edited == direct);
        CHECK(edited.size() == 53'636'129);
        CHECK(differing(original, edited) == 3);
        CHECK(replay(session) == direct);
    }
}

// --- records put in and taken out ---

namespace {

/// A placed entity with the navigation cell the maps store beside the
/// position: fields 10, 11, 20, 22, 23 and 24.
Bytes placedRecord(u32 id, const Vec3& position, i32 navX, i32 navZ)
{
    ListBuilder fields;
    fields.add(10, maps::u32Bytes(id));
    fields.add(11, maps::u32Bytes(0xFFFFFFFFu));
    fields.add(20, maps::vec3Bytes(position.x, position.y, position.z));
    fields.add(22, i32Bytes(navX));
    fields.add(23, i32Bytes(navZ));
    fields.add(24, i32Bytes(127));
    return maps::record(10, 48, fields);
}

/// The map of editMap() with its main list laid out by the rule of the game,
/// so that a record put in and taken out again gives the file back; one more
/// entity carries a navigation cell.
Bytes ruleMap()
{
    RuleList main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock({{"BASE",
                                     {maps::entityRecord(70, 11, Vec3{10.0f, 1.0f, 20.0f}, 0),
                                      maps::zoneRecord(12, 0x04400083u, "PQ_BLOCKER_01", Vec3{30.0f, 2.0f, 40.0f}),
                                      placedRecord(14, Vec3{50.5f, 3.0f, 60.25f}, 101, 120)}},
                                    {"CS1_ON", {maps::entityRecord(70, 13, Vec3{5.0f, 1.0f, 5.0f}, 0)}}}));
    main.add(22, maps::vec3Bytes(1.0f, 2.0f, 3.0f));
    main.add(23, maps::vec3Bytes(0.0f, 0.0f, 1.0f));
    main.add(24, maps::vec3Bytes(0.0f, 1.0f, 0.0f));
    ByteWriter w;
    w.bytes(ByteSpan(reinterpret_cast<const u8*>("OMP\0"), 4));
    w.i32v(0x24);
    w.i32v(0);
    w.i32v(20);
    w.u8v(3);
    w.u8v(0);
    w.u8v(70);
    w.u8v(0);
    while (w.buffer().size() < 0x2B) {
        w.u8v(0);
    }
    w.bytes(ListBuilder()
                .add(20, maps::u32Bytes(8))
                .add(21, maps::u32Bytes(8))
                .add(30, std::string_view("Test Map"))
                .build());
    w.bytes(main.build());
    w.bytes(kTail);
    return w.take();
}

/// The chain to the record list of namespace 23 of the edit pack: the top
/// list, item 23, its branch 21, the wrapper [1], then the records.
std::vector<container::ChainStep> templateListChain(const lab::EditableFile& file, size_t index)
{
    std::vector<container::ChainStep> chain;
    container::List list = file.tops[0];
    const auto step = [&](u32 id, u64 prefix) {
        const auto at = std::find_if(list.entries.begin(), list.entries.end(),
                                     [id](const container::Entry& e) { return e.id == id; });
        REQUIRE(at != list.entries.end());
        const size_t entry = static_cast<size_t>(at - list.entries.begin());
        std::optional<container::List> inner =
            container::parseList(file.bytes(), Span{at->offset() + prefix, at->data.end});
        REQUIRE(inner);
        chain.push_back({list, entry});
        list = std::move(*inner);
    };
    step(23, 0);
    step(21, 0);
    step(1, 0);
    chain.push_back({list, index});
    return chain;
}

/// The chunks of the records of namespace 23, in stored order, with the entry
/// ids of their list.
std::vector<std::pair<u32, std::string>> templateEntries(const Bytes& pack)
{
    Result<container::Pack> opened = container::Pack::fromMemory(pack);
    REQUIRE(opened);
    std::vector<std::pair<u32, std::string>> out;
    const container::Entry* ns = opened->topList().find(23);
    REQUIRE(ns != nullptr);
    std::optional<container::List> fields = container::parseList(opened->bytes(), *ns);
    REQUIRE(fields);
    std::optional<container::List> wrapper = container::parseList(opened->bytes(), *fields->find(21));
    REQUIRE(wrapper);
    std::optional<container::List> records = container::parseList(opened->bytes(), *wrapper->find(1));
    REQUIRE(records);
    for (const container::Entry& e : records->entries) {
        std::optional<container::Record> record = container::parseRecord(opened->bytes(), e);
        REQUIRE(record);
        out.emplace_back(e.id, container::readLengthString(opened->bytes(), *record->list.find(20)));
    }
    return out;
}

/// The ids of the entities of every group of a map, in file order.
std::vector<std::vector<u32>> entityIds(const Bytes& map)
{
    Result<map::Map> parsed = map::parseMap(map);
    REQUIRE(parsed);
    std::vector<std::vector<u32>> out;
    for (const map::EntityGroup& group : parsed->groups) {
        out.emplace_back();
        for (const map::Entity& entity : group.entities) {
            out.back().push_back(entity.id);
        }
    }
    return out;
}

const map::Entity* entityOf(const map::Map& map, u32 id)
{
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id == id) {
                return &entity;
            }
        }
    }
    return nullptr;
}

/// Every record of `before` but the one with chunk `except` is in `after`
/// with the same bytes; `after` may hold records `before` did not.
void checkRecordsKept(const Bytes& before, const Bytes& after, std::string_view except)
{
    Result<container::Pack> a = container::Pack::fromMemory(before);
    Result<container::Pack> b = container::Pack::fromMemory(after);
    REQUIRE(a);
    REQUIRE(b);
    size_t compared = 0;
    for (const container::Entry& item : a->topList().entries) {
        const std::vector<container::AssetRecord>& now = b->recordsOf(item.id);
        for (const container::AssetRecord& old : a->recordsOf(item.id)) {
            if (old.chunk == except) {
                continue;
            }
            const auto found = std::find_if(now.begin(), now.end(), [&old](const container::AssetRecord& record) {
                return record.chunk == old.chunk;
            });
            INFO(old.chunk);
            REQUIRE(found != now.end());
            CHECK(sameBytes(a->recordBytes(old), b->recordBytes(*found)));
            ++compared;
        }
    }
    CHECK(compared > 0);
}

} // namespace

TEST_CASE("a record put into a pack at the start, in the middle or at the end numbers the list again",
          "[container][edit][insert]")
{
    const Bytes original = editPack();
    const lab::EditableFile file = open(original, "prp");
    const Bytes third = templateRecord("[15]0\\2", "Oak C - Brown", 0x00400002u, 0.7f, 1.3f);
    for (const size_t index : {size_t{0}, size_t{1}, size_t{2}}) {
        INFO("index " << index);
        const std::vector<container::ChainStep> chain = templateListChain(file, 0);
        // the list numbers its records 0 and 1, so the new one takes the
        // number of its place and the ones behind it move up
        CHECK_FALSE(container::insertEntryInPack(file.bytes(), chain, index, 7, third));
        Result<container::EntryReplacement> inserted =
            container::insertEntryInPack(file.bytes(), chain, index, static_cast<u32>(index), third);
        INFO((inserted ? std::string() : inserted.error().message));
        REQUIRE(inserted);
        REQUIRE(inserted->lists.size() == 4);
        for (const container::ListChange& change : inserted->lists) {
            UNSCOPED_INFO("list at byte " << change.headerOffset << ": " << change.oldSize << " -> " << change.newSize
                                          << " bytes, type " << static_cast<int>(change.oldType) << " -> "
                                          << static_cast<int>(change.newType) << ", wide " << change.oldWide << " -> "
                                          << change.newWide);
        }
        CHECK(inserted->bytes.size() == original.size() + inserted->lists[0].newSize - inserted->lists[0].oldSize);
        const container::ListChange& records = inserted->lists.back();
        CHECK(records.oldCount == 2);
        CHECK(records.newCount == 3);
        CHECK(records.renumbered == (index < 2)); // appended: the numbers in front stay
        CHECK(records.relaid);
        CHECK(records.newSize == records.oldSize + third.size() + 2); // one more byte pair
        // every list above holds the records last, or moves: the top list
        // has item 26 behind item 23
        CHECK(inserted->lists[0].relaid);
        CHECK_FALSE(inserted->lists[1].relaid);
        CHECK_FALSE(inserted->lists[2].relaid);
        checkPackFrame(original, inserted->bytes);
        std::vector<std::pair<u32, std::string>> expected{{0, "[15]0\\0"}, {1, "[15]0\\1"}};
        expected.insert(expected.begin() + static_cast<std::ptrdiff_t>(index), {0, "[15]0\\2"});
        for (size_t i = 0; i < expected.size(); ++i) {
            expected[i].first = static_cast<u32>(i);
        }
        CHECK(templateEntries(inserted->bytes) == expected);
        checkRecordsKept(original, inserted->bytes, "[15]0\\2");

        // the same record taken out again gives the file back byte for byte
        const lab::EditableFile grown = open(inserted->bytes, "prp");
        Result<container::EntryReplacement> removed =
            container::removeEntryInPack(grown.bytes(), templateListChain(grown, 0), index);
        REQUIRE(removed);
        CHECK(removed->bytes == original);
        CHECK(removed->lists.back().oldCount == 3);
        CHECK(removed->lists.back().newCount == 2);
        CHECK(removed->lists.back().renumbered == (index < 2));
    }

    // a record taken out and put back at its place gives the file back too
    for (const size_t index : {size_t{0}, size_t{1}}) {
        const std::vector<container::ChainStep> chain = templateListChain(file, 0);
        const container::Entry& entry = chain.back().list.entries[index];
        const Bytes bytes(original.begin() + static_cast<std::ptrdiff_t>(entry.offset()),
                          original.begin() + static_cast<std::ptrdiff_t>(entry.data.end));
        Result<container::EntryReplacement> removed = container::removeEntryInPack(file.bytes(), chain, index);
        REQUIRE(removed);
        CHECK(templateEntries(removed->bytes).size() == 1);
        CHECK(templateEntries(removed->bytes)[0].first == 0);
        const lab::EditableFile shrunk = open(removed->bytes, "prp");
        Result<container::EntryReplacement> back = container::insertEntryInPack(
            shrunk.bytes(), templateListChain(shrunk, 0), index, static_cast<u32>(index), bytes);
        REQUIRE(back);
        CHECK(back->bytes == original);
    }

    // refusals: an index past the end, and a list that is not numbered keeps
    // its ids and refuses one it holds
    {
        const std::vector<container::ChainStep> chain = templateListChain(file, 0);
        CHECK_FALSE(container::insertEntryInPack(file.bytes(), chain, 3, 3, third));
        CHECK_FALSE(container::removeEntryInPack(file.bytes(), chain, 2));
        std::vector<container::ChainStep> fields = chain;
        fields.back().entry = 0;
        const container::Entry& record = chain.back().list.entries[0];
        std::optional<container::List> list =
            container::parseList(file.bytes(), Span{record.offset() + 4, record.data.end});
        REQUIRE(list);
        fields.push_back({*list, 0});
        const Bytes number = i32Bytes(5);
        CHECK_FALSE(container::insertEntryInPack(file.bytes(), fields, 0, 21, number)); // field 21 is there
        Result<container::EntryReplacement> field = container::insertEntryInPack(file.bytes(), fields, 2, 23, number);
        REQUIRE(field);
        CHECK_FALSE(field->lists.back().renumbered);
        CHECK(field->lists.back().newCount == list->entries.size() + 1);
        Result<container::Pack> opened = container::Pack::fromMemory(field->bytes);
        REQUIRE(opened);
        const container::AssetRecord* oak = recordByChunk(*opened, "[15]0\\0");
        REQUIRE(oak != nullptr);
        CHECK(oak->record.list.entries[2].id == 23);
        CHECK(container::readI32(opened->bytes(), *oak->record.list.find(23)) == 5);
        CHECK(oak->record.list.find(36) != nullptr);
    }
}

TEST_CASE("a list of 127 byte pairs refuses one more entry, and a list built from scratch follows the rule",
          "[container][edit][insert]")
{
    std::vector<container::NewListEntry> entries;
    std::vector<Bytes> bytes;
    for (u32 i = 0; i < 127; ++i) {
        bytes.push_back(Bytes{static_cast<u8>(i)});
    }
    for (u32 i = 0; i < 127; ++i) {
        entries.push_back({i, ByteSpan(bytes[i])});
    }
    Result<Bytes> full = container::buildList(entries);
    REQUIRE(full);
    CHECK((*full)[0] == 127);
    CHECK(full->size() == 1 + 2 * 127 + 127);
    std::optional<container::List> parsed = container::parseList(*full, Span{0, full->size()});
    REQUIRE(parsed);
    REQUIRE(parsed->entries.size() == 127);
    std::vector<container::ChainStep> chain{{*parsed, 0}};
    const Bytes one{0x7F};
    CHECK_FALSE(container::insertEntryInBareList(*full, chain, 127, 127, one));
    // an entry past byte 255 goes to the i32 pairs and the list takes the big
    // header, which still counts 127 byte pairs
    Bytes wide(300, 0);
    entries[126] = {126, ByteSpan(wide)};
    entries.push_back({127, ByteSpan(one)});
    Result<Bytes> big = container::buildList(entries);
    REQUIRE(big);
    CHECK((*big)[0] == 255);
    std::optional<container::List> bigList = container::parseList(*big, Span{0, big->size()});
    REQUIRE(bigList);
    CHECK(bigList->entries.size() == 128);
    CHECK(bigList->entries.back().wide);
    CHECK_FALSE(bigList->entries[126].wide);
    // and an empty list is the single zero byte
    Result<Bytes> empty = container::buildList({});
    REQUIRE(empty);
    CHECK(*empty == Bytes{0});
}

TEST_CASE("an entity put into a map and taken out again leaves the other entities and the lists as they were",
          "[lab][edit][insert]")
{
    const Bytes original = ruleMap();
    const lab::EditableFile file = open(original, "omp");
    Result<map::Map> parsed = map::parseMap(original);
    REQUIRE(parsed);
    REQUIRE(parsed->groups.size() == 2);
    REQUIRE(parsed->groups[0].entities.size() == 3);
    CHECK(map::highestId(*parsed) == 14);
    CHECK(map::nextFreeId(*parsed) == 15);
    CHECK(map::carriesId(*parsed, 12));
    CHECK_FALSE(map::carriesId(*parsed, 15));

    // a copy of the zone entity: the new id, the position with its cell, no
    // script name; everything else as stored
    const map::Entity& zone = parsed->groups[0].entities[1];
    REQUIRE(zone.id == 12);
    lab::EntityCopy copy;
    copy.id = 15;
    copy.position = "31,2,41.5";
    Result<Bytes> bytes = lab::entityCopyBytes(file, zone.span, copy);
    REQUIRE(bytes);
    const lab::RecordPlace place = recordAt(file, zone.span, lab::Scope::Map);
    Result<lab::RecordEdit> inserted = lab::insertRecordBeside(file, place, *bytes);
    INFO((inserted ? std::string() : inserted.error().message));
    REQUIRE(inserted);
    CHECK(inserted->index == 3);
    CHECK(inserted->entryId == 3);
    CHECK(inserted->newSize == original.size() + bytes->size() + 2);
    REQUIRE(inserted->lists.size() == 7);
    CHECK(inserted->lists.back().renumbered == false); // appended: the numbers in front stay
    CHECK(inserted->lists.back().newCount == 4);
    CHECK(entityIds(inserted->file) == std::vector<std::vector<u32>>{{11, 12, 14, 15}, {13}});
    Result<map::Map> grown = map::parseMap(inserted->file);
    REQUIRE(grown);
    const map::Entity& made = grown->groups[0].entities[3];
    CHECK(made.id == 15);
    CHECK(made.scriptName.empty());
    CHECK(made.templateId == zone.templateId);
    CHECK(made.position.x == 31.0f);
    CHECK(made.position.z == 41.5f);
    CHECK(made.flag == zone.flag);
    for (size_t e = 0; e < 3; ++e) {
        CHECK(sameBytes(ByteSpan(original).subspan(static_cast<size_t>(parsed->groups[0].entities[e].span.offset),
                                                   static_cast<size_t>(parsed->groups[0].entities[e].span.size())),
                        ByteSpan(inserted->file)
                            .subspan(static_cast<size_t>(grown->groups[0].entities[e].span.offset),
                                     static_cast<size_t>(grown->groups[0].entities[e].span.size()))));
    }
    // the copy with the name kept, and a record that is no entity
    copy.keepName = true;
    Result<Bytes> named = lab::entityCopyBytes(file, zone.span, copy);
    REQUIRE(named);
    CHECK(named->size() == bytes->size() + 4 + 13 + 2); // the counted name and its byte pair
    lab::EntityCopy nowhere;
    nowhere.id = 16;
    nowhere.position = "1,2,3";
    CHECK_FALSE(lab::entityCopyBytes(file, Span{zone.span.offset, zone.span.offset + 3}, nowhere));

    // a placed entity copied with a position takes the cell of the position
    const map::Entity& placed = parsed->groups[0].entities[2];
    REQUIRE(placed.id == 14);
    CHECK(placed.navX == 101);
    lab::EntityCopy moved;
    moved.id = 16;
    moved.position = "7.9,3,-2.5";
    Result<Bytes> movedBytes = lab::entityCopyBytes(file, placed.span, moved);
    REQUIRE(movedBytes);
    std::optional<container::Record> movedRecord = container::parseRecord(*movedBytes, Span{0, movedBytes->size()});
    REQUIRE(movedRecord);
    CHECK(container::readI32(*movedBytes, *movedRecord->list.find(22)) == 15);
    CHECK(container::readI32(*movedBytes, *movedRecord->list.find(23)) == -5);
    CHECK(container::readI32(*movedBytes, *movedRecord->list.find(24)) == 127);

    // the copy taken out gives the file back; the first entity taken out and
    // put back at its place as well
    const lab::EditableFile bigger = open(inserted->file, "omp");
    Result<lab::RecordEdit> removed =
        lab::removeRecord(bigger, recordAt(bigger, grown->groups[0].entities[3].span, lab::Scope::Map));
    REQUIRE(removed);
    CHECK(removed->file == original);
    CHECK(removed->index == 3);
    const map::Entity& first = parsed->groups[0].entities[0];
    Result<lab::RecordEdit> firstOut = lab::removeRecord(file, recordAt(file, first.span, lab::Scope::Map));
    REQUIRE(firstOut);
    CHECK(firstOut->lists.back().renumbered);
    CHECK(entityIds(firstOut->file) == std::vector<std::vector<u32>>{{12, 14}, {13}});
    const lab::EditableFile smaller = open(firstOut->file, "omp");
    Result<map::Map> less = map::parseMap(firstOut->file);
    REQUIRE(less);
    const Bytes firstBytes(original.begin() + static_cast<std::ptrdiff_t>(first.span.offset),
                           original.begin() + static_cast<std::ptrdiff_t>(first.span.end));
    Result<std::vector<container::ChainStep>> chain =
        lab::chainOfRecord(smaller, recordAt(smaller, less->groups[0].entities[0].span, lab::Scope::Map));
    REQUIRE(chain);
    Result<container::EntryReplacement> back = map::insertEntryInMapFile(smaller.bytes(), *chain, 0, 0, firstBytes);
    REQUIRE(back);
    CHECK(back->bytes == original);
}

TEST_CASE("a position set on an entity brings its navigation cell along", "[lab][edit]")
{
    const Bytes original = ruleMap();
    const lab::EditableFile file = open(original, "omp");
    Result<map::Map> parsed = map::parseMap(original);
    REQUIRE(parsed);
    const map::Entity& placed = parsed->groups[0].entities[2];
    const lab::FieldPlace place = placeOf(file, placed.span, lab::Scope::Map, "position");
    const lab::FieldEdit edit = set(file, place, "12.5, 3, 0.75");
    CHECK(edit.oldValue == "50.5,3,60.25");
    CHECK(edit.newValue == "12.5,3,0.75");
    CHECK(edit.newSize == original.size());
    CHECK(edit.recomputed == std::vector<std::string>{"22 101 -> 25", "23 120 -> 1"});
    CHECK(edit.warnings.empty());
    Result<map::Map> moved = map::parseMap(edit.file);
    REQUIRE(moved);
    CHECK(moved->groups[0].entities[2].navX == 25);
    CHECK(moved->groups[0].entities[2].navZ == 1);
    // an entity without the pair gets no cell, and the file is still the
    // same size
    const map::Entity& zone = parsed->groups[0].entities[1];
    const lab::FieldEdit zoneEdit = set(file, placeOf(file, zone.span, lab::Scope::Map, "20"), "1,2,3");
    CHECK(zoneEdit.recomputed.empty());
    CHECK(zoneEdit.warnings.empty());
    // the position set back brings the cell back and gives the file back
    const lab::EditableFile movedFile = open(edit.file, "omp");
    const lab::FieldEdit back =
        set(movedFile, placeOf(movedFile, moved->groups[0].entities[2].span, lab::Scope::Map, "20"), "50.5,3,60.25");
    CHECK(back.file == original);
}

TEST_CASE("the next chunk and the next global id of a pack follow its records and its counter", "[lab][edit][insert]")
{
    const Bytes original = editPack();
    const lab::EditableFile file = open(original, "prp");
    Result<std::string> chunk = lab::nextChunkBeside(file, "[15]0\\0");
    REQUIRE(chunk);
    CHECK(*chunk == "[15]0\\2");
    Result<std::string> mesh = lab::nextChunkBeside(file, "[TEST]MESH\\1");
    REQUIRE(mesh);
    CHECK(*mesh == "[TEST]MESH\\2");
    CHECK_FALSE(lab::nextChunkBeside(file, "[15]1\\0")); // no record of that group
    CHECK_FALSE(lab::nextChunkBeside(file, "Oak"));
    Result<lab::NewGlobalId> id = lab::nextGlobalId(file);
    REQUIRE(id);
    CHECK(id->fromCounter);
    CHECK(id->counter == 2);
    CHECK(id->id == 0x00400002u);

    // the copy of a template: the chunk, the global id, the counter bumped
    lab::RecordCopy copy;
    copy.chunk = *chunk;
    copy.hasGlobalId = true;
    copy.globalId = id->id;
    const Span oak = spanOfChunk(original, "[15]0\\0");
    Result<Bytes> bytes = lab::recordCopyBytes(file, oak, copy);
    REQUIRE(bytes);
    std::optional<container::Record> record = container::parseRecord(*bytes, Span{0, bytes->size()});
    REQUIRE(record);
    CHECK(container::readLengthString(*bytes, *record->list.find(20)) == "[15]0\\2");
    CHECK(container::readU32(*bytes, *record->list.find(22)) == 0x00400002u);
    CHECK(container::readLengthString(*bytes, *record->list.find(21)) == "Oak A - Brown");
    CHECK(bytes->size() == oak.size());
    lab::RecordCopy noId;
    noId.chunk = "[15]0\\3";
    noId.hasGlobalId = true;
    CHECK_FALSE(lab::recordCopyBytes(file, spanOfChunk(original, "[TEST]MESH\\1"), noId));
}

TEST_CASE("an edit session copies and removes entities and records, undoes and redoes them, and the recipe "
          "replays them",
          "[lab][edit][session][insert]")
{
    const std::filesystem::path scratch = scratchFolder("th_edit_session_records");
    const Bytes map = ruleMap();
    const Bytes pack = editPack();
    const std::filesystem::path game = gameWith(scratch / "game", "Maps/Test/Edit.omp", map);
    gameWith(game, "Resources/Edit Pack.prp", pack);
    const std::filesystem::path mod = scratch / "mod";

    // the map: a copy of the zone beside itself, the first entity removed,
    // the copy moved by a field edit afterwards
    lab::EditSession session = sessionOf(map, "Maps/Test/Edit.omp");
    lab::EditRequest copy;
    copy.kind = lab::EditRequest::Kind::Copy;
    copy.locator = lab::EditLocator::ofEntity(12);
    copy.position = "32,2,40";
    const lab::SessionEdit copied = applied(session, copy);
    CHECK(copied.label() == "copy of PQ_BLOCKER_01");
    CHECK(copied.request.newId == 15);
    CHECK(copied.request.kind == lab::EditRequest::Kind::Copy);
    CHECK(copied.className == "environmentZone");
    CHECK(copied.result.newValue == "entity 15");
    CHECK(copied.result.newSize > map.size());
    CHECK(copied.result.warnings.empty());
    CHECK(entityIds(bytesOf(session)) == std::vector<std::vector<u32>>{{11, 12, 14, 15}, {13}});
    const Bytes afterCopy = bytesOf(session);

    lab::EditRequest remove;
    remove.kind = lab::EditRequest::Kind::Remove;
    remove.locator = lab::EditLocator::ofEntity(11);
    const lab::SessionEdit removed = applied(session, remove);
    CHECK(removed.label() == "removal of entity 11");
    CHECK(removed.references.empty());
    CHECK(removed.result.newValue == "none");
    CHECK(entityIds(bytesOf(session)) == std::vector<std::vector<u32>>{{12, 14, 15}, {13}});
    const Bytes afterRemove = bytesOf(session);

    // the copy is found by its id behind the removal
    const lab::SessionEdit moved = applied(session, request(lab::EditLocator::ofEntity(15), "position", "33,2,40"));
    CHECK(moved.subject == "entity 15");
    CHECK(moved.result.recomputed.empty()); // the zone carries no cell
    Result<map::Map> parsed = map::parseMap(session.bytes());
    REQUIRE(parsed);
    REQUIRE(entityOf(*parsed, 15) != nullptr);
    CHECK(entityOf(*parsed, 15)->position.x == 33.0f);
    CHECK(entityOf(*parsed, 15)->scriptName.empty());
    CHECK(entityOf(*parsed, 11) == nullptr);

    // a second copy gets the next id, and an id in use or a missing entity
    // is refused without a change
    const Bytes before = bytesOf(session);
    lab::EditRequest taken = copy;
    taken.newId = 13;
    CHECK_FALSE(session.apply(taken));
    lab::EditRequest missing = copy;
    missing.locator = lab::EditLocator::ofEntity(11);
    CHECK_FALSE(session.apply(missing));
    lab::EditRequest walk = copy;
    walk.locator = lab::EditLocator::walk("20/33");
    CHECK_FALSE(session.apply(walk));
    CHECK(bytesOf(session) == before);
    lab::EditRequest second = copy;
    second.locator = lab::EditLocator::ofEntity(15);
    second.position.clear();
    second.keepName = true;
    const lab::SessionEdit twice = applied(session, second);
    CHECK(twice.request.newId == 16);
    REQUIRE(session.edits().size() == 4);

    // undo by replay, redo
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == afterRemove);
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == afterCopy);
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == map);
    REQUIRE(session.redo());
    CHECK(bytesOf(session) == afterCopy);
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    CHECK(session.edits().size() == 4);
    CHECK(entityOf(*map::parseMap(session.bytes()), 16) != nullptr);

    // the recipe carries the copies with the ids they got, and replays
    Result<lab::SavedMod> saved = lab::saveAsMod(session, mod, game);
    INFO((saved ? std::string() : saved.error().message));
    REQUIRE(saved);
    Result<Bytes> recipeText = file::readAll(saved->recipe);
    REQUIRE(recipeText);
    Result<json::Value> recipe =
        json::parse(std::string_view(reinterpret_cast<const char*>(recipeText->data()), recipeText->size()));
    REQUIRE(recipe);
    REQUIRE(recipe->get("edits").size() == 4);
    const json::Value& first = recipe->get("edits").asArray()[0];
    CHECK(first.get("copy").get("entity").asInt() == 12);
    CHECK(first.get("to").get("id").asInt() == 15);
    CHECK(first.get("to").get("position").asString() == "32,2,40");
    CHECK_FALSE(first.get("to").has("keepName"));
    CHECK_FALSE(first.has("field"));
    const json::Value& gone = recipe->get("edits").asArray()[1];
    CHECK(gone.get("remove").get("entity").asInt() == 11);
    CHECK_FALSE(gone.has("to"));
    const json::Value& kept = recipe->get("edits").asArray()[3];
    CHECK(kept.get("to").get("keepName").asBool());
    CHECK_FALSE(kept.get("to").has("position"));
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    INFO((replayed ? std::string() : replayed.error().message));
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
    CHECK(replayed->edits()[0].request.newId == 15);
    CHECK(replayed->edits()[3].request.keepName);
    CHECK(replayed->edits()[3].result.warnings.size() == 1);

    // the pack: a copy of a template with the next chunk, the next global id
    // and item 19 bumped, then the original removed; replayed as well
    lab::EditSession packSession = sessionOf(pack, "Resources/Edit Pack.prp");
    lab::EditRequest copyRecord;
    copyRecord.kind = lab::EditRequest::Kind::Copy;
    copyRecord.locator = lab::EditLocator::record("[15]0\\1");
    const lab::SessionEdit copiedRecord = applied(packSession, copyRecord);
    CHECK(copiedRecord.label() == "copy of Oak B - Brown");
    CHECK(copiedRecord.request.newChunk == "[15]0\\2");
    CHECK(copiedRecord.request.newId == 0x00400002u);
    CHECK(copiedRecord.result.recomputed == std::vector<std::string>{"19 2 -> 3"});
    CHECK(templateEntries(bytesOf(packSession)) ==
          std::vector<std::pair<u32, std::string>>{{0, "[15]0\\0"}, {1, "[15]0\\1"}, {2, "[15]0\\2"}});
    {
        Result<container::Pack> opened = container::Pack::fromMemory(bytesOf(packSession));
        REQUIRE(opened);
        CHECK(container::readI32(opened->bytes(), *opened->topList().find(19)) == 3);
        const container::AssetRecord* made = recordByChunk(*opened, "[15]0\\2");
        REQUIRE(made != nullptr);
        CHECK(made->name == "Oak B - Brown");
        CHECK(container::readU32(opened->bytes(), *made->record.list.find(22)) == 0x00400002u);
        checkRecordsKept(pack, bytesOf(packSession), "[15]0\\2");
    }
    lab::EditRequest removeRecord;
    removeRecord.kind = lab::EditRequest::Kind::Remove;
    removeRecord.locator = lab::EditLocator::record("[15]0\\1");
    const lab::SessionEdit removedRecord = applied(packSession, removeRecord);
    CHECK(removedRecord.label() == "removal of Oak B - Brown");
    CHECK(removedRecord.result.warnings.size() == 1);
    CHECK(templateEntries(bytesOf(packSession)) ==
          std::vector<std::pair<u32, std::string>>{{0, "[15]0\\0"}, {1, "[15]0\\2"}});
    lab::EditRequest again = copyRecord;
    again.locator = lab::EditLocator::record("[15]0\\2");
    again.newChunk = "[15]0\\0";
    CHECK_FALSE(packSession.apply(again)); // the chunk is in use
    again.newChunk = "[15]0\\7";
    again.newId = 0x00400009u;
    const lab::SessionEdit named = applied(packSession, again);
    CHECK(named.request.newChunk == "[15]0\\7");
    CHECK(named.result.recomputed.empty()); // an id given by hand leaves the counter
    Result<lab::SavedMod> savedPack = lab::saveAsMod(packSession, mod, game);
    REQUIRE(savedPack);
    Result<lab::EditSession> packAgain = lab::applyRecipeFile(savedPack->recipe, game);
    INFO((packAgain ? std::string() : packAgain.error().message));
    REQUIRE(packAgain);
    CHECK(bytesOf(*packAgain) == bytesOf(packSession));
    REQUIRE(packSession.undo());
    REQUIRE(packSession.undo());
    REQUIRE(packSession.undo());
    CHECK(bytesOf(packSession) == pack);
}

TEST_CASE("a copy and a removal on one line name their entity or record and the fields of the copy",
          "[lab][edit][session][insert]")
{
    Result<lab::EditRequest> copy = lab::parseEditRequest("copy entity=33554756 position=306.5,168.08,255.35");
    REQUIRE(copy);
    CHECK(copy->kind == lab::EditRequest::Kind::Copy);
    CHECK(copy->locator == lab::EditLocator::ofEntity(33554756));
    CHECK(copy->position == "306.5,168.08,255.35");
    CHECK(copy->newId == 0);
    CHECK_FALSE(copy->keepName);
    Result<lab::EditRequest> full = lab::parseEditRequest("copy  id=77 keep-name entity=12");
    REQUIRE(full);
    CHECK(full->newId == 77);
    CHECK(full->keepName);
    CHECK(full->locator == lab::EditLocator::ofEntity(12));
    Result<lab::EditRequest> record = lab::parseEditRequest("copy record=[15]0\\1 chunk=[15]0\\9");
    REQUIRE(record);
    CHECK(record->locator == lab::EditLocator::record("[15]0\\1"));
    CHECK(record->newChunk == "[15]0\\9");
    Result<lab::EditRequest> remove = lab::parseEditRequest("remove entity=33554756");
    REQUIRE(remove);
    CHECK(remove->kind == lab::EditRequest::Kind::Remove);
    CHECK(remove->locator == lab::EditLocator::ofEntity(33554756));
    CHECK_FALSE(lab::parseEditRequest("copy"));
    CHECK_FALSE(lab::parseEditRequest("copy position=1,2,3"));
    CHECK_FALSE(lab::parseEditRequest("copy entity=12 entity=13"));
    CHECK_FALSE(lab::parseEditRequest("copy entity=12 id=0"));
    CHECK_FALSE(lab::parseEditRequest("copy walk=20/33"));
    CHECK_FALSE(lab::parseEditRequest("remove entity=12 position=1,2,3"));
    CHECK_FALSE(lab::parseEditRequest("remove record=[15]0\\1 keep-name"));
    // the recipe forms read back
    json::Value edit = json::Value::object();
    json::Value from = json::Value::object();
    from.set("entity", 12);
    edit.set("copy", from);
    json::Value to = json::Value::object();
    to.set("id", 15);
    to.set("keepName", true);
    edit.set("to", to);
    json::Value recipe = json::Value::object();
    recipe.set("version", 1);
    recipe.set("file", "Maps/Test/Edit.omp");
    const Bytes map = ruleMap();
    recipe.set("size", static_cast<unsigned long long>(map.size()));
    Result<json::Value> made = lab::recipeOf(sessionOf(map, "Maps/Test/Edit.omp"));
    REQUIRE(made);
    recipe.set("head", made->get("head").asString());
    recipe.set("tail", made->get("tail").asString());
    recipe.set("edits", json::Value(json::Value::Array{edit}));
    const std::filesystem::path game =
        gameWith(scratchFolder("th_edit_session_record_recipe") / "game", "Maps/Test/Edit.omp", map);
    Result<lab::EditSession> replayed = lab::applyRecipe(recipe, game);
    INFO((replayed ? std::string() : replayed.error().message));
    REQUIRE(replayed);
    CHECK(replayed->edits()[0].request.kind == lab::EditRequest::Kind::Copy);
    CHECK(replayed->edits()[0].request.newId == 15);
    CHECK(replayed->edits()[0].request.keepName);
    to.set("keepName", "yes");
    edit.set("to", to);
    recipe.set("edits", json::Value(json::Value::Array{edit}));
    CHECK_FALSE(lab::applyRecipe(recipe, game));
    json::Value both = json::Value::object();
    both.set("copy", from);
    both.set("remove", from);
    recipe.set("edits", json::Value(json::Value::Array{both}));
    CHECK_FALSE(lab::applyRecipe(recipe, game));
}

TEST_CASE("the two files of the second gate: a prop of the tower copied beside itself and a prop taken out",
          "[lab][edit][session][insert][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // made once for both sections, so that the two files of the gate lie
    // beside each other afterwards
    static const std::filesystem::path scratch = scratchFolder("th_edit_records_game");
    const Bytes original = readGame(root, kTower);
    Result<map::Map> parsed = map::parseMap(original);
    REQUIRE(parsed);
    const map::MapScriptIndex index = map::MapScriptIndex::build(*parsed);
    const u32 nextId = map::nextFreeId(*parsed);
    CHECK(nextId == 33560316);
    CHECK(map::highestId(*parsed) == 33560315);
    const map::Entity* rubble = entityOf(*parsed, kRubbleId);
    REQUIRE(rubble != nullptr);
    CHECK(rubble->scriptName == "PQ_BLOCKER_01");
    // the rubble is named by the chunk of item 36 of the map, which destroys
    // it once a mistress is in; the pillar base nothing refers to
    const std::vector<map::EntityReference> rubbleRefs = map::referencesTo(*parsed, index, kRubbleId);
    REQUIRE(rubbleRefs.size() == 1);
    CHECK(rubbleRefs[0].kind == map::ReferenceKind::MapChunk);
    CHECK(rubbleRefs[0].what == "the chunk of item 36 of the map");
    constexpr u32 kPillarBase = 33554438; // ThroneRoom_Pillarbase_063, group BASE, (262, 168, 222)
    const map::Entity* pillar = entityOf(*parsed, kPillarBase);
    REQUIRE(pillar != nullptr);
    CHECK(pillar->templateId == 163578468u);
    CHECK(pillar->scriptName == "PILLAR_BASE"); // a name no script, event or body of the map uses
    CHECK(map::referencesTo(*parsed, index, kPillarBase).empty());
    const size_t entities = parsed->entityCount();
    CHECK(entities == 1042);

    // every entity of the map but the one that came or went holds the bytes
    // it held; the groups keep their order
    const auto checkOthersKept = [&](const Bytes& edited, u32 except, size_t expected) {
        Result<map::Map> reread = map::parseMap(edited);
        REQUIRE(reread);
        REQUIRE(reread->groups.size() == parsed->groups.size());
        size_t same = 0;
        size_t count = 0;
        for (size_t g = 0; g < parsed->groups.size(); ++g) {
            CHECK(reread->groups[g].name == parsed->groups[g].name);
            size_t e = 0;
            for (const map::Entity& old : parsed->groups[g].entities) {
                if (old.id == except) {
                    continue;
                }
                REQUIRE(e < reread->groups[g].entities.size());
                const map::Entity& now = reread->groups[g].entities[e++];
                CHECK(now.id == old.id);
                same += sameBytes(ByteSpan(original).subspan(static_cast<size_t>(old.span.offset),
                                                             static_cast<size_t>(old.span.size())),
                                  ByteSpan(edited).subspan(static_cast<size_t>(now.span.offset),
                                                           static_cast<size_t>(now.span.size())))
                            ? 1
                            : 0;
                ++count;
            }
            count += 0;
        }
        CHECK(same == count);
        CHECK(reread->entityCount() == expected);
        return reread;
    };

    SECTION("13-11: the stair rubble copied two units along x")
    {
        lab::EditSession session = sessionOf(original, kTower);
        lab::EditRequest copy;
        copy.kind = lab::EditRequest::Kind::Copy;
        copy.locator = lab::EditLocator::ofEntity(kRubbleId);
        copy.position = "306.541779,168.083282,255.352905";
        const lab::SessionEdit edit = applied(session, copy);
        CHECK(edit.label() == "copy of PQ_BLOCKER_01");
        CHECK(edit.request.newId == nextId);
        CHECK(edit.className == "entity");
        CHECK(edit.result.warnings.empty());
        const Bytes edited = bytesOf(session);
        Result<map::Map> reread = checkOthersKept(edited, 0, entities + 1);
        const map::Entity* made = entityOf(*reread, nextId);
        REQUIRE(made != nullptr);
        CHECK(made->scriptName.empty());
        CHECK(made->templateId == rubble->templateId);
        CHECK(made->position.x == 306.541779f);
        CHECK(made->position.y == rubble->position.y);
        CHECK(made->position.z == rubble->position.z);
        CHECK(made->navX == 613);
        CHECK(made->navZ == 510);
        CHECK(made->flag == rubble->flag);
        // the copy is the last entity of BASE, and the counters follow: the
        // id that comes next lies one above it; nothing else of the map changed
        CHECK(reread->groups.front().entities.back().id == nextId);
        CHECK(map::nextFreeId(*reread) == nextId + 1);
        CHECK(map::referencesTo(*reread, map::MapScriptIndex::build(*reread), nextId).empty());
        // field by field: 10, 20, 22 and 23 differ, 12 is left out, the rest
        // is byte for byte the original
        std::optional<container::Record> a = container::parseRecord(original, rubble->span);
        std::optional<container::Record> b = container::parseRecord(edited, made->span);
        REQUIRE(a);
        REQUIRE(b);
        REQUIRE(b->list.entries.size() + 1 == a->list.entries.size());
        size_t at = 0;
        for (const container::Entry& field : a->list.entries) {
            if (field.id == 12) {
                continue;
            }
            const container::Entry& other = b->list.entries[at++];
            INFO(field.id);
            CHECK(other.id == field.id);
            const bool differs = field.id == 10 || field.id == 20 || field.id == 22;
            const bool cell = field.id == 23; // twice the z, which did not move
            CHECK((cell || sameBytes(bytesOf(original, field), bytesOf(edited, other)) != differs));
        }
        // the copy is the record without the 17 bytes of the name (an i32 and
        // 13 characters, no NUL on a map) and its byte pair; the list of BASE
        // gains an i32 pair, since the copy sits past byte 255 of its data
        CHECK(made->span.size() == rubble->span.size() - (4 + 13) - 2);
        REQUIRE(edit.result.lists.size() == 7);
        CHECK(edit.result.lists.back().newWide == edit.result.lists.back().oldWide + 1);
        CHECK(edited.size() == original.size() + edit.result.lists[0].newSize - edit.result.lists[0].oldSize);
        CHECK(edited.size() == original.size() + made->span.size() + 8);

        Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "copy", root);
        INFO((saved ? std::string() : saved.error().message));
        REQUIRE(saved);
        Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, root);
        INFO((replayed ? std::string() : replayed.error().message));
        REQUIRE(replayed);
        CHECK(bytesOf(*replayed) == edited);
        CHECK(replayed->edits()[0].request.newId == nextId);
        REQUIRE(session.undo());
        CHECK(bytesOf(session) == original);
    }

    SECTION("13-12: the pillar base of the throne room taken out")
    {
        lab::EditSession session = sessionOf(original, kTower);
        lab::EditRequest remove;
        remove.kind = lab::EditRequest::Kind::Remove;
        remove.locator = lab::EditLocator::ofEntity(kPillarBase);
        const lab::SessionEdit edit = applied(session, remove);
        CHECK(edit.label() == "removal of PILLAR_BASE");
        CHECK(edit.references.empty());
        CHECK(edit.result.warnings.empty());
        const Bytes edited = bytesOf(session);
        Result<map::Map> reread = checkOthersKept(edited, kPillarBase, entities - 1);
        CHECK(entityOf(*reread, kPillarBase) == nullptr);
        CHECK(edited.size() == original.size() - pillar->span.size() - 8); // its i32 pair goes too
        REQUIRE(edit.result.lists.size() == 7);
        CHECK(edit.result.lists.back().renumbered);
        CHECK(map::nextFreeId(*reread) == nextId);
        Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "remove", root);
        REQUIRE(saved);
        Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, root);
        INFO((replayed ? std::string() : replayed.error().message));
        REQUIRE(replayed);
        CHECK(bytesOf(*replayed) == edited);
        REQUIRE(session.undo());
        CHECK(bytesOf(session) == original);

        // the rubble taken out instead: the chunk of item 36 is reported
        lab::EditRequest rubbleOut = remove;
        rubbleOut.locator = lab::EditLocator::ofEntity(kRubbleId);
        const lab::SessionEdit named = applied(session, rubbleOut);
        CHECK(named.references == std::vector<std::string>{"map chunk: the chunk of item 36 of the map"});
        CHECK(named.result.warnings.size() == 1);
    }
}
