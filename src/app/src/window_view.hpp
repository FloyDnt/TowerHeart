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
// every control with its rectangle in the design space, whether it shows,
// the pictures it is drawn with and the look of its text, the control under a
// point, and the eight rectangles of a frame. The rules are those the survey
// of the two interface packs gives; where the files say nothing (the order of
// overlapping controls, the states of a button, the place at another
// resolution) the view takes the file and says so.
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
    /// Its place and size added to the place of every control above it.
    DesignRect rect;
    /// The record carries no size (a 3D model): the view draws a box of its
    /// own size at the place and says so.
    bool sized = true;
    /// Field 27 of the record, and the same of every control above it.
    bool ownVisible = false;
    bool shown = false;
};

/// The size the view gives a box of a 3D control whose record carries none.
inline constexpr i32 kUnsizedBox = 120;

[[nodiscard]] std::vector<ViewControl> viewControls(const ui::Layout& layout);

/// The control a click at (x, y) of the design space selects: the last one
/// drawn there, among the controls that show, or among all of them while
/// the hidden controls are drawn; none on the empty space.
[[nodiscard]] std::optional<size_t> controlAt(const std::vector<ViewControl>& controls, i32 x, i32 y, bool hiddenToo);

/// How a picture of a control is drawn.
enum class PictureFill : u8
{
    Stretch, // over the whole rectangle of the control
    Frame    // the first of eight pieces of a frame, when the pack holds them; else stretched
};

/// A picture a control is drawn with: the field that names it and its fill.
struct PictureUse
{
    u32 field = 0;
    ui::Reference reference;
    PictureFill fill = PictureFill::Stretch;
};

/// The pictures of the normal state of a control, in the order they are
/// drawn: the background (55, or 51 when 55 names none), then the frame (54,
/// or 50) of a panel, a button, a list, a memo and an edit; the picture (50)
/// of an image. The highlighted and selected pictures of a button are not
/// drawn, and neither are those of a tab control, a gauge or a scroll bar.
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

/// How the text of a label, a button, a list, an edit or a memo is set:
/// the font by its stem, the height of its glyphs, its colour and its
/// alignment, from the style block (52 of a label, 62 of the others).
struct TextLook
{
    std::string font;
    i32 height = 0;         // 31 of the style, design space pixels; 0 when it is not there
    u32 colour = 0xFFFFFFu; // 20 of the style, 0x00BBGGRR
    i32 alignment = 1;      // 28 of the style: 1 centred, 2 left, 3 right (read off the data, not proven)
};

[[nodiscard]] TextLook textLook(const ui::Control& control);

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
    std::vector<FieldRow> entries;
};

[[nodiscard]] std::vector<FieldRow> fieldRows(const OpenWindow& window, const ui::Control& control,
                                              const StringLookup& lookup);

/// What the document says it cannot know, and the copy of the other pack.
[[nodiscard]] std::vector<std::string> windowNotes(const OpenWindow& window);

} // namespace th::app
