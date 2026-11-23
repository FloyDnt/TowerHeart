#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The window layouts of the interface packs. Item 39 of Interface.prp and of
// Interface Patch.prp holds one record per window, and a window is a tree of
// controls: panels, labels, buttons, pictures, memos, list boxes, scroll bars,
// a 3D model here and there. Every control keeps its place in a 1920 x 1080
// design space, the pictures it is drawn with, its font and the key of its
// text in the string tables; the children of a control sit in a wrapped record
// list of their own.
namespace th::ui {

/// Record classes of the layouts. Every control is (x,0,113,0); the first
/// byte tells the type of the control.
namespace recordClass {
inline constexpr std::array<u8, 4> kLayout{35, 0, 113, 0};     // one window, a record of item 39
inline constexpr std::array<u8, 4> kPanel{4, 0, 113, 0};       // a framed group of controls
inline constexpr std::array<u8, 4> kLabel{8, 0, 113, 0};       // one line of text
inline constexpr std::array<u8, 4> kButton{10, 0, 113, 0};     // a button with a caption
inline constexpr std::array<u8, 4> kListBox{21, 0, 113, 0};    // a scrolling list of rows
inline constexpr std::array<u8, 4> kVScrollBar{23, 0, 113, 0}; // the scroll bar of a memo or a list
inline constexpr std::array<u8, 4> kEdit{25, 0, 113, 0};       // a text input
inline constexpr std::array<u8, 4> kGauge{26, 0, 113, 0};      // a health or mana gauge
inline constexpr std::array<u8, 4> kMemo{29, 0, 113, 0};       // several lines of text
inline constexpr std::array<u8, 4> kImage{30, 0, 113, 0};      // one picture
inline constexpr std::array<u8, 4> kEffect{34, 0, 113, 0};     // a particle effect drawn in the window
inline constexpr std::array<u8, 4> kModel{38, 0, 113, 0};      // a 3D model with an animation
inline constexpr std::array<u8, 4> kTabControl{42, 0, 113, 0}; // a row of tabs, each with a page of controls
inline constexpr std::array<u8, 4> kHScrollBar{43, 0, 113, 0}; // a slider

[[nodiscard]] inline bool isLayout(const std::array<u8, 4>& flag)
{
    return flag == kLayout;
}

/// Whether the class bytes name a control of a window.
[[nodiscard]] inline bool isControl(const std::array<u8, 4>& flag)
{
    return flag[1] == 0 && flag[2] == 113 && flag[3] == 0 && flag != kLayout;
}
} // namespace recordClass

/// The type of a control, read off its class bytes. The names follow the type
/// names of the engine (TintPanel, TintLabel, TintMemo and so on) without
/// the prefix.
enum class ControlKind : u8
{
    Panel,
    Label,
    Button,
    ListBox,
    VScrollBar,
    Edit,
    Gauge,
    Memo,
    Image,
    Effect,
    Model,
    TabControl,
    HScrollBar,
    Unknown
};

[[nodiscard]] ControlKind controlKind(const std::array<u8, 4>& flag);
[[nodiscard]] const char* controlKindName(ControlKind kind);

/// Field ids of a layout record.
namespace layoutField {
inline constexpr u32 kPayload = 1;    // list {30 -> {1 -> root controls}}
inline constexpr u32 kRoots = 30;     // the wrapped list of the root controls
inline constexpr u32 kRootList = 1;   // the records themselves
inline constexpr u32 kEndMarker = 19; // i32 -1
inline constexpr u32 kChunk = 20;     // "[16281]0\1"
inline constexpr u32 kName = 21;      // the name of the window, AnnounceWin
inline constexpr u32 kGlobalId = 22;  // the global id every namespace record carries
inline constexpr u32 kFlag = 23;      // one byte, 1 on every record of the game
} // namespace layoutField

/// Field ids every control shares. Position and size are integers of the
/// design space; a missing left or top reads as zero, which is how the game
/// treats an absent field.
namespace controlField {
inline constexpr u32 kChildren = 20; // wrapped list of the controls inside this one
inline constexpr u32 kName = 22;     // the name of the control
inline constexpr u32 kLeft = 23;     // relative to the parent
inline constexpr u32 kTop = 24;
inline constexpr u32 kWidth = 25;
inline constexpr u32 kHeight = 26;
inline constexpr u32 kVisible = 27;     // one byte, 1 on nine controls in ten
inline constexpr u32 kSerial = 33;      // a running number of the editor
inline constexpr u32 kAlignWidth = 140; // 1 to 4, how the control follows the width of its parent
inline constexpr u32 kAlignHeight = 141;
inline constexpr u32 kTopOffset = 142; // pixels added to the edge a percent places
inline constexpr u32 kBottomOffset = 143;
inline constexpr u32 kLeftOffset = 144;
inline constexpr u32 kRightOffset = 145;
inline constexpr u32 kTopPercent = 146; // f32, a percentage of the size of the parent
inline constexpr u32 kBottomPercent = 147;
inline constexpr u32 kLeftPercent = 148;
inline constexpr u32 kRightPercent = 149;
inline constexpr u32 kWidthPercent = 150;
inline constexpr u32 kHeightPercent = 151;
inline constexpr u32 kPlatforms = 154; // 1 the console alone, 2 the PC alone; absent on both
inline constexpr u32 kTabPages = 61;   // tab control: the controls of its pages
inline constexpr u32 kScrollBar = 68;  // memo and list box: the scroll bar record
} // namespace controlField

/// The design space the coordinates live in: the farthest right edge and
/// bottom edge of any root control of the game.
inline constexpr i32 kDesignWidth = 1920;
inline constexpr i32 kDesignHeight = 1080;

/// Top level item of the packs the layouts sit in, and its field that holds
/// the window records, {1 -> records}.
inline constexpr u32 kLayoutItem = 39;
inline constexpr u32 kWindowList = 21;

/// A reference block of a control: {20 chunk, 21 name} for a record of a pack
/// (a picture, a model, an animation), {21 name} for a picture named without
/// its chunk, {20 name, 21 name} for a font, {20 text} for the text of a label
/// or a button, which is a key of the string tables (TAG@SCENE@ID) or a
/// literal.
struct Reference
{
    std::string chunk;
    std::string name;
    bool hasChunk = false;
    bool hasName = false;
};

/// What a reference of a control points at, decided by the type of the control
/// and the field it sits in.
enum class ReferenceKind : u8
{
    Picture,   // a picture record of a pack: class 152, 118, 119 or 61
    Font,      // one of the TrueType fonts of Language/ENGLISH, by stem
    Text,      // the text of the control: a key of the string tables or a literal
    Model,     // a model record of another pack
    Animation, // an animation record of another pack
    Effect,    // an effect record
    Unknown
};

[[nodiscard]] ReferenceKind referenceKind(ControlKind control, u32 fieldId);
[[nodiscard]] const char* referenceKindName(ReferenceKind kind);

/// Whether the text of a control is a key of the string tables rather than a
/// literal: TAG@SCENE@ID, two @ at least.
[[nodiscard]] bool isTextKey(std::string_view text);

/// One stored field of a control, read by its shape: four bytes are a number
/// kept both ways, one byte a byte, twelve bytes three floats, a length
/// prefixed printable text a string, a list of strings in 20 and 21 a
/// reference, a wrapped record list the children, any other list a list.
struct Field
{
    enum class Kind : u8
    {
        Number,
        Byte,
        Vec3,
        Text,
        Reference,
        Children,
        List,
        Raw
    };

    u32 id = 0;
    Kind kind = Kind::Raw;
    u64 size = 0;
    i32 asInt = 0;
    f32 asFloat = 0.0f;
    u8 byte = 0;
    Vec3 vec3;
    std::string text;
    Reference reference;
    /// The entries of a plain list (the text style block), read by their
    /// shape one level deep: numbers, bytes and texts.
    std::vector<Field> entries;
};

[[nodiscard]] const char* fieldKindName(Field::Kind kind);

struct Control
{
    std::array<u8, 4> flag{};
    ControlKind kind = ControlKind::Unknown;
    std::string name;
    /// Position inside the parent and size, design space pixels. A left or a
    /// top the record leaves out is zero; `hasLeft` / `hasTop` say which.
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
    bool hasLeft = false;
    bool hasTop = false;
    bool visible = false;
    i32 serial = 0;
    /// The field of the parent this control sits in: 20 for the contents,
    /// 61 for the pages of a tab control, 68 for the scroll bar of a memo or
    /// a list box. Zero for a root control.
    u32 parentField = 0;
    /// The place of the record in the list it sits in, 0 the first.
    size_t place = 0;
    /// The walk from the window record to this control: 1/30 for a root, then
    /// 20, 61 or 68 for every level, and per level the record by its name,
    /// #"OptionsPnl", or by its place, #@2, when another record of the same
    /// list carries the name. layoutWalk() puts the window in front of it.
    std::string walk;
    std::vector<Field> fields; // every field of the record, in file order
    std::vector<Control> children;

    [[nodiscard]] const Field* field(u32 fieldId) const;
    [[nodiscard]] std::optional<i32> number(u32 fieldId) const;
    /// The four bytes of a number field read as a float (the percents).
    [[nodiscard]] std::optional<f32> real(u32 fieldId) const;
    [[nodiscard]] const Reference* reference(u32 fieldId) const;
    /// The reference the type of the control reads as its text, when it has one.
    [[nodiscard]] const Reference* text() const;
    /// The reference the type of the control reads as its font, when it has one.
    [[nodiscard]] const Reference* font() const;
    /// This control and everything under it.
    [[nodiscard]] size_t count() const;
    /// Depth of the subtree: 1 for a leaf.
    [[nodiscard]] size_t depth() const;
};

/// What the game makes of a picture field of a control class, read off its
/// frames at the eighth and the tenth gate: of a panel and a button it drew
/// the frame of 50 and the ground of 51 where the reference carries its
/// chunk, nothing of a reference that names a picture alone, and never what
/// 54 and 55 name. A list, a memo and an edit are taken to follow it.
enum class PictureStanding : u8
{
    Drawn,    // 50 the frame, 51 the ground of a panel, button, list, memo, edit; 50 of an image
    NotDrawn, // 54 and 55 of those: the game draws 50 and 51
    NotKnown, // the highlighted and selected states of a button, the pieces of tabs, gauges and scroll bars
    None      // no picture field of the class
};

[[nodiscard]] PictureStanding pictureStanding(ControlKind kind, u32 fieldId);

/// The field the game draws in place of a field it does not draw: 50 for 54,
/// 51 for 55 of a panel, a button, a list, a memo and an edit; 0 for any other.
[[nodiscard]] u32 drawnInstead(ControlKind kind, u32 fieldId);

/// Whether the game draws the picture a field of the control names: a field
/// it draws, holding a reference with its chunk and its name.
[[nodiscard]] bool drawsPicture(const Control& control, u32 fieldId);

/// The same in words, for a reader: "drawn: the frame", "not drawn: a name
/// alone, the game draws a reference with its chunk", "not drawn: the game
/// draws 50", "not drawn: the highlighted state ...", "not known: the selected
/// state", "no picture" for a field holding the zero byte the game writes
/// where a control has none.
[[nodiscard]] std::string pictureDrawnText(const Control& control, u32 fieldId);

struct Layout
{
    std::string chunk;
    std::string name;
    u32 globalId = 0;
    u8 flag = 0; // field 23
    std::vector<Control> roots;
    /// The walk from the top list of the pack to the window record: item 39,
    /// field 21, then the record by its name, #"Options", or by its place,
    /// #@4, when another window of the pack carries the name. Set by
    /// LayoutLoader::load(); empty for a layout parsed on its own.
    std::string walk;

    [[nodiscard]] size_t controlCount() const;
    [[nodiscard]] size_t depth() const;
    /// First control of that name, depth first; null when there is none.
    [[nodiscard]] const Control* find(std::string_view controlName) const;
};

/// Reads one layout record of item 39.
[[nodiscard]] Result<Layout> parseLayout(ByteSpan file, const container::AssetRecord& record);

/// The step of a walk that names one record of a list of records: by its
/// name in the quote the name does not hold, #"Pnl" or #'Pnl', or by its
/// place, #@2, when another record of the list carries the name or the name
/// holds both quotes.
[[nodiscard]] std::string recordStep(std::string_view name, size_t place, bool nameShared);

/// The walk from the top list of the pack to a field of `control`, a control
/// of `layout`: the walk of the window, the walk of the control, the field
/// ("left", "23", "54/21:string"). Without a field it ends on the record.
[[nodiscard]] std::string layoutWalk(const Layout& layout, const Control& control, std::string_view field = {});

/// How two copies of one window differ (the window of the base pack and the
/// one the patch pack carries again): the controls are matched by the names
/// of the way down to them, a name two siblings carry by its turn among them.
struct LayoutDifference
{
    size_t added = 0;     // controls only the second copy holds
    size_t removed = 0;   // controls only the first copy holds
    size_t changed = 0;   // controls both hold whose own fields differ (children aside)
    size_t moved = 0;     // of the changed ones, those whose place or size differs
    size_t reordered = 0; // controls both hold at another place in their list

    [[nodiscard]] size_t differing() const { return added + removed + changed; }
};

[[nodiscard]] LayoutDifference compareLayouts(const Layout& first, const Layout& second);

/// The two axes a control is placed along: across by field 140, down by 141.
enum class Axis : u8
{
    Across,
    Down
};

/// How a control follows its parent along one axis, the value of 140 or 141.
enum class AlignMode : u8
{
    Pixels, // any other value: the pixel fields (6 controls across, 14 down)
    Near,   // 1: the near edge a percent and an offset from the near edge of the parent
    Far,    // 2: the far edge a percent and an offset from the far edge
    Both,   // 3: both edges so, the size between them
    Centre  // 4: the size of the pixel field, centred; percents and offsets aside
};

[[nodiscard]] AlignMode alignMode(const Control& control, Axis axis);

/// The fields of one axis: the mode, the edge and size in pixels, the offsets
/// and percents of the near and the far edge.
struct AxisFields
{
    u32 mode = 0;
    u32 start = 0; // 23 or 24
    u32 size = 0;  // 25 or 26
    u32 nearOffset = 0;
    u32 farOffset = 0;
    u32 nearPercent = 0;
    u32 farPercent = 0;
};

[[nodiscard]] const AxisFields& axisFields(Axis axis);

/// Where a control lies along one axis of its parent.
struct Span
{
    i32 start = 0;
    i32 size = 0;
};

/// The span the game gives the control along `axis` inside a parent `parent`
/// pixels long (the design space for a root). Near: start = parent * near
/// percent / 100 + near offset; Far: start = parent - (parent * far percent /
/// 100 + far offset) - size; Both: the start as Near and the end where Far
/// puts the far edge; Centre: (parent - size) / 2. The size is the pixel field
/// but for Both; an absent field reads 0; a pixel is the whole part. Proven at
/// 1920 x 1080 on the window Options by a frame of the game (modes 2, 3 and 4
/// across, 1 and 2 down). A 3D model without a size is a point: its middle.
[[nodiscard]] Span placeAlong(const Control& control, Axis axis, i32 parent);

/// Where the game puts a control at 1920 x 1080: its span along each axis
/// inside its parent by the rule (placeAlong), and the screen point of its
/// top left corner, that start added to the screen place of its parent; a
/// 3D model without a size is a point, its middle.
struct ControlPlace
{
    Span across;
    Span down;
    i32 screenLeft = 0;
    i32 screenTop = 0;
};

/// The place of `control` inside `parent`, the place of its parent, or the
/// design space for a root (null): the parent's size is its span, 0 for a
/// parent of no size.
[[nodiscard]] ControlPlace placeControl(const Control& control, const ControlPlace* parent);

/// What the game is known to draw of a picture field of the control, as one
/// word: "yes", "no" (a name alone, the zero byte, 54 or 55, 64 and 65 of a
/// button), "not known" (the selected state of a button, 77 and 78, the pieces
/// of tabs, gauges and scroll bars).
[[nodiscard]] const char* pictureDrawnWord(const Control& control, u32 fieldId);

/// Calls `visit` on every control of the layout, parents before children.
void forEachControl(const Layout& layout, const std::function<void(const Control&, size_t depth)>& visit);

/// The layouts of one pack: the records of item 39.
class LayoutLoader
{
public:
    explicit LayoutLoader(const container::Pack& pack);

    [[nodiscard]] const std::vector<container::AssetRecord>& layouts() const { return m_records; }
    [[nodiscard]] Result<Layout> load(const container::AssetRecord& record) const;
    /// Records named `wanted` (the name of the window, or its chunk).
    [[nodiscard]] std::vector<const container::AssetRecord*> find(std::string_view wanted) const;

private:
    const container::Pack* m_pack = nullptr;
    std::vector<container::AssetRecord> m_records;
};

/// The pictures of a pack a layout may name: the main list records of the
/// picture classes, by chunk and by name (case ignored). A reference without a
/// chunk is looked up by name; the chunks of the patch pack name records of
/// the base pack, so a caller indexes both.
class PictureIndex
{
public:
    PictureIndex() = default;
    explicit PictureIndex(const container::Pack& pack);

    /// Adds the pictures of another pack; the first pack wins on a clash.
    void add(const container::Pack& pack);

    [[nodiscard]] size_t size() const { return m_byChunk.size(); }
    /// The pack file and the record the reference resolves to, by chunk first
    /// and by name when the chunk is missing or unknown; null for none.
    struct Hit
    {
        const container::Pack* pack = nullptr;
        const container::AssetRecord* record = nullptr;
    };
    [[nodiscard]] std::optional<Hit> resolve(const Reference& reference) const;

private:
    std::vector<const container::Pack*> m_packs;
    std::unordered_map<std::string, Hit> m_byChunk;
    std::unordered_map<std::string, Hit> m_byName; // lower case
};

/// Whether the class bytes name a picture record a layout can draw.
[[nodiscard]] bool isPictureClass(const std::array<u8, 4>& flag);

} // namespace th::ui
