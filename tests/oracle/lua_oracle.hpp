#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <string_view>

// The compiler the tests hold the byte code against: Lua 5.0.3 itself, built
// from its own sources, writing chunks the way the game stores them.
namespace th::oracle {

/// How the compiler reads numerals. The compiler of the game read fractional
/// numerals at float precision (0.2 is stored as 0.2f widened to a double)
/// and integral ones exactly; six chunks of the maps were built by a tool
/// that kept fractions as doubles, which is what the plain setting is for.
enum class Numerals
{
    Game,
    Double,
};

/// Compiles `source` and dumps the main function in the layout of the game:
/// little endian, 4 byte int, size_t and instruction, 8 byte number. The dump
/// of Lua itself writes the host size_t, which is 8 bytes on x64, so the dump
/// is done here. `chunkName` becomes the source name of the chunk and shows
/// up in error messages; the game compiled its scripts under the empty name,
/// which is stored as a one byte string, so that is the default.
[[nodiscard]] Result<Bytes> compileLua50(std::string_view source, std::string_view chunkName = "",
                                         Numerals numerals = Numerals::Game);

} // namespace th::oracle
