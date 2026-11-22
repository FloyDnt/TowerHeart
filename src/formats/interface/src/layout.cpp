#include <th/core/strings.hpp>
#include <th/interface/layout.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace th::ui {

namespace {

using container::AssetRecord;
using container::Entry;
using container::List;
using container::Record;

/// Nesting deeper than this is not a window of the game (the deepest one has
/// five levels); it stops a cyclic or corrupt record from recursing forever.
constexpr size_t kMaxDepth = 32;

/// An i32 length followed by that many printable characters, a trailing zero
/// allowed inside the count.
bool readText(ByteSpan file, const Entry& entry, std::string& out)
{
    if (entry.size() < 5 || entry.offset() + entry.size() > file.size()) {
        return false;
    }
    i32 length = 0;
    std::memcpy(&length, file.data() + entry.offset(), 4);
    if (length < 0 || static_cast<u64>(length) + 4 != entry.size()) {
        return false;
    }
    ByteSpan text = file.subspan(static_cast<size_t>(entry.offset()) + 4, static_cast<size_t>(length));
    size_t n = text.size();
    while (n > 0 && text[n - 1] == 0) {
        --n;
    }
    if (n == 0 || !str::isPrintableAscii(text.subspan(0, n))) {
        return false;
    }
    out.assign(asText(text.first(n)));
    return true;
}

/// The empty wrapped record list: a list of one entry holding an empty list.
bool emptyWrappedList(ByteSpan file, const Entry& entry)
{
    static constexpr u8 kEmpty[4] = {1, 1, 0, 0};
    return entry.size() == 4 && entry.offset() + 4 <= file.size() &&
           std::memcmp(file.data() + entry.offset(), kEmpty, 4) == 0;
}

/// A reference block: a list whose entries are 20 and 21 only, each a text.
bool readReference(ByteSpan file, const List& list, Reference& out)
{
    if (list.empty() || list.size() > 2) {
        return false;
    }
    Reference reference;
    for (const Entry& entry : list.entries) {
        std::string text;
        if (entry.id == 20 && !reference.hasChunk && readText(file, entry, text)) {
            reference.chunk = std::move(text);
            reference.hasChunk = true;
        } else if (entry.id == 21 && !reference.hasName && readText(file, entry, text)) {
            reference.name = std::move(text);
            reference.hasName = true;
        } else {
            return false;
        }
    }
    out = std::move(reference);
    return true;
}

/// The records of a wrapped list {1 -> records} when every one of them is a
/// control; nothing when the shape is anything else.
std::optional<std::vector<Record>> controlRecords(ByteSpan file, const List& wrapper)
{
    if (wrapper.size() != 1 || wrapper.entries.front().id != 1) {
        return std::nullopt;
    }
    const Entry& inner = wrapper.entries.front();
    std::vector<Record> out;
    if (inner.size() <= 1) {
        return out;
    }
    const std::optional<List> records = container::parseList(file, inner);
    if (!records) {
        return std::nullopt;
    }
    out.reserve(records->size());
    for (const Entry& e : records->entries) {
        std::optional<Record> record = container::parseRecord(file, e);
        if (!record || !recordClass::isControl(record->flag)) {
            return std::nullopt;
        }
        out.push_back(std::move(*record));
    }
    return out;
}

Result<Control> parseControl(ByteSpan file, const Record& record, u32 parentField, size_t depth);

/// An entry of a plain list: a number, a byte or a text, anything else raw.
Field readSimple(ByteSpan file, const Entry& entry)
{
    Field field;
    field.id = entry.id;
    field.size = entry.size();
    const size_t at = static_cast<size_t>(entry.offset());
    if (field.size == 4) {
        field.kind = Field::Kind::Number;
        std::memcpy(&field.asInt, file.data() + at, 4);
        std::memcpy(&field.asFloat, file.data() + at, 4);
    } else if (field.size == 1) {
        field.kind = Field::Kind::Byte;
        field.byte = file[at];
    } else if (readText(file, entry, field.text)) {
        field.kind = Field::Kind::Text;
    }
    return field;
}

/// Whether a field of a control holds controls: its contents, the pages of a
/// tab control, the scroll bar of a memo or a list box.
bool holdsControls(u32 fieldId)
{
    return fieldId == controlField::kChildren || fieldId == controlField::kTabPages ||
           fieldId == controlField::kScrollBar;
}

Result<Field> readField(ByteSpan file, const Entry& entry, std::vector<Control>& children, size_t depth)
{
    // the empty list of controls has the bytes of the number 257, the width of
    // 16 controls of the game and the serial of four: only the fields that
    // hold controls take it
    if (holdsControls(entry.id) && emptyWrappedList(file, entry)) {
        Field empty;
        empty.id = entry.id;
        empty.size = entry.size();
        empty.kind = Field::Kind::Children;
        return empty;
    }
    Field field = readSimple(file, entry);
    if (field.kind != Field::Kind::Raw) {
        return field;
    }
    const size_t at = static_cast<size_t>(entry.offset());
    // twelve bytes are the angles of a 3D model, unless they read as a text
    // block: {20 "10000"} is twelve bytes long as well
    const std::optional<List> list = container::parseList(file, entry);
    if (list && readReference(file, *list, field.reference)) {
        field.kind = Field::Kind::Reference;
        return field;
    }
    if (field.size == 12) {
        field.kind = Field::Kind::Vec3;
        std::memcpy(&field.vec3.x, file.data() + at, 4);
        std::memcpy(&field.vec3.y, file.data() + at + 4, 4);
        std::memcpy(&field.vec3.z, file.data() + at + 8, 4);
        return field;
    }
    if (!list) {
        return field;
    }
    if (std::optional<std::vector<Record>> records = controlRecords(file, *list)) {
        if (depth + 1 >= kMaxDepth) {
            return Error("the controls nest deeper than " + std::to_string(kMaxDepth) + " levels");
        }
        field.kind = Field::Kind::Children;
        size_t place = 0;
        for (const Record& child : *records) {
            Result<Control> control = parseControl(file, child, entry.id, depth + 1);
            if (!control) {
                return control.error();
            }
            control->place = place++;
            children.push_back(std::move(*control));
        }
        return field;
    }
    field.kind = Field::Kind::List;
    field.entries.reserve(list->size());
    for (const Entry& e : list->entries) {
        field.entries.push_back(readSimple(file, e));
    }
    return field;
}

Result<Control> parseControl(ByteSpan file, const Record& record, u32 parentField, size_t depth)
{
    Control control;
    control.flag = record.flag;
    control.kind = controlKind(record.flag);
    control.parentField = parentField;
    control.fields.reserve(record.list.size());
    for (const Entry& entry : record.list.entries) {
        Result<Field> field = readField(file, entry, control.children, depth);
        if (!field) {
            return field.error();
        }
        switch (field->id) {
        case controlField::kName:
            if (field->kind == Field::Kind::Text) {
                control.name = field->text;
            }
            break;
        case controlField::kLeft:
            if (field->kind == Field::Kind::Number) {
                control.left = field->asInt;
                control.hasLeft = true;
            }
            break;
        case controlField::kTop:
            if (field->kind == Field::Kind::Number) {
                control.top = field->asInt;
                control.hasTop = true;
            }
            break;
        case controlField::kWidth:
            if (field->kind == Field::Kind::Number) {
                control.width = field->asInt;
            }
            break;
        case controlField::kHeight:
            if (field->kind == Field::Kind::Number) {
                control.height = field->asInt;
            }
            break;
        case controlField::kVisible:
            if (field->kind == Field::Kind::Byte) {
                control.visible = field->byte != 0;
            }
            break;
        case controlField::kSerial:
            if (field->kind == Field::Kind::Number) {
                control.serial = field->asInt;
            }
            break;
        default: break;
        }
        control.fields.push_back(std::move(*field));
    }
    return control;
}

std::string lower(std::string_view text)
{
    return str::toLower(text);
}

/// Gives every control of `controls` and below its walk from the window
/// record; `prefix` is the walk of the list they share, "1/30" for the roots.
void assignWalks(std::vector<Control>& controls, const std::string& prefix, u32 parentField)
{
    std::unordered_map<std::string, size_t> names;
    for (const Control& control : controls) {
        if (control.parentField == parentField) {
            names[control.name] += 1;
        }
    }
    for (Control& control : controls) {
        if (control.parentField != parentField) {
            continue;
        }
        control.walk = prefix + "/" + recordStep(control.name, control.place, names[control.name] > 1);
        for (const u32 field : {controlField::kChildren, controlField::kTabPages, controlField::kScrollBar}) {
            assignWalks(control.children, control.walk + "/" + std::to_string(field), field);
        }
    }
}

} // namespace

std::string recordStep(std::string_view name, size_t place, bool nameShared)
{
    const bool doubleQuote = name.find('"') != std::string_view::npos;
    const bool singleQuote = name.find('\'') != std::string_view::npos;
    if (nameShared || name.empty() || (doubleQuote && singleQuote)) {
        return "#@" + std::to_string(place);
    }
    const char quote = doubleQuote ? '\'' : '"';
    return std::string("#") + quote + std::string(name) + quote;
}

std::string layoutWalk(const Layout& layout, const Control& control, std::string_view field)
{
    std::string out = layout.walk.empty() ? control.walk : layout.walk + "/" + control.walk;
    if (!field.empty()) {
        out += "/" + std::string(field);
    }
    return out;
}

ControlKind controlKind(const std::array<u8, 4>& flag)
{
    if (!recordClass::isControl(flag)) {
        return ControlKind::Unknown;
    }
    switch (flag[0]) {
    case 4: return ControlKind::Panel;
    case 8: return ControlKind::Label;
    case 10: return ControlKind::Button;
    case 21: return ControlKind::ListBox;
    case 23: return ControlKind::VScrollBar;
    case 25: return ControlKind::Edit;
    case 26: return ControlKind::Gauge;
    case 29: return ControlKind::Memo;
    case 30: return ControlKind::Image;
    case 34: return ControlKind::Effect;
    case 38: return ControlKind::Model;
    case 42: return ControlKind::TabControl;
    case 43: return ControlKind::HScrollBar;
    default: return ControlKind::Unknown;
    }
}

const char* controlKindName(ControlKind kind)
{
    switch (kind) {
    case ControlKind::Panel: return "Panel";
    case ControlKind::Label: return "Label";
    case ControlKind::Button: return "Button";
    case ControlKind::ListBox: return "ListBox";
    case ControlKind::VScrollBar: return "VScrollBar";
    case ControlKind::Edit: return "Edit";
    case ControlKind::Gauge: return "Gauge";
    case ControlKind::Memo: return "Memo";
    case ControlKind::Image: return "Image";
    case ControlKind::Effect: return "Effect";
    case ControlKind::Model: return "Model";
    case ControlKind::TabControl: return "TabControl";
    case ControlKind::HScrollBar: return "HScrollBar";
    case ControlKind::Unknown: break;
    }
    return "Control";
}

ReferenceKind referenceKind(ControlKind control, u32 fieldId)
{
    // read off the references of every control of the game: the chunk suffix
    // (IMG, OBJ, ANIM) names the record class, a bare name is a picture or one
    // of the three fonts, a {20 text} block the text
    const auto picture = [fieldId](std::initializer_list<u32> ids) {
        return std::find(ids.begin(), ids.end(), fieldId) != ids.end() ? ReferenceKind::Picture
                                                                       : ReferenceKind::Unknown;
    };
    switch (control) {
    case ControlKind::Panel: return picture({50, 51, 54, 55});
    case ControlKind::Label:
        if (fieldId == 50) {
            return ReferenceKind::Font;
        }
        return fieldId == 54 ? ReferenceKind::Text : ReferenceKind::Unknown;
    case ControlKind::Button:
        if (fieldId == 60) {
            return ReferenceKind::Font;
        }
        if (fieldId == 167) {
            return ReferenceKind::Text;
        }
        return picture({50, 51, 54, 55, 57, 64, 65, 77, 78, 168, 169});
    case ControlKind::ListBox:
    case ControlKind::Memo:
        if (fieldId == 60) {
            return ReferenceKind::Font;
        }
        return picture({50, 51, 54, 55, 67});
    case ControlKind::VScrollBar:
    case ControlKind::HScrollBar: return picture({50, 53, 55, 56, 61});
    case ControlKind::Edit:
        if (fieldId == 60) {
            return ReferenceKind::Font;
        }
        return picture({50, 51, 54, 55});
    case ControlKind::Gauge: return picture({65, 66, 67});
    case ControlKind::Image: return picture({50});
    case ControlKind::Effect: return fieldId == 83 ? ReferenceKind::Effect : ReferenceKind::Unknown;
    case ControlKind::Model:
        if (fieldId == 50) {
            return ReferenceKind::Animation;
        }
        return fieldId == 51 ? ReferenceKind::Model : ReferenceKind::Unknown;
    case ControlKind::TabControl:
        if (fieldId == 54) {
            return ReferenceKind::Font;
        }
        return picture({50, 51, 52, 60});
    case ControlKind::Unknown: break;
    }
    return ReferenceKind::Unknown;
}

const char* referenceKindName(ReferenceKind kind)
{
    switch (kind) {
    case ReferenceKind::Picture: return "picture";
    case ReferenceKind::Font: return "font";
    case ReferenceKind::Text: return "text";
    case ReferenceKind::Model: return "model";
    case ReferenceKind::Animation: return "animation";
    case ReferenceKind::Effect: return "effect";
    case ReferenceKind::Unknown: break;
    }
    return "reference";
}

namespace {

/// The classes whose 50 and 51 the game draws as a frame and a ground.
bool framedClass(ControlKind kind)
{
    return kind == ControlKind::Panel || kind == ControlKind::Button || kind == ControlKind::ListBox ||
           kind == ControlKind::Memo || kind == ControlKind::Edit;
}

/// What the picture of a drawn field is: the frame, the ground, the picture.
const char* drawnRole(ControlKind kind, u32 fieldId)
{
    if (kind == ControlKind::Image) {
        return "the picture";
    }
    return fieldId == 50 ? "the frame" : "the ground";
}

/// The pictures of the highlighted state of a button: not drawn, the game
/// shows that state by the colour of the text (gate 11, Display of Options
/// under the pointer, its 64 and 65 with their chunk).
bool highlightPicture(ControlKind kind, u32 fieldId)
{
    return kind == ControlKind::Button && (fieldId == 64 || fieldId == 65);
}

/// Why the game is not known to draw a field of a class.
const char* unknownRole(ControlKind kind, u32 fieldId)
{
    if (kind == ControlKind::Button && (fieldId == 77 || fieldId == 78)) {
        return "the selected state";
    }
    if (kind == ControlKind::TabControl || kind == ControlKind::Gauge || kind == ControlKind::VScrollBar ||
        kind == ControlKind::HScrollBar) {
        return "a piece of a control the view does not lay out";
    }
    return "never seen in a frame of the game";
}

} // namespace

PictureStanding pictureStanding(ControlKind kind, u32 fieldId)
{
    if (referenceKind(kind, fieldId) != ReferenceKind::Picture) {
        return PictureStanding::None;
    }
    if (kind == ControlKind::Image) {
        return PictureStanding::Drawn;
    }
    if (framedClass(kind) && (fieldId == 50 || fieldId == 51)) {
        return PictureStanding::Drawn;
    }
    return drawnInstead(kind, fieldId) != 0 || highlightPicture(kind, fieldId) ? PictureStanding::NotDrawn
                                                                               : PictureStanding::NotKnown;
}

u32 drawnInstead(ControlKind kind, u32 fieldId)
{
    if (!framedClass(kind)) {
        return 0;
    }
    return fieldId == 54 ? 50 : (fieldId == 55 ? 51 : 0);
}

bool drawsPicture(const Control& control, u32 fieldId)
{
    const Reference* reference = control.reference(fieldId);
    return pictureStanding(control.kind, fieldId) == PictureStanding::Drawn && reference != nullptr &&
           reference->hasChunk && reference->hasName;
}

std::string pictureDrawnText(const Control& control, u32 fieldId)
{
    const Reference* reference = control.reference(fieldId);
    if (reference == nullptr) {
        return "no picture";
    }
    switch (pictureStanding(control.kind, fieldId)) {
    case PictureStanding::Drawn:
        return drawsPicture(control, fieldId) ? std::string("drawn: ") + drawnRole(control.kind, fieldId)
                                              : "not drawn: a name alone, the game draws a reference with its chunk";
    case PictureStanding::NotDrawn:
        if (highlightPicture(control.kind, fieldId)) {
            return "not drawn: the highlighted state, which the game shows by the colour of the text";
        }
        return str::format("not drawn: the game draws {}", drawnInstead(control.kind, fieldId));
    case PictureStanding::NotKnown: return std::string("not known: ") + unknownRole(control.kind, fieldId);
    case PictureStanding::None: break;
    }
    return "no picture field";
}

const char* pictureDrawnWord(const Control& control, u32 fieldId)
{
    if (drawsPicture(control, fieldId)) {
        return "yes";
    }
    return pictureStanding(control.kind, fieldId) == PictureStanding::NotKnown && control.reference(fieldId) != nullptr
               ? "not known"
               : "no";
}

bool isTextKey(std::string_view text)
{
    return std::count(text.begin(), text.end(), '@') >= 2;
}

const char* fieldKindName(Field::Kind kind)
{
    switch (kind) {
    case Field::Kind::Number: return "number";
    case Field::Kind::Byte: return "byte";
    case Field::Kind::Vec3: return "vec3";
    case Field::Kind::Text: return "text";
    case Field::Kind::Reference: return "reference";
    case Field::Kind::Children: return "children";
    case Field::Kind::List: return "list";
    case Field::Kind::Raw: break;
    }
    return "raw";
}

const Field* Control::field(u32 fieldId) const
{
    for (const Field& one : fields) {
        if (one.id == fieldId) {
            return &one;
        }
    }
    return nullptr;
}

std::optional<i32> Control::number(u32 fieldId) const
{
    const Field* one = field(fieldId);
    if (one == nullptr || one->kind != Field::Kind::Number) {
        return std::nullopt;
    }
    return one->asInt;
}

std::optional<f32> Control::real(u32 fieldId) const
{
    const Field* one = field(fieldId);
    if (one == nullptr || one->kind != Field::Kind::Number) {
        return std::nullopt;
    }
    return one->asFloat;
}

const Reference* Control::reference(u32 fieldId) const
{
    const Field* one = field(fieldId);
    if (one == nullptr || one->kind != Field::Kind::Reference) {
        return nullptr;
    }
    return &one->reference;
}

const Reference* Control::text() const
{
    for (const Field& one : fields) {
        if (one.kind == Field::Kind::Reference && referenceKind(kind, one.id) == ReferenceKind::Text) {
            return &one.reference;
        }
    }
    return nullptr;
}

const Reference* Control::font() const
{
    for (const Field& one : fields) {
        if (one.kind == Field::Kind::Reference && referenceKind(kind, one.id) == ReferenceKind::Font) {
            return &one.reference;
        }
    }
    return nullptr;
}

size_t Control::count() const
{
    size_t total = 1;
    for (const Control& child : children) {
        total += child.count();
    }
    return total;
}

size_t Control::depth() const
{
    size_t deepest = 0;
    for (const Control& child : children) {
        deepest = std::max(deepest, child.depth());
    }
    return deepest + 1;
}

size_t Layout::controlCount() const
{
    size_t total = 0;
    for (const Control& root : roots) {
        total += root.count();
    }
    return total;
}

size_t Layout::depth() const
{
    size_t deepest = 0;
    for (const Control& root : roots) {
        deepest = std::max(deepest, root.depth());
    }
    return deepest;
}

namespace {

const Control* findIn(const std::vector<Control>& controls, std::string_view name)
{
    for (const Control& control : controls) {
        if (control.name == name) {
            return &control;
        }
        if (const Control* found = findIn(control.children, name)) {
            return found;
        }
    }
    return nullptr;
}

void visitAll(const std::vector<Control>& controls, size_t depth,
              const std::function<void(const Control&, size_t)>& visit)
{
    for (const Control& control : controls) {
        visit(control, depth);
        visitAll(control.children, depth + 1, visit);
    }
}

} // namespace

const Control* Layout::find(std::string_view controlName) const
{
    return findIn(roots, controlName);
}

AlignMode alignMode(const Control& control, Axis axis)
{
    switch (control.number(axisFields(axis).mode).value_or(0)) {
    case 1: return AlignMode::Near;
    case 2: return AlignMode::Far;
    case 3: return AlignMode::Both;
    case 4: return AlignMode::Centre;
    default: return AlignMode::Pixels;
    }
}

const AxisFields& axisFields(Axis axis)
{
    using namespace controlField;
    static const AxisFields across{kAlignWidth, kLeft, kWidth, kLeftOffset, kRightOffset, kLeftPercent, kRightPercent};
    static const AxisFields down{kAlignHeight, kTop, kHeight, kTopOffset, kBottomOffset, kTopPercent, kBottomPercent};
    return axis == Axis::Across ? across : down;
}

Span placeAlong(const Control& control, Axis axis, i32 parent)
{
    const AxisFields& f = axisFields(axis);
    // a pixel is the whole part of the edge; the margin keeps 431.99997 of a
    // float percent on 432
    constexpr double kMargin = 1e-3;
    const auto pixel = [](double value) { return static_cast<i32>(std::floor(value + kMargin)); };
    const double size = control.number(f.size).value_or(0);
    const double whole = parent;
    const double nearEdge =
        whole * control.real(f.nearPercent).value_or(0.0f) / 100.0 + control.number(f.nearOffset).value_or(0);
    const double farGap =
        whole * control.real(f.farPercent).value_or(0.0f) / 100.0 + control.number(f.farOffset).value_or(0);
    const i32 pixelSize = static_cast<i32>(size);
    switch (alignMode(control, axis)) {
    case AlignMode::Near: return Span{pixel(nearEdge), pixelSize};
    case AlignMode::Far: return Span{pixel(whole - farGap - size), pixelSize};
    case AlignMode::Both: {
        const i32 start = pixel(nearEdge);
        return Span{start, pixel(whole - farGap) - start};
    }
    case AlignMode::Centre: return Span{pixel((whole - size) / 2.0), pixelSize};
    case AlignMode::Pixels: break;
    }
    return Span{control.number(f.start).value_or(0), pixelSize};
}

ControlPlace placeControl(const Control& control, const ControlPlace* parent)
{
    ControlPlace out;
    out.across = placeAlong(control, Axis::Across, parent != nullptr ? parent->across.size : kDesignWidth);
    out.down = placeAlong(control, Axis::Down, parent != nullptr ? parent->down.size : kDesignHeight);
    out.screenLeft = (parent != nullptr ? parent->screenLeft : 0) + out.across.start;
    out.screenTop = (parent != nullptr ? parent->screenTop : 0) + out.down.start;
    return out;
}

void forEachControl(const Layout& layout, const std::function<void(const Control&, size_t depth)>& visit)
{
    visitAll(layout.roots, 0, visit);
}

Result<Layout> parseLayout(ByteSpan file, const AssetRecord& record)
{
    if (!recordClass::isLayout(record.record.flag)) {
        return Error("record " + record.chunk + " is " + record.record.flagText() + ", not a window layout");
    }
    Layout layout;
    layout.chunk = record.chunk;
    layout.name = record.name;
    const List& list = record.record.list;
    try {
        if (const Entry* id = list.find(layoutField::kGlobalId); id != nullptr && id->size() == 4) {
            layout.globalId = container::readU32(file, *id);
        }
        if (const Entry* flag = list.find(layoutField::kFlag); flag != nullptr && flag->size() == 1) {
            layout.flag = file[static_cast<size_t>(flag->offset())];
        }
    } catch (const ReadError& error) {
        return Error(std::string("layout ") + record.chunk + ": " + error.what());
    }
    const Entry* payload = list.find(layoutField::kPayload);
    if (payload == nullptr) {
        return Error("layout " + record.chunk + " has no field 1");
    }
    const std::optional<List> outer = container::parseList(file, *payload);
    if (!outer) {
        return Error("field 1 of layout " + record.chunk + " is not a list");
    }
    const Entry* roots = outer->find(layoutField::kRoots);
    if (roots == nullptr) {
        return Error("field 1 of layout " + record.chunk + " has no entry 30");
    }
    if (emptyWrappedList(file, *roots)) {
        return layout;
    }
    const std::optional<List> wrapper = container::parseList(file, *roots);
    if (!wrapper) {
        return Error("the root list of layout " + record.chunk + " is not a list");
    }
    std::optional<std::vector<Record>> records = controlRecords(file, *wrapper);
    if (!records) {
        return Error("the root list of layout " + record.chunk + " does not hold control records");
    }
    layout.roots.reserve(records->size());
    for (const Record& root : *records) {
        Result<Control> control = parseControl(file, root, 0, 0);
        if (!control) {
            return Error("layout " + record.chunk + ": " + control.error().message);
        }
        control->place = layout.roots.size();
        layout.roots.push_back(std::move(*control));
    }
    assignWalks(layout.roots, std::to_string(layoutField::kPayload) + "/" + std::to_string(layoutField::kRoots), 0);
    return layout;
}

LayoutLoader::LayoutLoader(const container::Pack& pack) : m_pack(&pack)
{
    for (const AssetRecord& record : pack.recordsOf(kLayoutItem)) {
        if (recordClass::isLayout(record.record.flag)) {
            m_records.push_back(record);
        }
    }
}

Result<Layout> LayoutLoader::load(const AssetRecord& record) const
{
    Result<Layout> layout = parseLayout(m_pack->bytes(), record);
    if (!layout) {
        return layout;
    }
    // the windows are the records of {1 -> records} in field 21 of item 39,
    // numbered in the order the loader lists them
    size_t place = 0;
    size_t sameName = 0;
    for (size_t i = 0; i < m_records.size(); ++i) {
        if (m_records[i].span.offset == record.span.offset) {
            place = i;
        }
        if (m_records[i].name == record.name) {
            ++sameName;
        }
    }
    layout->walk = str::format("{}/{}/{}", kLayoutItem, kWindowList, recordStep(record.name, place, sameName > 1));
    return layout;
}

std::vector<const AssetRecord*> LayoutLoader::find(std::string_view wanted) const
{
    std::vector<const AssetRecord*> out;
    for (const AssetRecord& record : m_records) {
        if (record.name == wanted || record.chunk == wanted) {
            out.push_back(&record);
        }
    }
    if (out.empty()) {
        for (const AssetRecord& record : m_records) {
            if (str::iequals(record.name, wanted)) {
                out.push_back(&record);
            }
        }
    }
    return out;
}

bool isPictureClass(const std::array<u8, 4>& flag)
{
    if (flag[1] != 0 || flag[2] != 65 || flag[3] != 0) {
        return false;
    }
    return flag[0] == 152 || flag[0] == 118 || flag[0] == 119 || flag[0] == 61;
}

PictureIndex::PictureIndex(const container::Pack& pack)
{
    add(pack);
}

void PictureIndex::add(const container::Pack& pack)
{
    m_packs.push_back(&pack);
    for (const AssetRecord& record : pack.assetRecords()) {
        if (!isPictureClass(record.record.flag)) {
            continue;
        }
        // findRecord hands out a pointer that lives as long as the pack: the
        // vector returned here does not
        const AssetRecord* stable = pack.findRecord(record.chunk);
        if (stable == nullptr) {
            continue;
        }
        const Hit hit{&pack, stable};
        m_byChunk.emplace(record.chunk, hit);
        if (!record.name.empty()) {
            m_byName.emplace(lower(record.name), hit);
        }
    }
}

std::optional<PictureIndex::Hit> PictureIndex::resolve(const Reference& reference) const
{
    if (reference.hasChunk) {
        if (const auto it = m_byChunk.find(reference.chunk); it != m_byChunk.end()) {
            return it->second;
        }
    }
    if (reference.hasName) {
        if (const auto it = m_byName.find(lower(reference.name)); it != m_byName.end()) {
            return it->second;
        }
    }
    return std::nullopt;
}

namespace {

/// Every control of a window by the names of the way down to it: the field
/// of the parent and the name per level, a name two siblings carry with its
/// turn among them.
void keyControls(const std::vector<Control>& controls, const std::string& prefix,
                 std::map<std::string, const Control*>& out)
{
    std::map<std::string, size_t> seen;
    for (const Control& control : controls) {
        const std::string step = std::to_string(control.parentField) + ":" + control.name;
        const size_t turn = seen[step]++;
        const std::string key = prefix + "/" + step + (turn == 0 ? std::string() : "#" + std::to_string(turn));
        out.emplace(key, &control);
        keyControls(control.children, key, out);
    }
}

bool sameValue(const Field& a, const Field& b)
{
    if (a.id != b.id || a.kind != b.kind || a.size != b.size) {
        return false;
    }
    switch (a.kind) {
    case Field::Kind::Number: return a.asInt == b.asInt;
    case Field::Kind::Byte: return a.byte == b.byte;
    case Field::Kind::Vec3: return a.vec3.x == b.vec3.x && a.vec3.y == b.vec3.y && a.vec3.z == b.vec3.z;
    case Field::Kind::Text: return a.text == b.text;
    case Field::Kind::Reference:
        return a.reference.chunk == b.reference.chunk && a.reference.name == b.reference.name &&
               a.reference.hasChunk == b.reference.hasChunk && a.reference.hasName == b.reference.hasName;
    case Field::Kind::List:
        return std::equal(a.entries.begin(), a.entries.end(), b.entries.begin(), b.entries.end(), sameValue);
    case Field::Kind::Children:
    case Field::Kind::Raw: break;
    }
    return true;
}

/// The fields of the control but its children, in file order.
std::vector<const Field*> ownFields(const Control& control)
{
    std::vector<const Field*> out;
    for (const Field& field : control.fields) {
        if (field.kind != Field::Kind::Children) {
            out.push_back(&field);
        }
    }
    return out;
}

bool sameFields(const Control& a, const Control& b)
{
    const std::vector<const Field*> first = ownFields(a);
    const std::vector<const Field*> second = ownFields(b);
    return a.flag == b.flag && std::equal(first.begin(), first.end(), second.begin(), second.end(),
                                          [](const Field* x, const Field* y) { return sameValue(*x, *y); });
}

} // namespace

LayoutDifference compareLayouts(const Layout& first, const Layout& second)
{
    std::map<std::string, const Control*> a;
    std::map<std::string, const Control*> b;
    keyControls(first.roots, {}, a);
    keyControls(second.roots, {}, b);
    LayoutDifference out;
    for (const auto& [key, control] : a) {
        const auto other = b.find(key);
        if (other == b.end()) {
            ++out.removed;
            continue;
        }
        const Control& c = *other->second;
        if (control->place != c.place) {
            ++out.reordered;
        }
        if (sameFields(*control, c)) {
            continue;
        }
        ++out.changed;
        if (control->left != c.left || control->top != c.top || control->width != c.width ||
            control->height != c.height) {
            ++out.moved;
        }
    }
    for (const auto& [key, control] : b) {
        if (!a.contains(key)) {
            ++out.added;
        }
    }
    return out;
}

} // namespace th::ui
