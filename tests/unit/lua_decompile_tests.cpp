// The decompiler of the Lua 5.0 byte code and the compiler it is held
// against. The compiler is Lua 5.0.3 built from its own sources; loop A proves
// it on the maps, which store the source beside the byte code: compiling the
// stored source has to give back the stored bytes, one for one.

#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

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
        script::Compiled compiled = script::compile(entry.source);
        if (!compiled) {
            totals.mismatches.push_back(entry.name + ": " + compiled.error->text());
            continue;
        }
        if (*compiled == entry.bytecode) {
            totals.equal += 1;
            continue;
        }
        totals.mismatches.push_back(entry.name + ": " + describeDifference(*compiled, entry.bytecode));
    }
}

/// Compiles `source`, decompiles the result and compiles that again: the
/// bytes have to come back the same.
struct RoundTrip
{
    bool ok = false;
    std::string text;   // the decompiled source
    std::string detail; // what went wrong
};

RoundTrip roundTrip(std::string_view source, script::Numerals numerals = script::Numerals::Game)
{
    RoundTrip r;
    script::Compiled original = script::compile(source, numerals);
    if (!original) {
        r.detail = "does not compile: " + original.error->text();
        return r;
    }
    Result<script::LuaChunk> chunk = script::parseChunk(*original);
    if (!chunk) {
        r.detail = chunk.error().message;
        return r;
    }
    Result<std::string> text = script::decompile(*chunk);
    if (!text) {
        r.detail = text.error().message;
        return r;
    }
    r.text = *text;
    script::Compiled again = script::compile(*text, numerals);
    if (!again) {
        r.detail = "the decompiled text does not compile: " + again.error->text();
        return r;
    }
    if (*again != *original) {
        r.detail = describeDifference(*again, *original);
        return r;
    }
    r.ok = true;
    return r;
}

/// The round trip has to close; when `expected` is given the text has to
/// come back exactly so (the source is written the way the decompiler writes).
void checkRoundTrip(std::string_view source, std::string_view expected = {})
{
    INFO("source:\n" << source);
    const RoundTrip r = roundTrip(source);
    INFO("decompiled:\n" << r.text);
    if (!r.ok) {
        FAIL_CHECK(r.detail);
        return;
    }
    if (!expected.empty()) {
        CHECK(r.text == expected);
    }
}

/// Round trip of stored byte code: decompile, compile again, compare.
struct GameRoundTrip
{
    u64 chunks = 0;
    u64 equal = 0;
    u64 refused = 0; // an opcode the game never uses
    std::vector<std::string> mismatches;
};

void runGameRoundTrip(ByteSpan bytecode, const std::string& where, GameRoundTrip& totals)
{
    totals.chunks += 1;
    Result<script::LuaChunk> chunk = script::parseChunk(bytecode);
    if (!chunk) {
        totals.mismatches.push_back(where + ": " + chunk.error().message);
        return;
    }
    Result<std::string> text = script::decompile(*chunk);
    if (!text) {
        if (text.error().message.find("not used by the game") != std::string::npos) {
            totals.refused += 1;
        }
        totals.mismatches.push_back(where + ": " + text.error().message);
        return;
    }
    // Six chunks of the game keep fractions as doubles; the constants say
    // which compiler built a chunk.
    script::Compiled again = script::compile(*text, script::numeralsOf(*chunk));
    if (!again) {
        totals.mismatches.push_back(where + ": the decompiled text does not compile: " + again.error->text() + "\n" +
                                    *text);
        return;
    }
    if (*again != Bytes(bytecode.begin(), bytecode.end())) {
        totals.mismatches.push_back(where + ": " + describeDifference(*again, bytecode) + "\n" + *text);
        return;
    }
    totals.equal += 1;
}

} // namespace

TEST_CASE("the compiler writes chunks in the layout of the game", "[script]")
{
    script::Compiled compiled = script::compile("SetMetaBool(\"D1_SUB1_C_GATE\", true)");
    REQUIRE(bool(compiled));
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

TEST_CASE("the compiler rebuilds c_open_gate from its ten lines", "[script]")
{
    script::Compiled compiled = script::compile(kOpenGateSource);
    REQUIRE(bool(compiled));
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

TEST_CASE("the compiler reports a text that does not compile with its line", "[script]")
{
    const script::Compiled compiled = script::compile("x = 1\ny = = 2");
    REQUIRE_FALSE(compiled);
    CHECK(compiled.error->line == 2);
    CHECK(compiled.error->text() == "line 2: " + compiled.error->message);
    CHECK(compiled.error->message.find("near") != std::string::npos);

    // An empty chunk is a single RETURN.
    script::Compiled empty = script::compile("");
    REQUIRE(empty);
    Result<script::LuaChunk> chunk = script::parseChunk(*empty);
    REQUIRE(chunk.ok());
    CHECK(chunk->main.code.size() == 1);
}

TEST_CASE("the compiler takes the text back to Windows-1252 and refuses a character it lacks", "[script]")
{
    // the euro sign is byte 0x80 of the code page, the left arrow is none
    const script::Compiled euro = script::compile("x = \"\xE2\x82\xAC\"");
    REQUIRE(euro);
    Result<script::LuaChunk> chunk = script::parseChunk(*euro);
    REQUIRE(chunk);
    CHECK(std::string_view(reinterpret_cast<const char*>(euro->data()), euro->size()).find("\x80") !=
          std::string_view::npos);
    const script::Compiled arrow = script::compile("x = 1\ny = 2\nz = \"\xE2\x86\x90\"");
    REQUIRE_FALSE(arrow);
    CHECK(arrow.error->line == 3);
    CHECK(arrow.error->message.find("U+2190") != std::string::npos);
}

TEST_CASE("the compiler takes calls from several threads in turn", "[script]")
{
    // the numerals are a setting of the compiler: two threads asking for
    // both readings at once must each get their own
    std::vector<f64> seen(64);
    std::vector<std::thread> threads;
    for (size_t t = 0; t < 4; ++t) {
        threads.emplace_back([&seen, t] {
            for (size_t i = t; i < seen.size(); i += 4) {
                const script::Numerals numerals = i % 2 == 0 ? script::Numerals::Game : script::Numerals::Double;
                const script::Compiled compiled = script::compile("x = 0.2", numerals);
                Result<script::LuaChunk> chunk = compiled ? script::parseChunk(*compiled) : Error("no byte code");
                seen[i] = chunk ? chunk->main.constants[1].number : -1.0;
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    for (size_t i = 0; i < seen.size(); ++i) {
        CHECK(seen[i] == (i % 2 == 0 ? static_cast<f64>(0.2f) : 0.2));
    }
}

TEST_CASE("the compiler compiles a chunk the way its stored byte code was", "[script]")
{
    const script::Compiled game = script::compile("x = 0.2");
    const script::Compiled plain = script::compile("x = 0.25 + 0.1", script::Numerals::Double);
    REQUIRE(game);
    REQUIRE(plain);
    const Result<script::LuaChunk> gameChunk = script::parseChunk(*game);
    const Result<script::LuaChunk> plainChunk = script::parseChunk(*plain);
    REQUIRE(gameChunk);
    REQUIRE(plainChunk);
    CHECK(script::numeralsOf(*gameChunk) == script::Numerals::Game);
    CHECK(script::numeralsOf(*plainChunk) == script::Numerals::Double);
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
                          mismatch.find("SetGlobalBoo") != std::string::npos;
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

TEST_CASE("the compiler reads numerals the way the game did", "[script]")
{
    // 0.2 is the float 0.2f widened; the nine digit ids stay exact.
    script::Compiled game = script::compile("x = 0.2 + 574619671");
    REQUIRE(bool(game));
    Result<script::LuaChunk> chunk = script::parseChunk(*game);
    REQUIRE(chunk.ok());
    REQUIRE(chunk->main.constants.size() == 3);
    CHECK(chunk->main.constants[1].number == static_cast<f64>(0.2f));
    CHECK(chunk->main.constants[2].number == 574619671.0);

    script::Compiled plain = script::compile("x = 0.2 + 574619671", script::Numerals::Double);
    REQUIRE(bool(plain));
    Result<script::LuaChunk> chunkPlain = script::parseChunk(*plain);
    REQUIRE(chunkPlain.ok());
    REQUIRE(chunkPlain->main.constants.size() == 3);
    CHECK(chunkPlain->main.constants[1].number == 0.2);
    CHECK(chunkPlain->main.constants[2].number == 574619671.0);
}

TEST_CASE("listing and decompiled text of TH_LUA_SNIPPET", "[.snippet]")
{
    const char* snippet = std::getenv("TH_LUA_SNIPPET");
    if (snippet == nullptr) {
        SUCCEED("TH_LUA_SNIPPET is not set");
        return;
    }
    script::Compiled compiled = script::compile(snippet);
    REQUIRE(bool(compiled));
    Result<script::LuaChunk> chunk = script::parseChunk(*compiled);
    REQUIRE(chunk.ok());
    WARN(script::disassemble(*chunk));
    Result<std::string> text = script::decompile(*chunk);
    const std::string shown = text ? *text : text.error().message;
    WARN(shown);
}

TEST_CASE("round trip: calls and constants", "[script][decompile]")
{
    checkRoundTrip("SetMetaBool(\"D1_SUB1_C_GATE\", true)\n"
                   "SetAnimationBlockAnimPos(\"C_GATE\", GetWheelTurnRatio(\"C_WHEEL1\"))\n"
                   "SetX(nil, false, 0.2, -1, 574619671, \"a\\nb\", \"q\\\"q\")\n",
                   "SetMetaBool(\"D1_SUB1_C_GATE\", true)\n"
                   "SetAnimationBlockAnimPos(\"C_GATE\", GetWheelTurnRatio(\"C_WHEEL1\"))\n"
                   "SetX(nil, false, 0.2, -1, 574619671, \"a\\nb\", \"q\\\"q\")\n");
    checkRoundTrip("f()\ng(f())\nh(1, f())\nPrint(GetGroup(GetTargetAlias()));\n");
    checkRoundTrip("x = 1\ny = \"s\"\nz = nil\nw = true\nv = f(x, y)\n");
}

TEST_CASE("round trip: the lines of the source are kept", "[script][decompile]")
{
    checkRoundTrip("-- Open Meta Door\n"
                   "--\n"
                   "-- Debug\n"
                   "--Print(\"Making C_GATE Walkable\")\n"
                   "--\n"
                   "-- Set Meta state\n"
                   "SetMetaBool(\"D1_SUB1_C_GATE\", true)\n"
                   "--\n"
                   "-- Open Gate\n"
                   "SetAnimationBlockAnimPos(\"C_GATE\",GetWheelTurnRatio(\"C_WHEEL1\"))",
                   "\n\n\n\n\n\nSetMetaBool(\"D1_SUB1_C_GATE\", true)\n\n\n"
                   "SetAnimationBlockAnimPos(\"C_GATE\", GetWheelTurnRatio(\"C_WHEEL1\"))\n");
    checkRoundTrip("\n\nA()\n\n\nB()\n\n;\n");
}

TEST_CASE("round trip: arithmetic, concatenation and unary operators", "[script][decompile]")
{
    checkRoundTrip("x = (a + b) * c - d / e\ny = a + (b + c)\nz = -(a + b)\nw = a - -1\nv = 2 * -x\n");
    checkRoundTrip("s = a .. b .. c\nt = (a .. b) .. c\nu = a .. (b .. c)\nv = \"n=\" .. 1 .. \"\"\n");
    checkRoundTrip("x = not a\ny = not not a\nz = -a\nw = - -a\n");
    checkRoundTrip("x = 1 + a\ny = 10 - 3\nz = a * 1 / 2\n");
}

TEST_CASE("round trip: locals and assignments", "[script][decompile]")
{
    checkRoundTrip("local a = 1\nlocal b, c = 2, 3\nlocal d\nlocal e = f(a)\na = b\nSetX(a, b, c, d, e)\n",
                   "local a = 1\nlocal b, c = 2, 3\nlocal d\nlocal e = f(a)\na = b\nSetX(a, b, c, d, e)\n");
    checkRoundTrip("a, b = 1, 2\nlocal x, y = 3, 4\nx, y = y, x\na, b = f()\nlocal p, q = g()\n");
    checkRoundTrip("local t = f()\nlocal u = t + 1\nt = u\nu = t\n");
    checkRoundTrip("local a, b\nlocal c = nil\nx = nil\n");
}

TEST_CASE("round trip: tables and indexing", "[script][decompile]")
{
    checkRoundTrip("t = {}\nu = {1, 2, \"three\"}\nv = {f(1), 2}\nlocal w = {a, b, c}\n");
    checkRoundTrip("x = t[1] + t.name + t[\"a b\"] + t[k]\ny = t.a.b\n");
    std::string forty = "t = {";
    for (int i = 1; i <= 40; ++i) {
        forty += (i > 1 ? ", " : "") + std::to_string(i);
    }
    checkRoundTrip(forty + "}\n");
}

TEST_CASE("round trip: return", "[script][decompile]")
{
    checkRoundTrip("return\n");
    checkRoundTrip("A()\nreturn 1, 2\n");
    checkRoundTrip("return a, b, \"c\"\n");
}

TEST_CASE("round trip: comparisons and logic as values", "[script][decompile]")
{
    checkRoundTrip("x = a == b\ny = a < 5\nz = a ~= nil\nw = a >= b\n");
    checkRoundTrip("x = a or b\ny = a and b or c\nz = f(a and b)\nw = (a or b) and c\n");
    checkRoundTrip("x = a and b == c\ny = a == b and c\nz = not a or b\n");
    checkRoundTrip("local x, y = 1, 2\nx = x or y\nlocal z = x and y\ny = (x == z)\n");
    checkRoundTrip("if (a >= 0.96 and b) == false then X() end\nif (a or b) == c then Y() end\n");
    checkRoundTrip("SetGlobalInt(\"C\", (math.random(1, 2)))\nt = {1, (f())}\nreturn (g())\n");
    checkRoundTrip("SetGlobalInt(\"C\", math.random(1, 2))\nu = {f(2), 1}\nv = f(g(), h())\n");
}

TEST_CASE("round trip: if, elseif and else", "[script][decompile]")
{
    checkRoundTrip("if a then\n  X()\nend\n", "if a then\n    X()\nend\n");
    checkRoundTrip("if a == 1 then X() else Y() end\n");
    checkRoundTrip("if a then\n  X()\nelseif b then\n  Y()\nelse\n  Z()\nend\n",
                   "if a then\n    X()\nelseif b then\n    Y()\nelse\n    Z()\nend\n");
    checkRoundTrip("if GetGlobalBool(\"EVILREDS_01_SPAWNED\") == false then\n"
                   "SpawnCharacterSet(\"EVILREDS_01\", false);\n"
                   "SetGlobalBool(\"EVILREDS_01_SPAWNED\", true)\n"
                   "end\n");
    checkRoundTrip("if a then if b then X() end end\n");
    checkRoundTrip("if a then X() end\nif b then Y() end\n");
    checkRoundTrip("if not a then X() end\nif a ~= b then Y() end\nif not (a < b) then Z() end\n");
    checkRoundTrip("if a > b then X() end\nif a >= 5 then Y() end\nif 5 < a then Z() end\n");
    checkRoundTrip("if a then\nelse\n  Y()\nend\n");
}

TEST_CASE("round trip: and, or and not in conditions", "[script][decompile]")
{
    checkRoundTrip("if a and b then X() end\n");
    checkRoundTrip("if a or b then X() end\n");
    checkRoundTrip("if (a or b) and c then X() end\n");
    checkRoundTrip("if a and b or c then X() end\n");
    checkRoundTrip("if a or (b and c) then X() end\n");
    checkRoundTrip("if a or b or c then X() end\nif a and b and c then Y() end\n");
    checkRoundTrip("if not (a and b) then X() end\n");
    checkRoundTrip("if a == 1 and b ~= 2 or c < 3 then X() end\n");
    checkRoundTrip("if f(a) and g(b) then X() else Y() end\n");
}

TEST_CASE("round trip: shapes the compiler gives nested conditions", "[script][decompile]")
{
    // The farthest jump out of a condition marks the outermost and/or.
    checkRoundTrip("if (a == 1 and b) or c == 1 then X() end\n");
    checkRoundTrip("if ((a == 1 and b) or c == 1) and not d then X() end\n");
    checkRoundTrip("if ((a or b) and c) or d then X() end\nif a and (b or c) and d then Y() end\n");
    checkRoundTrip("x = ((a and b) or c) and d\ny = (a or b) and (c or d)\n");
    // Nested ifs on their own lines compile like one `and`; the lines tell.
    checkRoundTrip("if a ~= 1 then\n    if b > 0.85 and c == false then\n        X()\n    end\nend\n",
                   "if a ~= 1 then\n    if b > 0.85 and c == false then\n        X()\n    end\nend\n");
    // An empty else part, and a jump over dead code.
    checkRoundTrip("if a == true then\n    X()\n    Y()\n    else\nend\nZ()\n");
    checkRoundTrip("A()\nif false then\n    B()\nend\nC()\n");
    checkRoundTrip("if true then A() else B() end\n");
}

TEST_CASE("round trip: jumps threaded through the jump behind a statement", "[script][decompile]")
{
    // The false jumps of an if that a while follows land on the condition
    // of the while; the jumps out of an inner if land where the outer one
    // continues.
    checkRoundTrip("if a then X() end\nwhile b do Y() end\n");
    checkRoundTrip("if a then\n    if b then X() else Y() end\nelse\n    Z()\nend\n");
    checkRoundTrip("while a do\n    if b then X() end\nend\nwhile c do Y() end\n");
    checkRoundTrip("for i = 1, 3 do\n    if i == 2 then X() end\n    if i == 3 then break end\nend\n");
    checkRoundTrip("if a then\n    if b then\n        X()\n    end\nelseif c then\n    Y()\nend\nif d then Z() end\n");
    // The jump out of a then part carries the line of the inner `end`.
    checkRoundTrip(
        "if a then\n    if b then\n        X()\n    elseif c then\n        Y()\n    end\nelse\n    Z()\nend\n");
}

TEST_CASE("round trip: loops", "[script][decompile]")
{
    checkRoundTrip("while a do\n  X()\nend\n", "while a do\n    X()\nend\n");
    checkRoundTrip("while a and b do X() end\nwhile true do Y() end\n");
    checkRoundTrip("repeat X() until a\nrepeat Y() until a == b\n");
    checkRoundTrip("for i = 1, 10 do X(i) end\nfor j = 10, 1, -1 do Y(j) end\nfor k = a, b, c do Z(k) end\n");
    checkRoundTrip("for i = 1, 3 do\n  for j = 1, 3 do\n    X(i, j)\n  end\nend\n");
    checkRoundTrip("while a do if b then break end X() end\n");
    checkRoundTrip("for i = 1, 3 do if i == 2 then break end end\n");
    checkRoundTrip("local n = 0\nwhile n < 3 do n = n + 1 end\n");
}

TEST_CASE("the decompiler refuses what the game never compiled", "[script][decompile]")
{
    script::Compiled closure = script::compile("f = function() end\n");
    REQUIRE(bool(closure));
    Result<script::LuaChunk> chunk = script::parseChunk(*closure);
    REQUIRE(chunk.ok());
    Result<std::string> text = script::decompile(*chunk);
    REQUIRE_FALSE(text.ok());
    CHECK(text.error().message.find("CLOSURE not used by the game") != std::string::npos);

    script::Compiled table = script::compile("t.x = 1\n");
    REQUIRE(bool(table));
    chunk = script::parseChunk(*table);
    REQUIRE(chunk.ok());
    text = script::decompile(*chunk);
    REQUIRE_FALSE(text.ok());
    CHECK(text.error().message.find("SETTABLE not used by the game") != std::string::npos);
}

TEST_CASE("round trip: every SlaveCamp script decompiles back to its byte code", "[script][decompile][game]")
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
    GameRoundTrip totals;
    for (const map::ScriptEntry& entry : loaded->scripts) {
        if (!entry.bytecode.empty()) {
            runGameRoundTrip(entry.bytecode, entry.name, totals);
        }
    }
    for (size_t i = 0; i < totals.mismatches.size() && i < 20; ++i) {
        FAIL_CHECK(totals.mismatches[i]);
    }
    CHECK(totals.chunks == 117);
    CHECK(totals.equal == 117);
    CHECK(totals.refused == 0);
}

TEST_CASE("round trip: every map script decompiles back to its byte code", "[script][decompile][game]")
{
    const std::vector<std::filesystem::path> maps = mapFiles();
    if (maps.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    GameRoundTrip totals;
    for (const std::filesystem::path& path : maps) {
        Result<map::Map> loaded = map::loadMap(path);
        REQUIRE(loaded.ok());
        for (const map::ScriptEntry& entry : loaded->scripts) {
            if (!entry.bytecode.empty()) {
                runGameRoundTrip(entry.bytecode, file::toUtf8(path.filename()) + " " + entry.name, totals);
            }
        }
    }
    // Two records cannot come back byte for byte: EVIL_MINIONS_05_B calls a
    // global whose byte code name had a letter zeroed by hand ("SetGlobalBoo"
    // and a NUL, size 14), which no source spells, so the decompiler refuses
    // it; one CALL of DEBUG carries a garbage line number.
    for (const std::string& mismatch : totals.mismatches) {
        const bool patched = mismatch.find("EVIL_MINIONS_05_B") != std::string::npos &&
                             mismatch.find("not an identifier") != std::string::npos;
        const bool garbageLine = mismatch.find("Citadel.omp DEBUG") != std::string::npos &&
                                 mismatch.find("line -2147483647") != std::string::npos;
        if (!patched && !garbageLine) {
            FAIL_CHECK(mismatch);
        }
    }
    CHECK(totals.mismatches.size() == 2);
    CHECK(totals.chunks == 4890);
    CHECK(totals.equal == 4888);
    CHECK(totals.refused == 0);
}

/// Every chunk the signature scan finds in the files of one kind, through
/// the round trip.
GameRoundTrip roundTripFiles(const std::vector<std::filesystem::path>& files)
{
    GameRoundTrip totals;
    for (const std::filesystem::path& path : files) {
        Result<Bytes> data = file::readAll(path);
        REQUIRE(data.ok());
        for (const Span& span : script::findChunks(*data)) {
            const ByteSpan chunk =
                ByteSpan(*data).subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size()));
            Result<script::LuaChunk> parsed = script::parseChunk(chunk);
            REQUIRE(parsed.ok());
            // A record may hold slack behind the chunk; only the chunk is compared.
            runGameRoundTrip(chunk.subspan(0, static_cast<size_t>(parsed->size)),
                             file::toUtf8(path.filename()) + "+" + std::to_string(span.offset), totals);
        }
    }
    return totals;
}

std::vector<std::filesystem::path> gameFiles(const std::vector<std::string>& extensions)
{
    std::vector<std::filesystem::path> out;
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        return out;
    }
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

void reportMismatches(const GameRoundTrip& totals, size_t limit = 30)
{
    for (size_t i = 0; i < totals.mismatches.size() && i < limit; ++i) {
        FAIL_CHECK(totals.mismatches[i]);
    }
}

TEST_CASE("round trip: every chunk of every map file decompiles back to its byte code", "[script][decompile][game]")
{
    const std::vector<std::filesystem::path> maps = gameFiles({"omp"});
    if (maps.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    GameRoundTrip totals = roundTripFiles(maps);
    // The same two records as above cannot come back: the hand patched
    // global name and the garbage line number.
    std::vector<std::string> unexplained;
    for (const std::string& mismatch : totals.mismatches) {
        if (mismatch.find("not an identifier") == std::string::npos &&
            mismatch.find("line -2147483647") == std::string::npos) {
            unexplained.push_back(mismatch);
        }
    }
    for (size_t i = 0; i < unexplained.size() && i < 30; ++i) {
        FAIL_CHECK(unexplained[i]);
    }
    CHECK(totals.chunks == 6196);
    CHECK(totals.equal == 6194);
    CHECK(totals.refused == 0);
}

TEST_CASE("round trip: every chunk of every pack decompiles back to its byte code", "[script][decompile][game]")
{
    const std::vector<std::filesystem::path> packs = gameFiles({"prp", "psp", "pvp", "debug-vpk"});
    if (packs.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    GameRoundTrip totals = roundTripFiles(packs);
    reportMismatches(totals);
    CHECK(totals.chunks == 1281);
    CHECK(totals.equal == 1281);
    CHECK(totals.refused == 0);
}

TEST_CASE("round trip: the quest file and the loose byte code files decompile back", "[script][decompile][game]")
{
    const std::vector<std::filesystem::path> files = gameFiles({"spf", "lua", "luac"});
    if (files.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    GameRoundTrip totals = roundTripFiles(files);
    reportMismatches(totals);
    CHECK(totals.chunks == 48);
    CHECK(totals.equal == 48);
    CHECK(totals.refused == 0);
}
