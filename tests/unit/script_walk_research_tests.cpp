// The Lua of a map outside its item 25, as a walk from the main list reaches
// it: the scripts of the map itself (items 33, 36, 45, 122, 123, 127), the
// script events of the cutscene bodies (item 120) and the conditions of the
// lines of the spawners (field 49 of an entity). What is unique among the
// siblings a walk passes, the walk of every chunk read back against the map
// reader, and how far a walk survives an edit beside it.

#include "chunk_sites.hpp"
#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/script_edit.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace th;
using th::test::filesWith;
using th::test::gameRootOrSkip;

namespace {

using container::Entry;
using container::List;

/// The items of the main list that are a script block themselves.
constexpr std::array<u32, 6> kBlockItems = {33, 36, 45, 122, 123, 127};

struct OpenedMap
{
    std::filesystem::path path;
    lab::EditableFile file;
    map::Map parsed;
};

OpenedMap openMap(const std::filesystem::path& path)
{
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data);
    Result<lab::EditableFile> file = lab::openEditable(std::move(*data), "omp");
    REQUIRE(file);
    Result<map::Map> parsed = map::parseMap(file->bytes(), path);
    REQUIRE(parsed);
    return OpenedMap{path, std::move(*file), std::move(*parsed)};
}

const std::vector<std::filesystem::path>& mapFiles()
{
    static const std::vector<std::filesystem::path> files = filesWith(gameRootOrSkip(), {"omp"});
    return files;
}

/// How the items of one id stand over the maps.
struct ItemCensus
{
    u64 blocks = 0;     // a block with byte code
    u64 zero = 0;       // a zero byte
    u64 absent = 0;     // the main list lacks the item
    u64 otherShape = 0; // a block of other fields than 21, 22, 23
    u64 lines = 0;      // the lines of their sources
};

void countItem(ByteSpan bytes, const List& main, u32 id, ItemCensus& out)
{
    const Entry* item = main.find(id);
    if (item == nullptr) {
        out.absent += 1;
        return;
    }
    if (item->size() == 1) {
        out.zero += 1;
        return;
    }
    const std::optional<List> block = container::parseList(bytes, *item);
    REQUIRE(block);
    std::vector<u32> ids;
    for (const Entry& entry : block->entries) {
        ids.push_back(entry.id);
    }
    out.blocks += 1;
    out.otherShape += ids == std::vector<u32>{21, 22, 23} ? 0 : 1;
    ByteReader r = container::readerFor(bytes, *block->find(21));
    out.lines += static_cast<u64>(r.i32v());
}

} // namespace

TEST_CASE("research: the items 33, 36, 45, 122, 123 and 127 of a map are one script block each", "[map][script][game]")
{
    std::map<u32, ItemCensus> items;
    u64 otherItems = 0; // an item of the main list outside 25 and 120 that holds a block with byte code
    for (const std::filesystem::path& path : mapFiles()) {
        const OpenedMap opened = openMap(path);
        const ByteSpan bytes = opened.file.bytes();
        const List& main = opened.file.tops[1];
        for (const u32 id : kBlockItems) {
            countItem(bytes, main, id, items[id]);
        }
        for (const Entry& entry : main.entries) {
            const bool known = std::find(kBlockItems.begin(), kBlockItems.end(), entry.id) != kBlockItems.end();
            if (known || entry.id == 25 || entry.id == 120 || entry.size() < 5) {
                continue;
            }
            const std::optional<List> list = container::parseList(bytes, entry);
            otherItems += list && list->has(22) && list->has(23) && list->has(21) ? 1 : 0;
        }
        // the map reader reads 33, 36 and 127 of them
        size_t read = 0;
        for (const u32 id : {33u, 36u, 127u}) {
            const Entry* item = main.find(id);
            read += item != nullptr && item->size() > 1 ? 1 : 0;
        }
        CHECK(opened.parsed.mapChunks.size() == read);
    }
    REQUIRE(mapFiles().size() == 37);
    // blocks with byte code, zero bytes, absent; the block holds 21, 22 and 23 alone
    const std::map<u32, std::array<u64, 3>> expected = {
        {33, {29, 8, 0}}, {36, {36, 1, 0}}, {45, {6, 30, 1}}, {122, {2, 34, 1}}, {123, {3, 33, 1}}, {127, {20, 16, 1}},
    };
    u64 blocks = 0;
    for (const auto& [id, counts] : expected) {
        INFO("item " << id);
        CHECK(items[id].blocks == counts[0]);
        CHECK(items[id].zero == counts[1]);
        CHECK(items[id].absent == counts[2]);
        CHECK(items[id].otherShape == 0);
        blocks += items[id].blocks;
    }
    CHECK(blocks == 85 + 11);
    CHECK(otherItems == 0);
    CHECK(items[36].lines + items[127].lines > 0);
}

namespace {

/// A name a walk step can carry: not empty and not holding both quotes.
bool nameable(const std::string& name)
{
    return !name.empty() && (name.find('\'') == std::string::npos || name.find('"') == std::string::npos);
}

/// A walk step to the record of `name` at `place` among records whose names
/// are `names`: by its name where no sibling carries it, else by its place.
std::string recordStep(const std::vector<std::string>& names, size_t place)
{
    const std::string& name = names[place];
    if (nameable(name) && std::count(names.begin(), names.end(), name) == 1) {
        const char quote = name.find('\'') == std::string::npos ? '\'' : '"';
        return std::string("#") + quote + name + quote;
    }
    return "#@" + std::to_string(place);
}

/// A chunk of a map, its walk and what the map reader read of it.
struct WalkedChunk
{
    std::string kind;
    std::string walk;
    std::string source;
    Bytes bytecode; // empty for a condition
    bool byName = true;
    bool outerByName = true; // the body or the group the walk passes, by its name
};

/// The items that are a script block themselves: the reader reads 33, 36 and
/// 127; of the other three field 23 of the item itself is the oracle.
void addItemWalks(ByteSpan bytes, const map::Map& parsed, const List& main, std::vector<WalkedChunk>& out)
{
    size_t next = 0;
    for (const u32 id : kBlockItems) {
        const Entry* item = main.find(id);
        if (item == nullptr || item->size() <= 1) {
            continue;
        }
        WalkedChunk chunk{"map chunk", "scripts" + std::to_string(id), {}, {}, true};
        if (id == 33 || id == 36 || id == 127) {
            chunk.source = parsed.mapChunks[next].source;
            chunk.bytecode = parsed.mapChunks[next++].bytecode;
        } else {
            const std::optional<List> block = container::parseList(bytes, *item);
            REQUIRE(block);
            const Span code = block->find(23)->data;
            chunk.bytecode.assign(bytes.begin() + static_cast<ptrdiff_t>(code.offset),
                                  bytes.begin() + static_cast<ptrdiff_t>(code.end));
        }
        out.push_back(std::move(chunk));
    }
}

void addEventWalks(const map::Map& parsed, std::vector<WalkedChunk>& out)
{
    std::vector<std::string> bodies;
    for (const map::CutsceneBody& body : parsed.cutsceneBodies) {
        bodies.push_back(body.name);
    }
    for (size_t b = 0; b < parsed.cutsceneBodies.size(); ++b) {
        const map::CutsceneBody& body = parsed.cutsceneBodies[b];
        for (size_t t = 0; t < body.tracks.size(); ++t) {
            std::vector<std::string> labels;
            for (const map::CutsceneEvent& event : body.tracks[t].events) {
                labels.push_back(event.name);
            }
            for (size_t e = 0; e < labels.size(); ++e) {
                const map::CutsceneEvent& event = body.tracks[t].events[e];
                if (event.recordClass != map::cutsceneEvent::kScript || event.script.bytecode.empty()) {
                    continue;
                }
                const std::string step = recordStep(labels, e);
                out.push_back(WalkedChunk{
                    "cutscene event",
                    "120/" + recordStep(bodies, b) + "/20/#@" + std::to_string(t) + "/34/30/" + step + "/30",
                    event.script.source, event.script.bytecode, step[1] != '@', recordStep(bodies, b)[1] != '@'});
            }
        }
    }
}

void addConditionWalks(const map::Map& parsed, std::vector<WalkedChunk>& out)
{
    std::vector<std::string> groups;
    for (const map::EntityGroup& group : parsed.groups) {
        groups.push_back(group.name);
    }
    for (size_t g = 0; g < parsed.groups.size(); ++g) {
        std::vector<std::string> names;
        for (const map::Entity& entity : parsed.groups[g].entities) {
            names.push_back(entity.scriptName);
        }
        for (size_t n = 0; n < names.size(); ++n) {
            const map::Entity& entity = parsed.groups[g].entities[n];
            for (size_t i = 0; i < entity.lines.size(); ++i) {
                if (entity.lines[i].condition.empty()) {
                    continue;
                }
                const std::string step = recordStep(names, n);
                out.push_back(WalkedChunk{"entity condition",
                                          "21/20/" + recordStep(groups, g) + "/32/" + step + "/49/#@" +
                                              std::to_string(i) + "/20/25",
                                          entity.lines[i].condition,
                                          {},
                                          step[1] != '@',
                                          recordStep(groups, g)[1] != '@'});
            }
        }
    }
}

/// The walk of every chunk of the map outside item 25, built from the reader.
std::vector<WalkedChunk> walksOf(ByteSpan bytes, const map::Map& parsed, const List& main)
{
    std::vector<WalkedChunk> out;
    addItemWalks(bytes, parsed, main, out);
    addEventWalks(parsed, out);
    addConditionWalks(parsed, out);
    return out;
}
/// The block a walk names, read back: its byte code and its source.
struct ReadBack
{
    Bytes bytecode;
    std::string source;
    std::vector<u32> fields;
};

std::string sourceOf(ByteSpan block, const Entry& lines)
{
    std::string text;
    ByteReader r = container::readerFor(block, lines);
    const i32 count = r.i32v();
    for (i32 i = 0; i < count; ++i) {
        const i32 length = r.i32v();
        text += (i == 0 ? "" : "\n") + str::utf8FromFileBytes(asText(r.bytes(static_cast<u64>(length))));
    }
    return text;
}

Result<ReadBack> readWalk(const lab::EditableFile& file, const std::string& walk)
{
    Result<lab::FieldPlace> place = lab::placeInFile(file, walk);
    if (!place) {
        return place.error();
    }
    Result<Bytes> bytes = lab::fieldBytes(file, *place);
    if (!bytes) {
        return bytes.error();
    }
    const std::optional<List> block = container::parseList(*bytes, Span{0, bytes->size()});
    if (!block) {
        return Error("the walk names no block");
    }
    ReadBack out;
    for (const Entry& entry : block->entries) {
        out.fields.push_back(entry.id);
    }
    if (const Entry* code = block->find(23)) {
        out.bytecode.assign(bytes->begin() + static_cast<ptrdiff_t>(code->offset()),
                            bytes->begin() + static_cast<ptrdiff_t>(code->offset() + code->size()));
    }
    if (const Entry* lines = block->find(21)) {
        out.source = sourceOf(*bytes, *lines);
    }
    return out;
}

/// What the walks of every map found.
struct WalkCensus
{
    std::map<std::string, u64> chunks;
    std::map<std::string, u64> byName; // the last step names the record of the chunk by its name
    std::map<std::string, u64> outerByName;
    std::map<std::string, u64> readBack;
    std::vector<std::string> failed;
};

void checkWalks(const OpenedMap& opened, WalkCensus& census)
{
    for (const WalkedChunk& chunk : walksOf(opened.file.bytes(), opened.parsed, opened.file.tops[1])) {
        census.chunks[chunk.kind] += 1;
        census.byName[chunk.kind] += chunk.byName ? 1 : 0;
        census.outerByName[chunk.kind] += chunk.outerByName ? 1 : 0;
        const Result<ReadBack> back = readWalk(opened.file, chunk.walk);
        const bool same =
            back && back->bytecode == chunk.bytecode && (chunk.source.empty() || back->source == chunk.source) &&
            back->fields == (chunk.bytecode.empty() ? std::vector<u32>{21} : std::vector<u32>{21, 22, 23});
        if (same) {
            census.readBack[chunk.kind] += 1;
        } else if (census.failed.size() < 5) {
            census.failed.push_back(file::toUtf8(opened.path.filename()) + " " + chunk.walk + ": " +
                                    (back ? std::string("other bytes") : back.error().message));
        }
    }
}

} // namespace

TEST_CASE("research: every chunk of a map outside item 25 is reached by its walk and read back", "[map][script][game]")
{
    WalkCensus census;
    for (const std::filesystem::path& path : mapFiles()) {
        checkWalks(openMap(path), census);
    }
    INFO((census.failed.empty() ? std::string() : census.failed.front()));
    CHECK(census.failed.empty());
    // 85 + 11 map chunks, 1 210 script events, 390 conditions: 1 696
    CHECK(census.chunks["map chunk"] == 96);
    CHECK(census.chunks["cutscene event"] == 1210);
    CHECK(census.chunks["entity condition"] == 390);
    for (const auto& [kind, count] : census.chunks) {
        INFO(kind);
        CHECK(census.readBack[kind] == count);
    }
    // the label of a script event is unique among the events of its track on
    // 904 of them, the script name of a spawner among the entities of its
    // group on 318 of the conditions; the rest are named by their place
    CHECK(census.byName["cutscene event"] == 904);
    CHECK(census.byName["entity condition"] == 318);
    // the name of a body is unique among the bodies of its map, the name of a
    // group among the groups, wherever a chunk lies
    CHECK(census.outerByName["cutscene event"] == 1210);
    CHECK(census.outerByName["entity condition"] == 390);
}

namespace {

/// The block a walk leads to, in the file.
Span blockOnWalk(const lab::EditableFile& file, const std::string& walk)
{
    Result<lab::FieldPlace> place = lab::placeInFile(file, walk);
    REQUIRE(place);
    Result<std::vector<container::ChainStep>> chain = lab::chainOf(file, *place);
    REQUIRE(chain);
    return chain->back().list.entries[chain->back().entry].data;
}

/// The listing of one map against the walks of the research: the same
/// chunks in the same order, the same walk, bytes and source, and the block
/// the walk leads to.
u64 checkListing(const OpenedMap& opened)
{
    const ByteSpan bytes = opened.file.bytes();
    std::vector<lab::FileScript> listed;
    for (lab::FileScript& script : lab::scriptsOf(opened.file)) {
        if (lab::namedByWalk(script.place)) {
            listed.push_back(std::move(script));
        }
    }
    const std::vector<WalkedChunk> research = walksOf(bytes, opened.parsed, opened.file.tops[1]);
    REQUIRE(listed.size() == research.size());
    for (size_t i = 0; i < listed.size(); ++i) {
        const lab::FileScript& script = listed[i];
        INFO(file::toUtf8(opened.path.filename()) << " " << script.selector);
        CHECK(script.selector == research[i].walk);
        CHECK(lab::scriptPlaceName(script.place) == research[i].kind);
        const ByteSpan code =
            bytes.subspan(static_cast<size_t>(script.bytecode.offset), static_cast<size_t>(script.bytecode.size()));
        CHECK(std::equal(code.begin(), code.end(), research[i].bytecode.begin(), research[i].bytecode.end()));
        CHECK((research[i].source.empty() || script.stored == research[i].source));
        const Span block = blockOnWalk(opened.file, script.selector);
        CHECK(block.offset == script.blockSpan.offset);
        CHECK(block.end == script.blockSpan.end);
    }
    return listed.size();
}

} // namespace

TEST_CASE("the chunks of a map listed: every chunk outside item 25 by the walk of the research, which finds it",
          "[script][edit][game]")
{
    u64 listed = 0;
    for (const std::filesystem::path& path : mapFiles()) {
        listed += checkListing(openMap(path));
    }
    CHECK(listed == 1696);
}

TEST_CASE("a chunk of the tower is found by its selector, by another spelling of its walk, a record of item 25 by "
          "its number",
          "[script][edit][game]")
{
    const OpenedMap tower = openMap(gameRootOrSkip() / "Maps/Tower/Tower.omp");
    std::map<lab::ScriptPlace, lab::FileScript> first;
    for (const lab::FileScript& script : lab::scriptsOf(tower.file)) {
        first.emplace(script.place, script);
    }
    REQUIRE(first.size() == 4);
    for (const auto& [place, script] : first) {
        INFO(script.selector);
        Result<lab::FileScript> found = lab::findScript(tower.file, script.selector);
        REQUIRE(found);
        CHECK(found->place == place);
        CHECK(found->name == script.name);
        CHECK(found->selector == script.selector);
    }
    CHECK(first.at(lab::ScriptPlace::MapChunk).name == "item 33");
    CHECK(first.at(lab::ScriptPlace::MapChunk).selector == "scripts33");
    // the same block by the double quote and by places alone
    const std::string& event = first.at(lab::ScriptPlace::CutsceneEvent).selector;
    std::string doubled = event;
    std::replace(doubled.begin(), doubled.end(), '\'', '"');
    Result<lab::FileScript> again = lab::findScript(tower.file, doubled);
    REQUIRE(again);
    CHECK(again->selector == event);
    // a walk to a field that is no block of a script, and to nothing
    Result<lab::FileScript> name = lab::findScript(tower.file, "120/#@0/12");
    REQUIRE_FALSE(name);
    CHECK(name.error().message.find("leads to no script") != std::string::npos);
    CHECK_FALSE(lab::findScript(tower.file, "120/#'NO_SUCH_BODY'/20"));
    // a number names a record of item 25, never the item of that id
    Result<lab::FileScript> numbered = lab::findScript(tower.file, "33");
    REQUIRE(numbered);
    CHECK(numbered->place == lab::ScriptPlace::MapRecord);
    CHECK(numbered->index == 33);
}

namespace {

/// The records of `{1 -> records}` at `entry`, none for a zero byte.
std::vector<container::Record> recordsIn(ByteSpan bytes, const Entry* entry)
{
    std::vector<container::Record> out;
    const std::optional<List> outer = entry != nullptr ? container::parseList(bytes, *entry) : std::nullopt;
    const std::optional<lab::RecordList> records = outer ? lab::recordListAt(bytes, *outer) : std::nullopt;
    for (const Entry& each : records ? records->records.entries : std::vector<Entry>{}) {
        out.push_back(*container::parseRecord(bytes, each));
    }
    return out;
}

/// What the tracks and the events of the bodies keep beside their events: a
/// field `id` that is a zero byte or a block.
struct HeldBlocks
{
    std::map<u32, u64> zero;
    std::map<u32, u64> block;
    std::vector<std::string> sources; // "<map> <body> <field>: <first line>"
};

/// A field of a list, counted into the blocks a track or an event keeps; the
/// first line of a block kept behind `where`.
struct HeldField
{
    const List& list;
    u32 id = 0;
    std::string where;
};

void countHeld(ByteSpan bytes, const HeldField& field, HeldBlocks& out)
{
    const List& list = field.list;
    const u32 id = field.id;
    const std::string& where = field.where;
    const Entry* entry = list.find(id);
    if (entry == nullptr) {
        return;
    }
    if (entry->size() == 1) {
        out.zero[id] += 1;
        return;
    }
    out.block[id] += 1;
    const std::optional<List> block = container::parseList(bytes, *entry);
    REQUIRE(block);
    REQUIRE(block->entries.size() == 1);
    ByteReader r = container::readerFor(bytes, *block->find(21));
    r.i32v();
    const i32 length = r.i32v();
    out.sources.push_back(where + " " + std::to_string(id) + ": " +
                          std::string(asText(r.bytes(static_cast<u64>(length)))));
}

} // namespace

TEST_CASE(
    "research: the four blocks of the cutscenes kept as source alone are two of a track, two conditions of events",
    "[map][script][game]")
{
    HeldBlocks tracks;
    HeldBlocks events;
    for (const std::filesystem::path& path : mapFiles()) {
        const OpenedMap opened = openMap(path);
        const ByteSpan bytes = opened.file.bytes();
        for (const container::Record& body : recordsIn(bytes, opened.file.tops[1].find(120))) {
            const std::string where =
                file::toUtf8(path.filename()) + " " + lab::recordName(bytes, body, lab::Scope::Map);
            for (const container::Record& track : recordsIn(bytes, body.list.find(20))) {
                countHeld(bytes, HeldField{track.list, 32, where}, tracks);
                countHeld(bytes, HeldField{track.list, 33, where}, tracks);
                const std::optional<List> held = container::parseList(bytes, *track.list.find(34));
                REQUIRE(held);
                for (const container::Record& event : recordsIn(bytes, held->find(30))) {
                    countHeld(bytes,
                              HeldField{event.list, 24, where + " " + lab::recordName(bytes, event, lab::Scope::Map)},
                              events);
                }
            }
        }
    }
    // fields 32 and 33 of a track: a zero byte on 385 of the 386 tracks
    CHECK(tracks.zero[32] == 385);
    CHECK(tracks.zero[33] == 385);
    CHECK(tracks.block[32] == 1);
    CHECK(tracks.block[33] == 1);
    // field 24 of the head of an event: on 5 802 of the 5 919, a block on two
    CHECK(events.zero[24] + events.block[24] == 5802);
    CHECK(events.block[24] == 2);
    const std::vector<std::string> expected = {
        "HalflingMain.omp _00_INTRO 32: PlaySequence(\"ENTRYB\", \"PLAYER1\", TRUE);",
        "HalflingMain.omp _00_INTRO 33: StopCutScene(\"PLAYER1\");",
        "Tower.omp BUYABLE_CS Dialogue - 303@10 - Conditional 24: if (GetMetaInt(\"TOWER@TO_MISTRESS2\") == 1) then",
        "Tower.omp BUYABLE_CS Dialogue - 203@10 - Conditional 24: if (GetMetaInt(\"TOWER@TO_MISTRESS1\") == 1) then",
    };
    std::vector<std::string> found = tracks.sources;
    found.insert(found.end(), events.sources.begin(), events.sources.end());
    CHECK(found == expected);
}

namespace {

/// The names of the records a list of records holds, by the walk's reading.
std::vector<std::string> namesAt(const lab::EditableFile& file, const std::string& walk)
{
    std::vector<std::string> out;
    Result<lab::FieldPlace> place = lab::placeInFile(file, walk);
    REQUIRE(place);
    Result<Bytes> bytes = lab::fieldBytes(file, *place);
    REQUIRE(bytes);
    const std::optional<List> outer = container::parseList(*bytes, Span{0, bytes->size()});
    REQUIRE(outer);
    std::optional<lab::RecordList> records = lab::recordListAt(*bytes, *outer);
    REQUIRE(records);
    for (const Entry& entry : records->records.entries) {
        const std::optional<container::Record> record = container::parseRecord(*bytes, entry);
        REQUIRE(record);
        out.push_back(lab::recordName(*bytes, *record, lab::Scope::Map));
    }
    return out;
}

} // namespace

TEST_CASE("research: a walk to a chunk by names survives an edit beside it", "[map][script][game]")
{
    const OpenedMap tower = openMap(gameRootOrSkip() / "Maps/Tower/Tower.omp");
    // the group of the jester, the spawner that keeps 42 conditions
    std::string group;
    for (const map::EntityGroup& each : tower.parsed.groups) {
        for (const map::Entity& entity : each.entities) {
            group = entity.scriptName == "JESTER_MINION" ? each.name : group;
        }
    }
    REQUIRE_FALSE(group.empty());
    const std::string entities = "21/20/#'" + group + "'/32";
    // the condition of line 4 of the jester, named by its script name
    const std::string condition = entities + "/#'JESTER_MINION'/49/#@4/20/25";
    const Result<ReadBack> before = readWalk(tower.file, condition);
    REQUIRE(before);
    CHECK(before->fields == std::vector<u32>{21});
    CHECK_FALSE(before->source.empty());
    // the entity in front of the jester in its group renamed longer: every
    // record behind it moves, the walk finds the same block by its names
    const std::vector<std::string> names = namesAt(tower.file, entities);
    const auto jester = std::find(names.begin(), names.end(), "JESTER_MINION");
    REQUIRE(jester != names.end());
    REQUIRE(jester != names.begin());
    const size_t front = static_cast<size_t>(jester - names.begin()) - 1;
    Result<lab::WalkEdit> renamed =
        lab::setOnWalk(tower.file, entities + "/#@" + std::to_string(front) + "/12",
                       lab::EditValue{"A_NAME_LONGER_THAN_ANY_OF_THE_GAME_" + names[front]});
    REQUIRE(renamed);
    Result<lab::EditableFile> after = lab::openEditable(std::move(renamed->edit.file), "omp");
    REQUIRE(after);
    const Result<ReadBack> moved = readWalk(*after, condition);
    REQUIRE(moved);
    CHECK(moved->source == before->source);
    // the walk by place names the same entity: an edit moves records and adds
    // none in front of it
    const Result<ReadBack> placed = readWalk(*after, entities + "/#@" + std::to_string(front + 1) + "/49/#@4/20/25");
    REQUIRE(placed);
    CHECK(placed->source == before->source);
}
