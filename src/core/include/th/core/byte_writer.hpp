#pragma once

#include <th/core/types.hpp>

#include <algorithm>
#include <cstring>
#include <string_view>
#include <vector>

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

/// Builds a synthetic container list for tests: a type byte, then id/offset
/// pairs, offsets counted from the end of the header. Entries are emitted in
/// the order they were added, which is also their offset order. Picks the
/// small header (byte id/offset pairs) when it fits and every id is <= 255,
/// otherwise the big header (i32 count of i32 id/offset pairs).
class ListBuilder
{
public:
    ListBuilder& add(u32 id, ByteSpan bytes)
    {
        m_entries.push_back({id, Bytes(bytes.begin(), bytes.end())});
        return *this;
    }

    /// Entry holding the game's `int32 length` string layout.
    ListBuilder& add(u32 id, std::string_view text)
    {
        ByteWriter w;
        w.lengthString(text);
        return add(id, w.buffer());
    }

    ListBuilder& addList(u32 id, const ListBuilder& nested) { return add(id, nested.build()); }

    [[nodiscard]] Bytes build() const
    {
        std::vector<u64> offsets(m_entries.size());
        u64 running = 0;
        for (size_t i = 0; i < m_entries.size(); ++i) {
            offsets[i] = running;
            running += m_entries[i].bytes.size();
        }
        const bool small = m_entries.size() < 128 && (offsets.empty() || offsets.back() <= 0xff) &&
                           std::all_of(m_entries.begin(), m_entries.end(), [](const Item& e) { return e.id <= 0xff; });

        ByteWriter w;
        if (small) {
            w.u8v(static_cast<u8>(m_entries.size()));
            for (size_t i = 0; i < m_entries.size(); ++i) {
                w.u8v(static_cast<u8>(m_entries[i].id));
                w.u8v(static_cast<u8>(offsets[i]));
            }
        } else {
            w.u8v(128); // no byte-sized pairs, all entries follow as int32 pairs
            w.i32v(static_cast<i32>(m_entries.size()));
            for (size_t i = 0; i < m_entries.size(); ++i) {
                w.i32v(static_cast<i32>(m_entries[i].id));
                w.i32v(static_cast<i32>(offsets[i]));
            }
        }
        for (const Item& e : m_entries) {
            w.bytes(e.bytes);
        }
        return w.take();
    }

private:
    struct Item
    {
        u32 id;
        Bytes bytes;
    };

    std::vector<Item> m_entries;
};

} // namespace th
