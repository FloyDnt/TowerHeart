#pragma once

// What the edit tests build their files from: lists laid out by the rule of
// the game's writer, the strings and records inside them, a pack around a top
// list, and the session and the installation a case edits.

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit_session.hpp>
#include <th/map/map.hpp>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::test {

/// A list laid out by the rule of the game's writer: a byte pair for every
/// entry whose id is below 128 and whose offset is below 256, an i32 pair for
/// the rest, and the big header exactly when one entry needs an i32 pair. The
/// ListBuilder of the other tests puts every entry of a big list in the i32
/// pairs, which no file of the game does.
class RuleList
{
public:
    RuleList& add(u32 id, ByteSpan bytes)
    {
        m_entries.push_back({id, Bytes(bytes.begin(), bytes.end())});
        return *this;
    }
    RuleList& add(u32 id, const Bytes& bytes) { return add(id, ByteSpan(bytes)); }
    RuleList& addList(u32 id, const RuleList& nested) { return add(id, nested.build()); }

    [[nodiscard]] Bytes build() const
    {
        std::vector<std::pair<u32, u64>> narrow;
        std::vector<std::pair<u32, u64>> wide;
        u64 offset = 0;
        for (const Item& e : m_entries) {
            (e.id < 128 && offset < 256 ? narrow : wide).emplace_back(e.id, offset);
            offset += e.bytes.size();
        }
        REQUIRE(narrow.size() <= 127);
        ByteWriter w;
        if (wide.empty()) {
            w.u8v(static_cast<u8>(narrow.size()));
        } else {
            w.u8v(static_cast<u8>(128 + narrow.size()));
            w.i32v(static_cast<i32>(wide.size()));
        }
        for (const auto& [id, at] : narrow) {
            w.u8v(static_cast<u8>(id));
            w.u8v(static_cast<u8>(at));
        }
        for (const auto& [id, at] : wide) {
            w.i32v(static_cast<i32>(id));
            w.i32v(static_cast<i32>(at));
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

/// A string the way most of the game's strings are stored: the i32 length
/// counts the NUL that closes the text.
inline Bytes nulString(std::string_view text)
{
    ByteWriter w;
    w.i32v(static_cast<i32>(text.size() + 1));
    w.bytes(text.data(), text.size());
    w.u8v(0);
    return w.take();
}

inline Bytes f32Of(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

inline Bytes recordOf(const std::array<u8, 4>& flag, const RuleList& fields)
{
    Bytes out(flag.begin(), flag.end());
    const Bytes list = fields.build();
    out.insert(out.end(), list.begin(), list.end());
    return out;
}

/// The tail every pack of the game ends with.
inline const Bytes kTail = {0xEF, 0xBE, 0xAD, 0xDE, 0xAF, 0xDE, 0xED, 0xFE, 0x44, 0x33, 0x22, 0x11, 0x0C, 0x01, 0, 0};

/// A pack the way the game writes one: the header with the payload size of
/// its top list, the top list, the tail.
inline Bytes packBytes(const RuleList& top, std::string_view title)
{
    const Bytes list = top.build();
    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(1);
    w.u32v(static_cast<u32>(list.size()));
    w.fixedString(title, container::PackHeader::kTitleSize);
    w.bytes(list);
    w.bytes(kTail);
    return w.take();
}

/// A session over `data`, the file at `relative` below the game root.
inline lab::EditSession sessionOf(const Bytes& data, const char* relative)
{
    Result<lab::EditSession> session = lab::EditSession::open(data, file::fromUtf8(relative));
    INFO((session ? std::string() : session.error().message));
    REQUIRE(session);
    return std::move(*session);
}

/// The request applied to the session, which has to take it.
inline lab::SessionEdit applied(lab::EditSession& session, const lab::EditRequest& request)
{
    Result<lab::SessionEdit> edit = session.apply(request);
    INFO((edit ? std::string() : edit.error().message));
    REQUIRE(edit);
    return std::move(*edit);
}

/// The entity of the map with that id, or null.
inline const map::Entity* entityOf(const map::Map& map, u32 id)
{
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id == id) {
                return &entity;
            }
        }
    }
    return nullptr;
}

/// The ids of the fields of an entity record in stored order.
inline std::vector<u32> fieldIds(ByteSpan file, Span span)
{
    std::vector<u32> out;
    const std::optional<container::Record> record = container::parseRecord(file, span);
    REQUIRE(record);
    for (const container::Entry& e : record->list.entries) {
        out.push_back(e.id);
    }
    return out;
}

/// `data` written to `relative` below `root`, an installation of one file.
inline std::filesystem::path gameWith(const std::filesystem::path& root, const char* relative, const Bytes& data)
{
    const std::filesystem::path path = root / file::fromUtf8(relative);
    std::filesystem::create_directories(path.parent_path());
    REQUIRE(file::writeAll(path, data));
    return root;
}

} // namespace th::test
