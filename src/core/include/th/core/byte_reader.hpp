#pragma once

#include <th/core/types.hpp>

#include <cstring>
#include <stdexcept>
#include <string>

namespace th {

/// Thrown by ByteReader when a read would leave the buffer. Parsers let it
/// propagate to their public entry point, which converts it into an Error.
class ReadError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

/// Bounds checked little-endian reader over a byte span. The span is not
/// owned; keep the underlying buffer alive while reading.
class ByteReader
{
public:
    ByteReader() = default;
    explicit ByteReader(ByteSpan data, u64 position = 0) : m_data(data), m_pos(position) {}

    [[nodiscard]] ByteSpan data() const { return m_data; }
    [[nodiscard]] u64 tell() const { return m_pos; }
    [[nodiscard]] u64 size() const { return m_data.size(); }
    [[nodiscard]] u64 remaining() const { return m_pos < size() ? size() - m_pos : 0; }
    [[nodiscard]] bool eof() const { return m_pos >= size(); }

    void seek(u64 position)
    {
        if (position > size()) {
            throw ReadError("seek past the end of the buffer");
        }
        m_pos = position;
    }

    void skip(u64 count) { seek(m_pos + count); }

    u8 u8v() { return readRaw<u8>(); }
    u16 u16v() { return readRaw<u16>(); }
    u32 u32v() { return readRaw<u32>(); }
    u64 u64v() { return readRaw<u64>(); }
    i8 i8v() { return readRaw<i8>(); }
    i16 i16v() { return readRaw<i16>(); }
    i32 i32v() { return readRaw<i32>(); }
    f32 f32v() { return readRaw<f32>(); }
    f64 f64v() { return readRaw<f64>(); }

    Vec2 vec2() { return {f32v(), f32v()}; }
    Vec3 vec3()
    {
        Vec3 v;
        v.x = f32v();
        v.y = f32v();
        v.z = f32v();
        return v;
    }
    Vec4 vec4()
    {
        Vec4 v;
        v.x = f32v();
        v.y = f32v();
        v.z = f32v();
        v.w = f32v();
        return v;
    }
    Quat quat()
    {
        Quat q;
        q.x = f32v();
        q.y = f32v();
        q.z = f32v();
        q.w = f32v();
        return q;
    }
    Mat4 mat4()
    {
        Mat4 m;
        for (float& value : m.m) {
            value = f32v();
        }
        return m;
    }

    /// Returns a view of `count` bytes and advances.
    ByteSpan bytes(u64 count)
    {
        require(count);
        ByteSpan out = m_data.subspan(static_cast<size_t>(m_pos), static_cast<size_t>(count));
        m_pos += count;
        return out;
    }

    /// Fixed size field: stops at the first NUL.
    std::string fixedString(u64 length)
    {
        ByteSpan raw = bytes(length);
        size_t n = 0;
        while (n < raw.size() && raw[n] != 0) {
            ++n;
        }
        return std::string(reinterpret_cast<const char*>(raw.data()), n);
    }

    /// `int32 length` followed by that many bytes (the common string layout of the game files).
    std::string lengthString()
    {
        const i32 length = i32v();
        if (length < 0) {
            throw ReadError("negative string length");
        }
        ByteSpan raw = bytes(static_cast<u64>(length));
        size_t n = raw.size();
        while (n > 0 && raw[n - 1] == 0) {
            --n;
        }
        return std::string(reinterpret_cast<const char*>(raw.data()), n);
    }

    /// Peek helpers used by format detection.
    [[nodiscard]] u8 peekU8(u64 offset = 0) const
    {
        if (m_pos + offset >= size()) {
            throw ReadError("peek past the end of the buffer");
        }
        return m_data[static_cast<size_t>(m_pos + offset)];
    }

    /// Reads a scalar at `offset` from the current position without advancing.
    template <typename T>
    [[nodiscard]] T peek(u64 offset = 0) const
    {
        requireAt(offset, sizeof(T));
        T value;
        std::memcpy(&value, m_data.data() + m_pos + offset, sizeof(T));
        return value;
    }

    [[nodiscard]] u32 peekU32(u64 offset = 0) const { return peek<u32>(offset); }

    /// Reads `count` consecutive values of `T` and advances past them. `T`
    /// must be a POD whose in-memory layout matches the file layout
    /// (u8/u16/u32/i32/f32, Vec3, Quat).
    template <typename T>
    [[nodiscard]] std::vector<T> readArray(u64 count)
    {
        // checked before the reservation, so a count taken from broken data
        // fails here instead of asking for that much memory
        if (count > remaining() / sizeof(T)) {
            throw ReadError("array of " + std::to_string(count) + " values of " + std::to_string(sizeof(T)) +
                            " bytes at " + std::to_string(m_pos) + " leaves the buffer of " + std::to_string(size()) +
                            " bytes");
        }
        std::vector<T> out;
        out.reserve(static_cast<size_t>(count));
        for (u64 i = 0; i < count; ++i) {
            out.push_back(readRaw<T>());
        }
        return out;
    }

    /// Reader over `span` of the same underlying buffer, positioned at its start.
    [[nodiscard]] ByteReader subReader(Span span) const
    {
        if (span.offset > span.end || span.end > size()) {
            throw ReadError("sub-reader span outside the buffer");
        }
        return ByteReader(m_data.subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size())));
    }

private:
    template <typename T>
    [[nodiscard]] T readRaw()
    {
        require(sizeof(T));
        T value;
        std::memcpy(&value, m_data.data() + m_pos, sizeof(T));
        m_pos += sizeof(T);
        return value;
    }

    void require(u64 count) const
    {
        if (count > remaining()) {
            throw ReadError("read of " + std::to_string(count) + " bytes at " + std::to_string(m_pos) +
                            " leaves the buffer of " + std::to_string(size()) + " bytes");
        }
    }

    void requireAt(u64 offset, u64 count) const
    {
        if (offset > remaining() || count > remaining() - offset) {
            throw ReadError("peek of " + std::to_string(count) + " bytes at " + std::to_string(m_pos + offset) +
                            " leaves the buffer of " + std::to_string(size()) + " bytes");
        }
    }

    ByteSpan m_data;
    u64 m_pos = 0;
};

} // namespace th
