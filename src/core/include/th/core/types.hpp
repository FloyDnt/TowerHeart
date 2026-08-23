#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace th {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i8 = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using f32 = float;
using f64 = double;

using Bytes = std::vector<u8>;
using ByteSpan = std::span<const u8>;

/// Byte range inside a file or buffer: [offset, end).
struct Span
{
    u64 offset = 0;
    u64 end = 0;

    [[nodiscard]] u64 size() const { return end > offset ? end - offset : 0; }
    [[nodiscard]] bool empty() const { return end <= offset; }
    [[nodiscard]] bool contains(u64 pos) const { return pos >= offset && pos < end; }
};

struct Vec2
{
    f32 x = 0, y = 0;
};

struct Vec3
{
    f32 x = 0, y = 0, z = 0;
};

struct Vec4
{
    f32 x = 0, y = 0, z = 0, w = 0;
};

/// Quaternion stored the way the game stores it: (x, y, z, w).
struct Quat
{
    f32 x = 0, y = 0, z = 0, w = 1;
};

/// Row-major 4x4 matrix with the translation in the last row (row-vector convention).
struct Mat4
{
    f32 m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    [[nodiscard]] f32& at(int row, int col) { return m[row * 4 + col]; }
    [[nodiscard]] f32 at(int row, int col) const { return m[row * 4 + col]; }
};

} // namespace th
