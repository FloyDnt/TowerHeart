// The Lua a map keeps as source alone: the conditions of the lines a spawner
// can say (field 49 of its record), read off the 37 maps of the installation,
// compiled, and their calls counted; and every other script block of the list
// based files that holds source lines and no byte code.

#include "chunk_sites.hpp"
#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>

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
using th::test::innerList;

namespace {

using container::Entry;
using container::List;

/// Field 21 of a script block as its lines: an i32 count, then per line an
/// i32 length and the bytes, filling the field; none for any other bytes.
std::optional<std::vector<std::string>> sourceLines(ByteSpan file, const Entry& field)
{
    try {
        ByteReader r = container::readerFor(file, field);
        const i32 count = r.i32v();
        u64 used = 4;
        std::vector<std::string> lines;
        for (i32 i = 0; i < count && used <= field.size(); ++i) {
            const i32 length = r.i32v();
            if (length < 0 || static_cast<u64>(length) > field.size()) {
                return std::nullopt;
            }
            lines.emplace_back(asText(r.bytes(static_cast<u64>(length))));
            used += 4 + static_cast<u64>(length);
        }
        return count >= 0 && used == field.size() ? std::optional(std::move(lines)) : std::nullopt;
    } catch (const ReadError&) {
        return std::nullopt;
    }
}

/// One condition as the file keeps it.
struct Condition
{
    std::string map;
    u32 entity = 0;
    std::string source;
};

/// What the walk over the entities of the maps finds in field 49.
struct LineCensus
{
    std::map<std::string, u64> carriers;            // by the class bytes of the entity
    std::map<std::string, u64> entries;             // by the class bytes of the entry
    std::map<u32, u64> blockFields;                 // field of the block of an entry -> entries that carry it
    std::map<std::string, u64> conditionsPerMap;    // by file name
    std::set<std::pair<std::string, u32>> entities; // the entities with a condition
    std::vector<Condition> conditions;
    u64 keys = 0;
    u64 textFields = 0; // field 21 of a block: a line typed in beside its key
};

std::string flagText(const std::array<u8, 4>& flag)
{
    return "(" + std::to_string(flag[0]) + "," + std::to_string(flag[1]) + "," + std::to_string(flag[2]) + "," +
           std::to_string(flag[3]) + ")";
}

void countEntry(ByteSpan bytes, const container::Record& entry, Condition where, LineCensus& out)
{
    out.entries[flagText(entry.flag)] += 1;
    const Entry* held = entry.list.find(20);
    REQUIRE(held != nullptr);
    const std::optional<List> block = container::parseList(bytes, *held);
    REQUIRE(block);
    for (const Entry& field : block->entries) {
        out.blockFields[field.id] += 1;
    }
    const Entry* key = block->find(33);
    const std::optional<List> ref = key && key->size() > 1 ? container::parseList(bytes, *key) : std::nullopt;
    out.keys += ref && ref->find(20) != nullptr ? 1 : 0;
    const Entry* condition = block->find(25);
    REQUIRE(condition != nullptr);
    if (condition->size() == 1) {
        return;
    }
    // a script block of field 21 alone: no size and no byte code beside the lines
    const std::optional<List> script = container::parseList(bytes, *condition);
    REQUIRE(script);
    REQUIRE(script->entries.size() == 1);
    const std::optional<std::vector<std::string>> lines = sourceLines(bytes, *script->find(21));
    REQUIRE(lines);
    for (const std::string& line : *lines) {
        where.source += str::utf8FromFileBytes(line) + "\n";
    }
    out.conditionsPerMap[where.map] += 1;
    out.entities.emplace(where.map, where.entity);
    out.conditions.push_back(std::move(where));
}

void countEntity(ByteSpan bytes, const container::Record& entity, const std::string& map, LineCensus& out)
{
    const Entry* field = entity.list.find(49);
    if (field == nullptr) {
        return;
    }
    out.carriers[flagText(entity.flag)] += 1;
    // {1 -> the entries}, and nothing else
    const std::optional<List> holder = container::parseList(bytes, *field);
    REQUIRE(holder);
    REQUIRE(holder->entries.size() == 1);
    const std::optional<List> entries = container::parseList(bytes, *holder->find(1));
    const Entry* id = entity.list.find(10);
    for (size_t i = 0; entries && i < entries->entries.size(); ++i) {
        const std::optional<container::Record> entry = container::parseRecord(bytes, entries->entries[i]);
        REQUIRE(entry);
        countEntry(bytes, *entry, Condition{map, id ? container::readU32(bytes, *id) : 0, {}}, out);
    }
}

/// The census of the 37 maps, made once for the cases of this file.
const LineCensus& census()
{
    static const LineCensus made = [] {
        LineCensus out;
        for (const std::filesystem::path& path : filesWith(th::test::gameRoot(), {"omp"})) {
            Result<Bytes> data = file::readAll(path);
            REQUIRE(data);
            Result<lab::EditableFile> opened = lab::openEditable(std::move(*data), "omp");
            REQUIRE(opened);
            const std::string name = file::toUtf8(path.filename());
            for (const Entry* groups : opened->tops[1].findAll(map::mapItem::kObjectGroups)) {
                map::visitObjectGroups(
                    opened->bytes(), *groups, [](const container::Record&) {},
                    [&](const container::Record& entity, const Entry&) {
                        countEntity(opened->bytes(), entity, name, out);
                    });
            }
        }
        return out;
    }();
    return made;
}

} // namespace

TEST_CASE("research: field 49 of a spawner holds the lines it can say, 994 on the 37 maps", "[map][script][game]")
{
    gameRootOrSkip();
    const LineCensus& all = census();
    // every carrier is a spawner (kind 64), every entry a record (8,17,70,0)
    const std::map<std::string, u64> carriers = {{"(22,64,70,0)", 3422}, {"(26,64,70,0)", 44}, {"(38,64,70,0)", 12}};
    CHECK(all.carriers == carriers);
    CHECK(all.entries == std::map<std::string, u64>{{"(8,17,70,0)", 994}});
    CHECK(all.keys == 987);
    // the block of an entry: 20, 24, 25, 26, 27, 33 and 35 on every one
    const std::map<u32, u64> fields = {{20, 994}, {21, 10},  {23, 82}, {24, 994}, {25, 994},
                                       {26, 994}, {27, 994}, {29, 32}, {30, 206}, {31, 204},
                                       {32, 158}, {33, 994}, {34, 48}, {35, 994}, {50, 441}};
    CHECK(all.blockFields == fields);

    // 390 entries keep a condition, on 111 spawners of nine maps
    CHECK(all.conditions.size() == 390);
    CHECK(all.entities.size() == 111);
    const std::map<std::string, u64> perMap = {
        {"ElfMain.omp", 50},      {"HalflingMain.omp", 151}, {"PaladinMain.omp", 57},
        {"Red Light Inn.omp", 1}, {"Sewers1of2.omp", 1},     {"SlaveCamp.omp", 14},
        {"SpreeDungeon.omp", 7},  {"Tower.omp", 85},         {"Tower_Spawnpit.omp", 24}};
    CHECK(all.conditionsPerMap == perMap);
}

TEST_CASE("research: the map reader hands out the lines of field 49 with their keys and conditions",
          "[map][script][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    size_t carriers = 0;
    size_t lines = 0;
    size_t keys = 0;
    std::vector<std::string> conditions;
    for (const std::filesystem::path& path : filesWith(root, {"omp"})) {
        Result<map::Map> parsed = map::loadMap(path);
        REQUIRE(parsed);
        for (const map::EntityGroup& group : parsed->groups) {
            for (const map::Entity& entity : group.entities) {
                carriers += entity.lines.empty() ? 0 : 1;
                for (const map::EntityLine& line : entity.lines) {
                    ++lines;
                    keys += line.key.empty() ? 0 : 1;
                    if (!line.condition.empty()) {
                        conditions.push_back(line.condition + "\n");
                    }
                }
            }
        }
    }
    CHECK(carriers == 298);
    CHECK(lines == 994);
    CHECK(keys == 987);
    // the same texts the walk over the bytes read, in the same order
    std::vector<std::string> walked;
    for (const Condition& condition : census().conditions) {
        walked.push_back(condition.source);
    }
    CHECK(conditions == walked);
}

namespace {

constexpr std::array<std::string_view, 9> kQuestFunctions = {
    "SetQuestEnabled", "SetQuestCompleted", "SetQuestCompletedEvil", "SetQuestCompletedSilent", "IncreaseQuestCounter",
    "GetQuestEnabled", "GetQuestCompleted", "GetQuestCompletedEvil", "GetQuestCounter",
};

/// How often the text calls a quest function by name, a line comment aside:
/// the name with an opening bracket behind it.
size_t questCallsInText(std::string_view source)
{
    size_t hits = 0;
    for (const std::string& line : str::split(source, '\n')) {
        const std::string_view code = std::string_view(line).substr(0, line.find("--"));
        for (const std::string_view name : kQuestFunctions) {
            for (size_t at = code.find(name); at != std::string_view::npos; at = code.find(name, at + 1)) {
                const size_t behind = code.find_first_not_of(' ', at + name.size());
                hits += behind != std::string_view::npos && code[behind] == '(' ? 1 : 0;
            }
        }
    }
    return hits;
}

/// What the conditions call once compiled.
struct CallCensus
{
    std::map<std::string, u64> functions; // "" for a callee that is no global
    std::vector<std::string> refused;     // "<map> <entity>: <message>"
    u64 questSites = 0;
    u64 questCallsInText = 0;
    u64 withQuestSite = 0;
    u64 withoutCall = 0;
};

CallCensus callsOfConditions()
{
    CallCensus out;
    for (const Condition& condition : census().conditions) {
        const script::Compiled code = script::compile(condition.source);
        if (!code) {
            out.refused.push_back(str::format("{} {}: {}", condition.map, condition.entity, code.error->text()));
            continue;
        }
        Result<script::LuaChunk> chunk = script::parseChunk(*code);
        REQUIRE(chunk);
        const std::vector<script::CallSite> calls = script::callSites(*chunk);
        u64 sites = 0;
        for (const script::CallSite& call : calls) {
            out.functions[call.function] += 1;
            sites += std::find(kQuestFunctions.begin(), kQuestFunctions.end(), call.function) != kQuestFunctions.end();
        }
        // the calls the byte code makes are the calls the text spells
        CHECK(sites == questCallsInText(condition.source));
        out.questSites += sites;
        out.questCallsInText += questCallsInText(condition.source);
        out.withQuestSite += sites != 0 ? 1 : 0;
        out.withoutCall += calls.empty() ? 1 : 0;
    }
    return out;
}

} // namespace

TEST_CASE("research: 389 of the 390 conditions compile, and ten functions of the API are what they call",
          "[map][script][game]")
{
    gameRootOrSkip();
    const CallCensus calls = callsOfConditions();
    // one text of the editor is no Lua: "localX==...", "Return true"
    CHECK(calls.refused == std::vector<std::string>{"SlaveCamp.omp 33555323: line 1: `=' expected near `=='"});
    const std::map<std::string, u64> functions = {{"GetMetaInt", 143},
                                                  {"GetQuestCompleted", 109},
                                                  {"GetGlobalInt", 74},
                                                  {"GetMetaBool", 72},
                                                  {"SetGlobalInt", 57},
                                                  {"GetRandomNumber", 56},
                                                  {"", 56},
                                                  {"Print", 41},
                                                  {"GetQuestCompletedEvil", 39},
                                                  {"GetGlobalBool", 17},
                                                  {"GetQuestEnabled", 6}};
    CHECK(calls.functions == functions);
    // 154 calls of a quest function in 126 conditions, the count of the text;
    // every one reads, none sets a quest
    CHECK(calls.questSites == 154);
    CHECK(calls.questCallsInText == 154);
    CHECK(calls.withQuestSite == 126);
    CHECK(calls.withoutCall == 1);
}

namespace {

/// What a walk over every list of a file finds: the lists that hold source
/// lines in field 21 and no byte code in field 23, by their path, and how
/// many lists it saw.
struct SourceSweep
{
    std::vector<std::string> blocks;
    u64 lists = 0;
};

void sourceOnlyBlocks(ByteSpan file, const List& list, const std::string& path, SourceSweep& out)
{
    ++out.lists;
    const Entry* lines = list.find(21);
    if (lines != nullptr && lines->size() > 8 && list.find(23) == nullptr) {
        const std::optional<std::vector<std::string>> text = sourceLines(file, *lines);
        const bool printable =
            text && !text->empty() && std::all_of(text->begin(), text->end(), [](const std::string& line) {
                return std::all_of(line.begin(), line.end(), [](char c) { return static_cast<unsigned char>(c) >= 9; });
            });
        if (printable) {
            out.blocks.push_back(path);
        }
    }
    for (const Entry& entry : list.entries) {
        if (entry.size() < 3 || entry.size() == 4 || std::count(path.begin(), path.end(), '/') > 20) {
            continue;
        }
        if (const std::optional<List> inner = innerList(file, entry)) {
            sourceOnlyBlocks(file, *inner, path + "/" + std::to_string(entry.id), out);
        }
    }
}

} // namespace

TEST_CASE("research: source with no byte code is kept by the conditions and by four blocks of two cutscenes",
          "[map][script][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    SourceSweep sweep;
    for (const std::filesystem::path& path : filesWith(root, {"omp", "prp", "psp", "pvp", "debug-vpk", "spf"})) {
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data);
        Result<lab::EditableFile> opened = lab::openEditable(std::move(*data), file::extension(path));
        REQUIRE(opened);
        for (const List& top : opened->tops) {
            sourceOnlyBlocks(opened->bytes(), top, file::toUtf8(path.filename()), sweep);
        }
    }
    CHECK(sweep.lists == 2091719);
    // a condition is field 25 of the block (20) of an entry of field 49
    std::vector<std::string> others;
    size_t conditions = 0;
    for (const std::string& path : sweep.blocks) {
        const bool condition = path.size() > 6 && path.compare(path.size() - 6, 6, "/20/25") == 0 &&
                               path.find("/49/1/") != std::string::npos;
        conditions += condition ? 1 : 0;
        if (!condition) {
            others.push_back(path);
        }
    }
    CHECK(conditions == 390);
    std::sort(others.begin(), others.end());
    // the rest: two blocks of a track of the first cutscene body of the
    // Mellow Hills, two of an event of the first body of the Tower
    const std::vector<std::string> expected = {
        "HalflingMain.omp/120/1/0/20/1/0/32", "HalflingMain.omp/120/1/0/20/1/0/33",
        "Tower.omp/120/1/0/20/1/1/34/30/1/2/24", "Tower.omp/120/1/0/20/1/1/34/30/1/3/24"};
    CHECK(others == expected);
}
