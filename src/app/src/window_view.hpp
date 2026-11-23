#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/interface/layout.hpp>
#include <th/project/chunk_index.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What the window document draws of a window of the interface, free of Qt:
// every control with its rectangle in the design space, placed by its
// alignment fields as the game places it, whether it shows, the pictures it
// is drawn with and the look of its text, the control under a point, and the
// eight rectangles of a frame. The rules are those the survey of the two
// interface packs and a frame of the game at 1920 x 1080 give; where neither
// says (the order of overlapping controls, the states of a button, the place
// at another resolution) the view takes the file and says so.
namespace th::app {

/// A rectangle of the 1920 x 1080 design space.
struct DesignRect
{
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;

    [[nodiscard]] bool contains(i32 x, i32 y) const
    {
        return x >= left && y >= top && x < left + width && y < top + height;
    }
    [[nodiscard]] bool empty() const { return width <= 0 || height <= 0; }
};

/// One control as the view lays it out, in file order: a parent before its
/// children, an earlier sibling and all below it before a later one, which is
/// the order the view draws them in.
struct ViewControl
{
    static constexpr size_t kNoParent = static_cast<size_t>(-1);

    const ui::Control* control = nullptr;
    size_t parent = kNoParent;
    size_t depth = 0;
    /// Its place inside its parent by the alignment fields (ui::placeControl),
    /// in a parent of the size the rule gave it, and on the screen.
    ui::ControlPlace place;
    ui::Span across;
    ui::Span down;
    /// That place added to the place of every control above it.
    DesignRect rect;
    /// The record carries no size (a 3D model): the place is its middle, and
    /// the view draws a box of its own size about it and says so.
    bool sized = true;
    /// Field 27 of the record, and the same of every control above it.
    bool ownVisible = false;
    /// Field 154 keeps it to the console: the PC does not show it.
    bool consoleOnly = false;
    /// It shows on the PC: its own field 27, not kept to the console, and the
    /// same of every control above it.
    bool shown = false;
};

/// The size the view gives a box of a 3D control whose record carries none.
inline constexpr i32 kUnsizedBox = 120;

[[nodiscard]] std::vector<ViewControl> viewControls(const ui::Layout& layout);

/// The controls whose place by the alignment fields is not the one their
/// pixel fields 23 to 26 give, in a parent the rule placed.
[[nodiscard]] size_t placedElsewhere(const std::vector<ViewControl>& controls);

/// The control a click at (x, y) of the design space selects: the last one
/// drawn there, among the controls that show, or among all of them while
/// the hidden controls are drawn; none on the empty space.
[[nodiscard]] std::optional<size_t> controlAt(const std::vector<ViewControl>& controls, i32 x, i32 y, bool hiddenToo);

/// How a picture of a control is drawn.
enum class PictureFill : u8
{
    Stretch, // over the whole rectangle of the control
    Inside,  // a background: inside the frame the control is drawn with, else over the whole rectangle
    Frame    // the first of eight pieces of a frame, when the pack holds them; else stretched
};

/// A picture a control is drawn with: the field that names it and its fill.
struct PictureUse
{
    u32 field = 0;
    ui::Reference reference;
    PictureFill fill = PictureFill::Stretch;
};

/// The pictures of the normal state of a control the game draws
/// (ui::drawsPicture), in the order they are drawn: of a panel, a button, a
/// list, a memo and an edit the ground of 51 inside the frame, then the frame
/// of 50, each where its reference carries a chunk; the picture (50) of an
/// image. Nothing of 54 and 55 nor of a reference naming a picture alone
/// (gate 10: OptionsPnl drew nothing, DisplayPnl and Column their 50 and 51);
/// none of a tab control, a gauge or a scroll bar.
[[nodiscard]] std::vector<PictureUse> drawnPictures(const ui::Control& control);

/// The names of the eight pieces of a frame that opens with `first`,
/// "Main_Window_Frame.TIF[0]" to "[7]"; none when the name carries no index.
[[nodiscard]] std::optional<std::array<std::string, 8>> framePieceNames(const std::string& first);

/// The width and height of a picture.
struct PictureSize
{
    i32 width = 0;
    i32 height = 0;
};

/// Whether eight pieces are laid out as a frame: three across the top of one
/// height, a left and a right side, three across the bottom, the corners as
/// wide as the sides, the two long edges of one length.
[[nodiscard]] bool isFrame(const std::array<PictureSize, 8>& pieces);

/// Where the eight pieces of a frame go on `rect`: the four corners at their
/// size, the top and bottom edges stretched between them across, the sides
/// stretched between them down.
[[nodiscard]] std::array<DesignRect, 8> frameRects(const DesignRect& rect, const std::array<PictureSize, 8>& pieces);

/// What a frame of these pieces leaves inside `rect`: the rectangle between
/// the corners.
[[nodiscard]] DesignRect insideFrame(const DesignRect& rect, const std::array<PictureSize, 8>& pieces);

/// Where a text stands across its control.
enum class TextAlign : u8
{
    Left,
    Centre,
    Right
};

/// How the text of a label, a button, a list, an edit or a memo is set:
/// the font by its stem, the height of its glyphs and its colour from the
/// style block (52 of a label, 62 of the others), its alignment from field 53
/// of a label and 63 of a button: absent left, 1 centred, 2 right (gate 10:
/// Accept left, Back and Brightness right, the titles centred). The text of a
/// list, a memo and an edit stands left: theirs is not seen.
struct TextLook
{
    std::string font;
    i32 height = 0;         // 31 of the style, design space pixels; 0 when it is not there
    u32 colour = 0xFFFFFFu; // 20 of the style, 0x00BBGGRR
    TextAlign align = TextAlign::Left;
};

[[nodiscard]] TextLook textLook(const ui::Control& control);

/// The em of a text as the game sets it, design space pixels: 0.95 of the
/// height of its style (the frames of gates 10 and 11 at 1920 x 1080 fit the
/// fonts of the game at 36 for 38, 43 for 45, 57 for 60 and 77 for 80); 27 for
/// a text whose style holds no height, whatever the height of the control
/// (Back of Options, 45 high, and of the display options, 38 high, both 27).
[[nodiscard]] int textEm(const TextLook& look);

/// The line of a key of the string tables in the language picked; null
/// when no table carries the key.
using StringLookup = std::function<const std::string*(std::string_view key)>;

/// The text a control shows: a key of the tables by its line (the key itself
/// when the tables lack it), a literal as it is; empty for a control without
/// text.
struct ShownText
{
    std::string text;
    std::string key; // empty for a literal
    bool resolved = true;
};

[[nodiscard]] ShownText shownText(const ui::Control& control, const StringLookup& lookup);

/// A piece of a text as it is set: words, or the icon a mark <I=n> stands
/// for (the picture [PCMOUSE_ICONS]IMG\n of PC Pack.prp; 11 is the red arrow
/// in front of Back).
struct TextRun
{
    std::string text;
    int icon = -1; // the n of the mark; -1 for words
};

/// The text cut at its marks <I=n>, in order; a "<I=" without a number and a
/// ">" stays words.
[[nodiscard]] std::vector<TextRun> textRuns(std::string_view text);

/// A picture decoded for the view: RGBA8 rows of `width` pixels.
struct WindowPicture
{
    i32 width = 0;
    i32 height = 0;
    Bytes rgba;
};

/// One picture a control is drawn with, resolved: the record it names, and
/// for a frame the eight pieces it opens.
struct DrawnPicture
{
    PictureUse use;
    bool resolved = false;
    bool frame = false; // the eight pieces were found and are laid out as a frame
    std::string name;   // the name of the record, else the name the reference carries
    /// Keys into OpenWindow::images: the first alone for a stretched picture.
    std::array<std::string, 8> keys;
    std::array<PictureSize, 8> sizes{};
};

/// A window read for the document: the layout, its controls laid out, the
/// pictures they are drawn with, the copy of the other pack and the fonts.
/// Not copied: the controls point into the layout.
struct OpenWindow
{
    OpenWindow() = default;
    OpenWindow(const OpenWindow&) = delete;
    OpenWindow& operator=(const OpenWindow&) = delete;

    std::filesystem::path packPath;
    std::string packName; // "Interface Patch.prp"
    ui::Layout layout;
    std::vector<ViewControl> controls;
    /// Per control, in the order of `controls`.
    std::vector<std::vector<DrawnPicture>> pictures;
    /// "<pack file>|<chunk>" -> the picture.
    std::map<std::string, WindowPicture> images;
    /// The packs the pictures are named in: this one first, then the base pack.
    std::vector<std::shared_ptr<const container::Pack>> packs;
    ui::PictureIndex pictureIndex;
    std::shared_ptr<const project::ChunkIndex> chunks;
    std::filesystem::path gameRoot;
    /// The other interface pack and its copy of the window, when it carries one.
    std::string otherPack;
    size_t otherCopies = 0;
    /// The game reads this copy: no other, or this is the copy of the patch
    /// pack (the game read the patch copy of Options at the eighth gate).
    bool readByGame = true;
    ui::LayoutDifference difference; // from the copy of the base pack to the copy of the patch
    /// The TrueType files of Language/ENGLISH by their stem in lower case.
    std::map<std::string, std::filesystem::path> fonts;
};

/// Where a window is read from.
struct WindowSource
{
    std::filesystem::path pack;
    std::string chunk;
    std::filesystem::path gameRoot;
    std::function<Result<std::shared_ptr<const container::Pack>>(const std::filesystem::path&)> open;
    std::shared_ptr<const project::ChunkIndex> chunks; // the models and animations of other packs; may be null
};

/// Reads the window `source` names into `out`: the layout, the copy the other
/// interface pack beside it carries, the pictures (decoded to RGBA8), the
/// frames and the fonts of the game. A worker does this, never the UI thread.
[[nodiscard]] Status readWindow(const WindowSource& source, OpenWindow& out);

/// One field of a control for the inspector of the document: its path, the
/// name the schema gives it, fact or hypothesis, its value and, for a
/// reference, what it resolves to; the entries of a style block below it.
struct FieldRow
{
    std::string path;
    std::string name;
    std::string standing; // "fact", "hypothesis", or "not named" for a field the schema leaves out
    std::string value;
    /// What the game makes of it where the field does not say: a pixel field
    /// the alignment fields override ("the game: 1185 by alignWidth 2").
    std::string note;
    std::vector<FieldRow> entries;
};

[[nodiscard]] std::vector<FieldRow> fieldRows(const OpenWindow& window, const ui::Control& control,
                                              const StringLookup& lookup);

/// What the document says it cannot know, and the copy of the other pack.
[[nodiscard]] std::vector<std::string> windowNotes(const OpenWindow& window);

} // namespace th::app
