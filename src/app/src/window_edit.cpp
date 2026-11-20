#include "window_edit.hpp"

#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/schema.hpp>

#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <optional>
#include <set>
#include <utility>

namespace th::app {

namespace {

using ui::AlignMode;
using ui::Axis;

lab::EditRequest setRequest(const OpenWindow& window, const ui::Control& control, std::string_view field,
                            std::string value)
{
    lab::EditRequest request;
    request.locator = lab::EditLocator::walk(ui::layoutWalk(window.layout, control, field));
    request.value.text = std::move(value);
    return request;
}

/// The control at `index`, when the window takes an edit of it.
Result<const ViewControl*> editable(const OpenWindow& window, size_t index)
{
    if (index >= window.controls.size()) {
        return Error(str::format("the window {} has no control {}", window.layout.name, index));
    }
    if (!window.readByGame) {
        return Error(str::format("{} of {} takes no edit: the game reads the copy of {}", window.layout.name,
                                 window.packName, window.otherPack));
    }
    return &window.controls[index];
}

ui::Field& fieldOf(ui::Control& control, u32 id)
{
    for (ui::Field& field : control.fields) {
        if (field.id == id) {
            return field;
        }
    }
    ui::Field added;
    added.id = id;
    added.kind = ui::Field::Kind::Number;
    added.size = 4;
    control.fields.push_back(added);
    return control.fields.back();
}

/// Sets a number field of a copy of a control; an absent field stays absent
/// for a 0, as the records of the game leave a zero place out.
void putNumber(ui::Control& control, u32 id, i32 value)
{
    if (control.field(id) == nullptr && value == 0) {
        return;
    }
    ui::Field& field = fieldOf(control, id);
    field.kind = ui::Field::Kind::Number;
    field.asInt = value;
    field.asFloat = std::bit_cast<f32>(value);
}

void putReal(ui::Control& control, u32 id, f32 value)
{
    if (control.field(id) == nullptr && value == 0.0f) {
        return;
    }
    ui::Field& field = fieldOf(control, id);
    field.kind = ui::Field::Kind::Number;
    field.asFloat = value;
    field.asInt = std::bit_cast<i32>(value);
}

/// The shortest text that reads back to the same float.
std::string floatText(f32 value)
{
    std::array<char, 32> text{};
    const std::to_chars_result written = std::to_chars(text.data(), text.data() + text.size(), value);
    return std::string(text.data(), written.ptr);
}

bool sameSpan(const ui::Span& a, const ui::Span& b)
{
    return a.start == b.start && a.size == b.size;
}

/// A percent field and the gap in pixels it is to stand for; `shift` leads
/// to the middle of the pixel, the second value tried.
struct PercentAim
{
    u32 id = 0;
    double pixels = 0.0;
    double shift = 0.0;
};

/// Sets the percent the aim names in a parent `parent` long to the gap
/// itself or to the middle of its pixel, whichever the rule takes back to
/// what `holds` asks of the copy.
template <typename Holds>
bool settlePercent(ui::Control& copy, const PercentAim& aim, i32 parent, const Holds& holds)
{
    // a percent that puts the edge there already is kept as the record holds it
    if (holds()) {
        return true;
    }
    for (const double gap : {aim.pixels, aim.pixels + aim.shift}) {
        putReal(copy, aim.id, static_cast<f32>(gap * 100.0 / parent));
        if (holds()) {
            return true;
        }
    }
    return false;
}

/// Puts on `copy` the fields that place it at `wanted` along `axis` by its
/// mode; the span the rule then gives.
Result<ui::Span> placeOn(ui::Control& copy, Axis axis, i32 parent, ui::Span wanted)
{
    const ui::AxisFields& f = ui::axisFields(axis);
    const AlignMode mode = ui::alignMode(copy, axis);
    putNumber(copy, f.size, wanted.size);
    if (mode != AlignMode::Pixels && mode != AlignMode::Centre && parent <= 0) {
        return Error("its parent has no size to take a percent of");
    }
    const auto offset = [&copy](u32 id) { return static_cast<double>(copy.number(id).value_or(0)); };
    const auto startHolds = [&] { return ui::placeAlong(copy, axis, parent).start == wanted.start; };
    const auto spanHolds = [&] { return sameSpan(ui::placeAlong(copy, axis, parent), wanted); };
    const double end = static_cast<double>(wanted.start) + wanted.size;
    const PercentAim nearAim{f.nearPercent, wanted.start - offset(f.nearOffset), 0.5};
    const PercentAim farAim{f.farPercent, parent - end - offset(f.farOffset), -0.5};
    bool settled = true;
    switch (mode) {
    case AlignMode::Near: settled = settlePercent(copy, nearAim, parent, startHolds); break;
    case AlignMode::Far: settled = settlePercent(copy, farAim, parent, startHolds); break;
    case AlignMode::Both:
        settled = settlePercent(copy, nearAim, parent, startHolds) && settlePercent(copy, farAim, parent, spanHolds);
        break;
    case AlignMode::Pixels: putNumber(copy, f.start, wanted.start); break;
    case AlignMode::Centre: break;
    }
    if (!settled) {
        return Error(str::format("no percent puts it at {}", wanted.start));
    }
    const ui::Span placed = ui::placeAlong(copy, axis, parent);
    putNumber(copy, f.start, placed.start);
    const u32 sizePercent = axis == Axis::Across ? ui::controlField::kWidthPercent : ui::controlField::kHeightPercent;
    if (copy.field(sizePercent) != nullptr && parent > 0) {
        putReal(copy, sizePercent, static_cast<f32>(placed.size * 100.0 / parent));
    }
    return placed;
}

/// The fields of the place the copy changed against the control, as walks;
/// a field the schema of its class does not name (the left of a 3D model) is
/// left out.
std::vector<std::pair<u32, std::string>> placeWrites(const ui::Control& control, const ui::Control& copy)
{
    using namespace ui::controlField;
    std::vector<std::pair<u32, std::string>> out;
    for (const u32 id : {kLeft, kTop, kWidth, kHeight, kTopPercent, kBottomPercent, kLeftPercent, kRightPercent,
                         kWidthPercent, kHeightPercent}) {
        const ui::Field* before = control.field(id);
        const ui::Field* after = copy.field(id);
        if (after == nullptr || (before != nullptr && before->asInt == after->asInt) ||
            lab::fieldEntry(control.flag, std::to_string(id), lab::Scope::Pack) == nullptr) {
            continue;
        }
        const bool real = id >= kTopPercent;
        out.emplace_back(id, real ? floatText(after->asFloat) : std::to_string(after->asInt));
    }
    return out;
}

std::pair<i32, i32> parentSize(const OpenWindow& window, const ViewControl& view)
{
    if (view.parent == ViewControl::kNoParent) {
        return {ui::kDesignWidth, ui::kDesignHeight};
    }
    const ViewControl& parent = window.controls[view.parent];
    return parent.sized ? std::pair{parent.rect.width, parent.rect.height} : std::pair{0, 0};
}

/// Why a size is refused along one axis: under 1, or given to a control
/// whose record has none.
std::optional<std::string> sizeRefusal(const ViewControl& view, Axis axis, i32 wanted)
{
    const bool across = axis == Axis::Across;
    const i32 held = across ? view.across.size : view.down.size;
    const char* what = across ? "width" : "height";
    if (held == 0 && wanted != 0) {
        return str::format("{} has no {} in its record to set", view.control->name, what);
    }
    if (held > 0 && wanted < 1) {
        return str::format("a {} under 1 is refused: {} asked for {}", what, view.control->name, wanted);
    }
    return std::nullopt;
}

std::string centredNote(const ViewControl& view, Axis axis, i32 asked, i32 placed)
{
    if (ui::alignMode(*view.control, axis) != AlignMode::Centre || asked == placed) {
        return {};
    }
    return str::format("the game centres {} {} (mode 4): it stays at {}", view.control->name,
                       axis == Axis::Across ? "across" : "down", placed);
}

/// The name the schema gives a field of the control, its id when none.
std::string fieldName(const ui::Control& control, u32 id)
{
    const lab::FieldEntry* entry = lab::fieldEntry(control.flag, std::to_string(id), lab::Scope::Pack);
    return entry != nullptr ? std::string(entry->name) : std::to_string(id);
}

} // namespace

Result<WindowEdit> placeRequest(const OpenWindow& window, size_t control, ui::Span across, ui::Span down)
{
    const Result<const ViewControl*> found = editable(window, control);
    if (!found) {
        return found.error();
    }
    const ViewControl& view = **found;
    for (const auto& [axis, size] : {std::pair{Axis::Across, across.size}, std::pair{Axis::Down, down.size}}) {
        if (const std::optional<std::string> refusal = sizeRefusal(view, axis, size)) {
            return Error(*refusal);
        }
    }
    ui::Control copy = *view.control;
    copy.children.clear();
    const auto [width, height] = parentSize(window, view);
    const Result<ui::Span> placedAcross = placeOn(copy, Axis::Across, width, across);
    const Result<ui::Span> placedDown = placeOn(copy, Axis::Down, height, down);
    for (const Result<ui::Span>* placed : {&placedAcross, &placedDown}) {
        if (!*placed) {
            return Error(str::format("{} is not placed: {}", view.control->name, placed->error().message));
        }
    }
    const std::vector<std::pair<u32, std::string>> writes = placeWrites(*view.control, copy);
    if (writes.empty() || (sameSpan(*placedAcross, view.across) && sameSpan(*placedDown, view.down))) {
        return Error(str::format("{} stands there already", view.control->name));
    }
    WindowEdit out;
    const bool sized = across.size != view.across.size || down.size != view.down.size;
    out.label = (sized ? "size of " : "place of ") + view.control->name;
    for (const auto& [id, value] : writes) {
        out.requests.push_back(setRequest(window, *view.control, std::to_string(id), value));
    }
    for (const std::string& note : {centredNote(view, Axis::Across, across.start, placedAcross->start),
                                    centredNote(view, Axis::Down, down.start, placedDown->start)}) {
        if (!note.empty()) {
            out.note += (out.note.empty() ? "" : "; ") + note;
        }
    }
    return out;
}

namespace {

/// What the game makes of the picture a field holds after an edit, for the note.
std::string pictureNote(const ui::Control& control, u32 field, bool chunkGained)
{
    switch (ui::pictureStanding(control.kind, field)) {
    case ui::PictureStanding::Drawn:
        return chunkGained ? "the reference gains its chunk: the game draws a picture so" : std::string();
    case ui::PictureStanding::NotDrawn:
        return str::format("the game does not draw field {}: it draws {}", field,
                           ui::drawnInstead(control.kind, field));
    case ui::PictureStanding::NotKnown: return str::format("whether the game draws field {} is not known", field);
    case ui::PictureStanding::None: break;
    }
    return {};
}

/// The picture field of the control an edit sets, or why it takes none: a
/// picture field of its class that holds a reference or the zero byte.
Result<const ui::Field*> pictureField(const ui::Control& control, u32 field)
{
    if (ui::pictureStanding(control.kind, field) == ui::PictureStanding::None) {
        return Error(str::format("field {} of a {} names no picture", field, ui::controlKindName(control.kind)));
    }
    const ui::Field* held = control.field(field);
    if (held == nullptr) {
        return Error(str::format("{} does not carry field {}", control.name, field));
    }
    const bool none = held->kind == ui::Field::Kind::Byte && held->byte == 0;
    if (held->kind != ui::Field::Kind::Reference && !none) {
        return Error(str::format("field {} of {} holds no picture reference", field, control.name));
    }
    return held;
}

/// The picture of the field taken off: the zero byte the game writes where
/// a control has none.
Result<WindowEdit> pictureTakenOff(const OpenWindow& window, const ui::Control& target, u32 field)
{
    if (target.reference(field) == nullptr) {
        return Error(str::format("{} holds no picture in field {}", target.name, field));
    }
    WindowEdit out;
    out.label = fieldName(target, field) + " of " + target.name + " taken off";
    out.requests.push_back(setRequest(window, target, std::to_string(field), {}));
    out.note = str::format("field {} holds the zero byte the game writes where a control has no picture", field);
    return out;
}

} // namespace

Result<WindowEdit> pictureRequest(const OpenWindow& window, size_t control, u32 field, std::string_view picture)
{
    const Result<const ViewControl*> found = editable(window, control);
    if (!found) {
        return found.error();
    }
    const ui::Control& target = *(*found)->control;
    if (const Result<const ui::Field*> held = pictureField(target, field); !held) {
        return held.error();
    }
    if (picture.empty()) {
        return pictureTakenOff(window, target, field);
    }
    ui::Reference wanted;
    wanted.chunk = std::string(picture);
    wanted.name = std::string(picture);
    wanted.hasChunk = true;
    wanted.hasName = true;
    const std::optional<ui::PictureIndex::Hit> hit = window.pictureIndex.resolve(wanted);
    if (!hit) {
        return Error(str::format("no pack of the interface holds a picture {}", picture));
    }
    // a field the game draws, or one holding nothing, takes the chunk and the
    // name; any other keeps the form it has
    const ui::Reference* held = target.reference(field);
    const bool drawn = ui::pictureStanding(target.kind, field) == ui::PictureStanding::Drawn;
    const bool chunk = drawn || held == nullptr || held->hasChunk;
    WindowEdit out;
    const bool chunkGained = chunk && (held == nullptr || !held->hasChunk);
    if (chunk && (chunkGained || held->chunk != hit->record->chunk)) {
        out.requests.push_back(setRequest(window, target, std::to_string(field), hit->record->chunk));
    }
    if (held == nullptr || !held->hasName || held->name != hit->record->name) {
        out.requests.push_back(setRequest(window, target, std::to_string(field) + "/21:string", hit->record->name));
    }
    if (out.requests.empty()) {
        return Error(str::format("{} names {} already in field {}", target.name, hit->record->name, field));
    }
    out.label = fieldName(target, field) + " of " + target.name;
    out.note = pictureNote(target, field, drawn && held != nullptr && !held->hasChunk);
    return out;
}

Result<WindowEdit> textRequest(const OpenWindow& window, size_t control, std::string_view value,
                               const StringLookup& lookup)
{
    const Result<const ViewControl*> found = editable(window, control);
    if (!found) {
        return found.error();
    }
    const ui::Control& target = *(*found)->control;
    const u32 id = target.kind == ui::ControlKind::Label ? 54u : (target.kind == ui::ControlKind::Button ? 167u : 0u);
    const ui::Reference* held = id == 0 ? nullptr : target.reference(id);
    if (held == nullptr || !held->hasChunk) {
        return Error(str::format("{} is a {} without a text", target.name, ui::controlKindName(target.kind)));
    }
    if (value.empty()) {
        return Error(str::format("the text of {} is not left empty", target.name));
    }
    if (held->chunk == value) {
        return Error(str::format("{} holds {} already", target.name, value));
    }
    WindowEdit out;
    out.label = "text of " + target.name;
    out.requests.push_back(setRequest(window, target, std::to_string(id), std::string(value)));
    if (!ui::isTextKey(value)) {
        out.note = str::format("\"{}\" is a literal: the game shows it as it is written", value);
    } else if (!lookup || lookup(value) == nullptr) {
        out.note = str::format("no string table carries the key {}", value);
    }
    return out;
}

namespace {

/// A left, top, width or height typed: the place with that one value changed.
Result<WindowEdit> pixelRequest(const OpenWindow& window, size_t control, u32 field, std::string_view value)
{
    using namespace ui::controlField;
    i32 number = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc() || end != value.data() + value.size()) {
        return Error(str::format("{} is no whole number of pixels", value));
    }
    const ViewControl& view = window.controls[control];
    ui::Span across = view.across;
    ui::Span down = view.down;
    (field == kLeft ? across.start : field == kTop ? down.start : field == kWidth ? across.size : down.size) = number;
    return placeRequest(window, control, across, down);
}

/// The number typed for a field of that schema type, as a walk writes it.
Result<std::string> typedNumber(const lab::FieldEntry& entry, std::string_view value)
{
    const char* first = value.data();
    const char* last = value.data() + value.size();
    if (entry.type == lab::FieldType::Float32) {
        f32 number = 0.0f;
        const auto [end, error] = std::from_chars(first, last, number);
        if (error != std::errc() || end != last || !std::isfinite(number)) {
            return Error(str::format("{} is no number", value));
        }
        return floatText(number);
    }
    i32 number = 0;
    const auto [end, error] = std::from_chars(first, last, number);
    const bool flag = entry.type == lab::FieldType::Bool8;
    const bool byte = entry.type == lab::FieldType::Byte;
    if (error != std::errc() || end != last || (flag && number != 0 && number != 1) ||
        (byte && (number < 0 || number > 255))) {
        return Error(
            str::format("{} is no {}", value, flag ? "flag of 0 or 1" : (byte ? "byte of 0 to 255" : "whole number")));
    }
    return std::to_string(number);
}

/// Whether the control holds the number already, in the form its type keeps.
bool holdsNumber(const ui::Control& control, u32 field, const lab::FieldEntry& entry, const std::string& text)
{
    const ui::Field* held = control.field(field);
    if (held == nullptr) {
        return false;
    }
    switch (entry.type) {
    case lab::FieldType::Float32: return floatText(held->asFloat) == text;
    case lab::FieldType::Bool8:
    case lab::FieldType::Byte: return std::to_string(held->byte) == text;
    default: return std::to_string(held->asInt) == text;
    }
}

} // namespace

Result<WindowEdit> fieldRequest(const OpenWindow& window, size_t control, u32 field, std::string_view value)
{
    const Result<const ViewControl*> found = editable(window, control);
    if (!found) {
        return found.error();
    }
    if (field >= ui::controlField::kLeft && field <= ui::controlField::kHeight) {
        return pixelRequest(window, control, field, value);
    }
    const ui::Control& target = *(*found)->control;
    const lab::FieldEntry* entry = lab::fieldEntry(target.flag, std::to_string(field), lab::Scope::Pack);
    const bool number =
        entry != nullptr && (entry->type == lab::FieldType::Float32 || entry->type == lab::FieldType::Int32 ||
                             entry->type == lab::FieldType::Bool8 || entry->type == lab::FieldType::Byte);
    if (!number) {
        return Error(
            str::format("the schema gives field {} of a {} no number type", field, ui::controlKindName(target.kind)));
    }
    const Result<std::string> text = typedNumber(*entry, value);
    if (!text) {
        return text.error();
    }
    if (holdsNumber(target, field, *entry, *text)) {
        return Error(str::format("{} of {} holds {} already", entry->name, target.name, *text));
    }
    WindowEdit out;
    out.label = std::string(entry->name) + " of " + target.name;
    out.requests.push_back(setRequest(window, target, std::to_string(field), *text));
    return out;
}

std::vector<PictureChoice> pictureChoices(const OpenWindow& window)
{
    std::vector<PictureChoice> out;
    std::set<std::string> seen;
    for (const std::shared_ptr<const container::Pack>& pack : window.packs) {
        const std::string file = file::toUtf8(pack->path().filename());
        for (const container::AssetRecord& record : pack->assetRecords()) {
            if (ui::isPictureClass(record.record.flag) && seen.insert(record.chunk).second) {
                out.push_back(PictureChoice{file, record.chunk, record.name});
            }
        }
    }
    return out;
}

} // namespace th::app
