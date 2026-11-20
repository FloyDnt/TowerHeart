#pragma once

// Window layouts built by hand: control records, a layout record over them
// and an interface pack holding one picture and the layouts.

#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/interface/layout.hpp>

#include <optional>
#include <string_view>
#include <vector>

namespace th::test::layouts {

inline Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

/// The empty wrapped record list a leaf control carries in field 20.
inline Bytes emptyChildren()
{
    return Bytes{1, 1, 0, 0};
}

/// {1 -> records}: the children of a control, the roots of a window.
inline Bytes wrapped(const std::vector<Bytes>& records)
{
    ListBuilder inner;
    for (size_t i = 0; i < records.size(); ++i) {
        inner.add(static_cast<u32>(i), ByteSpan(records[i]));
    }
    ListBuilder outer;
    outer.addList(1, inner);
    return outer.build();
}

inline Bytes reference(std::string_view chunk, std::string_view name)
{
    ListBuilder block;
    if (!chunk.empty()) {
        block.add(20, chunk);
    }
    if (!name.empty()) {
        block.add(21, name);
    }
    return block.build();
}

inline Bytes labelRecord(std::string_view name, std::string_view text)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(25, i32Bytes(100));
    fields.add(26, i32Bytes(40));
    fields.add(27, u8Bytes(1));
    fields.add(33, i32Bytes(12));
    fields.add(50, reference("Subtitle", "Subtitle"));
    ListBuilder style;
    style.add(20, i32Bytes(0xFFFFFF));
    style.add(21, i32Bytes(0x0000FF));
    style.add(28, i32Bytes(2));
    style.add(31, i32Bytes(40));
    fields.addList(52, style);
    fields.add(54, reference(text, ""));
    fields.add(140, i32Bytes(3));
    fields.add(148, f32Bytes(50.0f));
    return recordBytes(ui::recordClass::kLabel, fields);
}

inline Bytes imageRecord(std::string_view name, std::string_view chunk, std::string_view picture)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(23, i32Bytes(5));
    fields.add(25, i32Bytes(64));
    fields.add(26, i32Bytes(64));
    fields.add(33, i32Bytes(13));
    fields.add(50, reference(chunk, picture));
    return recordBytes(ui::recordClass::kImage, fields);
}

inline Bytes scrollBarRecord()
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, "VScrollBar");
    fields.add(25, i32Bytes(36));
    fields.add(26, i32Bytes(200));
    fields.add(27, u8Bytes(1));
    fields.add(50, reference("[X]IMG\\0", "Frame.TIF"));
    return recordBytes(ui::recordClass::kVScrollBar, fields);
}

inline Bytes memoRecord()
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, "Memo");
    fields.add(24, i32Bytes(60));
    fields.add(25, i32Bytes(250));
    fields.add(26, i32Bytes(120));
    fields.add(27, u8Bytes(1));
    fields.add(60, reference("Overlord", "Overlord"));
    fields.add(68, wrapped({scrollBarRecord()}));
    return recordBytes(ui::recordClass::kMemo, fields);
}

inline Bytes panelRecord(const std::vector<Bytes>& children)
{
    ListBuilder fields;
    fields.add(20, wrapped(children));
    fields.add(22, "Pnl");
    fields.add(23, i32Bytes(10));
    fields.add(24, i32Bytes(20));
    fields.add(25, i32Bytes(300));
    fields.add(26, i32Bytes(200));
    fields.add(27, u8Bytes(1));
    fields.add(33, i32Bytes(7));
    fields.add(40, i32Bytes(-1));
    fields.add(50, reference("", "Frame.TIF"));
    fields.add(54, reference("[X]IMG\\0", "Frame.TIF"));
    fields.add(140, i32Bytes(1));
    fields.add(141, i32Bytes(2));
    fields.add(146, f32Bytes(12.5f));
    return recordBytes(ui::recordClass::kPanel, fields);
}

/// A label kept to one platform by field 154: 1 the console, 2 the PC.
inline Bytes consoleLabel(std::string_view name, i32 platform)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(23, i32Bytes(40));
    fields.add(25, i32Bytes(100));
    fields.add(26, i32Bytes(40));
    fields.add(27, u8Bytes(1));
    fields.add(54, reference("SYSTEM_RPK@TEST@HINT", ""));
    fields.add(ui::controlField::kPlatforms, i32Bytes(platform));
    return recordBytes(ui::recordClass::kLabel, fields);
}

/// A 3D control without a size, centred across and 20 % down.
inline Bytes sizelessModel(std::string_view name)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(27, u8Bytes(1));
    fields.add(ui::controlField::kAlignWidth, i32Bytes(4));
    fields.add(ui::controlField::kAlignHeight, i32Bytes(1));
    fields.add(ui::controlField::kRightOffset, i32Bytes(300));
    fields.add(ui::controlField::kTopPercent, f32Bytes(20.0f));
    return recordBytes(ui::recordClass::kModel, fields);
}

/// A button with a frame by name (50) and by chunk (54), a background by name
/// (51) and its text key in 167.
inline Bytes buttonRecord(std::string_view name)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(25, i32Bytes(600));
    fields.add(26, i32Bytes(45));
    fields.add(27, u8Bytes(1));
    fields.add(50, reference("", "Frame.TIF"));
    fields.add(51, reference("", "Frame.TIF"));
    fields.add(54, reference("[X]IMG\\0", "Frame.TIF"));
    fields.add(167, reference("SYSTEM_RPK@TEST@BUTTON", ""));
    return recordBytes(ui::recordClass::kButton, fields);
}

/// A button whose frame (50) and ground (51) carry their chunks, the caption
/// set by field 63 (1 centred, 2 right; none left).
inline Bytes framedButtonRecord(std::string_view name, std::optional<i32> alignment)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(25, i32Bytes(300));
    fields.add(26, i32Bytes(45));
    fields.add(27, u8Bytes(1));
    fields.add(50, reference("[X]IMG\\0", "Frame.TIF"));
    fields.add(51, reference("[X]IMG\\0", "Frame.TIF"));
    fields.add(54, Bytes{0});
    fields.add(55, reference("[X]IMG\\0", "Frame.TIF"));
    if (alignment) {
        fields.add(63, u8Bytes(static_cast<u8>(*alignment)));
    }
    fields.add(167, reference("SYSTEM_RPK@TEST@BUTTON", ""));
    return recordBytes(ui::recordClass::kButton, fields);
}

/// A panel with a frame, two backgrounds and field 63, as the roots of the menus carry it.
inline Bytes menuRootRecord(const std::vector<Bytes>& children, std::optional<i32> field63)
{
    ListBuilder fields;
    fields.add(20, wrapped(children));
    fields.add(22, "MenuPnl");
    fields.add(25, i32Bytes(600));
    fields.add(26, i32Bytes(1080));
    fields.add(27, u8Bytes(1));
    fields.add(50, reference("[X]IMG\\0", "Frame.TIF"));
    fields.add(51, reference("", "Frame.TIF"));
    fields.add(54, reference("[X]IMG\\0", "Frame.TIF"));
    fields.add(55, reference("[X]IMG\\0", "Other.TIF"));
    if (field63) {
        fields.add(63, i32Bytes(*field63));
    }
    return recordBytes(ui::recordClass::kPanel, fields);
}

inline Bytes layoutRecord(std::string_view chunk, std::string_view name, const std::vector<Bytes>& roots,
                          bool withPayload = true)
{
    ListBuilder fields;
    fields.add(20, chunk);
    fields.add(21, name);
    fields.add(22, i32Bytes(532676609));
    fields.add(23, u8Bytes(1));
    fields.add(19, i32Bytes(-1));
    if (withPayload) {
        ListBuilder payload;
        payload.add(30, wrapped(roots));
        fields.addList(1, payload);
    }
    return recordBytes(ui::recordClass::kLayout, fields);
}

inline Bytes pictureRecord(std::string_view chunk, std::string_view name)
{
    ListBuilder fields;
    fields.add(20, chunk);
    fields.add(21, name);
    fields.add(32, i32Bytes(2));
    fields.add(33, i32Bytes(1));
    fields.add(19, i32Bytes(-1));
    ListBuilder payload;
    payload.add(30, Bytes(16, u8{0x80}));
    fields.addList(1, payload);
    return recordBytes({152, 0, 65, 0}, fields);
}

/// A pack with one picture in its main list and the layouts in item 39,
/// shaped like the namespace items of the game: {20 number, 21 -> {1 -> records}}.
inline Bytes interfacePack(const std::vector<Bytes>& layouts)
{
    ListBuilder pictures;
    pictures.add(0, pictureRecord("[X]IMG\\0", "Frame.TIF"));
    ListBuilder item26;
    item26.addList(1, pictures);

    ListBuilder item39;
    item39.add(20, "16281");
    item39.add(21, wrapped(layouts));

    ListBuilder top;
    top.addList(container::packItem::kRecords, item26);
    top.addList(ui::kLayoutItem, item39);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(1);
    w.u32v(0);
    w.fixedString("Interface", container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

inline Bytes testWindow()
{
    return layoutRecord("[16281]0\\0", "TestWin",
                        {panelRecord({labelRecord("Lbl", "SYSTEM_RPK@TEST@TITLE"), imageRecord("Pic", "", "frame.tif"),
                                      memoRecord()})});
}

} // namespace th::test::layouts
