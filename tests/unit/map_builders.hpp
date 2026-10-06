#pragma once

// Map files built by hand: records, the wrapped record lists of the main
// list, entities, point lights, groups and the file around a main list.

#include <th/core/byte_writer.hpp>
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

/// A point light entity of class (4,33,70,0): the light block of field 3080
/// the way the maps store it, one field of the eight left out so that the
/// default of the struct shows.
inline Bytes lightRecord(u32 id, const Vec3& position, u32 color, f32 radius, bool quadratic, i32 effect)
{
    ListBuilder block;
    block.add(3020, u32Bytes(static_cast<u32>(effect)));
    block.add(3021, f32Bytes(0.5f));
    block.add(3023, u32Bytes(quadratic ? 1u : 0u));
    block.add(3024, u32Bytes(color));
    block.add(3025, vec3Bytes(0.0f, 2.5f, 0.0f));
    block.add(3026, Bytes{32});
    block.add(3027, f32Bytes(radius));
    ListBuilder fields;
    fields.add(10, u32Bytes(id));
    fields.add(11, u32Bytes(0xFFFFFFFFu));
    fields.add(20, vec3Bytes(position.x, position.y, position.z));
    fields.add(3080, block.build());
    return record(4, 33, fields);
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
