#pragma once

// Records of the effect system built by hand: effects, their particle types
// and events, sound actions, target priority sets, action slots and a
// pack shaped like the system pack that carries them.

#include "geometry_builders.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/effect/effect.hpp>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace th::test::fx {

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

/// The wrapped list of the effect system: {10 next id, 1 -> records}, or the
/// empty form 01 01 00 00 when there are no records and no counter.
inline Bytes wrappedWithCounter(i32 nextId, const std::vector<Bytes>& records)
{
    ListBuilder outer;
    outer.add(10, i32Bytes(nextId));
    if (records.empty()) {
        outer.add(1, u8Bytes(0));
    } else {
        ListBuilder inner;
        for (size_t i = 0; i < records.size(); ++i) {
            inner.add(static_cast<u32>(i), ByteSpan(records[i]));
        }
        outer.addList(1, inner);
    }
    return outer.build();
}

inline Bytes eventRecord(i32 id, std::string_view name, i32 target, f32 start, std::string_view sound)
{
    ListBuilder fields;
    fields.add(1, i32Bytes(id));
    fields.add(2, name);
    fields.add(23, f32Bytes(start));
    fields.add(50, i32Bytes(target));
    fields.add(54, i32Bytes(3));
    if (sound.empty()) {
        fields.add(70, u8Bytes(0));
    } else {
        ListBuilder link;
        link.add(21, sound);
        fields.addList(70, link);
    }
    return recordBytes(effect::recordClass::kEvent, fields);
}

inline Bytes emitterRecord(i32 id, std::string_view name, i32 imageMin, i32 imageMax, i32 colourMin, i32 colourMax,
                           const std::vector<Bytes>& events, i32 nextEventId)
{
    ListBuilder fields;
    fields.add(1, i32Bytes(id));
    fields.add(2, name);
    fields.add(21, vec3Bytes(0.0f, 2.0f, 0.0f));
    fields.add(23, f32Bytes(-1.0f));
    fields.add(29, f32Bytes(0.5f));
    fields.add(30, f32Bytes(1.5f));
    fields.add(32, i32Bytes(5));
    if (events.empty() && nextEventId == 0) {
        fields.add(50, Bytes{1, 1, 0, 0});
    } else {
        fields.add(50, ByteSpan(wrappedWithCounter(nextEventId, events)));
    }
    fields.add(52, i32Bytes(imageMin));
    fields.add(55, i32Bytes(14));
    fields.add(58, i32Bytes(colourMin));
    fields.add(59, i32Bytes(imageMax));
    fields.add(69, i32Bytes(colourMax));
    fields.add(70, f32Bytes(100.0f));
    return recordBytes(effect::recordClass::kEmitter, fields);
}

inline Bytes effectRecord(std::string_view chunk, std::string_view name, u32 globalId,
                          const std::vector<Bytes>& emitters, i32 nextEmitterId)
{
    ListBuilder payload;
    payload.add(30, ByteSpan(wrappedWithCounter(nextEmitterId, emitters)));
    ListBuilder fields;
    fields.add(20, chunk);
    fields.add(21, name);
    fields.add(22, i32Bytes(static_cast<i32>(globalId)));
    fields.add(23, u8Bytes(1));
    fields.add(19, i32Bytes(-1));
    fields.addList(1, payload);
    return recordBytes(effect::recordClass::kEffect, fields);
}

/// An AssetRecord over bytes that hold one record, the way the pack hands
/// them out.
inline container::AssetRecord assetRecordOf(const Bytes& bytes)
{
    const std::optional<container::Record> record = container::parseRecord(ByteSpan(bytes), Span{0, bytes.size()});
    REQUIRE(record);
    container::AssetRecord out;
    out.record = *record;
    out.span = Span{0, bytes.size()};
    if (const container::Entry* chunk = record->list.find(20)) {
        out.chunk = container::readLengthString(ByteSpan(bytes), *chunk);
    }
    if (const container::Entry* name = record->list.find(21)) {
        out.name = container::readLengthString(ByteSpan(bytes), *name);
    }
    return out;
}

inline Bytes particleMapBytes(std::string_view magic, const std::vector<std::array<f32, 4>>& cells)
{
    ByteWriter w;
    w.bytes(magic.data(), magic.size());
    w.u8v(0);
    for (const std::array<f32, 4>& cell : cells) {
        for (const f32 value : cell) {
            w.f32v(value);
        }
    }
    return w.take();
}

/// The wrapped list of the effect system: {10 next id, 1 -> records}, with
/// one zero byte in entry 1 when there are no records.
inline Bytes countedRecords(i32 nextId, const std::vector<Bytes>& records,
                            const std::vector<std::pair<u32, Bytes>>& extra = {})
{
    ListBuilder outer;
    outer.add(10, i32Bytes(nextId));
    if (records.empty()) {
        outer.add(1, u8Bytes(0));
    } else {
        ListBuilder inner;
        for (size_t i = 0; i < records.size(); ++i) {
            inner.add(static_cast<u32>(i), ByteSpan(records[i]));
        }
        outer.addList(1, inner);
    }
    for (const auto& [id, bytes] : extra) {
        outer.add(id, ByteSpan(bytes));
    }
    return outer.build();
}

inline Bytes soundEvent(i32 id, std::string_view name, std::string_view chunk, std::string_view sound, f32 volume,
                        i32 frequency)
{
    ListBuilder fields;
    fields.add(1, i32Bytes(id));
    fields.add(2, name);
    fields.add(21, Bytes(12, u8{0}));
    fields.add(29, f32Bytes(0.5f));
    fields.add(50, i32Bytes(-1));
    fields.add(52, i32Bytes(3));
    fields.add(54, i32Bytes(1));
    fields.add(61, i32Bytes(frequency));
    fields.add(63, f32Bytes(volume));
    fields.add(65, f32Bytes(3.0f));
    fields.add(66, f32Bytes(80.0f));
    ListBuilder link;
    link.add(20, chunk);
    link.add(21, sound);
    fields.addList(70, link);
    return recordBytes(effect::recordClass::kEvent, fields);
}

inline Bytes actionRecord(std::string_view chunk, std::string_view name, u32 globalId, const std::vector<Bytes>& events,
                          i32 nextId, bool limits)
{
    std::vector<std::pair<u32, Bytes>> extra;
    if (limits) {
        extra.emplace_back(20, i32Bytes(10));
        extra.emplace_back(21, f32Bytes(0.3f));
        extra.emplace_back(22, f32Bytes(0.1f));
    }
    ListBuilder fields;
    fields.add(1, u8Bytes(0));
    fields.add(19, i32Bytes(-1));
    fields.add(20, chunk);
    fields.add(21, name);
    fields.add(22, i32Bytes(static_cast<i32>(globalId)));
    fields.add(23, u8Bytes(1));
    fields.add(40, ByteSpan(countedRecords(nextId, events, extra)));
    return recordBytes(effect::recordClass::kAction, fields);
}

inline Bytes soundRecord(std::string_view chunk, std::string_view name)
{
    ListBuilder fields;
    fields.add(20, chunk);
    fields.add(21, name);
    fields.add(30, Bytes(8, u8{0}));
    return recordBytes({0, 0, 161, 0}, fields);
}

inline Bytes prioritySet(i32 id, std::string_view name, const std::vector<std::pair<u32, i32>>& weights)
{
    ListBuilder fields;
    fields.add(1, i32Bytes(id));
    fields.add(2, name);
    for (const auto& [field, weight] : weights) {
        fields.add(field, i32Bytes(weight));
    }
    return recordBytes(effect::recordClass::kTargetPrioritySet, fields);
}

inline Bytes slotBytes(u32 globalId, std::string_view name)
{
    ListBuilder ref;
    ref.add(19, i32Bytes(static_cast<i32>(globalId)));
    ref.add(20, name);
    ListBuilder slot;
    slot.addList(20, ref);
    return slot.build();
}

/// A namespace item of a pack: {20 number, 21 -> {1 -> records}}.
inline ListBuilder namespaceItem(std::string_view number, const std::vector<Bytes>& records)
{
    ListBuilder item;
    item.add(20, number);
    item.addList(21, wrappedRecords(records));
    return item;
}

/// A pack shaped like the system pack: a sound in the main list, actions in
/// item 37, one effect in item 23, the priority sets in item 71 and the slots
/// in item 78.
inline Bytes systemPack(const std::vector<Bytes>& actions)
{
    ListBuilder sounds;
    sounds.add(0, soundRecord("[OVERLORD]SFX\\304", "BodyImpact07"));
    ListBuilder item26;
    item26.addList(1, sounds);

    ListBuilder effectPayload;
    effectPayload.add(30, ByteSpan(countedRecords(1, {})));
    ListBuilder effectFields;
    effectFields.add(20, std::string_view("[15]2\\1"));
    effectFields.add(21, std::string_view("Cursor"));
    effectFields.add(22, i32Bytes(140));
    effectFields.add(23, u8Bytes(1));
    effectFields.add(19, i32Bytes(-1));
    effectFields.addList(1, effectPayload);
    const Bytes cursor = recordBytes(effect::recordClass::kEffect, effectFields);

    ListBuilder item71;
    item71.add(40, f32Bytes(10.0f));
    item71.add(43, u8Bytes(0));
    item71.add(
        45,
        ByteSpan(countedRecords(
            11, {prioritySet(4, "Default Target", {{20, 1000}, {21, 900}, {22, 800}, {23, 600}, {25, 0}, {26, 700}}),
                 prioritySet(6, "Wisp - Minions (BRG) Only", {{20, 1}, {21, 1}, {22, 1}, {25, 0}}),
                 prioritySet(10, "Chaser - Overlord Only", {{25, 0}, {26, 100}})})));
    item71.add(46, f32Bytes(10.0f));

    ListBuilder item78;
    item78.add(40, i32Bytes(5121));
    item78.add(42, ByteSpan(slotBytes(140, "Cursor")));
    item78.add(43, i32Bytes(128));
    item78.add(44, ByteSpan(slotBytes(279, "Recall Minion")));
    item78.add(99, ByteSpan(slotBytes(9999, "Health Warning")));

    ListBuilder top;
    top.addList(container::packItem::kRecords, item26);
    top.addList(23, namespaceItem("15", {cursor}));
    top.addList(37, namespaceItem("23", actions));
    top.addList(effect::kTargetPrioritiesItem, item71);
    top.addList(effect::kActionSlotsItem, item78);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(0);
    w.u32v(0);
    w.fixedString("System", container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

inline Bytes sendMinionVoice()
{
    return actionRecord("[23]0\\0", "Send Minion Voice", 278,
                        {soundEvent(1, "Send Minion", "[OVERLORD]SFX\\304", "BodyImpact07", 0.85f, -1),
                         soundEvent(2, "Send Minion", "[OVERLORD]SFX\\309", "BodyImpact12", 0.9f, 45000)},
                        3, true);
}

} // namespace th::test::fx
