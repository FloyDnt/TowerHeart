#pragma once

#include <th/core/types.hpp>
#include <th/script/lua50.hpp>

#include <set>
#include <string>
#include <string_view>
#include <vector>

// The calls a function makes, read off its byte code: which global it calls
// and what each argument register holds at the call. A straight pass over the
// instructions is enough for the scripts of the game, which load their
// arguments with LOADK right in front of the CALL, or read a global the script
// set to a literal at its head (c = 1 ... SetState("BLOCK_025", c)); anything
// the pass cannot vouch for is reported as dynamic rather than guessed at.
namespace th::script {

/// What a register holds when a call reads it.
enum class ArgKind : u8
{
    String,  // a string constant (LOADK, or a folded global)
    Number,  // a number constant (LOADK, or a folded global)
    Boolean, // LOADBOOL
    Nil,     // LOADNIL, or a nil constant
    Dynamic  // anything else: a result, a field, an arithmetic value, an upvalue
};

struct CallArgument
{
    ArgKind kind = ArgKind::Dynamic;
    /// String: the constant. Dynamic: the name of the global the register was
    /// read from (GETGLOBAL), empty for every other origin.
    std::string text;
    f64 number = 0.0;     // Number
    bool boolean = false; // Boolean
    /// Dynamic: the opcode that last wrote the register, "GETGLOBAL", "CALL",
    /// "GETTABLE", "CONCAT"...; "JOIN" when the register was written before a
    /// jump target that lies between the write and the call, so another path
    /// may have left something else in it; "REGISTER" when nothing wrote it.
    /// A constant: empty when the function loaded it itself, kFoldedGlobal
    /// when it is the literal a global held (see `global`).
    std::string_view origin;
    /// A folded global: its name. The function read it after the only write
    /// of that global in the chunk, a SETGLOBAL of a literal, with no jump
    /// target between that write and the call.
    std::string global;
    /// Dynamic, origin CALL: the global the call that wrote the register
    /// called and its first argument where that is a string constant, so
    /// GetMetaInt and "Buy_Spire" for SetState("BLOCK_010",
    /// GetMetaInt("Buy_Spire")); empty for any other call.
    std::string call;
    std::string key;
    /// Dynamic, origin CALL: the instruction of that call.
    u32 callPc = 0;
};

/// The origin of a constant read through a global (CallArgument::global).
inline constexpr std::string_view kFoldedGlobal = "SETGLOBAL";

/// One CALL or TAILCALL instruction.
struct CallSite
{
    u32 pc = 0;   // index of the instruction in the code
    i32 line = 0; // source line of the line info, 0 when the chunk carries none
    /// The global the callee register was loaded from, "MoveCharacterToTarget";
    /// empty when the callee is not a global: a table field, a method, a local
    /// or a value joined from two branches. `origin` then says what wrote it.
    std::string function;
    std::string_view origin;
    /// R(A+1) .. R(A+B-1) in order. With B = 0 the arguments run to the top
    /// of the stack, which the pass cannot count: it reports the registers it
    /// knows above A and sets openEnded.
    std::vector<CallArgument> arguments;
    bool openEnded = false;
    bool tail = false; // TAILCALL rather than CALL

    [[nodiscard]] bool global() const { return !function.empty(); }
};

/// Every call of the function in code order, the calls of its nested
/// functions after it (the scripts of the game nest none). A global is
/// written once when one SETGLOBAL of the function and its nested ones names it.
/// The MOVE or GETUPVAL behind a CLOSURE, one per upvalue of the function it
/// makes, names that upvalue and never runs: no register takes it.
[[nodiscard]] std::vector<CallSite> callSites(const LuaFunction& function);
[[nodiscard]] std::vector<CallSite> callSites(const LuaChunk& chunk);

/// One conditional test of a function: EQ, LT or LE with the two operands RK
/// reads (`expect` its A), or TEST with the register it tests in `left`
/// (`expect` its C). The instruction after it is the jump the test skips
/// when it does not hold.
struct Branch
{
    u32 pc = 0;
    OpCode op = OpCode::Test;
    u16 expect = 0;
    CallArgument left;
    CallArgument right;
};

/// The calls and the tests of one function, in code order: what the paths
/// through it are decided by (reach.hpp). The calls of its nested functions
/// are not among them, and a global counts as written once over the function
/// and its nested ones, as callSites counts it.
struct CallFlow
{
    std::vector<CallSite> calls;
    std::vector<Branch> branches;
};

[[nodiscard]] CallFlow callFlow(const LuaFunction& function);

/// The globals a function and its nested ones write (SETGLOBAL) with anything
/// but a function they make there (CLOSURE): `Alias = SetMetaInt`, a value
/// joined from two paths, a literal. A call of one of them by its name may
/// call anything. A write through the table of globals (_G, setfenv) is no
/// SETGLOBAL and is not among them.
[[nodiscard]] std::set<std::string> rewrittenGlobals(const LuaFunction& function);

/// Every global a function and its nested ones write (SETGLOBAL), whatever the
/// value: `function GetMetaInt(n) return 5 end` names one. A call by such a
/// name calls what the chunk gave it, not the function of the engine.
[[nodiscard]] std::set<std::string> writtenGlobals(const LuaFunction& function);

/// Where a function and its nested ones read the global `name` as a value
/// rather than to call it there: a GETGLOBAL whose register no call by that
/// name takes as its function (`Alias = SetState`, `local S = SetState`,
/// `pcall(SetState, ...)`, a table or a return of it). The source lines, in
/// code order, the main function first; 0 where the chunk keeps none.
[[nodiscard]] std::vector<i32> globalValueReads(const LuaFunction& function, std::string_view name);

/// The argument as source text: "C_GATE", 0.5, true, nil, <Candidate> for a
/// global read, ? for anything else dynamic.
[[nodiscard]] std::string argumentText(const CallArgument& argument);

/// The call as one line of source: MoveCharacterToTarget("C_TROLL", "C_TROLL_WAY", 0, 0, 1);
/// a call that is not a global is written as <field>(...) by its origin, and
/// an open ended one ends in "...".
[[nodiscard]] std::string callText(const CallSite& call);

} // namespace th::script
