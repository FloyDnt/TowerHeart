// The cross reference the script document draws between a Lua chunk and the
// entities of a map: which string constants of the chunk name one. The
// synthetic cases pin the rule that splits the constants; the [game] ones pin
// what it finds on a map of the installation, plus the chunk numbering the
// Quests document addresses a quest script by.

#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/map/script_index.hpp>
#include <th/script/lua50.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::map;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// One instruction word in the layout of Lua 5.0: OP (6 bits), C (9), B (9),
/// A (8) from the low bit up, with Bx spanning C and B.
u32 abx(script::OpCode op, u8 a, u32 bx)
{
    return static_cast<u32>(op) | (bx << 6) | (static_cast<u32>(a) << 24);
}

/// A chunk of one function with the given string constants, where the
/// constants named in `globals` are reached through GETGLOBAL and the rest
/// only through LOADK.
script::LuaChunk chunkOf(const std::vector<std::string>& constants, const std::vector<std::string>& globals)
{
    script::LuaChunk chunk;
    chunk.main.maxStack = 4;
    for (const std::string& value : constants) {
        script::LuaConstant constant;
        constant.type = script::LuaType::String;
        constant.string = value;
        chunk.main.constants.push_back(constant);
    }
    for (u32 i = 0; i < constants.size(); ++i) {
        const bool global = std::find(globals.begin(), globals.end(), constants[i]) != globals.end();
        chunk.main.code.push_back(abx(global ? script::OpCode::GetGlobal : script::OpCode::LoadK, 0, i));
    }
    return chunk;
}

/// The byte code of such a chunk, which is what a map record carries.
Bytes bytesOf(const std::vector<std::string>& constants, const std::vector<std::string>& globals)
{
    const script::LuaChunk chunk = chunkOf(constants, globals);
    ByteWriter w;
    w.bytes("\x1b\x4c\x75\x61", 4);
    w.u8v(0x50);
    w.u8v(1); // little endian
    w.u8v(4); // int
    w.u8v(4); // size_t
    w.u8v(4); // instruction
    w.u8v(6); // SIZE_OP
    w.u8v(8); // SIZE_A
    w.u8v(9); // SIZE_B
    w.u8v(9); // SIZE_C
    w.u8v(8); // lua_Number
    w.f64v(script::kLuaTestNumber);
    w.u32v(1); // chunk name: the empty string, one byte long
    w.u8v(0);
    w.u32v(0); // line defined
    w.u8v(0);  // upvalues
    w.u8v(0);  // parameters
    w.u8v(0);  // is vararg
    w.u8v(chunk.main.maxStack);
    w.u32v(0); // line info
    w.u32v(0); // locals
    w.u32v(0); // upvalue names
    w.u32v(static_cast<u32>(chunk.main.constants.size()));
    for (const script::LuaConstant& constant : chunk.main.constants) {
        w.u8v(static_cast<u8>(script::LuaType::String));
        w.u32v(static_cast<u32>(constant.string.size() + 1));
        w.bytes(constant.string.data(), constant.string.size());
        w.u8v(0);
    }
    w.u32v(0); // nested functions
    w.u32v(static_cast<u32>(chunk.main.code.size()));
    for (const u32 word : chunk.main.code) {
        w.u32v(word);
    }
    return w.take();
}

/// An entity carrying the two names an index compares against.
map::Entity entityOf(u32 id, std::string scriptName, std::string displayName)
{
    map::Entity entity;
    entity.id = id;
    entity.scriptName = std::move(scriptName);
    entity.displayName = std::move(displayName);
    return entity;
}

Result<map::Map> loadSlaveCamp()
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        return Error("TH_GAME_ROOT is not set");
    }
    return map::loadMap(root / "Maps" / "domain_01" / "Sub 01 - Slave Camp" / "SlaveCamp.omp");
}

} // namespace

TEST_CASE("a constant reached through GETGLOBAL is a global, the rest are plain", "[script][mentions]")
{
    const script::LuaChunk chunk =
        chunkOf({"SetMetaBool", "C_GATE", "GetWheelTurnRatio", "C_WHEEL1"}, {"SetMetaBool", "GetWheelTurnRatio"});
    const ChunkNames names = chunkNames(chunk);
    CHECK(names.globals == std::vector<std::string>{"SetMetaBool", "GetWheelTurnRatio"});
    CHECK(names.strings == std::vector<std::string>{"C_GATE", "C_WHEEL1"});
}

TEST_CASE("a name the code reads as a global is no plain constant", "[script][mentions]")
{
    // the same constant serves both instructions: what the byte code does with
    // it decides, and a global wins
    const script::LuaChunk chunk = chunkOf({"Enable", "A_GATE"}, {"Enable"});
    script::LuaChunk both = chunk;
    both.main.code.push_back(abx(script::OpCode::LoadK, 1, 0));
    const ChunkNames names = chunkNames(both);
    CHECK(names.globals == std::vector<std::string>{"Enable"});
    CHECK(names.strings == std::vector<std::string>{"A_GATE"});
}

TEST_CASE("the numbers of a chunk name nothing", "[script][mentions]")
{
    script::LuaChunk chunk = chunkOf({"C_GATE"}, {});
    script::LuaConstant number;
    number.type = script::LuaType::Number;
    number.number = 42.0;
    chunk.main.constants.push_back(number);
    CHECK(chunkNames(chunk).strings == std::vector<std::string>{"C_GATE"});
}

TEST_CASE("a plain constant that names an entity links the two", "[script][mentions]")
{
    map::Map file;
    map::EntityGroup group;
    group.name = "BASE";
    group.entities.push_back(entityOf(1, "C_GATE", {}));
    group.entities.push_back(entityOf(2, {}, "Wheel"));
    group.entities.push_back(entityOf(3, "C_GATE", {})); // two copies of one name
    group.entities.push_back(entityOf(4, "UNTOUCHED", {}));
    file.groups.push_back(std::move(group));

    map::ScriptEntry named;
    named.name = "c_open_gate";
    named.bytecode = bytesOf({"SetMetaBool", "C_gate", "wheel", "NOBODY"}, {"SetMetaBool"});
    file.scripts.push_back(std::move(named));
    map::ScriptEntry quiet;
    quiet.name = "c_idle";
    quiet.bytecode = bytesOf({"Print", "hello"}, {"Print"});
    file.scripts.push_back(std::move(quiet));

    const MapScriptIndex index = MapScriptIndex::build(file);
    REQUIRE(index.scriptCount() == 2);
    CHECK(index.scriptsWithMention() == 1);
    // three entities carry a mentioned name, the fourth is named by nothing
    CHECK(index.namedEntities() == 3);
    CHECK(index.nameCount() == 3);

    // the names are compared without case and kept as the constant spells them
    REQUIRE(index.mentions(0).size() == 2);
    CHECK(index.mentions(0)[0].name == "C_gate");
    CHECK(index.mentions(0)[0].entityIds == std::vector<u32>{1, 3});
    CHECK(index.mentions(0)[1].name == "wheel");
    CHECK(index.mentions(0)[1].entityIds == std::vector<u32>{2});
    CHECK(index.mentions(1).empty());

    CHECK(index.scriptsNaming("C_GATE") == std::vector<size_t>{0});
    CHECK(index.scriptsNaming("NOBODY").empty());
    CHECK(index.scriptsOf(file.groups[0].entities[1]) == std::vector<size_t>{0});
    CHECK(index.scriptsOf(file.groups[0].entities[3]).empty());
    REQUIRE(index.entities("wheel") != nullptr);
    CHECK(*index.entities("wheel") == std::vector<u32>{2});
    CHECK(index.entities("D1_SUB1_C_GATE") == nullptr);
}

TEST_CASE("an entity without a name is named by no script", "[script][mentions]")
{
    map::Map file;
    map::EntityGroup group;
    group.name = "BASE";
    group.entities.push_back(entityOf(7, {}, {}));
    file.groups.push_back(std::move(group));
    map::ScriptEntry entry;
    entry.name = "c_empty";
    entry.bytecode = bytesOf({"Print", ""}, {"Print"});
    file.scripts.push_back(std::move(entry));

    const MapScriptIndex index = MapScriptIndex::build(file);
    CHECK(index.nameCount() == 0);
    CHECK(index.namedEntities() == 0);
    CHECK(index.scriptsOf(file.groups[0].entities[0]).empty());
}

TEST_CASE("the mentions of a script of the game are the entities it addresses", "[script][mentions][game]")
{
    Result<map::Map> loaded = loadSlaveCamp();
    if (!loaded) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const MapScriptIndex index = MapScriptIndex::build(*loaded);

    size_t openGate = loaded->scripts.size();
    for (size_t i = 0; i < loaded->scripts.size(); ++i) {
        if (loaded->scripts[i].name == "c_open_gate") {
            openGate = i;
        }
    }
    REQUIRE(openGate < loaded->scripts.size());

    // the six constants of the record are three globals and three strings;
    // two of the strings stand for entities of this map, and the third,
    // D1_SUB1_C_GATE, is the meta flag the map builds out of its own id
    // (D1_SUB1_MAP1) and the entity name - no entity carries it
    const std::vector<MapScriptIndex::Mention>& mentions = index.mentions(openGate);
    REQUIRE(mentions.size() == 2);
    CHECK(mentions[0].name == "C_GATE");
    CHECK(mentions[1].name == "C_WHEEL1");
    CHECK(index.entities("D1_SUB1_C_GATE") == nullptr);
    REQUIRE(index.entities("C_WHEEL1") != nullptr);
    CHECK(index.entities("C_WHEEL1")->size() == 1);

    // and the way back: the entity the second constant names is opened from
    // this script and no other
    CHECK(index.scriptsNaming("C_WHEEL1") == std::vector<size_t>{openGate});
}

TEST_CASE("the scripts of a map of the game name a part of its entities", "[script][mentions][game]")
{
    Result<map::Map> loaded = loadSlaveCamp();
    if (!loaded) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const MapScriptIndex index = MapScriptIndex::build(*loaded);

    size_t withName = 0;
    for (const map::EntityGroup& group : loaded->groups) {
        for (const map::Entity& entity : group.entities) {
            withName += entity.scriptName.empty() && entity.displayName.empty() ? 0 : 1;
        }
    }
    CHECK(loaded->entityCount() == 1505);
    CHECK(withName == 160);
    // 149 script names and 37 display names, 25 of them the same word; 160 of
    // the 1 505 entities carry at least one of the two
    CHECK(index.nameCount() == 161);
    CHECK(index.scriptCount() == 117);
    CHECK(index.scriptsWithMention() == 65);
    CHECK(index.namedEntities() == 81);
}

TEST_CASE("the quest scripts are the chunks of the quest file in record order", "[script][mentions][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const std::filesystem::path path = root / "Resources" / "System_Quests.spf";
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data.ok());
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(*data);
    REQUIRE(quests.ok());

    // the Quests document numbers a quest script by the quests with one before
    // it, which only holds while the chunks stand in record order
    const std::vector<Span> chunks = script::findChunks(*data);
    size_t chunk = 0;
    for (const quest::Quest& record : *quests) {
        const quest::Field* field = record.field(48);
        if (field == nullptr || field->kind != quest::ValueKind::Script || field->number <= 0) {
            continue;
        }
        REQUIRE(chunk < chunks.size());
        // a span of findChunks runs to the next signature, so the end of the
        // chunk itself comes from parsing it
        const ByteSpan bytes(data->data() + chunks[chunk].offset, static_cast<size_t>(chunks[chunk].size()));
        const Result<script::LuaChunk> parsed = script::parseChunk(bytes);
        REQUIRE(parsed.ok());
        CHECK(chunks[chunk].offset >= field->data.offset);
        CHECK(chunks[chunk].offset + parsed->size <= field->data.end);
        CHECK(parsed->size == static_cast<u64>(field->number));
        ++chunk;
    }
    CHECK(quests->size() == 82);
    CHECK(chunk == 28);
    CHECK(chunks.size() == 28);
}
