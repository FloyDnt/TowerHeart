#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <string>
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
    std::vector<u32> code; // raw instructions; the opcodes are decoded in Phase 9.2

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

/// Finds Lua byte code blobs inside an arbitrary buffer (records keep them
/// raw). Returns the spans of every "\x1bLua" chunk found.
[[nodiscard]] std::vector<Span> findChunks(ByteSpan data);

/// Reads the header and the whole function tree. Only the layout the game
/// uses is accepted: little endian, 4 byte int / size_t / instruction, 8 byte
/// number, 6/8/9/9 bit instruction fields.
[[nodiscard]] Result<LuaChunk> parseChunk(ByteSpan data);

/// Human readable listing in the spirit of `luac -l`.
[[nodiscard]] std::string disassemble(const LuaChunk& chunk);

} // namespace th::script
