#pragma once

#include <th/core/types.hpp>
#include <th/script/lua50.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace th::script {

/// How the compiler reads numerals. The compiler of the game read fractional
/// numerals at float precision (0.2 is stored as 0.2f widened to a double)
/// and integral ones exactly; six chunks of the maps were built by a tool
/// that kept fractions as doubles.
enum class Numerals
{
    Game,
    Double,
};

/// The numerals the stored chunk was compiled with: Double when one of its
/// number constants is a fraction no float holds, Game otherwise. A chunk
/// compiled again this way from the text it came from is the stored chunk.
[[nodiscard]] Numerals numeralsOf(const LuaChunk& chunk);

/// Why a text does not compile: the line the compiler names (from 1; 0 when it
/// names none) and its message without the chunk name and the line in front.
struct CompileError
{
    int line = 0;
    std::string message;

    /// "line 3: '=' expected near 'x'", or the message alone without a line.
    [[nodiscard]] std::string text() const;
};

/// The byte code a text compiled to, or why it did not.
struct Compiled
{
    Bytes bytecode;
    std::optional<CompileError> error;

    [[nodiscard]] explicit operator bool() const { return !error.has_value(); }
    [[nodiscard]] const Bytes& operator*() const { return bytecode; }
    [[nodiscard]] const Bytes* operator->() const { return &bytecode; }
};

/// Compiles `source` (UTF-8) with Lua 5.0.3 and dumps the main function in the
/// layout of the game: little endian, 4 byte int, size_t and instruction, 8
/// byte number, the empty chunk name (a one byte string). The editor wrote its
/// scripts in Windows-1252, so the text goes back to that code page first, and
/// a character the code page lacks is an error on its line. Calls from several
/// threads take turns: the numerals are a setting of the compiler, not of a
/// call.
[[nodiscard]] Compiled compile(std::string_view source, Numerals numerals = Numerals::Game);

} // namespace th::script
