#pragma once

#include <th/core/types.hpp>
#include <th/script/lua50.hpp>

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
[[nodiscard]] std::vector<CallSite> callSites(const LuaFunction& function);
[[nodiscard]] std::vector<CallSite> callSites(const LuaChunk& chunk);

/// The argument as source text: "C_GATE", 0.5, true, nil, <Candidate> for a
/// global read, ? for anything else dynamic.
[[nodiscard]] std::string argumentText(const CallArgument& argument);

/// The call as one line of source: MoveCharacterToTarget("C_TROLL", "C_TROLL_WAY", 0, 0, 1);
/// a call that is not a global is written as <field>(...) by its origin, and
/// an open ended one ends in "...".
[[nodiscard]] std::string callText(const CallSite& call);

} // namespace th::script
