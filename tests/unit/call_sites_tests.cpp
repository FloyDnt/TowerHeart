// The calls a function makes, read off its byte code: functions assembled
// instruction by instruction pin the register rules, a chunk the compiler of
// the tests built pins them on code a compiler laid out, and the [game] case
// counts the calls of the scripts of a map of the installation.

#include "lua_oracle.hpp"

#include <th/map/map.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/lua50.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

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

script::LuaConstant str(const std::string& text)
{
    script::LuaConstant k;
    k.type = script::LuaType::String;
    k.string = text;
    return k;
}

script::LuaConstant num(f64 value)
{
    script::LuaConstant k;
    k.type = script::LuaType::Number;
    k.number = value;
    return k;
}

script::LuaFunction functionOf(std::vector<script::LuaConstant> constants, std::vector<u32> code)
{
    script::LuaFunction f;
    f.maxStack = 8;
    f.constants = std::move(constants);
    f.code = std::move(code);
    return f;
}

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("a call reads its arguments off the registers in front of it", "[script][calls]")
{
    using script::OpCode;
    // Move("WHO", "WHERE", 1.5, true, nil, ?): the sixth register was never written
    script::LuaFunction f =
        functionOf({str("Move"), str("WHO"), str("WHERE"), num(1.5)},
                   {iABx(OpCode::GetGlobal, 0, 0), iABx(OpCode::LoadK, 1, 1), iABx(OpCode::LoadK, 2, 2),
                    iABx(OpCode::LoadK, 3, 3), iABC(OpCode::LoadBool, 4, 1, 0), iABC(OpCode::LoadNil, 5, 5, 0),
                    iABC(OpCode::Call, 0, 7, 1), iABC(OpCode::Return, 0, 1, 0)});
    f.lineInfo = {3, 3, 3, 3, 3, 3, 3, 4};
    const std::vector<script::CallSite> sites = script::callSites(f);
    REQUIRE(sites.size() == 1);
    const script::CallSite& call = sites[0];
    CHECK(call.global());
    CHECK(call.function == "Move");
    CHECK(call.pc == 6);
    CHECK(call.line == 3);
    CHECK_FALSE(call.openEnded);
    CHECK_FALSE(call.tail);
    REQUIRE(call.arguments.size() == 6);
    CHECK(call.arguments[0].kind == script::ArgKind::String);
    CHECK(call.arguments[0].text == "WHO");
    CHECK(call.arguments[1].text == "WHERE");
    CHECK(call.arguments[2].kind == script::ArgKind::Number);
    CHECK(call.arguments[2].number == Approx(1.5));
    CHECK(call.arguments[3].kind == script::ArgKind::Boolean);
    CHECK(call.arguments[3].boolean);
    CHECK(call.arguments[4].kind == script::ArgKind::Nil);
    CHECK(call.arguments[5].kind == script::ArgKind::Dynamic);
    CHECK(call.arguments[5].origin == "REGISTER");
    CHECK(script::callText(call) == "Move(\"WHO\", \"WHERE\", 1.5, true, nil, ?)");
}

TEST_CASE("a result, a global value, a field and a joined value are dynamic", "[script][calls]")
{
    using script::OpCode;
    SECTION("the result of a call and the value of a global")
    {
        // local who = GetTargetAlias(); Move(who, Candidate, "WP")
        const script::LuaFunction f =
            functionOf({str("GetTargetAlias"), str("Move"), str("Candidate"), str("WP")},
                       {iABx(OpCode::GetGlobal, 0, 0), iABC(OpCode::Call, 0, 1, 2), iABx(OpCode::GetGlobal, 1, 1),
                        iABC(OpCode::Move, 2, 0, 0), iABx(OpCode::GetGlobal, 3, 2), iABx(OpCode::LoadK, 4, 3),
                        iABC(OpCode::Call, 1, 4, 1), iABC(OpCode::Return, 0, 1, 0)});
        const std::vector<script::CallSite> sites = script::callSites(f);
        REQUIRE(sites.size() == 2);
        CHECK(sites[0].function == "GetTargetAlias");
        CHECK(sites[0].arguments.empty());
        const script::CallSite& move = sites[1];
        REQUIRE(move.arguments.size() == 3);
        CHECK(move.arguments[0].kind == script::ArgKind::Dynamic);
        CHECK(move.arguments[0].origin == "CALL");
        CHECK(move.arguments[1].kind == script::ArgKind::Dynamic);
        CHECK(move.arguments[1].origin == "GETGLOBAL");
        CHECK(move.arguments[1].text == "Candidate");
        CHECK(move.arguments[2].text == "WP");
        CHECK(script::callText(move) == "Move(?, <Candidate>, \"WP\")");
    }
    SECTION("a callee that is a field or a method is no global")
    {
        // T.f(); obj:m("x")
        const script::LuaFunction f =
            functionOf({str("T"), str("f"), str("obj"), str("m"), str("x")},
                       {iABx(OpCode::GetGlobal, 0, 0), iABC(OpCode::GetTable, 0, 0, script::kMaxStack + 1),
                        iABC(OpCode::Call, 0, 1, 1), iABx(OpCode::GetGlobal, 0, 2),
                        iABC(OpCode::Self, 0, 0, script::kMaxStack + 3), iABx(OpCode::LoadK, 2, 4),
                        iABC(OpCode::Call, 0, 3, 1), iABC(OpCode::Return, 0, 1, 0)});
        const std::vector<script::CallSite> sites = script::callSites(f);
        REQUIRE(sites.size() == 2);
        CHECK_FALSE(sites[0].global());
        CHECK(sites[0].origin == "GETTABLE");
        CHECK(script::callText(sites[0]) == "<GETTABLE>()");
        CHECK_FALSE(sites[1].global());
        CHECK(sites[1].origin == "SELF");
        REQUIRE(sites[1].arguments.size() == 2);
        // the object itself travels as the first argument of a method call
        CHECK(sites[1].arguments[0].origin == "GETGLOBAL");
        CHECK(sites[1].arguments[0].text == "obj");
        CHECK(sites[1].arguments[1].text == "x");
    }
    SECTION("a register written on one branch is a join at the call")
    {
        // local a = "A"; if Flag then a = "B" end; F(a)
        const script::LuaFunction f =
            functionOf({str("A"), str("Flag"), str("B"), str("F")},
                       {iABx(OpCode::LoadK, 0, 0), iABx(OpCode::GetGlobal, 1, 1), iABC(OpCode::Test, 1, 1, 0),
                        iAsBx(OpCode::Jmp, 0, 1), iABx(OpCode::LoadK, 0, 2), iABx(OpCode::GetGlobal, 1, 3),
                        iABC(OpCode::Move, 2, 0, 0), iABC(OpCode::Call, 1, 2, 1), iABC(OpCode::Return, 0, 1, 0)});
        const std::vector<script::CallSite> sites = script::callSites(f);
        REQUIRE(sites.size() == 1);
        REQUIRE(sites[0].arguments.size() == 1);
        CHECK(sites[0].arguments[0].kind == script::ArgKind::Dynamic);
        CHECK(sites[0].arguments[0].origin == "JOIN");
    }
    SECTION("an open ended call names the registers it knows and says so")
    {
        // Print(GetAlias()) with the results of the inner call running to the top
        const script::LuaFunction f =
            functionOf({str("Print"), str("GetAlias")},
                       {iABx(OpCode::GetGlobal, 0, 0), iABx(OpCode::GetGlobal, 1, 1), iABC(OpCode::Call, 1, 1, 0),
                        iABC(OpCode::Call, 0, 0, 1), iABC(OpCode::Return, 0, 1, 0)});
        const std::vector<script::CallSite> sites = script::callSites(f);
        REQUIRE(sites.size() == 2);
        CHECK(sites[1].function == "Print");
        CHECK(sites[1].openEnded);
        REQUIRE(sites[1].arguments.size() == 1);
        CHECK(sites[1].arguments[0].origin == "CALL");
        CHECK(script::callText(sites[1]) == "Print(?, ...)");
    }
    SECTION("a tail call is a call")
    {
        const script::LuaFunction f =
            functionOf({str("F")},
                       {iABx(OpCode::GetGlobal, 0, 0), iABC(OpCode::TailCall, 0, 1, 0), iABC(OpCode::Return, 0, 0, 0)});
        const std::vector<script::CallSite> sites = script::callSites(f);
        REQUIRE(sites.size() == 1);
        CHECK(sites[0].tail);
        CHECK(sites[0].function == "F");
    }
}

TEST_CASE("the calls of a chunk the compiler built", "[script][calls]")
{
    const Result<Bytes> bytes = oracle::compileLua50("local who = GetTargetAlias()\n"
                                                     "MoveCharacterToTarget(who, \"C_TROLL_WAY\", 0, 0, 1)\n"
                                                     "SpawnCharacterSet(\"A_SPAWNER\", false)\n"
                                                     "SetOpenWayPointIndex(\"TO_1\", -1)\n"
                                                     "Print(\"done\")\n");
    REQUIRE(bytes.ok());
    const Result<script::LuaChunk> chunk = script::parseChunk(*bytes);
    REQUIRE(chunk.ok());
    const std::vector<script::CallSite> sites = script::callSites(*chunk);
    REQUIRE(sites.size() == 5);
    CHECK(sites[0].function == "GetTargetAlias");
    CHECK(sites[0].line == 1);
    CHECK(script::callText(sites[1]) == "MoveCharacterToTarget(?, \"C_TROLL_WAY\", 0, 0, 1)");
    CHECK(sites[1].arguments[0].origin == "CALL");
    CHECK(sites[1].line == 2);
    CHECK(script::callText(sites[2]) == "SpawnCharacterSet(\"A_SPAWNER\", false)");
    CHECK(script::callText(sites[3]) == "SetOpenWayPointIndex(\"TO_1\", -1)");
    CHECK(script::callText(sites[4]) == "Print(\"done\")");
    CHECK(sites[4].line == 5);
}

TEST_CASE("the calls of the scripts of a map of the game", "[script][calls][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    const Result<map::Map> loaded = map::loadMap(root / "Maps" / "domain_01" / "Sub 01 - Slave Camp" / "SlaveCamp.omp");
    REQUIRE(loaded.ok());
    std::map<std::string, size_t> perFunction;
    size_t sites = 0;
    size_t notGlobal = 0;
    size_t scripts = 0;
    for (const map::ScriptEntry& entry : loaded->scripts) {
        const Result<script::LuaChunk> chunk = script::parseChunk(entry.bytecode);
        REQUIRE(chunk.ok());
        ++scripts;
        for (const script::CallSite& site : script::callSites(*chunk)) {
            ++sites;
            if (site.global()) {
                ++perFunction[site.function];
            } else {
                ++notGlobal;
            }
        }
    }
    // the 117 scripts of the camp make 253 calls of 41 globals and one of
    // a table field
    CHECK(scripts == 117);
    CHECK(sites == 253);
    CHECK(perFunction.size() == 41);
    CHECK(notGlobal == 1);
    CHECK(perFunction["MoveGroupToTarget"] == 28);
    CHECK(perFunction["MoveCharacterToTarget"] == 9);
    CHECK(perFunction["SpawnCharacterSet"] == 3);
    CHECK(perFunction["TeleportCharacterToEntity"] == 2);
    CHECK(perFunction["SetOpenWayPointIndex"] == 1);
    CHECK(perFunction["PatrolCharacterToTarget"] == 1);
    CHECK(perFunction.count("CloneEntity") == 0);
}
