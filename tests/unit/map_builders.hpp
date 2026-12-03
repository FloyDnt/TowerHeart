#pragma once

// Map files built by hand: records, the wrapped record lists of the main
// list, entities, point lights, groups and the file around a main list.

#include <th/core/byte_writer.hpp>
#include <th/core/strings.hpp>
#include <th/core/types.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace th::test::maps {

inline Bytes u32Bytes(u32 value)
{
    ByteWriter w;
    w.u32v(value);
    return w.take();
}

inline Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

inline Bytes vec3Bytes(f32 x, f32 y, f32 z)
{
    ByteWriter w;
    w.f32v(x);
    w.f32v(y);
    w.f32v(z);
    return w.take();
}

/// A record: four class bytes and a list.
inline Bytes record(u8 a, u8 b, const ListBuilder& fields)
{
    ByteWriter w;
    w.u8v(a);
    w.u8v(b);
    w.u8v(70);
    w.u8v(0);
    w.bytes(fields.build());
    return w.take();
}

/// The `list { 1 -> list of records }` wrapper every block of the main list
/// puts around its records.
inline Bytes wrapped(const std::vector<Bytes>& records)
{
    ListBuilder inner;
    for (u32 i = 0; i < records.size(); ++i) {
        inner.add(i, records[i]);
    }
    return ListBuilder().add(1, inner.build()).build();
}

/// A reference field: `list { 10 -> id }`.
inline Bytes ref(u32 id)
{
    return ListBuilder().add(10, u32Bytes(id)).build();
}

/// A map file with the blocks the caller fills in. The header sits at the
/// fixed offset the format puts it at and the main list follows it, which is
/// where parseMap() picks it up.
inline Bytes mapFileOf(const ListBuilder& main)
{
    ByteWriter w;
    w.bytes(ByteSpan(reinterpret_cast<const u8*>("OMP\0"), 4));
    w.i32v(0x24);
    w.i32v(0);
    w.i32v(20);
    w.u8v(3);
    w.u8v(0);
    w.u8v(70);
    w.u8v(0);
    while (w.buffer().size() < 0x2B) {
        w.u8v(0);
    }
    w.bytes(ListBuilder().add(20, u32Bytes(8)).add(21, u32Bytes(8)).add(30, std::string_view("Test Map")).build());
    w.bytes(main.build());
    return w.take();
}

/// Terrain block big enough that the main list needs the wide header the file
/// format uses, which is what parseMap() scans for.
inline Bytes terrainBlock()
{
    Bytes grid(8 * 8 * 4, 0);
    return ListBuilder().add(30, u32Bytes(8)).add(31, u32Bytes(8)).add(33, grid).build();
}

/// The start camera of the file, items 22 to 24. Every map carries it, and
/// the main list is found by its first entries, so a synthetic map keeps it.
inline void addStartCamera(ListBuilder& main)
{
    main.add(22, vec3Bytes(1.0f, 2.0f, 3.0f));
    main.add(23, vec3Bytes(0.0f, 0.0f, 1.0f));
    main.add(24, vec3Bytes(0.0f, 1.0f, 0.0f));
}

/// One entity of a group.
inline Bytes entityRecord(u8 kind, u32 id, const Vec3& position, u32 linkId)
{
    ListBuilder fields;
    fields.add(10, u32Bytes(id));
    fields.add(11, u32Bytes(0xFFFFFFFFu));
    fields.add(20, vec3Bytes(position.x, position.y, position.z));
    if (linkId != 0) {
        fields.add(70, ref(linkId));
    }
    return record(60, kind, fields);
}

/// The light block of a point light (field 3080 of an entity, 70 of its
/// template) the way the maps store it, one field of the eight (3022) left
/// out so that the default of the struct shows.
inline Bytes lightBlock(u32 color, f32 radius, bool quadratic, i32 effect)
{
    ListBuilder block;
    block.add(3020, u32Bytes(static_cast<u32>(effect)));
    block.add(3021, f32Bytes(0.5f));
    block.add(3023, u32Bytes(quadratic ? 1u : 0u));
    block.add(3024, u32Bytes(color));
    block.add(3025, vec3Bytes(0.0f, 2.5f, 0.0f));
    block.add(3026, Bytes{32});
    block.add(3027, f32Bytes(radius));
    return block.build();
}

/// A point light entity of class (4,33,70,0) with the block of lightBlock().
inline Bytes lightRecord(u32 id, const Vec3& position, u32 color, f32 radius, bool quadratic, i32 effect)
{
    ListBuilder fields;
    fields.add(10, u32Bytes(id));
    fields.add(11, u32Bytes(0xFFFFFFFFu));
    fields.add(20, vec3Bytes(position.x, position.y, position.z));
    fields.add(3080, lightBlock(color, radius, quadratic, effect));
    return record(4, 33, fields);
}

/// A record with all four class bytes given, for the classes of the map
/// states (186,0,0,4) and the start state (84,0,70,0).
inline Bytes recordOf(u8 a, u8 b, u8 c, u8 d, const ListBuilder& fields)
{
    ByteWriter w;
    w.u8v(a);
    w.u8v(b);
    w.u8v(c);
    w.u8v(d);
    w.bytes(fields.build());
    return w.take();
}

/// An int32 array of a map state: `list { 22 -> count, 23 -> values }`.
inline Bytes stateNumbers(const std::vector<i32>& values)
{
    ByteWriter w;
    for (const i32 v : values) {
        w.i32v(v);
    }
    return ListBuilder().add(22, u32Bytes(static_cast<u32>(values.size()))).add(23, w.buffer()).build();
}

/// One map state record: the names as the int32 count and the length strings
/// the files store, the two number arrays and the byte.
inline Bytes stateRecord(const std::string& name, const std::vector<std::string>& groups,
                         const std::vector<i32>& values)
{
    ByteWriter names;
    names.i32v(static_cast<i32>(groups.size()));
    for (const std::string& group : groups) {
        names.lengthString(group);
    }
    std::vector<i32> order;
    for (size_t i = 0; i < groups.size(); ++i) {
        order.push_back(static_cast<i32>(i));
    }
    ListBuilder body;
    body.add(20, names.buffer());
    body.add(22, stateNumbers(values));
    body.add(23, stateNumbers(order));
    body.add(24, Bytes{0});
    ListBuilder fields;
    fields.add(20, std::string_view(name));
    fields.add(21, body.build());
    return recordOf(186, 0, 0, 4, fields);
}

/// Main list item 31: the start state record (84,0,70,0) under field 32, with
/// its name, the two empty script slots and a music file.
inline Bytes startStateBlock(std::string_view name, std::string_view music)
{
    ListBuilder slots;
    slots.add(30, ListBuilder().add(10, u32Bytes(257)).build());
    slots.add(31, ListBuilder().add(10, u32Bytes(257)).build());
    ListBuilder start;
    start.add(31, name);
    start.add(32, Bytes{0});
    start.add(35, slots.build());
    start.add(50, music);
    return ListBuilder().add(32, wrapped({recordOf(84, 0, 70, 0, start)})).build();
}

/// An entity of class (0,33,70,0) on template `templateId`: an environment
/// zone when the template is an influencer. The radii, fields 63 and 64, are
/// written when `rangeEnd` is above zero; an empty script name is left out.
inline Bytes zoneRecord(u32 id, u32 templateId, std::string_view scriptName, const Vec3& position,
                        f32 rangeStart = 0.0f, f32 rangeEnd = 0.0f)
{
    ListBuilder fields;
    fields.add(10, u32Bytes(id));
    fields.add(11, u32Bytes(templateId));
    if (!scriptName.empty()) {
        fields.add(12, scriptName);
    }
    fields.add(20, vec3Bytes(position.x, position.y, position.z));
    if (rangeEnd > 0.0f) {
        fields.add(63, f32Bytes(rangeStart));
        fields.add(64, f32Bytes(rangeEnd));
    }
    return record(0, 33, fields);
}

/// One line of a spawner: its key and the Lua it waits for (empty: none).
struct SpawnerLine
{
    std::string key;
    std::string condition;
};

/// A spawner of class (22,64,70,0) with a script name and its lines in field
/// 49: `{1 -> records (8,17,70,0) {20 -> {25 the condition, 33 -> {20 key}},
/// 21 -> the number of the line}}`. A condition is a script block of its
/// source lines alone; a line without one leaves field 25 at a zero byte.
inline Bytes spawnerRecord(u32 id, std::string_view scriptName, const std::vector<SpawnerLine>& lines)
{
    std::vector<Bytes> entries;
    for (size_t i = 0; i < lines.size(); ++i) {
        ByteWriter source;
        const std::vector<std::string> rows = str::split(lines[i].condition, '\n');
        source.i32v(static_cast<i32>(rows.size()));
        for (const std::string& row : rows) {
            source.lengthString(row);
        }
        ListBuilder block;
        block.add(25, lines[i].condition.empty() ? Bytes{0} : ListBuilder().add(21, source.buffer()).build());
        block.add(33, ListBuilder().add(20, std::string_view(lines[i].key)).build());
        ListBuilder entry;
        entry.add(20, block.build());
        entry.add(21, u32Bytes(static_cast<u32>(100 + i)));
        entries.push_back(record(8, 17, entry));
    }
    ListBuilder fields;
    fields.add(10, u32Bytes(id));
    fields.add(11, u32Bytes(0xFFFFFFFFu));
    fields.add(12, scriptName);
    fields.add(20, vec3Bytes(1.0f, 2.0f, 3.0f));
    fields.add(49, wrapped(entries));
    return record(22, 64, fields);
}

inline Bytes groupsBlock(const std::vector<std::pair<std::string, std::vector<Bytes>>>& groups)
{
    std::vector<Bytes> records;
    records.reserve(groups.size());
    for (const auto& [name, entities] : groups) {
        ListBuilder fields;
        fields.add(31, std::string_view(name));
        fields.add(32, wrapped(entities));
        records.push_back(record(9, 0, fields));
    }
    ListBuilder inner;
    for (u32 i = 0; i < records.size(); ++i) {
        inner.add(i, records[i]);
    }
    return ListBuilder().add(20, ListBuilder().add(1, inner.build()).build()).build();
}

} // namespace th::test::maps
