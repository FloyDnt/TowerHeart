// The decompiler of the Lua 5.0 byte code and the compiler it is held
// against. The oracle is Lua 5.0.3 built from its own sources; loop A proves
// it on the maps, which store the source beside the byte code: compiling the
// stored source has to give back the stored bytes, one for one.

#include "lua_oracle.hpp"

#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::vector<std::filesystem::path> mapFiles()
{
    std::vector<std::filesystem::path> out;
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        return out;
    }
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() && file::extension(entry.path()) == "omp") {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

/// The ten lines of c_open_gate as SlaveCamp stores them.
constexpr std::string_view kOpenGateSource = "-- Open Meta Door\n"
                                             "--\n"
                                             "-- Debug\n"
                                             "--Print(\"Making C_GATE Walkable\")\n"
                                             "--\n"
                                             "-- Set Meta state\n"
                                             "SetMetaBool(\"D1_SUB1_C_GATE\", true)\n"
                                             "--\n"
                                             "-- Open Gate\n"
                                             "SetAnimationBlockAnimPos(\"C_GATE\",GetWheelTurnRatio(\"C_WHEEL1\"))";

/// Offset of the first byte the two differ at; the shorter size when one is
/// a prefix of the other, and the common size when they are equal.
size_t firstDifference(ByteSpan a, ByteSpan b)
{
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return i;
        }
    }
    return n;
}

/// A constant as the listing prints it, with the number kept exact.
std::string constantText(const script::LuaConstant& k)
{
    switch (k.type) {
    case script::LuaType::Nil: return "nil";
    case script::LuaType::Boolean: return k.boolean ? "true" : "false";
    case script::LuaType::Number: {
        char buffer[40];
        std::snprintf(buffer, sizeof(buffer), "%.17g", k.number);
        return buffer;
    }
    case script::LuaType::String: return "\"" + k.string + "\"";
    }
    return "?";
}

std::string constantList(const script::LuaFunction& f)
{
    std::string out = "[";
    for (size_t i = 0; i < f.constants.size(); ++i) {
        out += (i ? ", " : "") + constantText(f.constants[i]);
    }
    return out + "]";
}

/// One line of an instruction: "pc 12 [line 7] CALL 0 3 1".
std::string instructionText(const script::LuaFunction& f, size_t pc)
{
    const script::Instruction in = script::decodeInstruction(f.code[pc]);
    std::string text = "pc " + std::to_string(pc) + " [line " +
                       std::to_string(pc < f.lineInfo.size() ? f.lineInfo[pc] : -1) + "] " +
                       std::string(script::opCodeName(in.opcode)) + " " + std::to_string(in.a) + " ";
    switch (script::opCodeMode(in.opcode)) {
    case script::OpMode::ABC: text += std::to_string(in.b) + " " + std::to_string(in.c); break;
    case script::OpMode::ABx: text += std::to_string(in.bx); break;
    case script::OpMode::AsBx: text += std::to_string(in.sbx); break;
    }
    return text;
}

/// Where two chunks part: the first field that differs, named, so a mismatch
/// of loop A or of the round trip says what kind it is.
std::string describeDifference(ByteSpan compiled, ByteSpan stored)
{
    Result<script::LuaChunk> a = script::parseChunk(compiled);
    Result<script::LuaChunk> b = script::parseChunk(stored);
    if (!a || !b) {
        return "compiled " + std::to_string(compiled.size()) + " bytes, stored " + std::to_string(stored.size()) +
               ", first difference at " + std::to_string(firstDifference(compiled, stored));
    }
    const script::LuaFunction& fa = a->main;
    const script::LuaFunction& fb = b->main;
    if (fa.maxStack != fb.maxStack) {
        return "maxstack " + std::to_string(fa.maxStack) + " vs " + std::to_string(fb.maxStack);
    }
    if (fa.code.size() != fb.code.size()) {
        return std::to_string(fa.code.size()) + " instructions vs " + std::to_string(fb.code.size());
    }
    for (size_t pc = 0; pc < fa.code.size(); ++pc) {
        if (fa.code[pc] != fb.code[pc]) {
            return "code: " + instructionText(fa, pc) + " vs " + instructionText(fb, pc);
        }
    }
    for (size_t pc = 0; pc < fa.lineInfo.size() && pc < fb.lineInfo.size(); ++pc) {
        if (fa.lineInfo[pc] != fb.lineInfo[pc]) {
            return "line: " + instructionText(fa, pc) + " vs line " + std::to_string(fb.lineInfo[pc]);
        }
    }
    if (fa.constants.size() != fb.constants.size()) {
        return std::to_string(fa.constants.size()) + " constants vs " + std::to_string(fb.constants.size());
    }
    for (size_t i = 0; i < fa.constants.size(); ++i) {
        if (fa.constants[i].type != fb.constants[i].type || fa.constants[i].string != fb.constants[i].string ||
            fa.constants[i].number != fb.constants[i].number) {
            return "constant " + std::to_string(i) + ": " + constantText(fa.constants[i]) + " vs " +
                   constantText(fb.constants[i]) + "; compiled " + constantList(fa) + ", stored " + constantList(fb);
        }
    }
    if (fa.locals.size() != fb.locals.size()) {
        return std::to_string(fa.locals.size()) + " locals vs " + std::to_string(fb.locals.size());
    }
    for (size_t i = 0; i < fa.locals.size(); ++i) {
        if (fa.locals[i].name != fb.locals[i].name || fa.locals[i].startPc != fb.locals[i].startPc ||
            fa.locals[i].endPc != fb.locals[i].endPc) {
            return "local " + std::to_string(i) + ": " + fa.locals[i].name + " " +
                   std::to_string(fa.locals[i].startPc) + ".." + std::to_string(fa.locals[i].endPc) + " vs " +
                   fb.locals[i].name + " " + std::to_string(fb.locals[i].startPc) + ".." +
                   std::to_string(fb.locals[i].endPc);
        }
    }
    return "bytes differ at " + std::to_string(firstDifference(compiled, stored)) + " outside the parsed fields";
}

/// Loop A over one map: every script with byte code is compiled from its
/// stored source and compared byte for byte.
struct LoopA
{
    u64 withCode = 0;
    u64 equal = 0;
    std::vector<std::string> mismatches;
};

void runLoopA(const map::Map& m, LoopA& totals)
{
    for (const map::ScriptEntry& entry : m.scripts) {
        if (entry.bytecode.empty()) {
            continue;
        }
        totals.withCode += 1;
        Result<Bytes> compiled = oracle::compileLua50(entry.source);
        if (!compiled) {
            totals.mismatches.push_back(entry.name + ": " + compiled.error().message);
            continue;
        }
        if (*compiled == entry.bytecode) {
            totals.equal += 1;
            continue;
        }
        totals.mismatches.push_back(entry.name + ": " + describeDifference(*compiled, entry.bytecode));
    }
}

} // namespace

TEST_CASE("the oracle writes chunks in the layout of the game", "[script]")
{
    Result<Bytes> compiled = oracle::compileLua50("SetMetaBool(\"D1_SUB1_C_GATE\", true)");
    REQUIRE(compiled.ok());
    Result<script::LuaChunk> chunk = script::parseChunk(*compiled);
    REQUIRE(chunk.ok());
    CHECK(chunk->size == compiled->size());
    CHECK(chunk->header.sizeOfSizeT == 4);
    CHECK(chunk->header.sizeOfInt == 4);
    CHECK(chunk->main.source.empty());
    // The empty chunk name is a real string of one NUL byte, size 1.
    REQUIRE(compiled->size() > 27);
    CHECK((*compiled)[22] == 1);
    CHECK((*compiled)[23] == 0);
    CHECK((*compiled)[26] == 0);
    CHECK(chunk->main.lineDefined == 0);
    CHECK(chunk->main.code.size() == 5); // GETGLOBAL, LOADK, LOADBOOL, CALL, RETURN
    REQUIRE(chunk->main.constants.size() == 2);
    CHECK(chunk->main.constants[0].string == "SetMetaBool");
    CHECK(chunk->main.constants[1].string == "D1_SUB1_C_GATE");
}

TEST_CASE("the oracle rebuilds c_open_gate from its ten lines", "[script]")
{
    Result<Bytes> compiled = oracle::compileLua50(kOpenGateSource);
    REQUIRE(compiled.ok());
    CHECK(compiled->size() == 263);
    Result<script::LuaChunk> chunk = script::parseChunk(*compiled);
    REQUIRE(chunk.ok());
    // The same listing the byte code of the map gives.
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
}

TEST_CASE("the oracle reports a chunk that does not compile", "[script]")
{
    Result<Bytes> compiled = oracle::compileLua50("x = = 1", "=broken");
    REQUIRE_FALSE(compiled.ok());
    CHECK(compiled.error().message.find("broken:1:") != std::string::npos);

    // An empty chunk is a single RETURN.
    Result<Bytes> empty = oracle::compileLua50("");
    REQUIRE(empty.ok());
    Result<script::LuaChunk> chunk = script::parseChunk(*empty);
    REQUIRE(chunk.ok());
    CHECK(chunk->main.code.size() == 1);
}

TEST_CASE("loop A: the stored source of every SlaveCamp script compiles to its byte code", "[script][game]")
{
    const std::vector<std::filesystem::path> maps = mapFiles();
    const auto found = std::find_if(
        maps.begin(), maps.end(), [](const std::filesystem::path& path) { return path.filename() == "SlaveCamp.omp"; });
    if (found == maps.end()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    Result<map::Map> loaded = map::loadMap(*found);
    REQUIRE(loaded.ok());

    LoopA totals;
    runLoopA(*loaded, totals);
    for (const std::string& mismatch : totals.mismatches) {
        FAIL_CHECK(mismatch);
    }
    CHECK(totals.withCode == 117);
    CHECK(totals.equal == 117);
}

TEST_CASE("loop A: the stored source of every map script compiles to its byte code", "[script][game]")
{
    const std::vector<std::filesystem::path> maps = mapFiles();
    if (maps.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    REQUIRE(maps.size() == 37);

    LoopA totals;
    for (const std::filesystem::path& path : maps) {
        Result<map::Map> loaded = map::loadMap(path);
        REQUIRE(loaded.ok());
        LoopA here;
        runLoopA(*loaded, here);
        totals.withCode += here.withCode;
        totals.equal += here.equal;
        for (const std::string& mismatch : here.mismatches) {
            totals.mismatches.push_back(file::toUtf8(path.filename()) + " " + mismatch);
        }
    }
    // Two records keep a source that is not the source of their byte code:
    // the byte code of EVIL_MINIONS_05_B calls SetGlobalBoo, a typo the
    // source has fixed, and one CALL of DEBUG carries a garbage line number.
    for (const std::string& mismatch : totals.mismatches) {
        const bool typo = mismatch.find("EVIL_MINIONS_05_B") != std::string::npos &&
                          mismatch.find("\"SetGlobalBoo\"") != std::string::npos;
        const bool garbageLine = mismatch.find("Citadel.omp DEBUG") != std::string::npos &&
                                 mismatch.find("line -2147483647") != std::string::npos;
        if (!typo && !garbageLine) {
            FAIL_CHECK(mismatch);
        }
    }
    CHECK(totals.mismatches.size() == 2);
    CHECK(totals.withCode == 4890);
    CHECK(totals.equal == 4888);
}

TEST_CASE("the oracle reads numerals the way the game did", "[script]")
{
    // 0.2 is the float 0.2f widened; the nine digit ids stay exact.
    Result<Bytes> game = oracle::compileLua50("x = 0.2 + 574619671");
    REQUIRE(game.ok());
    Result<script::LuaChunk> chunk = script::parseChunk(*game);
    REQUIRE(chunk.ok());
    REQUIRE(chunk->main.constants.size() == 3);
    CHECK(chunk->main.constants[1].number == static_cast<f64>(0.2f));
    CHECK(chunk->main.constants[2].number == 574619671.0);

    Result<Bytes> plain = oracle::compileLua50("x = 0.2 + 574619671", "", oracle::Numerals::Double);
    REQUIRE(plain.ok());
    Result<script::LuaChunk> chunkPlain = script::parseChunk(*plain);
    REQUIRE(chunkPlain.ok());
    REQUIRE(chunkPlain->main.constants.size() == 3);
    CHECK(chunkPlain->main.constants[1].number == 0.2);
    CHECK(chunkPlain->main.constants[2].number == 574619671.0);
}
