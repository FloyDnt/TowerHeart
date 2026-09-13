#pragma once

#include <th/core/types.hpp>

#include <string>
#include <vector>

namespace th::lab {

/// A way of reading the bytes under a cursor. The shapes are the ones the
/// files use: little endian numbers, an int32 length in front of the
/// characters of a string, four floats for a rotation, four bytes for a
/// colour.
enum class ValueKind
{
    I8,
    U8,
    I16,
    U16,
    I32,
    U32,
    F32,
    F64,
    String,
    Quaternion,
    Color
};

[[nodiscard]] const char* valueKindName(ValueKind kind);

/// The cap on the characters a string reading takes in, and on the ones it
/// shows. A name in these files is a word, not a page.
inline constexpr u64 kMaxStringLength = 4096;
inline constexpr size_t kShownStringLength = 64;

struct Reading
{
    ValueKind kind = ValueKind::I8;
    u64 size = 0;     // bytes the reading covers
    std::string text; // the value spelled out
    /// Whether the bytes look like a value of that shape at all: a finite
    /// float of a workable magnitude, a counted string of printable
    /// characters, a rotation of unit length. A fixed width integer and a
    /// colour leave nothing to judge, so those are always plausible.
    bool plausible = true;
};

/// Every reading of one offset, shortest first.
struct CursorValues
{
    u64 offset = 0;    // absolute offset the readings start at
    u64 available = 0; // bytes from there to the end of the buffer
    std::vector<Reading> readings;

    [[nodiscard]] const Reading* of(ValueKind kind) const;
};

/// Reads the bytes at `offset` every way the list above spells. A reading
/// that does not fit in what is left of the buffer is left out; so is a
/// string whose declared length runs past the end or past kMaxStringLength.
[[nodiscard]] CursorValues interpretAt(ByteSpan bytes, u64 offset);

} // namespace th::lab
