#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <string>
#include <vector>

// The game scripts in Lua 5.0 byte code ("\x1bLua" + version 0x50). Packs
// and maps keep the compiled chunks, maps sometimes keep the source too.
namespace th::script {

inline constexpr u8 kLuaVersion50 = 0x50;

struct LuaHeader
{
    u8 version = 0;    // 0x50
    u8 endianness = 1; // 1 = little endian
    u8 sizeOfInt = 4;
    u8 sizeOfSizeT = 4;
    u8 sizeOfInstruction = 4;
    u8 sizeOfNumber = 8;
    std::string sourceName;
};

struct LuaFunction
{
    std::string source;
    u32 lineDefined = 0;
    u8 numParams = 0;
    bool isVararg = false;
    u8 maxStack = 0;
    std::vector<u32> code;
    std::vector<std::string> constants; // rendered for listings
    std::vector<LuaFunction> children;
    std::vector<std::string> locals;
    std::vector<std::string> upvalues;
};

struct LuaChunk
{
    LuaHeader header;
    LuaFunction main;
};

/// Finds Lua byte code blobs inside an arbitrary buffer (records keep them
/// raw). Returns the spans of every "\x1bLua" chunk found.
[[nodiscard]] std::vector<Span> findChunks(ByteSpan data);

[[nodiscard]] Result<LuaChunk> parseChunk(ByteSpan data);

/// Human readable listing in the spirit of `luac -l`.
[[nodiscard]] std::string disassemble(const LuaChunk& chunk);

} // namespace th::script
