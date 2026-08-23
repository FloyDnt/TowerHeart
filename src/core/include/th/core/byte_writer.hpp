#pragma once

#include <th/core/types.hpp>

#include <cstring>
#include <string_view>

namespace th {

/// Little-endian writer into a growing byte vector. Used by exporters and by
/// the tests that build synthetic files.
class ByteWriter
{
public:
    [[nodiscard]] const Bytes& buffer() const { return m_buffer; }
    [[nodiscard]] Bytes take() { return std::move(m_buffer); }
    [[nodiscard]] u64 size() const { return m_buffer.size(); }

    void u8v(u8 v) { writeRaw(v); }
    void u16v(u16 v) { writeRaw(v); }
    void u32v(u32 v) { writeRaw(v); }
    void u64v(u64 v) { writeRaw(v); }
    void i8v(i8 v) { writeRaw(v); }
    void i16v(i16 v) { writeRaw(v); }
    void i32v(i32 v) { writeRaw(v); }
    void f32v(f32 v) { writeRaw(v); }
    void f64v(f64 v) { writeRaw(v); }

    void bytes(ByteSpan data) { m_buffer.insert(m_buffer.end(), data.begin(), data.end()); }
    void bytes(const void* data, size_t count)
    {
        const u8* p = static_cast<const u8*>(data);
        m_buffer.insert(m_buffer.end(), p, p + count);
    }

    void fixedString(std::string_view text, size_t length)
    {
        size_t n = text.size() < length ? text.size() : length;
        bytes(text.data(), n);
        m_buffer.insert(m_buffer.end(), length - n, u8{0});
    }

    void lengthString(std::string_view text)
    {
        i32v(static_cast<i32>(text.size()));
        bytes(text.data(), text.size());
    }

    /// Overwrite an earlier written 32-bit value (used for back-patching sizes).
    void patchU32(u64 position, u32 v) { std::memcpy(m_buffer.data() + position, &v, sizeof(v)); }

private:
    template <typename T>
    void writeRaw(T v)
    {
        const size_t at = m_buffer.size();
        m_buffer.resize(at + sizeof(T));
        std::memcpy(m_buffer.data() + at, &v, sizeof(T));
    }

    Bytes m_buffer;
};

} // namespace th
