#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <string>
#include <string_view>
#include <vector>

// The game scripts in Lua 5.0 byte code ("\x1bLua" + version 0x50). Packs and
// maps keep the compiled chunks; a map keeps the source beside them.
namespace th::script {

inline constexpr u8 kLuaVersion50 = 0x50;

/// The number Lua 5.0 writes after the header to prove the number format.
inline constexpr f64 kLuaTestNumber = 3.14159265358979323846e7;

/// The twelve bytes in front of every chunk plus the test number. Every chunk
/// of the game carries the same values, which are the defaults here.
struct LuaHeader
{
    u8 version = kLuaVersion50;
    u8 endianness = 1; // 1 = little
    u8 sizeOfInt = 4;
    u8 sizeOfSizeT = 4;
    u8 sizeOfInstruction = 4;
    u8 sizeOp = 6; // instruction field widths, in bits
    u8 sizeA = 8;
    u8 sizeB = 9;
    u8 sizeC = 9;
    u8 sizeOfNumber = 8;
    f64 testNumber = kLuaTestNumber;
};

/// Type tags of a constant: the type numbers of Lua 5.0. Booleans and nil are
/// loaded by their own opcodes, so only numbers and strings are expected.
enum class LuaType : u8
{
    Nil = 0,
    Boolean = 1,
    Number = 3,
    String = 4,
};

struct LuaConstant
{
    LuaType type = LuaType::Nil;
    bool boolean = false;
    f64 number = 0.0;
    std::string string;
};

/// A local variable and the instruction range it is alive over.
struct LuaLocal
{
    std::string name;
    i32 startPc = 0;
    i32 endPc = 0;
};

struct LuaFunction
{
    /// Chunk name. A nested function stores nothing when it shares the name of
    /// its parent, in which case the parent's name is copied in here.
    std::string source;
    i32 lineDefined = 0;
    u8 numUpvalues = 0;
    u8 numParams = 0;
    bool isVararg = false;
    u8 maxStack = 0;
    std::vector<i32> lineInfo; // one source line per instruction
    std::vector<LuaLocal> locals;
    std::vector<std::string> upvalues;
    std::vector<LuaConstant> constants;
    std::vector<LuaFunction> children;
    std::vector<u32> code; // raw instructions, split by decodeInstruction()

    /// Functions in this sub tree, this one included.
    [[nodiscard]] u64 functionCount() const;
    /// Nesting levels below this function; a leaf is 0.
    [[nodiscard]] u64 depth() const;
};

struct LuaChunk
{
    LuaHeader header;
    LuaFunction main;
    /// Bytes the chunk takes; a record may hold slack behind it.
    u64 size = 0;
};

/// The opcodes of Lua 5.0 in their own numbering. Lua 5.1 renumbered the table
/// and added opcodes, so its numbers do not fit this byte code.
enum class OpCode : u8
{
    Move = 0,
    LoadK,
    LoadBool,
    LoadNil,
    GetUpval,
    GetGlobal,
    GetTable,
    SetGlobal,
    SetUpval,
    SetTable,
    NewTable,
    Self,
    Add,
    Sub,
    Mul,
    Div,
    Pow,
    Unm,
    Not,
    Concat,
    Jmp,
    Eq,
    Lt,
    Le,
    Test,
    Call,
    TailCall,
    Return,
    ForLoop,
    TForLoop,
    TForPrep,
    SetList,
    SetListO,
    Close,
    Closure,
};

/// Opcodes Lua 5.0 has, OP_MOVE .. OP_CLOSURE.
inline constexpr u8 kOpCodeCount = 35;

/// Which operands an instruction carries.
enum class OpMode : u8
{
    ABC,
    ABx,
    AsBx,
};

/// An RK operand below this is a register, from it on it indexes the
/// constants: Lua 5.0 splits at MAXSTACK, 250 (5.1 moved the split to 256).
inline constexpr u16 kMaxStack = 250;

/// Bias of the signed sBx field: (2^18 - 1) / 2.
inline constexpr i32 kMaxArgSBx = 131071;

/// One instruction word split into fields. Lua 5.0 packs them from the low bit
/// up as OP (6 bits), C (9), B (9), A (8); Bx is C and B read as one number.
struct Instruction
{
    u8 opcode = 0;
    u8 a = 0;
    u16 b = 0;
    u16 c = 0;
    u32 bx = 0;
    i32 sbx = 0;

    /// False when the six opcode bits name no opcode of Lua 5.0.
    [[nodiscard]] bool known() const { return opcode < kOpCodeCount; }
    [[nodiscard]] OpCode op() const { return static_cast<OpCode>(opcode); }
};

[[nodiscard]] Instruction decodeInstruction(u32 word);

/// The instructions behind `in` that belong to it: for a CLOSURE one MOVE or
/// GETUPVAL per upvalue of the function it makes, which name that upvalue and
/// are stepped over when the CLOSURE runs; 0 for every other instruction.
[[nodiscard]] u32 closureUpvalues(const LuaFunction& function, const Instruction& in);

/// "GETGLOBAL"; "UNKNOWN" when the opcode is none of Lua 5.0.
[[nodiscard]] std::string_view opCodeName(u8 opcode);
[[nodiscard]] OpMode opCodeMode(u8 opcode);

/// Finds Lua byte code blobs inside an arbitrary buffer (records keep them
/// raw). Returns the spans of every "\x1bLua" chunk found.
[[nodiscard]] std::vector<Span> findChunks(ByteSpan data);

/// Reads the header and the whole function tree. Only the layout the game
/// uses is accepted: little endian, 4 byte int / size_t / instruction, 8 byte
/// number, 6/8/9/9 bit instruction fields.
[[nodiscard]] Result<LuaChunk> parseChunk(ByteSpan data);

/// Human readable listing in the spirit of `luac -l`: one block per function
/// with its header, its instructions and its constants. Instructions,
/// constants and locals are numbered from zero, so the numbers in a line are
/// the operands themselves.
[[nodiscard]] std::string disassemble(const LuaChunk& chunk);
[[nodiscard]] std::string disassemble(const LuaFunction& function);

/// The source the byte code came from, rebuilt so that the compiler of the
/// game gives the same bytes back: every statement sits on the line the line
/// info records, and the constants are met in the order of the constant
/// table. Opcodes the scripts of the game never use are refused with an
/// error rather than guessed at.
[[nodiscard]] Result<std::string> decompile(const LuaChunk& chunk);
[[nodiscard]] Result<std::string> decompile(const LuaFunction& function);

/// A number constant as source text: an integer as it is, anything else with
/// the fewest digits that read back as the same value (a value that came from
/// a float only has to read back as that float). This is what the decompiler
/// writes and what a call listing shows.
[[nodiscard]] std::string sourceNumberText(f64 value);

} // namespace th::script
