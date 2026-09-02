// The Lua 5.0 byte code chunks of the game. The synthetic cases build a chunk
// byte by byte and pin every field the format has, plus what a broken chunk
// must answer; the [game] ones parse every chunk of every map, pack and loose
// file of the installation and pin the counts.

#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Writes the twelve header bytes and the test number of a Lua 5.0 chunk.
void writeHeader(ByteWriter& w)
{
    w.bytes("\x1b\x4c\x75\x61", 4); // "\x1bLua"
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
}

/// A size_t byte count that counts the trailing NUL; 0 stands for no string.
void writeString(ByteWriter& w, std::string_view text)
{
    w.u32v(static_cast<u32>(text.size() + 1));
    w.bytes(text.data(), text.size());
    w.u8v(0);
}

/// The nested function of the synthetic chunk: two parameters, one local, one
/// upvalue, one number constant, three instructions.
void writeChild(ByteWriter& w)
{
    w.u32v(0); // source: the same as the parent
    w.i32v(12);
    w.u8v(1); // nups
    w.u8v(2); // numparams
    w.u8v(1); // is_vararg
    w.u8v(6); // maxstacksize
    w.i32v(3);
    w.i32v(12);
    w.i32v(13);
    w.i32v(13);
    w.i32v(1); // locals
    writeString(w, "step");
    w.i32v(0);
    w.i32v(3);
    w.i32v(1); // upvalues
    writeString(w, "counter");
    w.i32v(1); // constants
    w.u8v(3);
    w.f64v(2.5);
    w.i32v(0); // no functions of its own
    w.i32v(3); // code
    w.u32v(0x00000101);
    w.u32v(0x00000202);
    w.u32v(0x00000303);
}

/// Main function: a string and a nil constant, one local, one nested function,
/// two instructions.
Bytes buildChunk()
{
    ByteWriter w;
    writeHeader(w);
    writeString(w, "@map.lua");
    w.i32v(0); // line defined
    w.u8v(0);  // nups
    w.u8v(0);  // numparams
    w.u8v(0);  // is_vararg
    w.u8v(5);  // maxstacksize
    w.i32v(2); // line info
    w.i32v(4);
    w.i32v(9);
    w.i32v(1); // locals
    writeString(w, "gate");
    w.i32v(0);
    w.i32v(2);
    w.i32v(0); // upvalues
    w.i32v(2); // constants
    w.u8v(4);
    writeString(w, "OpenGate");
    w.u8v(0);  // nil
    w.i32v(1); // one nested function
    writeChild(w);
    w.i32v(2); // code
    w.u32v(0x0000002a);
    w.u32v(0x0000002b);
    return w.take();
}

/// Instruction words. Lua 5.0 packs the fields from the low bit up as
/// OP (6 bits), C (9), B (9), A (8); Bx is C and B read as one number.
u32 iABC(script::OpCode op, u32 a, u32 b, u32 c)
{
    return static_cast<u32>(op) | (c << 6) | (b << 15) | (a << 24);
}

u32 iABx(script::OpCode op, u32 a, u32 bx)
{
    return static_cast<u32>(op) | (bx << 6) | (a << 24);
}

u32 iAsBx(script::OpCode op, u32 a, i32 sbx)
{
    return iABx(op, a, static_cast<u32>(sbx + script::kMaxArgSBx));
}

/// A chunk written for the listing: all three instruction formats, both RK
/// operands as constants, a backward jump and a nested function that reads an
/// upvalue.
Bytes buildListingChunk()
{
    ByteWriter w;
    writeHeader(w);
    writeString(w, "@gate.lua");
    w.i32v(0); // line defined
    w.u8v(0);  // nups
    w.u8v(1);  // numparams
    w.u8v(0);  // is_vararg
    w.u8v(6);  // maxstacksize
    w.i32v(8); // line info
    for (const i32 line : {1, 1, 2, 2, 3, 4, 5, 5}) {
        w.i32v(line);
    }
    w.i32v(1); // locals
    writeString(w, "gate");
    w.i32v(0);
    w.i32v(8);
    w.i32v(0); // upvalues
    w.i32v(4); // constants
    w.u8v(4);
    writeString(w, "OpenGate");
    w.u8v(3);
    w.f64v(2.5);
    w.u8v(4);
    writeString(w, "gate");
    w.u8v(0);  // nil
    w.i32v(1); // one nested function
    w.u32v(0); // its source: the same as the parent
    w.i32v(12);
    w.u8v(1); // nups
    w.u8v(2); // numparams
    w.u8v(1); // is_vararg
    w.u8v(4); // maxstacksize
    w.i32v(3);
    w.i32v(12);
    w.i32v(13);
    w.i32v(13);
    w.i32v(0); // locals
    w.i32v(1); // upvalues
    writeString(w, "counter");
    w.i32v(1); // constants
    w.u8v(4);
    writeString(w, "hit");
    w.i32v(0); // no functions of its own
    w.i32v(3); // code
    w.u32v(iABC(script::OpCode::GetUpval, 0, 0, 0));
    w.u32v(iABx(script::OpCode::SetGlobal, 0, 0));
    w.u32v(iABC(script::OpCode::Return, 0, 1, 0));
    w.i32v(8); // code of the main function
    w.u32v(iABx(script::OpCode::GetGlobal, 0, 0));
    w.u32v(iABx(script::OpCode::LoadK, 1, 1));
    w.u32v(iABC(script::OpCode::Add, 2, 1, script::kMaxStack + 1));
    w.u32v(iABC(script::OpCode::Eq, 1, script::kMaxStack, script::kMaxStack + 1));
    w.u32v(iAsBx(script::OpCode::Jmp, 0, -3));
    w.u32v(iABx(script::OpCode::Closure, 0, 0));
    w.u32v(iABC(script::OpCode::Self, 1, 0, script::kMaxStack + 2));
    w.u32v(iABC(script::OpCode::Return, 0, 1, 0));
    return w.take();
}

/// Every chunk of `data`, parsed. Fails the test on the first broken one.
struct Totals
{
    u64 chunks = 0;
    u64 functions = 0;
    u64 instructions = 0;
    u64 strings = 0;
    u64 numbers = 0;
    u64 nils = 0;
    u64 booleans = 0;
    /// Fractional number constants that are a float widened to a double, and
    /// the ones that are not: the compiler of the game read fractions at
    /// float precision, six chunks came from a tool that did not.
    u64 floatFractions = 0;
    u64 doubleFractions = 0;
    u64 depth = 0;
    u64 unknownOpcodes = 0;
    std::vector<u64> opcodes = std::vector<u64>(script::kOpCodeCount, 0);
};

void countFunction(const script::LuaFunction& function, Totals& totals)
{
    totals.functions += 1;
    totals.instructions += function.code.size();
    for (const u32 word : function.code) {
        const script::Instruction in = script::decodeInstruction(word);
        if (in.known()) {
            totals.opcodes[in.opcode] += 1;
        } else {
            totals.unknownOpcodes += 1;
        }
    }
    for (const script::LuaConstant& constant : function.constants) {
        switch (constant.type) {
        case script::LuaType::Nil: totals.nils += 1; break;
        case script::LuaType::Boolean: totals.booleans += 1; break;
        case script::LuaType::Number:
            totals.numbers += 1;
            if (constant.number != std::floor(constant.number)) {
                const bool isFloat = static_cast<f64>(static_cast<f32>(constant.number)) == constant.number;
                (isFloat ? totals.floatFractions : totals.doubleFractions) += 1;
            }
            break;
        case script::LuaType::String: totals.strings += 1; break;
        }
    }
    for (const script::LuaFunction& child : function.children) {
        countFunction(child, totals);
    }
}

/// Parses every chunk the signature scan finds in `data` and adds it up.
/// `where` names the file in the failure message.
void addChunks(ByteSpan data, const std::string& where, Totals& totals)
{
    for (const Span& span : script::findChunks(data)) {
        Result<script::LuaChunk> chunk =
            script::parseChunk(data.subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size())));
        if (!chunk) {
            FAIL(where << " at " << span.offset << ": " << chunk.error().message);
        }
        totals.chunks += 1;
        totals.depth = std::max(totals.depth, chunk->main.depth());
        countFunction(chunk->main, totals);
    }
}

std::vector<std::filesystem::path> filesUnder(const std::filesystem::path& root,
                                              const std::vector<std::string>& extensions)
{
    std::vector<std::filesystem::path> out;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::string ext = file::extension(entry.path());
        if (std::find(extensions.begin(), extensions.end(), ext) != extensions.end()) {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

/// The map the script tests read: the smallest one that carries scripts of
/// every kind. Fails when TH_GAME_ROOT is not set, so a test can skip itself.
Result<map::Map> loadSlaveCamp()
{
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        return Error("TH_GAME_ROOT is not set");
    }
    const std::vector<std::filesystem::path> maps = filesUnder(root, {"omp"});
    const auto found = std::find_if(
        maps.begin(), maps.end(), [](const std::filesystem::path& path) { return path.filename() == "SlaveCamp.omp"; });
    if (found == maps.end()) {
        return Error("SlaveCamp.omp is not in the installation");
    }
    return map::loadMap(*found);
}

} // namespace

TEST_CASE("a hand written chunk reads back field by field", "[script]")
{
    const Bytes data = buildChunk();
    Result<script::LuaChunk> parsed = script::parseChunk(data);
    REQUIRE(parsed.ok());
    const script::LuaChunk& chunk = *parsed;

    CHECK(chunk.size == data.size());
    CHECK(chunk.header.version == script::kLuaVersion50);
    CHECK(chunk.header.endianness == 1);
    CHECK(chunk.header.sizeOfInt == 4);
    CHECK(chunk.header.sizeOfSizeT == 4);
    CHECK(chunk.header.sizeOfInstruction == 4);
    CHECK(chunk.header.sizeOp == 6);
    CHECK(chunk.header.sizeA == 8);
    CHECK(chunk.header.sizeB == 9);
    CHECK(chunk.header.sizeC == 9);
    CHECK(chunk.header.sizeOfNumber == 8);
    CHECK(chunk.header.testNumber == Approx(script::kLuaTestNumber));

    const script::LuaFunction& main = chunk.main;
    CHECK(main.source == "@map.lua");
    CHECK(main.lineDefined == 0);
    CHECK(main.numUpvalues == 0);
    CHECK(main.numParams == 0);
    CHECK_FALSE(main.isVararg);
    CHECK(main.maxStack == 5);
    CHECK(main.lineInfo == std::vector<i32>{4, 9});
    REQUIRE(main.locals.size() == 1);
    CHECK(main.locals[0].name == "gate");
    CHECK(main.locals[0].startPc == 0);
    CHECK(main.locals[0].endPc == 2);
    CHECK(main.upvalues.empty());
    REQUIRE(main.constants.size() == 2);
    CHECK(main.constants[0].type == script::LuaType::String);
    CHECK(main.constants[0].string == "OpenGate");
    CHECK(main.constants[1].type == script::LuaType::Nil);
    CHECK(main.code == std::vector<u32>{0x2a, 0x2b});

    REQUIRE(main.children.size() == 1);
    const script::LuaFunction& child = main.children[0];
    CHECK(child.source == "@map.lua"); // stored empty, taken from the parent
    CHECK(child.lineDefined == 12);
    CHECK(child.numUpvalues == 1);
    CHECK(child.numParams == 2);
    CHECK(child.isVararg);
    CHECK(child.maxStack == 6);
    CHECK(child.lineInfo == std::vector<i32>{12, 13, 13});
    REQUIRE(child.locals.size() == 1);
    CHECK(child.locals[0].name == "step");
    CHECK(child.locals[0].endPc == 3);
    REQUIRE(child.upvalues.size() == 1);
    CHECK(child.upvalues[0] == "counter");
    REQUIRE(child.constants.size() == 1);
    CHECK(child.constants[0].type == script::LuaType::Number);
    CHECK(child.constants[0].number == Approx(2.5));
    CHECK(child.code.size() == 3);
    CHECK(child.children.empty());

    CHECK(main.functionCount() == 2);
    CHECK(main.depth() == 1);
    CHECK(child.depth() == 0);
}

TEST_CASE("the listing of a hand written chunk reads line by line", "[script]")
{
    Result<script::LuaChunk> chunk = script::parseChunk(buildListingChunk());
    REQUIRE(chunk.ok());
    const std::string listing = script::disassemble(*chunk);
    const std::string expected = "main <gate.lua:0> (8 instructions, 32 bytes)\n"
                                 "1 params, 6 stacks, 0 upvalues, 1 locals, 4 constants, 1 functions\n"
                                 "    0  [1]    GETGLOBAL 0 0         ; OpenGate\n"
                                 "    1  [1]    LOADK     1 1         ; 2.5\n"
                                 "    2  [2]    ADD       2 1 251     ; R1 2.5\n"
                                 "    3  [2]    EQ        1 250 251   ; \"OpenGate\" 2.5\n"
                                 "    4  [3]    JMP       0 -3        ; to 2\n"
                                 "    5  [4]    CLOSURE   0 0         ; function 0\n"
                                 "    6  [5]    SELF      1 0 252     ; \"gate\"\n"
                                 "    7  [5]    RETURN    0 1 0\n"
                                 "constants (4):\n"
                                 "    0  \"OpenGate\"\n"
                                 "    1  2.5\n"
                                 "    2  \"gate\"\n"
                                 "    3  nil\n"
                                 "locals (1):\n"
                                 "    0  gate  pc 0..8\n"
                                 "\n"
                                 "function <gate.lua:12> (3 instructions, 12 bytes)\n"
                                 "2+ params, 4 stacks, 1 upvalues, 0 locals, 1 constants, 0 functions\n"
                                 "    0  [12]   GETUPVAL  0 0 0       ; counter\n"
                                 "    1  [13]   SETGLOBAL 0 0         ; hit\n"
                                 "    2  [13]   RETURN    0 1 0\n"
                                 "constants (1):\n"
                                 "    0  \"hit\"\n"
                                 "upvalues (1):\n"
                                 "    0  counter\n";
    CHECK(listing == expected);
}

TEST_CASE("instruction fields come out of the word the way Lua 5.0 packs them", "[script]")
{
    const script::Instruction abc = script::decodeInstruction(iABC(script::OpCode::Call, 3, 300, 511));
    CHECK(abc.opcode == static_cast<u8>(script::OpCode::Call));
    CHECK(abc.a == 3);
    CHECK(abc.b == 300);
    CHECK(abc.c == 511);
    CHECK(abc.known());
    CHECK(script::opCodeName(abc.opcode) == "CALL");
    CHECK(script::opCodeMode(abc.opcode) == script::OpMode::ABC);

    const script::Instruction abx = script::decodeInstruction(iABx(script::OpCode::LoadK, 255, 262143));
    CHECK(abx.a == 255);
    CHECK(abx.bx == 262143);
    CHECK(script::opCodeMode(abx.opcode) == script::OpMode::ABx);

    const script::Instruction back = script::decodeInstruction(iAsBx(script::OpCode::Jmp, 0, -131071));
    CHECK(back.sbx == -131071);
    CHECK(script::opCodeMode(back.opcode) == script::OpMode::AsBx);
    CHECK(script::decodeInstruction(iAsBx(script::OpCode::ForLoop, 1, 200)).sbx == 200);

    // The six opcode bits can name an opcode Lua 5.0 does not have.
    const script::Instruction unknown = script::decodeInstruction(0x3F);
    CHECK_FALSE(unknown.known());
    CHECK(script::opCodeName(unknown.opcode) == "UNKNOWN");
}

TEST_CASE("slack behind a chunk is left alone", "[script]")
{
    Bytes data = buildChunk();
    const u64 chunkSize = data.size();
    data.insert(data.end(), 16, u8{0xCD});
    Result<script::LuaChunk> parsed = script::parseChunk(data);
    REQUIRE(parsed.ok());
    CHECK(parsed->size == chunkSize);
}

TEST_CASE("broken chunks are reported, not crashed on", "[script]")
{
    const Bytes good = buildChunk();

    SECTION("truncated anywhere")
    {
        for (size_t cut = 1; cut < good.size(); ++cut) {
            const Bytes data(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut));
            CHECK_FALSE(script::parseChunk(data).ok());
        }
    }

    SECTION("another version")
    {
        Bytes data = good;
        data[4] = 0x51;
        Result<script::LuaChunk> parsed = script::parseChunk(data);
        REQUIRE_FALSE(parsed.ok());
        CHECK(parsed.error().message.find("version") != std::string::npos);
    }

    SECTION("big endian")
    {
        Bytes data = good;
        data[5] = 0;
        CHECK_FALSE(script::parseChunk(data).ok());
    }

    SECTION("size_t of eight bytes")
    {
        Bytes data = good;
        data[7] = 8;
        Result<script::LuaChunk> parsed = script::parseChunk(data);
        REQUIRE_FALSE(parsed.ok());
        CHECK(parsed.error().message.find("size_t") != std::string::npos);
    }

    SECTION("other instruction field widths")
    {
        Bytes data = good;
        data[10] = 7;
        CHECK_FALSE(script::parseChunk(data).ok());
    }

    SECTION("a number format the test value does not match")
    {
        Bytes data = good;
        const f64 wrong = 3.14159265358979323846e8; // the constant of another exponent
        std::memcpy(data.data() + 14, &wrong, sizeof(wrong));
        Result<script::LuaChunk> parsed = script::parseChunk(data);
        REQUIRE_FALSE(parsed.ok());
        CHECK(parsed.error().message.find("test number") != std::string::npos);
    }

    SECTION("a count that cannot fit")
    {
        Bytes data = good;
        const size_t lineInfoCount = 22 + 4 + 9 + 4 + 4; // header, source, header of the function
        data[lineInfoCount] = 0xFF;
        data[lineInfoCount + 1] = 0xFF;
        Result<script::LuaChunk> parsed = script::parseChunk(data);
        REQUIRE_FALSE(parsed.ok());
        CHECK(parsed.error().message.find("offset") != std::string::npos);
    }

    SECTION("no signature")
    {
        Bytes data = good;
        data[1] = 'X';
        Result<script::LuaChunk> parsed = script::parseChunk(data);
        REQUIRE_FALSE(parsed.ok());
        CHECK(parsed.error().message.find("signature") != std::string::npos);
    }

    SECTION("nothing at all")
    {
        CHECK_FALSE(script::parseChunk(Bytes{}).ok());
    }
}

TEST_CASE("every chunk of every map parses", "[script][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const std::vector<std::filesystem::path> maps = filesUnder(root, {"omp"});
    REQUIRE(maps.size() == 37);

    Totals totals;
    for (const std::filesystem::path& path : maps) {
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data.ok());
        addChunks(*data, file::toUtf8(path), totals);
    }
    CHECK(totals.chunks == 6196);
    CHECK(totals.functions == 6196); // every chunk of the game is a single function
    CHECK(totals.depth == 0);
    CHECK(totals.instructions == 120415);
    CHECK(totals.strings == 38562);
    CHECK(totals.numbers == 7343);
    CHECK(totals.floatFractions == 545);
    CHECK(totals.doubleFractions == 6); // two cutscene chunks of BlueCave, four of WarriorMain
    CHECK(totals.nils == 19);
    CHECK(totals.booleans == 0);
    CHECK(totals.unknownOpcodes == 0);
    // Opcodes the maps use, MOVE .. CLOSURE in the numbering of Lua 5.0.
    CHECK(totals.opcodes == std::vector<u64>{811,  38740, 4738, 19,   0,   29274, 152, 1078, 0,    0,    1,   0,
                                             524,  672,   106,  26,   0,   2,     11,  1034, 5515, 2084, 378, 366,
                                             1299, 27010, 0,    6212, 363, 0,     0,   0,    0,    0,    0});
}

TEST_CASE("the quest file carries byte code too", "[script][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const std::vector<std::filesystem::path> quests = filesUnder(root, {"spf"});
    REQUIRE(quests.size() == 1);

    Totals totals;
    for (const std::filesystem::path& path : quests) {
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data.ok());
        addChunks(*data, file::toUtf8(path), totals);
    }
    CHECK(totals.chunks == 28);
    CHECK(totals.functions == 28);
    CHECK(totals.instructions == 252);
    CHECK(totals.strings == 119);
    CHECK(totals.numbers == 8);
    CHECK(totals.floatFractions == 0);
    CHECK(totals.doubleFractions == 0);
    CHECK(totals.unknownOpcodes == 0);
}

TEST_CASE("every chunk of every pack parses", "[script][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const std::vector<std::filesystem::path> packs = filesUnder(root, {"prp", "psp", "pvp", "debug-vpk"});
    REQUIRE(packs.size() == 192);

    Totals totals;
    for (const std::filesystem::path& path : packs) {
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data.ok());
        addChunks(*data, file::toUtf8(path), totals);
    }
    CHECK(totals.chunks == 1281);
    CHECK(totals.functions == 1281);
    CHECK(totals.depth == 0);
    CHECK(totals.instructions == 42529);
    CHECK(totals.strings == 10195);
    CHECK(totals.numbers == 1582);
    CHECK(totals.floatFractions == 514);
    CHECK(totals.doubleFractions == 0);
    CHECK(totals.nils == 4);
    CHECK(totals.booleans == 0);
    CHECK(totals.unknownOpcodes == 0);
    CHECK(totals.opcodes == std::vector<u64>{2771, 9945,  256, 25,   0,  10898, 272, 45,  0,    0,   119,  0,
                                             225,  122,   8,   904,  0,  0,     0,   299, 2736, 511, 1036, 83,
                                             88,   10701, 0,   1282, 84, 0,     0,   119, 0,    0,   0});
}

TEST_CASE("the loose byte code files parse and end on the file size", "[script][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const std::vector<std::filesystem::path> files = filesUnder(root, {"lua", "luac"});
    REQUIRE(files.size() == 20);

    Totals totals;
    for (const std::filesystem::path& path : files) {
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data.ok());
        Result<script::LuaChunk> chunk = script::parseChunk(*data);
        REQUIRE(chunk.ok());
        CHECK(chunk->size == data->size());
        totals.chunks += 1;
        countFunction(chunk->main, totals);
    }
    CHECK(totals.chunks == 20);
    CHECK(totals.functions == 20);
    CHECK(totals.instructions == 496);
    CHECK(totals.strings == 138);
    CHECK(totals.numbers == 14);
    CHECK(totals.floatFractions == 4);
    CHECK(totals.doubleFractions == 0);
    CHECK(totals.unknownOpcodes == 0);
}

TEST_CASE("the scripts a map hands out parse and end on their record", "[script][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const std::vector<std::filesystem::path> maps = filesUnder(root, {"omp"});
    const auto found = std::find_if(
        maps.begin(), maps.end(), [](const std::filesystem::path& path) { return path.filename() == "SlaveCamp.omp"; });
    REQUIRE(found != maps.end());
    Result<map::Map> loaded = map::loadMap(*found);
    REQUIRE(loaded.ok());
    const map::Map& slaveCamp = *loaded;

    Totals totals;
    u64 withCode = 0;
    const script::LuaFunction* openGate = nullptr;
    script::LuaChunk openGateChunk;
    for (const map::ScriptEntry& entry : slaveCamp.scripts) {
        if (entry.bytecode.empty()) {
            continue;
        }
        Result<script::LuaChunk> chunk = script::parseChunk(entry.bytecode);
        if (!chunk) {
            FAIL(entry.name << ": " << chunk.error().message);
        }
        // The record holds the byte code and nothing else.
        CHECK(chunk->size == entry.bytecode.size());
        withCode += 1;
        countFunction(chunk->main, totals);
        if (entry.name == "c_open_gate") {
            openGateChunk = *chunk;
            openGate = &openGateChunk.main;
        }
    }
    CHECK(slaveCamp.scripts.size() == 117);
    CHECK(withCode == 117);
    CHECK(totals.functions == 117);
    CHECK(totals.instructions == 1225);
    CHECK(totals.strings == 475);
    CHECK(totals.numbers == 100);
    CHECK(totals.nils == 0);

    // Read out of the file by hand: 263 bytes, six string constants, eleven
    // instructions on source lines 7 and 10.
    REQUIRE(openGate != nullptr);
    CHECK(openGateChunk.size == 263);
    CHECK(openGate->source.empty());
    CHECK(openGate->lineDefined == 0);
    CHECK(openGate->numUpvalues == 0);
    CHECK(openGate->numParams == 0);
    CHECK_FALSE(openGate->isVararg);
    CHECK(openGate->maxStack == 4);
    CHECK(openGate->locals.empty());
    CHECK(openGate->upvalues.empty());
    CHECK(openGate->children.empty());
    CHECK(openGate->code.size() == 11);
    CHECK(openGate->lineInfo == std::vector<i32>{7, 7, 7, 7, 10, 10, 10, 10, 10, 10, 10});
    REQUIRE(openGate->constants.size() == 6);
    for (const script::LuaConstant& constant : openGate->constants) {
        CHECK(constant.type == script::LuaType::String);
    }
    CHECK(openGate->constants[0].string == "SetMetaBool");
    CHECK(openGate->constants[1].string == "D1_SUB1_C_GATE");
    CHECK(openGate->constants[2].string == "SetAnimationBlockAnimPos");
    CHECK(openGate->constants[3].string == "C_GATE");
    CHECK(openGate->constants[4].string == "GetWheelTurnRatio");
    CHECK(openGate->constants[5].string == "C_WHEEL1");
}

TEST_CASE("the listing of a script of the game matches the hand decoded one", "[script][game]")
{
    const map::ScriptEntry* openGate = nullptr;
    Result<map::Map> loaded = loadSlaveCamp();
    if (!loaded) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    for (const map::ScriptEntry& entry : loaded->scripts) {
        if (entry.name == "c_open_gate") {
            openGate = &entry;
        }
    }
    REQUIRE(openGate != nullptr);
    Result<script::LuaChunk> chunk = script::parseChunk(openGate->bytecode);
    REQUIRE(chunk.ok());

    // Decoded out of the eleven instruction words by hand:
    // 00000005 01000041 02008002 00018059 00000085 010000c1
    // 02000105 03000141 02010019 00000059 0000801b
    const std::string expected = "main <?:0> (11 instructions, 44 bytes)\n"
                                 "0 params, 4 stacks, 0 upvalues, 0 locals, 6 constants, 0 functions\n"
                                 "    0  [7]    GETGLOBAL 0 0         ; SetMetaBool\n"
                                 "    1  [7]    LOADK     1 1         ; \"D1_SUB1_C_GATE\"\n"
                                 "    2  [7]    LOADBOOL  2 1 0\n"
                                 "    3  [7]    CALL      0 3 1\n"
                                 "    4  [10]   GETGLOBAL 0 2         ; SetAnimationBlockAnimPos\n"
                                 "    5  [10]   LOADK     1 3         ; \"C_GATE\"\n"
                                 "    6  [10]   GETGLOBAL 2 4         ; GetWheelTurnRatio\n"
                                 "    7  [10]   LOADK     3 5         ; \"C_WHEEL1\"\n"
                                 "    8  [10]   CALL      2 2 0\n"
                                 "    9  [10]   CALL      0 0 1\n"
                                 "   10  [10]   RETURN    0 1 0\n"
                                 "constants (6):\n"
                                 "    0  \"SetMetaBool\"\n"
                                 "    1  \"D1_SUB1_C_GATE\"\n"
                                 "    2  \"SetAnimationBlockAnimPos\"\n"
                                 "    3  \"C_GATE\"\n"
                                 "    4  \"GetWheelTurnRatio\"\n"
                                 "    5  \"C_WHEEL1\"\n";
    CHECK(script::disassemble(*chunk) == expected);

    // Field 21 of the same record: ten lines, and the two that are not
    // comments are the calls the byte code makes.
    CHECK(openGate->source == "-- Open Meta Door\n"
                              "--\n"
                              "-- Debug\n"
                              "--Print(\"Making C_GATE Walkable\")\n"
                              "--\n"
                              "-- Set Meta state\n"
                              "SetMetaBool(\"D1_SUB1_C_GATE\", true)\n"
                              "--\n"
                              "-- Open Gate\n"
                              "SetAnimationBlockAnimPos(\"C_GATE\",GetWheelTurnRatio(\"C_WHEEL1\"))");
}

TEST_CASE("the source a map keeps beside the byte code says the same thing", "[script][game]")
{
    Result<map::Map> loaded = loadSlaveCamp();
    if (!loaded) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }

    u64 withSource = 0;
    u64 characters = 0;
    u64 globalsChecked = 0;
    for (const map::ScriptEntry& entry : loaded->scripts) {
        if (entry.source.empty()) {
            continue;
        }
        withSource += 1;
        characters += entry.source.size();
        for (const char c : entry.source) {
            const unsigned char byte = static_cast<unsigned char>(c);
            CHECK(((byte >= 0x20 && byte < 0x7F) || c == '\n' || c == '\t'));
        }
        Result<script::LuaChunk> chunk = script::parseChunk(entry.bytecode);
        REQUIRE(chunk.ok());
        // Every global the byte code reads or writes is named in the source:
        // the two fields are read apart and have to agree.
        for (const u32 word : chunk->main.code) {
            const script::Instruction in = script::decodeInstruction(word);
            if (in.op() != script::OpCode::GetGlobal && in.op() != script::OpCode::SetGlobal) {
                continue;
            }
            REQUIRE(in.bx < chunk->main.constants.size());
            const script::LuaConstant& name = chunk->main.constants[static_cast<size_t>(in.bx)];
            REQUIRE(name.type == script::LuaType::String);
            globalsChecked += 1;
            if (entry.source.find(name.string) == std::string::npos) {
                FAIL(entry.name << ": the source does not name " << name.string);
            }
        }
    }
    CHECK(withSource == 117);
    CHECK(characters == 13753);
    CHECK(globalsChecked == 253);
}
