// The edit primitive: one entry of a file replaced and every list above it
// laid out again, and `lab set` on top of it, which finds a field by its
// schema path and reads the value by its schema type. The synthetic cases
// build a pack and a map whose lists follow the rule of the game's writer, so
// an edit that is undone gives the file back byte for byte; the [game] cases
// write the three files of the in-game checks from the installation and read
// them back.

#include "edit_builders.hpp"
#include "effect_builders.hpp"
#include "lzx_builders.hpp"
#include "map_builders.hpp"
#include "mini_pack.hpp"
#include "test_env.hpp"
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
#include <th/lab/edit_line.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/lab/schema.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/references.hpp>
#include <th/text/localisation.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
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
    return packBytes(top, "Edit Pack");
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
    Result<text::StringTable> table = text::parseStringTable(asText(block->text.first(longer.size())));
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

lab::EditRequest request(lab::EditLocator locator, std::string field, std::string value, bool fromFile = false)
{
    return lab::EditRequest{std::move(locator), std::move(field), lab::EditValue{std::move(value), fromFile}};
}

/// A game folder holding `data` at `relative`, for a recipe to be replayed on.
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
    Result<json::Value> recipe = json::parse(asText(*recipeText));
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
    CHECK(lab::applyRecipe(*recipe, {game}));

    // the file of another installation: one byte more, or other bytes at the ends
    {
        Bytes longer = pack;
        longer.push_back(0);
        const std::filesystem::path other = gameWith(scratch / "longer", "Resources/Edit Pack.prp", longer);
        Result<lab::EditSession> refused = lab::applyRecipe(*recipe, {other});
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message.find("bytes") != std::string::npos);
    }
    {
        Bytes changed = pack;
        changed[13] ^= 1;
        const std::filesystem::path other = gameWith(scratch / "changed", "Resources/Edit Pack.prp", changed);
        CHECK_FALSE(lab::applyRecipe(*recipe, {other}));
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
        CHECK_FALSE(lab::applyRecipe(bad, {game}));
    }
    {
        json::Value bad = *recipe;
        json::Value edit = json::Value::object();
        edit.set("record", "[15]0\\0");
        edit.set("entity", 12);
        edit.set("field", "36");
        edit.set("value", "1");
        bad.set("edits", json::Value(json::Value::Array{edit}));
        CHECK_FALSE(lab::applyRecipe(bad, {game}));
        json::Value missing = json::Value::object();
        missing.set("record", "[15]0\\7");
        missing.set("field", "36");
        missing.set("value", "1");
        bad.set("edits", json::Value(json::Value::Array{missing}));
        Result<lab::EditSession> refused = lab::applyRecipe(bad, {game});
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

TEST_CASE("the words of an edit line: the spaces in front skipped, a quoted name one word, the rest behind one space",
          "[lab][edit][session]")
{
    lab::EditLineReader line("  walk=70/92/#\"Banner B\"/44  'a b' c  ");
    CHECK(line.word() == "walk=70/92/#\"Banner B\"/44");
    CHECK(line.rest() == " 'a b' c  ");
    // a quote that opens no record name of a walk step is a character
    CHECK(line.word() == "'a");
    CHECK(line.word() == "b'");
    CHECK(line.word() == "c");
    CHECK(line.rest() == " ");
    CHECK(line.word().empty());
    CHECK(line.rest().empty());

    // a quote of the other kind inside a quoted name, and a quote never closed
    lab::EditLineReader mixed("#\"Ban'ner\" x");
    CHECK(mixed.word() == "#\"Ban'ner\"");
    CHECK(mixed.rest() == "x");
    lab::EditLineReader open("#'open x y");
    CHECK(open.word() == "#'open x y");
    CHECK(open.rest().empty());
}

TEST_CASE("an unpaired quote in a group, a chunk or a key glues no word behind it", "[lab][edit][session]")
{
    Result<lab::EditRequest> add = lab::parseEditRequest("add template=5 position=1,2,3 group=O'Brien seed=3");
    REQUIRE(add);
    CHECK(add->locator.group == "O'Brien");
    CHECK(add->seed == 3);
    Result<lab::EditRequest> copy = lab::parseEditRequest("copy record=[X]\"0\\1 chunk=[X]\"0\\2 id=7");
    REQUIRE(copy);
    CHECK(copy->locator.chunk == "[X]\"0\\1");
    CHECK(copy->newChunk == "[X]\"0\\2");
    CHECK(copy->newId == 7);
    Result<lab::EditRequest> text = lab::parseEditRequest("text=O'NEIL@1@10 english It's here");
    REQUIRE(text);
    CHECK(text->key == "O'NEIL@1@10");
    CHECK(text->language == "english");
    CHECK(text->value.text == "It's here");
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
    std::string text(asText(block->text));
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
    const std::filesystem::path root = gameRootOrSkip();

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
        Result<text::StringTable> table = text::parseStringTable(asText(block->text));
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
    const std::filesystem::path root = gameRootOrSkip();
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
    const std::filesystem::path root = gameRootOrSkip();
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
    const std::filesystem::path root = gameRootOrSkip();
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
    Result<json::Value> recipe = json::parse(asText(*recipeText));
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

TEST_CASE("a copy of a record takes no global id another record of the pack carries", "[lab][edit][session][insert]")
{
    const Bytes pack = editPack();
    lab::EditSession session = sessionOf(pack, "Resources/Edit Pack.prp");
    lab::EditRequest copy;
    copy.kind = lab::EditRequest::Kind::Copy;
    copy.locator = lab::EditLocator::record("[15]0\\1");
    // the id of the other template, and the copy's own original's: both in use
    for (const u32 used : {0x00400000u, 0x00400001u}) {
        copy.newId = used;
        Result<lab::SessionEdit> refused = session.apply(copy);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message == str::format("a record of the pack already carries the global id {}", used));
    }
    CHECK(bytesOf(session) == pack);
    // a free one is taken, and leaves the counter of item 19
    copy.newId = 0x00400009u;
    const lab::SessionEdit taken = applied(session, copy);
    CHECK(taken.request.newId == 0x00400009u);
    CHECK(taken.result.recomputed.empty());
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
    Result<lab::EditSession> replayed = lab::applyRecipe(recipe, {game});
    INFO((replayed ? std::string() : replayed.error().message));
    REQUIRE(replayed);
    CHECK(replayed->edits()[0].request.kind == lab::EditRequest::Kind::Copy);
    CHECK(replayed->edits()[0].request.newId == 15);
    CHECK(replayed->edits()[0].request.keepName);
    to.set("keepName", "yes");
    edit.set("to", to);
    recipe.set("edits", json::Value(json::Value::Array{edit}));
    CHECK_FALSE(lab::applyRecipe(recipe, {game}));
    json::Value both = json::Value::object();
    both.set("copy", from);
    both.set("remove", from);
    recipe.set("edits", json::Value(json::Value::Array{both}));
    CHECK_FALSE(lab::applyRecipe(recipe, {game}));
}

TEST_CASE("the two files of the second gate: a prop of the tower copied beside itself and a prop taken out",
          "[lab][edit][session][insert][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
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

// --- a new entity from a template, and a field put into a record ---

namespace {

/// A structure piece the way the maps store one: fields 10, 11, 20, 60 (the
/// cell of the position), 61 (no turn) and 62 (an empty list), no rotation.
Bytes structureRecord(u32 id, const Vec3& position)
{
    const std::array<i32, 3> cell = lab::structureCell(position);
    ByteWriter cellBytes;
    cellBytes.i32v(cell[0]);
    cellBytes.i32v(cell[1]);
    cellBytes.i32v(cell[2]);
    ListBuilder fields;
    fields.add(10, maps::u32Bytes(id));
    fields.add(11, maps::u32Bytes(0x00400001u));
    fields.add(20, maps::vec3Bytes(position.x, position.y, position.z));
    fields.add(60, cellBytes.buffer());
    fields.add(61, i32Bytes(0));
    fields.add(62, Bytes{0});
    return maps::record(4, 80, fields);
}

/// The map of ruleMap() with a structure piece more in BASE (id 16) and an
/// empty third group.
Bytes templateMap()
{
    RuleList main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock({{"BASE",
                                     {maps::entityRecord(70, 11, Vec3{10.0f, 1.0f, 20.0f}, 0),
                                      maps::zoneRecord(12, 0x04400083u, "PQ_BLOCKER_01", Vec3{30.0f, 2.0f, 40.0f}),
                                      placedRecord(14, Vec3{50.5f, 3.0f, 60.25f}, 101, 120),
                                      structureRecord(16, Vec3{254.0f, 168.0f, 238.0f})}},
                                    {"CS1_ON", {maps::entityRecord(70, 13, Vec3{5.0f, 1.0f, 5.0f}, 0)}},
                                    {"EMPTY", {}}}));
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

/// The templates of editPack() as a session finds them: two oaks of class
/// (11,70,70,0).
std::optional<lab::TemplateFacts> syntheticTemplate(u32 id)
{
    if (id != 0x00400000u && id != 0x00400001u) {
        return std::nullopt;
    }
    lab::TemplateFacts facts;
    facts.id = id;
    facts.flag = {11, 70, 70, 0};
    facts.name = id == 0x00400000u ? "Oak A - Brown" : "Oak B - Brown";
    return facts;
}

} // namespace

TEST_CASE("the record of a new entity carries the fields of its class in their stored order", "[lab][edit][record]")
{
    // an oak of the synthetic pack: template class (11,70) places entities of
    // class (8,70), whose records carry two empty hook slots in field 30
    lab::NewEntity entity;
    entity.id = 17;
    entity.templateId = 0x00400000u;
    entity.flag = *lab::entityClassOfTemplate({11, 70, 70, 0});
    entity.position = Vec3{12.5f, 3.0f, -2.25f};
    CHECK(entity.flag == std::array<u8, 4>{8, 70, 70, 0});
    Result<lab::NewEntityRecord> made = lab::entityRecordBytes(entity);
    REQUIRE(made);
    CHECK(made->scope == "class (8,70,70,0)");
    CHECK(made->leftOut.empty());
    CHECK(fieldIds(made->bytes, Span{0, made->bytes.size()}) ==
          std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 42, 30});
    std::optional<container::Record> record = container::parseRecord(made->bytes, Span{0, made->bytes.size()});
    REQUIRE(record);
    CHECK(record->flag == entity.flag);
    CHECK(container::readU32(made->bytes, *record->list.find(10)) == 17);
    CHECK(container::readU32(made->bytes, *record->list.find(11)) == 0x00400000u);
    CHECK(container::readI32(made->bytes, *record->list.find(22)) == 25);
    CHECK(container::readI32(made->bytes, *record->list.find(23)) == -5);
    CHECK(container::readI32(made->bytes, *record->list.find(24)) == 127);
    CHECK(record->list.find(40)->size() == 1);
    CHECK(made->bytes[static_cast<size_t>(record->list.find(42)->offset())] == 1);
    // the hook block {30 -> {10 -> 257}, 31 -> {10 -> 257}}
    const container::Entry* hooks = record->list.find(30);
    REQUIRE(hooks != nullptr);
    CHECK(hooks->size() == 19);
    std::optional<container::List> slots = container::parseList(made->bytes, *hooks);
    REQUIRE(slots);
    REQUIRE(slots->size() == 2);
    CHECK(slots->entries[0].id == 30);
    CHECK(slots->entries[1].id == 31);
    std::optional<container::List> slot = container::parseList(made->bytes, slots->entries[0]);
    REQUIRE(slot);
    CHECK(container::readI32(made->bytes, *slot->find(10)) == 257);
    // the identity rotation unless one is asked for, and a seed where the
    // family stores one
    const container::Entry* rotation = record->list.find(21);
    REQUIRE(rotation != nullptr);
    CHECK(container::readF32Array(made->bytes, *rotation) == std::vector<f32>{0.0f, 0.0f, 0.0f, 1.0f});
    entity.rotation = Quat{0.0f, 0.707106781f, 0.0f, 0.707106781f};
    entity.seed = 200;
    Result<lab::NewEntityRecord> turned = lab::entityRecordBytes(entity);
    REQUIRE(turned);
    CHECK(fieldIds(turned->bytes, Span{0, turned->bytes.size()}) ==
          std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 41, 42, 30});
    record = container::parseRecord(turned->bytes, Span{0, turned->bytes.size()});
    REQUIRE(record);
    CHECK(container::readF32Array(turned->bytes, *record->list.find(21))[1] == 0.707106781f);
    CHECK(turned->bytes[static_cast<size_t>(record->list.find(41)->offset())] == 200);
    CHECK(turned->fields.size() == 11);

    // a structure piece: the cell and the quarter turns from the request; a
    // rotation is its quarter turns alone and goes into no field 21, and no
    // seed anywhere
    lab::NewEntity piece;
    piece.id = 18;
    piece.templateId = 0x00400001u;
    piece.flag = *lab::entityClassOfTemplate({5, 80, 70, 0});
    piece.position = Vec3{254.0f, 168.0f, 238.0f};
    CHECK(piece.flag == std::array<u8, 4>{4, 80, 70, 0});
    Result<lab::NewEntityRecord> structure = lab::entityRecordBytes(piece);
    REQUIRE(structure);
    CHECK(fieldIds(structure->bytes, Span{0, structure->bytes.size()}) == std::vector<u32>{10, 11, 20, 60, 61, 62});
    record = container::parseRecord(structure->bytes, Span{0, structure->bytes.size()});
    REQUIRE(record);
    CHECK(container::readF32Array(structure->bytes, *record->list.find(60)).size() == 3);
    CHECK(lab::structureCell(piece.position) == std::array<i32, 3>{63, 59, 56});
    CHECK(container::readI32(structure->bytes, *record->list.find(60)) == 63);
    CHECK(container::readU32(structure->bytes, *record->list.find(61)) == 0);
    CHECK(record->list.find(62)->size() == 1);
    piece.rotation = lab::rotationFromAngles(90.0f, 0.0f, 0.0f);
    Result<lab::NewEntityRecord> turnedPiece = lab::entityRecordBytes(piece);
    REQUIRE(turnedPiece);
    CHECK(fieldIds(turnedPiece->bytes, Span{0, turnedPiece->bytes.size()}) == std::vector<u32>{10, 11, 20, 60, 61, 62});
    record = container::parseRecord(turnedPiece->bytes, Span{0, turnedPiece->bytes.size()});
    REQUIRE(record);
    CHECK(container::readU32(turnedPiece->bytes, *record->list.find(61)) == 1);
    piece.rotation = lab::rotationFromAngles(45.0f, 0.0f, 0.0f);
    CHECK_FALSE(lab::entityRecordBytes(piece)); // no quarter turn
    piece.rotation = lab::rotationFromAngles(90.0f, 30.0f, 0.0f);
    CHECK_FALSE(lab::entityRecordBytes(piece)); // not about y alone
    piece.rotation = lab::rotationFromAngles(-90.0f, 0.0f, 0.0f);
    piece.seed = 3;
    CHECK_FALSE(lab::entityRecordBytes(piece));

    // the families the rule refuses, and a template class it does not know
    lab::NewEntity spawner = entity;
    spawner.flag = {22, 64, 70, 0};
    CHECK_FALSE(lab::entityRecordBytes(spawner));
    lab::NewEntity logic = entity;
    logic.flag = {19, 0, 70, 0};
    CHECK_FALSE(lab::entityRecordBytes(logic));
    lab::NewEntity light = entity;
    light.flag = {4, 33, 70, 0};
    CHECK_FALSE(lab::entityRecordBytes(light));
    CHECK_FALSE(lab::entityClassOfTemplate({99, 48, 70, 0}));

    // the place of a new field by the sequence of a family
    const std::span<const u32> objects = lab::entityFieldSequence(70);
    const std::vector<u32> present{10, 11, 20, 22, 23, 24, 40, 42, 30};
    CHECK(lab::fieldInsertIndex(objects, present, 21) == 3);
    CHECK(lab::fieldInsertIndex(objects, present, 41) == 7);
    CHECK(lab::fieldInsertIndex(objects, present, 12) == 2);
    CHECK(lab::fieldInsertIndex(objects, present, 70) == 9);
    CHECK_FALSE(lab::fieldInsertIndex(objects, present, 3080));
    CHECK_FALSE(lab::fieldInsertIndex(lab::entityFieldSequence(80), {}, 41));
    CHECK(lab::entityFieldSequence(5).empty());

    // the angles: a quarter turn about y, read back as the file stores it
    const Quat quarter = lab::rotationFromAngles(90.0f, 0.0f, 0.0f);
    CHECK(std::abs(quarter.y - 0.707106781f) < 1e-6f);
    CHECK(std::abs(quarter.w - 0.707106781f) < 1e-6f);
    CHECK(lab::quarterTurns(quarter) == 1);
    CHECK(lab::quarterTurns(lab::rotationFromAngles(180.0f, 0.0f, 0.0f)) == 2);
    CHECK(lab::quarterTurns(lab::rotationFromAngles(-90.0f, 0.0f, 0.0f)) == 3);
    CHECK(lab::quarterTurns(lab::rotationFromAngles(-40.0f, 0.0f, 0.0f)) == 0);
    CHECK(lab::quarterTurns(Quat{0.0f, 0.0f, 0.0f, 0.0f}) == 0);
    // the turns a structure piece takes, and the rotation 61 stands for
    for (const i32 turns : {0, 1, 2, 3, 5, -1}) {
        const Quat stood = map::quarterTurnRotation(turns);
        CHECK(lab::quarterTurns(stood) == static_cast<u32>(((turns % 4) + 4) % 4));
        CHECK(lab::isQuarterTurn(stood));
    }
    CHECK(lab::isQuarterTurn(quarter));
    CHECK(lab::isQuarterTurn(Quat{0.0f, -1.0f, 0.0f, 0.0f}));
    CHECK_FALSE(lab::isQuarterTurn(lab::rotationFromAngles(-40.0f, 0.0f, 0.0f)));
    CHECK_FALSE(lab::isQuarterTurn(lab::rotationFromAngles(90.0f, 0.0f, 90.0f)));
    CHECK_FALSE(lab::isQuarterTurn(Quat{0.0f, 0.0f, 0.0f, 0.0f}));
    Result<Quat> back = lab::parseRotation(lab::rotationText(quarter));
    REQUIRE(back);
    CHECK(back->y == quarter.y);
    CHECK_FALSE(lab::parseRotation("1,2,3"));
    CHECK_FALSE(lab::parsePosition("1,2"));
    CHECK_FALSE(lab::parsePosition("1,2,x"));
}

TEST_CASE("the line of the seed of a new entity says its number", "[lab][edit][record]")
{
    lab::NewEntity entity;
    entity.id = 17;
    entity.templateId = 0x00400000u;
    entity.flag = *lab::entityClassOfTemplate({11, 70, 70, 0});
    entity.position = Vec3{12.5f, 3.0f, -2.25f};
    // 9 would be a tab and 65 an A as a character
    for (const u8 seed : {u8{9}, u8{65}, u8{200}}) {
        entity.seed = seed;
        Result<lab::NewEntityRecord> made = lab::entityRecordBytes(entity);
        REQUIRE(made);
        const std::string line =
            str::format("41 seed: {} (the request; put in where the family stores it)", static_cast<int>(seed));
        CHECK(std::count(made->fields.begin(), made->fields.end(), line) == 1);
    }
}

namespace {

/// A light template (7,33,70,0) with its block, one of the same class without
/// a block, and an id that a light template and an owl carry.
std::optional<lab::TemplateFacts> lightTemplates(u32 id)
{
    lab::TemplateFacts facts;
    facts.id = id;
    facts.flag = {7, 33, 70, 0};
    facts.pack = "Edit Pack.prp";
    switch (id) {
    case 0x00400010u:
        facts.name = "Lantern";
        facts.lightBlock = maps::lightBlock(0x000080FFu, 7.0f, false, 1);
        return facts;
    case 0x00400011u: facts.name = "Lantern without a block"; return facts;
    case 0x00400012u:
        facts.name = "Light- Normal";
        facts.lightBlock = maps::lightBlock(0x00FFFFFFu, 10.0f, true, 0);
        facts.otherClasses = {"owl (3,64,70,0) in Other Pack.prp"};
        return facts;
    default: return std::nullopt;
    }
}

/// The bytes of field `id` of the entity record at `span`.
Bytes recordField(ByteSpan file, Span span, u32 id)
{
    const std::optional<container::Record> record = container::parseRecord(file, span);
    REQUIRE(record);
    const container::Entry* entry = record->list.find(id);
    REQUIRE(entry != nullptr);
    const ByteSpan bytes = bytesOf(file, *entry);
    return Bytes(bytes.begin(), bytes.end());
}

} // namespace

TEST_CASE("an edit session adds a point light that starts with the light block of its template",
          "[lab][edit][session][record][light]")
{
    const std::filesystem::path scratch = scratchFolder("th_edit_session_light");
    const Bytes map = templateMap();
    const std::filesystem::path game = gameWith(scratch / "game", "Maps/Test/Light.omp", map);
    lab::EditSession session = sessionOf(map, "Maps/Test/Light.omp");
    session.setTemplateLookup(lightTemplates);
    Result<lab::EditRequest> add = lab::parseEditRequest("add template=4194320 position=12.5,3,-2.25");
    REQUIRE(add);
    const lab::SessionEdit added = applied(session, *add);
    CHECK(added.className == "class (4,33,70,0)");
    CHECK(added.request.newId == 17);
    const Bytes block = maps::lightBlock(0x000080FFu, 7.0f, false, 1);
    CHECK(std::count(added.fields.begin(), added.fields.end(),
                     str::format("3080 light block: {} bytes, field 70 of the template (a new light starts with the "
                                 "values of its template)",
                                 block.size())) == 1);
    Result<map::Map> after = map::parseMap(session.bytes());
    REQUIRE(after);
    const map::Entity* made = entityOf(*after, 17);
    REQUIRE(made != nullptr);
    CHECK(made->flag == std::array<u8, 4>{4, 33, 70, 0});
    CHECK(fieldIds(session.bytes(), made->span) == std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 42, 3080});
    CHECK(recordField(session.bytes(), made->span, 3080) == block);
    // read back by the parser of the maps with the values of the template
    REQUIRE(made->hasLight);
    CHECK(made->light.color == 0x000080FFu);
    CHECK(made->light.radius == 7.0f);
    CHECK_FALSE(made->light.quadratic);
    CHECK(made->light.effect == map::LightEffect::Flicker);
    CHECK(made->light.offset.y == 2.5f);
    CHECK(made->rotation.w == 1.0f);
    // the recipe gives the same bytes
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", game);
    REQUIRE(saved);
    Result<lab::EditSession> again = lab::applyRecipeFile(saved->recipe, game, lightTemplates);
    REQUIRE(again);
    CHECK(bytesOf(*again) == bytesOf(session));
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == map);

    // a light template without a block, and an id two classes carry
    Result<lab::SessionEdit> bare = session.apply(*lab::parseEditRequest("add template=4194321 position=1,2,3"));
    REQUIRE_FALSE(bare);
    CHECK(bare.error().message ==
          "the template keeps no light block in its field 70, which a new point light starts with");
    Result<lab::SessionEdit> shared = session.apply(*lab::parseEditRequest("add template=4194322 position=1,2,3"));
    REQUIRE_FALSE(shared);
    CHECK(shared.error().message ==
          "records of two classes carry the global id 4194322 (Light- Normal (7,33,70,0) in Edit Pack.prp; owl "
          "(3,64,70,0) in Other Pack.prp), so add builds no entity from it; an entity of that template is made by a "
          "copy of one that stands (copy entity=<id>)");
    CHECK(bytesOf(session) == map);
}

TEST_CASE("the record of a point light takes a light block and nothing else does", "[lab][edit][record][light]")
{
    lab::NewEntity light;
    light.id = 40;
    light.templateId = 448;
    light.flag = {4, 33, 70, 0};
    light.position = Vec3{1.0f, 2.0f, 3.0f};
    light.lightBlock = maps::lightBlock(0x00FFDFAEu, 12.0f, true, 0);
    Result<lab::NewEntityRecord> made = lab::entityRecordBytes(light);
    REQUIRE(made);
    CHECK(made->scope == "class (4,33,70,0)");
    CHECK(made->leftOut.empty());
    CHECK(fieldIds(made->bytes, Span{0, made->bytes.size()}) ==
          std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 42, 3080});
    CHECK(recordField(made->bytes, Span{0, made->bytes.size()}, 24) == maps::u32Bytes(127));
    CHECK(recordField(made->bytes, Span{0, made->bytes.size()}, 40) == Bytes{0});
    CHECK(recordField(made->bytes, Span{0, made->bytes.size()}, 42) == Bytes{1});
    // no block, a block that is no list
    light.lightBlock.clear();
    CHECK_FALSE(lab::entityRecordBytes(light));
    light.lightBlock = Bytes{1, 2, 3};
    Result<lab::NewEntityRecord> broken = lab::entityRecordBytes(light);
    REQUIRE_FALSE(broken);
    CHECK(broken.error().message == "field 70 of the template is no list, so it is no light block");
    // a zone of (0,33,70,0) takes none: its template is no light template
    lab::NewEntity zone = light;
    zone.flag = {0, 33, 70, 0};
    zone.lightBlock = maps::lightBlock(0x00FFDFAEu, 12.0f, true, 0);
    Result<lab::NewEntityRecord> zoneRecord = lab::entityRecordBytes(zone);
    REQUIRE_FALSE(zoneRecord);
    CHECK(zoneRecord.error().message == "an entity of class (0,33,70,0) carries no light block; only a point light of "
                                        "(4,33,70,0) takes the block of its template");
    zone.lightBlock.clear();
    REQUIRE(lab::entityRecordBytes(zone));
}

TEST_CASE("an edit session adds an entity from a template, undoes it and replays it from the recipe",
          "[lab][edit][session][record]")
{
    const std::filesystem::path scratch = scratchFolder("th_edit_session_add");
    const Bytes map = templateMap();
    const std::filesystem::path game = gameWith(scratch / "game", "Maps/Test/Add.omp", map);
    const std::filesystem::path mod = scratch / "mod";
    Result<map::Map> before = map::parseMap(map);
    REQUIRE(before);
    REQUIRE(before->groups.size() == 3);
    REQUIRE(before->groups[0].entities.size() == 4);
    CHECK(before->groups[2].entities.empty());

    lab::EditSession session = sessionOf(map, "Maps/Test/Add.omp");
    Result<lab::EditRequest> parsed = lab::parseEditRequest("add template=4194304 position=12.5,3,-2.25");
    REQUIRE(parsed);
    CHECK(parsed->kind == lab::EditRequest::Kind::Add);
    CHECK(parsed->locator == lab::EditLocator::ofGroup("BASE"));
    CHECK(parsed->templateId == 0x00400000u);
    CHECK(parsed->position == "12.5,3,-2.25");
    CHECK(parsed->seed == -1);
    // no template index: refused without a change
    CHECK_FALSE(session.apply(*parsed));
    CHECK(bytesOf(session) == map);
    session.setTemplateLookup(syntheticTemplate);
    const lab::SessionEdit added = applied(session, *parsed);
    CHECK(added.label() == "Oak A - Brown added");
    CHECK(added.request.newId == 17);
    CHECK(added.request.locator.group == "BASE");
    CHECK(added.className == "class (8,70,70,0)");
    CHECK(added.result.oldValue == "none");
    CHECK(added.result.newValue == "entity 17");
    CHECK(added.fields.size() == 10);
    CHECK(added.result.lists.back().newCount == 5);
    CHECK_FALSE(added.result.lists.back().renumbered);
    Result<map::Map> after = map::parseMap(session.bytes());
    REQUIRE(after);
    REQUIRE(after->groups[0].entities.size() == 5);
    const map::Entity& made = after->groups[0].entities[4];
    CHECK(made.id == 17);
    CHECK(made.templateId == 0x00400000u);
    CHECK(made.flag == std::array<u8, 4>{8, 70, 70, 0});
    CHECK(made.position.x == 12.5f);
    CHECK(made.position.z == -2.25f);
    CHECK(made.navX == 25);
    CHECK(made.navZ == -5);
    CHECK(made.priority == 127);
    CHECK(made.rotationPresent);
    CHECK_FALSE(made.seedPresent);
    CHECK(made.scriptName.empty());
    CHECK(fieldIds(session.bytes(), made.span) == std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 42, 30});
    // every other entity byte for byte
    for (size_t g = 0; g < 2; ++g) {
        for (size_t e = 0; e < before->groups[g].entities.size(); ++e) {
            CHECK(sameBytes(bytesOf(map, container::Entry{0, before->groups[g].entities[e].span}),
                            bytesOf(session.bytes(), container::Entry{0, after->groups[g].entities[e].span})));
        }
    }
    CHECK(entityIds(bytesOf(session)) == std::vector<std::vector<u32>>{{11, 12, 14, 16, 17}, {13}, {}});

    // a second one into the empty group with a rotation, a seed and an id of
    // its own; a group the map lacks, an id in use, an unknown template and a
    // bad position are refused
    Result<lab::EditRequest> second =
        lab::parseEditRequest("add template=4194305 position=1,2,3 group=EMPTY id=40 rotation=0,1,0,0 seed=9");
    REQUIRE(second);
    const lab::SessionEdit addedSecond = applied(session, *second);
    CHECK(addedSecond.request.newId == 40);
    CHECK(addedSecond.subject == "Oak B - Brown");
    after = map::parseMap(session.bytes());
    REQUIRE(after);
    REQUIRE(after->groups[2].entities.size() == 1);
    CHECK(after->groups[2].entities[0].id == 40);
    CHECK(after->groups[2].entities[0].seed == 9);
    CHECK(after->groups[2].entities[0].rotation.y == 1.0f);
    CHECK(fieldIds(session.bytes(), after->groups[2].entities[0].span) ==
          std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 41, 42, 30});
    const Bytes twice = bytesOf(session);
    lab::EditRequest wrong = *parsed;
    wrong.locator = lab::EditLocator::ofGroup("NOWHERE");
    CHECK_FALSE(session.apply(wrong));
    wrong = *parsed;
    wrong.newId = 12;
    CHECK_FALSE(session.apply(wrong));
    wrong = *parsed;
    wrong.templateId = 0x00400009u;
    CHECK_FALSE(session.apply(wrong));
    wrong = *parsed;
    wrong.position = "1,2";
    CHECK_FALSE(session.apply(wrong));
    wrong = *parsed;
    wrong.seed = 300;
    CHECK_FALSE(session.apply(wrong));
    CHECK(bytesOf(session) == twice);
    CHECK_FALSE(lab::parseEditRequest("add position=1,2,3"));
    CHECK_FALSE(lab::parseEditRequest("add template=5"));
    CHECK_FALSE(lab::parseEditRequest("add template=5 position=1,2,3 seed=256"));
    CHECK_FALSE(lab::parseEditRequest("add template=5 position=1,2,3 keep-name"));

    // the recipe: the add lines with the ids given, replayed to the same bytes
    Result<lab::SavedMod> saved = lab::saveAsMod(session, mod, game);
    REQUIRE(saved);
    Result<json::Value> recipe = lab::recipeOf(session);
    REQUIRE(recipe);
    REQUIRE(recipe->get("edits").size() == 2);
    const json::Value& first = recipe->get("edits").asArray()[0];
    CHECK(first.get("add").get("template").asInt() == 0x00400000);
    CHECK(first.get("to").get("group").asString() == "BASE");
    CHECK(first.get("to").get("position").asString() == "12.5,3,-2.25");
    CHECK(first.get("to").get("id").asInt() == 17);
    CHECK_FALSE(first.get("to").has("rotation"));
    CHECK_FALSE(first.get("to").has("seed"));
    const json::Value& next = recipe->get("edits").asArray()[1];
    CHECK(next.get("to").get("group").asString() == "EMPTY");
    CHECK(next.get("to").get("rotation").asString() == "0,1,0,0");
    CHECK(next.get("to").get("seed").asInt() == 9);
    CHECK_FALSE(lab::applyRecipeFile(saved->recipe, game)); // no template index
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game, syntheticTemplate);
    INFO((replayed ? std::string() : replayed.error().message));
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == twice);
    CHECK(replayed->edits()[0].request.newId == 17);

    // undo gives the file back, redo the entity
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == map);
    REQUIRE(session.redo());
    CHECK(entityIds(bytesOf(session)) == std::vector<std::vector<u32>>{{11, 12, 14, 16, 17}, {13}, {}});
}

TEST_CASE("a field a record lacks is put in at the place the stored order gives", "[lab][edit][record]")
{
    const Bytes map = templateMap();
    lab::EditSession session = sessionOf(map, "Maps/Test/Add.omp");
    Result<map::Map> before = map::parseMap(map);
    REQUIRE(before);
    const map::Entity& piece = before->groups[0].entities[3];
    REQUIRE(piece.id == 16);
    REQUIRE_FALSE(piece.rotationPresent);
    CHECK(fieldIds(map, piece.span) == std::vector<u32>{10, 11, 20, 60, 61, 62});

    // a structure piece turns by its quarter turns about y, field 61: the
    // rotation asked of a piece without field 21 is written there, and field
    // 21 is not put in
    CHECK(piece.quarterTurns == 0);
    CHECK(piece.rotationFromTurns);
    const lab::SessionEdit turned =
        applied(session, request(lab::EditLocator::ofEntity(16), "21", "0,0.707106781,0,0.707106781"));
    CHECK(turned.label() == "rotation of entity 16");
    CHECK_FALSE(turned.result.inserted);
    CHECK(turned.result.writtenAs == 61);
    CHECK(turned.result.oldValue == "0,0,0,1");
    CHECK(turned.result.newValue == "0,0.707106769,0,0.707106769");
    CHECK(turned.result.recomputed == std::vector<std::string>{"61 0 -> 1"});
    CHECK(turned.result.newSize == turned.result.oldSize);
    Result<map::Map> after = map::parseMap(session.bytes());
    REQUIRE(after);
    const map::Entity& turnedPiece = after->groups[0].entities[3];
    CHECK_FALSE(turnedPiece.rotationPresent);
    CHECK(turnedPiece.rotationFromTurns);
    CHECK(turnedPiece.quarterTurns == 1);
    CHECK(std::abs(turnedPiece.rotation.y - 0.707106781f) < 1e-6f);
    CHECK(fieldIds(session.bytes(), turnedPiece.span) == std::vector<u32>{10, 11, 20, 60, 61, 62});
    for (size_t e = 0; e < 3; ++e) {
        CHECK(sameBytes(bytesOf(map, container::Entry{0, before->groups[0].entities[e].span}),
                        bytesOf(session.bytes(), container::Entry{0, after->groups[0].entities[e].span})));
    }
    // a piece turns by quarter turns about y alone, and 61 holds 0 to 3
    CHECK_FALSE(session.apply(request(lab::EditLocator::ofEntity(16), "21", "0,0.382683426,0,0.923879533")));
    CHECK_FALSE(session.apply(request(lab::EditLocator::ofEntity(16), "21", "0.707106781,0,0,0.707106781")));
    CHECK_FALSE(session.apply(request(lab::EditLocator::ofEntity(16), "61", "4")));
    CHECK_FALSE(session.apply(request(lab::EditLocator::ofEntity(16), "quarterTurns", "-1")));
    // set again, the turns follow; set by name, field 61 itself; moved, the cell follows
    const lab::SessionEdit turnedAgain = applied(session, request(lab::EditLocator::ofEntity(16), "21", "0,1,0,0"));
    CHECK_FALSE(turnedAgain.result.inserted);
    CHECK(turnedAgain.result.recomputed == std::vector<std::string>{"61 1 -> 2"});
    const lab::SessionEdit byTurns = applied(session, request(lab::EditLocator::ofEntity(16), "quarterTurns", "3"));
    CHECK(byTurns.label() == "quarterTurns of entity 16");
    CHECK(byTurns.result.oldValue == "2");
    CHECK(byTurns.result.recomputed.empty()); // no field 21 to follow
    CHECK(byTurns.result.writtenAs == 0);
    after = map::parseMap(session.bytes());
    REQUIRE(after);
    CHECK(after->groups[0].entities[3].quarterTurns == 3);
    CHECK(std::abs(after->groups[0].entities[3].rotation.w + 0.707106781f) < 1e-6f);
    const lab::SessionEdit moved = applied(session, request(lab::EditLocator::ofEntity(16), "20", "100,30,7"));
    CHECK(moved.result.recomputed == std::vector<std::string>{"60 63,59,56 -> 25,1,10"});
    // a seed on a structure piece: no structure of the game carries one
    CHECK_FALSE(session.apply(request(lab::EditLocator::ofEntity(16), "41", "5")));
    // the script name of a placed object goes in behind the template id,
    // without the NUL the entities of the maps leave out
    const lab::SessionEdit named = applied(session, request(lab::EditLocator::ofEntity(14), "12", "NEW_NAME"));
    CHECK(named.result.inserted);
    CHECK(named.result.insertAfter == 11);
    after = map::parseMap(session.bytes());
    REQUIRE(after);
    CHECK(after->groups[0].entities[2].scriptName == "NEW_NAME");
    CHECK(fieldIds(session.bytes(), after->groups[0].entities[2].span) == std::vector<u32>{10, 11, 12, 20, 22, 23, 24});
    // undo takes every edit back
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == map);

    // a record of a pack: a template without 36 and 37 gets 36 where the other
    // templates of its class store it, with the NUL of a string as they count
    // one; a field no record of the class carries is refused
    RuleList model;
    model.add(20, nulString("[]OBJ\\0"));
    model.add(21, nulString("Oak"));
    RuleList fields;
    fields.add(20, nulString("[15]0\\2"));
    fields.add(21, nulString("Oak C - Brown"));
    fields.add(22, i32Bytes(0x00400002));
    fields.addList(31, model);
    fields.add(33, f32Of(200.0f));
    fields.add(19, i32Bytes(-1));
    fields.add(1, Bytes{0});
    const Bytes bare = recordOf({11, 70, 70, 0}, fields);
    lab::EditSession packSession = sessionOf(editPack(), "Resources/Edit Pack.prp");
    {
        const lab::EditableFile file = open(bytesOf(packSession), "prp");
        const lab::RecordPlace sibling =
            recordAt(file, spanOfChunk(bytesOf(packSession), "[15]0\\1"), lab::Scope::Pack);
        Result<lab::RecordEdit> put = lab::insertRecordBeside(file, sibling, bare);
        REQUIRE(put);
        packSession = sessionOf(put->file, "Resources/Edit Pack.prp");
    }
    const lab::SessionEdit scaled = applied(packSession, request(lab::EditLocator::record("[15]0\\2"), "36", "0.5"));
    CHECK(scaled.result.inserted);
    CHECK(scaled.result.insertAfter == 33);
    CHECK(scaled.result.newValue == "0.5");
    Result<container::Pack> grown = container::Pack::fromMemory(bytesOf(packSession));
    REQUIRE(grown);
    const container::AssetRecord* third = recordByChunk(*grown, "[15]0\\2");
    REQUIRE(third != nullptr);
    CHECK(fieldIds(grown->bytes(), third->span) == std::vector<u32>{20, 21, 22, 31, 33, 36, 19, 1});
    CHECK(container::readF32(grown->bytes(), *third->record.list.find(36)) == 0.5f);
    const lab::SessionEdit scaledUp = applied(packSession, request(lab::EditLocator::record("[15]0\\2"), "37", "1.5"));
    CHECK(scaledUp.result.insertAfter == 36);
    CHECK_FALSE(packSession.apply(request(lab::EditLocator::record("[15]0\\2"), "34", "1")));
    REQUIRE(packSession.undo());
    REQUIRE(packSession.undo());
    // the one-line form says the same
    Result<lab::EditRequest> line = lab::parseEditRequest("entity=16 21 0,0.707106781,0,0.707106781");
    REQUIRE(line);
    CHECK(line->kind == lab::EditRequest::Kind::Set);
    Result<lab::EditLocator> group = lab::EditLocator::parse("group=BASE");
    REQUIRE(group);
    CHECK(*group == lab::EditLocator::ofGroup("BASE"));
    CHECK(lab::EditLocator::ofGroup("BASE").text() == "group=BASE");
}

TEST_CASE("the two files of the third gate: a torch of the tower placed from its template and the throne turned",
          "[lab][edit][record][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path scratch = scratchFolder("th_edit_gate_3");
    const std::filesystem::path towerPath = root / "Maps" / "Tower" / "Tower.omp";
    Result<Bytes> tower = file::readAll(towerPath);
    REQUIRE(tower);
    Result<map::Map> before = map::parseMap(*tower);
    REQUIRE(before);
    const map::Entity* torch = entityOf(*before, 33554478);
    REQUIRE(torch != nullptr);
    REQUIRE(torch->templateId == 163579186);
    const std::array<u8, 4> torchClass = torch->flag;
    CHECK(torchClass == std::array<u8, 4>{32, 70, 70, 0});

    // the torch: the template of the torches of the forge (class (33,70))
    // placed beside the fire statues of the throne walkway
    const lab::TemplateLookup lookup = [](u32 id) -> std::optional<lab::TemplateFacts> {
        if (id != 163579186) {
            return std::nullopt;
        }
        return lab::TemplateFacts{id, {33, 70, 70, 0}, "Forge Torch"};
    };
    lab::EditSession session = sessionOf(*tower, "Maps/Tower/Tower.omp");
    session.setTemplateLookup(lookup);
    Result<lab::EditRequest> add = lab::parseEditRequest("add template=163579186 position=310.5,168,262");
    REQUIRE(add);
    const lab::SessionEdit added = applied(session, *add);
    CHECK(added.request.newId == 33560316);
    CHECK(added.className == "class (32,70,70,0)");
    CHECK(added.result.oldSize == 2165278);
    CHECK(added.result.newSize == 2165359);
    Result<map::Map> after = map::parseMap(session.bytes());
    REQUIRE(after);
    const map::Entity* made = entityOf(*after, 33560316);
    REQUIRE(made != nullptr);
    CHECK(made->flag == torchClass);
    CHECK(made->templateId == 163579186);
    CHECK(made->position.x == 310.5f);
    CHECK(made->position.y == 168.0f);
    CHECK(made->navX == 621);
    CHECK(made->navZ == 524);
    CHECK(made->priority == 127);
    CHECK(made->rotationPresent);
    CHECK(fieldIds(session.bytes(), made->span) == std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 42});
    // the same fields as the torches of the forge carry, in the same order
    CHECK(fieldIds(*tower, torch->span) == std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 42});
    CHECK(after->groups[0].entities.size() == before->groups[0].entities.size() + 1);
    CHECK(after->groups[0].entities.back().id == 33560316);
    size_t kept = 0;
    for (size_t g = 0; g < before->groups.size(); ++g) {
        for (size_t e = 0; e < before->groups[g].entities.size(); ++e) {
            kept += sameBytes(bytesOf(*tower, container::Entry{0, before->groups[g].entities[e].span}),
                              bytesOf(session.bytes(), container::Entry{0, after->groups[g].entities[e].span}))
                        ? 1
                        : 0;
        }
    }
    CHECK(kept == 1042);
    Result<lab::SavedMod> savedTorch = lab::saveAsMod(session, scratch / "torch", root);
    REQUIRE(savedTorch);
    Result<lab::EditSession> torchAgain = lab::applyRecipeFile(savedTorch->recipe, root, lookup);
    REQUIRE(torchAgain);
    CHECK(bytesOf(*torchAgain) == bytesOf(session));
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == *tower);

    // the throne, a structure piece without a rotation, turned 90 degrees
    // about y: field 61 set to one quarter, which the game turns it by (row
    // 13-29), and no field 21 put in
    const map::Entity* throne = entityOf(*before, 33554446);
    REQUIRE(throne != nullptr);
    REQUIRE_FALSE(throne->rotationPresent);
    CHECK(fieldIds(*tower, throne->span) ==
          std::vector<u32>{10, 11, 12, 20, 60, 61, 62, 110, 111, 112, 113, 114, 115, 116, 117});
    lab::EditSession turnSession = sessionOf(*tower, "Maps/Tower/Tower.omp");
    const lab::SessionEdit turned =
        applied(turnSession, request(lab::EditLocator::ofEntity(33554446), "21",
                                     lab::rotationText(lab::rotationFromAngles(90.0f, 0.0f, 0.0f))));
    CHECK_FALSE(turned.result.inserted);
    CHECK(turned.result.recomputed == std::vector<std::string>{"61 0 -> 1"});
    CHECK(turned.result.newSize == 2165278);
    after = map::parseMap(turnSession.bytes());
    REQUIRE(after);
    const map::Entity* turnedThrone = entityOf(*after, 33554446);
    REQUIRE(turnedThrone != nullptr);
    CHECK_FALSE(turnedThrone->rotationPresent);
    CHECK(turnedThrone->rotationFromTurns);
    CHECK(turnedThrone->quarterTurns == 1);
    CHECK(lab::quarterTurns(turnedThrone->rotation) == 1);
    CHECK(fieldIds(turnSession.bytes(), turnedThrone->span) ==
          std::vector<u32>{10, 11, 12, 20, 60, 61, 62, 110, 111, 112, 113, 114, 115, 116, 117});
    // one byte of the file changed: the low byte of field 61
    size_t changed = 0;
    for (size_t i = 0; i < tower->size(); ++i) {
        changed += (*tower)[i] != turnSession.bytes()[i] ? 1 : 0;
    }
    CHECK(changed == 1);
    kept = 0;
    for (size_t g = 0; g < before->groups.size(); ++g) {
        for (size_t e = 0; e < before->groups[g].entities.size(); ++e) {
            if (before->groups[g].entities[e].id == 33554446) {
                continue;
            }
            kept += sameBytes(bytesOf(*tower, container::Entry{0, before->groups[g].entities[e].span}),
                              bytesOf(turnSession.bytes(), container::Entry{0, after->groups[g].entities[e].span}))
                        ? 1
                        : 0;
        }
    }
    CHECK(kept == 1041);
    Result<lab::SavedMod> savedThrone = lab::saveAsMod(turnSession, scratch / "throne", root);
    REQUIRE(savedThrone);
    Result<lab::EditSession> throneAgain = lab::applyRecipeFile(savedThrone->recipe, root);
    REQUIRE(throneAgain);
    CHECK(bytesOf(*throneAgain) == bytesOf(turnSession));
    REQUIRE(turnSession.undo());
    CHECK(bytesOf(turnSession) == *tower);

    // a piece that carries field 21: a turn sets both, and so does its quarter
    // turns set alone
    const map::Entity* carrier = nullptr;
    for (const map::Entity& entity : before->groups[0].entities) {
        if (entity.family() == map::EntityFamily::Structure && entity.rotationPresent && entity.quarterTurns == 1) {
            carrier = &entity;
            break;
        }
    }
    REQUIRE(carrier != nullptr);
    const lab::SessionEdit both =
        applied(turnSession, request(lab::EditLocator::ofEntity(carrier->id), "quarterTurns", "3"));
    REQUIRE(both.result.recomputed.size() == 1);
    CHECK(both.result.recomputed[0].starts_with("21 "));
    CHECK(both.result.recomputed[0].ends_with(" -> 0,0.707106769,0,-0.707106769"));
    after = map::parseMap(turnSession.bytes());
    REQUIRE(after);
    const map::Entity* bothTurned = entityOf(*after, carrier->id);
    REQUIRE(bothTurned != nullptr);
    CHECK(bothTurned->rotationPresent);
    CHECK(bothTurned->quarterTurns == 3);
    CHECK(lab::quarterTurns(bothTurned->rotation) == 3);
    const lab::SessionEdit again =
        applied(turnSession, request(lab::EditLocator::ofEntity(carrier->id), "21", "0,1,0,0"));
    CHECK(again.result.recomputed == std::vector<std::string>{"61 3 -> 2"});
    CHECK(again.result.writtenAs == 0);
    REQUIRE(turnSession.undo());
    REQUIRE(turnSession.undo());
    CHECK(bytesOf(turnSession) == *tower);
    WARN("gate files: " << file::toUtf8(savedTorch->file) << " (" << bytesOf(*torchAgain).size() << " bytes), "
                        << file::toUtf8(savedThrone->file) << " (" << bytesOf(*throneAgain).size() << " bytes)");
}

TEST_CASE("an edit session applies a batch of requests as one edit, undone and redone as one",
          "[lab][edit][session][batch]")
{
    const Bytes map = templateMap();
    lab::EditSession session = sessionOf(map, "Maps/Test/Batch.omp");
    applied(session, request(lab::EditLocator::ofEntity(11), "20", "10,1,21"));
    const Bytes afterFirst = bytesOf(session);

    // three moves, the last by the name of its field, as one edit
    const std::vector<lab::EditRequest> moves{request(lab::EditLocator::ofEntity(11), "20", "12,1,21"),
                                              request(lab::EditLocator::ofEntity(12), "20", "32,2,40"),
                                              request(lab::EditLocator::ofEntity(14), "position", "52.5,3,60.25")};
    Result<lab::SessionEdit> batch = session.applyBatch("move of 3 entities", moves);
    INFO((batch ? std::string() : batch.error().message));
    REQUIRE(batch);
    CHECK(batch->isBatch());
    CHECK(batch->label() == "move of 3 entities");
    REQUIRE(batch->parts.size() == 3);
    CHECK(batch->parts[0].label() == "position of entity 11");
    CHECK(batch->parts[1].label() == "position of PQ_BLOCKER_01");
    CHECK(batch->parts[2].request.field == "20"); // logged as the schema path it resolved to
    CHECK(batch->result.oldSize == afterFirst.size());
    CHECK(batch->result.newSize == afterFirst.size());
    // the fields the parts recomputed, gathered in their order
    std::vector<std::string> recomputed;
    for (const lab::SessionEdit& part : batch->parts) {
        recomputed.insert(recomputed.end(), part.result.recomputed.begin(), part.result.recomputed.end());
    }
    CHECK(batch->result.recomputed == recomputed);
    REQUIRE(session.edits().size() == 2);
    CHECK(session.edits().back().parts.size() == 3);
    const Bytes afterBatch = bytesOf(session);
    Result<map::Map> moved = map::parseMap(afterBatch);
    REQUIRE(moved);
    CHECK(entityOf(*moved, 11)->position.x == 12.0f);
    CHECK(entityOf(*moved, 12)->position.x == 32.0f);
    CHECK(entityOf(*moved, 14)->position.x == 52.5f);
    // the same requests one by one give the same bytes
    lab::EditSession single = sessionOf(afterFirst, "Maps/Test/Batch.omp");
    for (const lab::EditRequest& one : moves) {
        applied(single, one);
    }
    CHECK(bytesOf(single) == afterBatch);

    // a part that is refused refuses the batch and leaves the session as it
    // was, the parts in front of it with it
    const std::vector<lab::EditRequest> failing{request(lab::EditLocator::ofEntity(11), "20", "99,1,99"),
                                                request(lab::EditLocator::ofEntity(999), "20", "1,1,1")};
    Result<lab::SessionEdit> refused = session.applyBatch("move of 2 entities", failing);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("part 2 of move of 2 entities (entity=999 20)") != std::string::npos);
    CHECK(bytesOf(session) == afterBatch);
    CHECK(session.edits().size() == 2);
    CHECK_FALSE(session.canRedo());
    CHECK_FALSE(session.applyBatch("nothing", {}));

    // undo takes the batch back as one, redo applies it again as one
    Result<lab::SessionEdit> undone = session.undo();
    REQUIRE(undone);
    CHECK(undone->isBatch());
    CHECK(undone->label() == "move of 3 entities");
    CHECK(bytesOf(session) == afterFirst);
    REQUIRE(session.undone().size() == 1);
    CHECK(session.undone().back().parts.size() == 3);
    Result<lab::SessionEdit> redone = session.redo();
    REQUIRE(redone);
    CHECK(redone->parts.size() == 3);
    CHECK(bytesOf(session) == afterBatch);

    // a copy, a removal and a move as one batch: the copy logs the id it gave
    lab::EditRequest copy;
    copy.kind = lab::EditRequest::Kind::Copy;
    copy.locator = lab::EditLocator::ofEntity(11);
    copy.position = "13,1,22";
    lab::EditRequest removal;
    removal.kind = lab::EditRequest::Kind::Remove;
    removal.locator = lab::EditLocator::ofEntity(13);
    Result<lab::SessionEdit> mixed = session.applyBatch(
        "edit of 3 entities", {copy, removal, request(lab::EditLocator::ofEntity(14), "20", "53,3,60")});
    INFO((mixed ? std::string() : mixed.error().message));
    REQUIRE(mixed);
    const u32 copyId = mixed->parts[0].request.newId;
    CHECK(copyId == 17);
    CHECK(entityIds(bytesOf(session)) == std::vector<std::vector<u32>>{{11, 12, 14, 16, 17}, {}, {}});
    const Bytes afterMixed = bytesOf(session);
    // undo replays the first edit and the move batch on the original
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == afterBatch);
    REQUIRE(session.redo());
    CHECK(bytesOf(session) == afterMixed);

    // the recipe: one object per edit, a batch with its parts inside
    Result<json::Value> recipe = lab::recipeOf(session);
    REQUIRE(recipe);
    const json::Value::Array& edits = recipe->get("edits").asArray();
    REQUIRE(edits.size() == 3);
    CHECK_FALSE(edits[0].has("batch"));
    CHECK(edits[1].get("batch").asString() == "move of 3 entities");
    REQUIRE(edits[1].get("edits").asArray().size() == 3);
    CHECK(edits[1].get("edits").asArray()[2].get("field").asString() == "20");
    CHECK(edits[2].get("batch").asString() == "edit of 3 entities");
    const json::Value::Array& mixedParts = edits[2].get("edits").asArray();
    REQUIRE(mixedParts.size() == 3);
    CHECK(mixedParts[0].get("to").get("id").asInt() == 17);
    CHECK(mixedParts[1].get("remove").get("entity").asInt() == 13);

    // the round trip: saved, replayed on an installation that holds the
    // original, the same bytes and the same three edits
    const std::filesystem::path scratch = scratchFolder("th_edit_batch");
    const std::filesystem::path game = gameWith(scratch / "game", "Maps/Test/Batch.omp", map);
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", game);
    REQUIRE(saved);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    INFO((replayed ? std::string() : replayed.error().message));
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == afterMixed);
    REQUIRE(replayed->edits().size() == 3);
    CHECK(replayed->edits()[1].isBatch());
    CHECK(replayed->edits()[2].parts[0].request.newId == 17);
    // undone as one there too
    REQUIRE(replayed->undo());
    CHECK(bytesOf(*replayed) == afterBatch);

    // a recipe of single edits alone, as 13.3 to 13.6 wrote them, reads as before
    lab::EditSession plain = sessionOf(map, "Maps/Test/Batch.omp");
    applied(plain, request(lab::EditLocator::ofEntity(11), "20", "10,1,21"));
    applied(plain, copy);
    Result<json::Value> plainRecipe = lab::recipeOf(plain);
    REQUIRE(plainRecipe);
    for (const json::Value& edit : plainRecipe->get("edits").asArray()) {
        CHECK_FALSE(edit.has("batch"));
    }
    Result<lab::EditSession> plainAgain = lab::applyRecipe(*plainRecipe, {game});
    REQUIRE(plainAgain);
    CHECK(bytesOf(*plainAgain) == bytesOf(plain));
    CHECK(plainAgain->edits().size() == 2);
    CHECK_FALSE(plainAgain->edits()[0].isBatch());

    // a batch within a batch, and a batch with no edits, are refused
    const auto recipeWith = [&](json::Value edit) {
        json::Value out = json::Value::object();
        for (const char* key : {"version", "file", "size", "head", "tail"}) {
            out.set(key, recipe->get(key));
        }
        json::Value list = json::Value::array();
        list.push(std::move(edit));
        out.set("edits", std::move(list));
        return out;
    };
    json::Value inner = json::Value::object();
    inner.set("batch", "inner");
    json::Value innerEdits = json::Value::array();
    innerEdits.push(edits[0]);
    inner.set("edits", std::move(innerEdits));
    json::Value outer = json::Value::object();
    outer.set("batch", "outer");
    json::Value outerEdits = json::Value::array();
    outerEdits.push(std::move(inner));
    outer.set("edits", std::move(outerEdits));
    Result<lab::EditSession> nested = lab::applyRecipe(recipeWith(std::move(outer)), {game});
    REQUIRE_FALSE(nested);
    CHECK(nested.error().message.find("a batch within a batch") != std::string::npos);
    json::Value empty = json::Value::object();
    empty.set("batch", "nothing");
    empty.set("edits", json::Value::array());
    CHECK_FALSE(lab::applyRecipe(recipeWith(std::move(empty)), {game}));
}

TEST_CASE("the --set lines of thcli mod recipe --batch are one batch of the session and of the recipe",
          "[lab][edit][session][batch][cli]")
{
    // what modRecipe does with --batch: every line parsed, then one batch
    const Bytes map = templateMap();
    lab::EditSession session = sessionOf(map, "Maps/Test/Batch.omp");
    std::vector<lab::EditRequest> requests;
    for (const char* line :
         {"entity=11 position 11,1,20", "copy entity=14 position=51.5,3,60.25", "remove entity=13"}) {
        Result<lab::EditRequest> parsed = lab::parseEditRequest(line);
        REQUIRE(parsed);
        requests.push_back(std::move(*parsed));
    }
    Result<lab::SessionEdit> batch = session.applyBatch("lines of the tool", requests);
    REQUIRE(batch);
    CHECK(session.edits().size() == 1);
    CHECK(batch->parts.size() == 3);
    const std::filesystem::path scratch = scratchFolder("th_edit_batch_cli");
    const std::filesystem::path game = gameWith(scratch / "game", "Maps/Test/Batch.omp", map);
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", game);
    REQUIRE(saved);
    Result<Bytes> text = file::readAll(saved->recipe);
    REQUIRE(text);
    Result<json::Value> recipe = json::parse(asText(*text));
    REQUIRE(recipe);
    REQUIRE(recipe->get("edits").asArray().size() == 1);
    CHECK(recipe->get("edits").asArray()[0].get("batch").asString() == "lines of the tool");
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
    // a refused line refuses them all: nothing written to the log
    lab::EditSession other = sessionOf(map, "Maps/Test/Batch.omp");
    Result<lab::EditRequest> bad = lab::parseEditRequest("remove entity=4242");
    REQUIRE(bad);
    CHECK_FALSE(other.applyBatch("lines of the tool", {requests[0], *bad}));
    CHECK(other.edits().empty());
    CHECK(bytesOf(other) == map);
}

TEST_CASE("three props of the tower moved as one batch, replayed from the recipe", "[lab][edit][batch][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Bytes tower = readGame(root, kTower);
    Result<map::Map> before = map::parseMap(tower);
    REQUIRE(before);
    // the stair rubble and the next two destructible props of BASE
    std::vector<const map::Entity*> props{entityOf(*before, kRubbleId)};
    REQUIRE(props.front() != nullptr);
    for (const map::Entity& entity : before->groups[0].entities) {
        if (props.size() < 3 && entity.id != kRubbleId && entity.hasTransform &&
            entity.family() == map::EntityFamily::DestructibleProp) {
            props.push_back(&entity);
        }
    }
    REQUIRE(props.size() == 3);
    std::vector<lab::EditRequest> moves;
    for (const map::Entity* prop : props) {
        char text[96];
        std::snprintf(text, sizeof text, "%.9g,%.9g,%.9g", static_cast<double>(prop->position.x) + 2.0,
                      static_cast<double>(prop->position.y), static_cast<double>(prop->position.z));
        moves.push_back(request(lab::EditLocator::ofEntity(prop->id), "20", text));
    }
    lab::EditSession session = sessionOf(tower, kTower);
    Result<lab::SessionEdit> batch = session.applyBatch("move of 3 entities", moves);
    INFO((batch ? std::string() : batch.error().message));
    REQUIRE(batch);
    CHECK(batch->result.newSize == tower.size());
    Result<map::Map> after = map::parseMap(session.bytes());
    REQUIRE(after);
    size_t kept = 0;
    size_t movedCount = 0;
    for (size_t g = 0; g < before->groups.size(); ++g) {
        REQUIRE(after->groups[g].entities.size() == before->groups[g].entities.size());
        for (size_t e = 0; e < before->groups[g].entities.size(); ++e) {
            const map::Entity& was = before->groups[g].entities[e];
            const map::Entity& now = after->groups[g].entities[e];
            if (std::find(props.begin(), props.end(), &was) != props.end()) {
                CHECK(now.position.x == static_cast<f32>(static_cast<double>(was.position.x) + 2.0));
                CHECK(now.position.y == was.position.y);
                CHECK(now.position.z == was.position.z);
                ++movedCount;
                continue;
            }
            kept += sameBytes(bytesOf(tower, container::Entry{0, was.span}),
                              bytesOf(session.bytes(), container::Entry{0, now.span}))
                        ? 1
                        : 0;
        }
    }
    CHECK(movedCount == 3);
    CHECK(kept == 1039);
    const std::filesystem::path scratch = scratchFolder("th_edit_batch_tower");
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch, root);
    REQUIRE(saved);
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, root);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
    REQUIRE(replayed->edits().size() == 1);
    CHECK(replayed->edits()[0].parts.size() == 3);
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == tower);
}

TEST_CASE("a string set in item 28 of a pack through the session: 28/11 follows, the change back gives the pack back",
          "[lab][edit][session][text]")
{
    const Bytes original = editPack();
    lab::EditSession session = sessionOf(original, "Resources/Edit Pack.prp");
    Result<lab::EditRequest> line = lab::parseEditRequest("text=D1_MAIN@100@10 german Hallo Welt");
    REQUIRE(line);
    Result<lab::SessionEdit> edit = session.apply(*line);
    REQUIRE(edit);
    CHECK(edit->label() == "text D1_MAIN@100@10 german");
    CHECK(edit->result.oldValue == "Ah!");
    CHECK(edit->result.newValue == "Hallo Welt");
    REQUIRE(edit->fields.size() == 1);
    CHECK(edit->fields[0].starts_with("item 28 (D1_MAIN): row 3 of the table as written, column 7 (GERMAN)"));
    REQUIRE(edit->result.recomputed.size() == 1);
    CHECK(edit->result.recomputed[0] == str::format("28/11 {} -> {}", kSheetText.size() + 1, kSheetText.size() + 8));
    CHECK(edit->result.newSize == original.size() + 7);
    Result<std::vector<text::StringTable>> tables =
        text::readStringTables(session.bytes(), "Resources/Edit Pack.prp", "Edit Pack.prp");
    REQUIRE(tables);
    REQUIRE(tables->size() == 1);
    CHECK(tables->front().item == 28);
    CHECK(tables->front().find("100", "10")->in(text::Language::German) == "Hallo Welt");
    CHECK(tables->front().find("100", "10")->in(text::Language::English) == "Ah, you made it");

    // the change back is the pack again, and so is an undo
    Result<lab::EditRequest> back = lab::parseEditRequest("text=D1_MAIN@100@10 german Ah!");
    REQUIRE(back);
    REQUIRE(session.apply(*back));
    CHECK(bytesOf(session) == original);
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == original);

    // a key the pack carries no table for is refused with what it does carry
    Result<lab::EditRequest> elsewhere = lab::parseEditRequest("text=SYSTEM_RPK@MAINMENU@NEW_GAME english x");
    REQUIRE(elsewhere);
    Result<lab::SessionEdit> refused = session.apply(*elsewhere);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("item 28 carries D1_MAIN") != std::string::npos);
    Result<lab::EditRequest> unknown = lab::parseEditRequest("text=D1_MAIN@999@10 english x");
    REQUIRE(unknown);
    CHECK_FALSE(session.apply(*unknown));
    CHECK(session.edits().empty());
}

TEST_CASE("the --set text lines of thcli mod recipe are strings of the session, the recipe and its replay",
          "[lab][edit][session][text][cli]")
{
    const Bytes original = editPack();
    lab::EditSession session = sessionOf(original, "Resources/Edit Pack.prp");
    // what modRecipe does with the lines; two strings as one batch as well
    std::vector<lab::EditRequest> requests;
    for (const char* text : {"text=D1_MAIN@100@10 french Salut", "text=D1_MAIN@200@20 italian Seconda riga"}) {
        Result<lab::EditRequest> parsed = lab::parseEditRequest(text);
        REQUIRE(parsed);
        requests.push_back(std::move(*parsed));
    }
    REQUIRE(session.apply(requests[0]));
    Result<lab::SessionEdit> batch = session.applyBatch("two strings", {requests[1]});
    REQUIRE(batch);
    CHECK(batch->parts.front().label() == "text D1_MAIN@200@20 italian");

    const std::filesystem::path scratch = scratchFolder("th_edit_text_cli");
    const std::filesystem::path game = gameWith(scratch / "game", "Resources/Edit Pack.prp", original);
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", game);
    REQUIRE(saved);
    Result<Bytes> text = file::readAll(saved->recipe);
    REQUIRE(text);
    Result<json::Value> recipe = json::parse(asText(*text));
    REQUIRE(recipe);
    const json::Value& edits = recipe->get("edits");
    REQUIRE(edits.asArray().size() == 2);
    CHECK(edits.asArray()[0].get("text").asString() == "D1_MAIN@100@10");
    CHECK(edits.asArray()[0].get("language").asString() == "french");
    CHECK(edits.asArray()[0].get("value").asString() == "Salut");
    CHECK_FALSE(edits.asArray()[0].has("walk"));
    CHECK(edits.asArray()[1].get("edits").asArray()[0].get("value").asString() == "Seconda riga");
    Result<lab::EditSession> replayed = lab::applyRecipeFile(saved->recipe, game);
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == bytesOf(session));
    REQUIRE(replayed->edits().size() == 2);
    // the copy reads back the way `thcli text <file>` reads it
    Result<std::vector<text::StringTable>> tables =
        text::readStringTables(replayed->bytes(), "Edit Pack.prp", saved->file);
    REQUIRE(tables);
    const text::LocalizationIndex index =
        text::LocalizationIndex::fromTables(std::move(*tables), text::Language::Italian);
    CHECK(index.text("D1_MAIN@200@20") == "Seconda riga");
    CHECK(index.find("d1_main@100@10")->in(text::Language::French) == "Salut");
}
