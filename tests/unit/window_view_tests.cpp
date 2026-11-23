// What the window document draws of a window, free of Qt: the rectangles in
// the design space, the controls that show, the control under a point, the
// pictures of a control and the eight pieces of a frame.

#include "layout_builders.hpp"
#include "test_env.hpp"
#include "window_view.hpp"

#include <th/container/pack.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

using namespace th;
using namespace th::test;
using namespace th::test::layouts;

namespace {

ui::Layout testLayout(const Bytes& pack)
{
    const Result<container::Pack> opened = container::Pack::fromMemory(pack, "Interface.prp");
    REQUIRE(opened);
    const ui::LayoutLoader loader(*opened);
    Result<ui::Layout> layout = loader.load(loader.layouts().front());
    REQUIRE(layout);
    return std::move(*layout);
}

} // namespace

TEST_CASE("the controls of a window are laid out by their alignment fields in file order", "[window]")
{
    const Bytes pack = interfacePack({testWindow()});
    const ui::Layout layout = testLayout(pack);
    const std::vector<app::ViewControl> controls = app::viewControls(layout);
    // the panel, its label, its image, its memo and the scroll bar of the memo
    REQUIRE(controls.size() == 5);
    CHECK(controls[0].control->name == "Pnl");
    CHECK(controls[0].parent == app::ViewControl::kNoParent);
    // mode 1 across with no left percent: at 0, not at its pixel 10; mode 2
    // down with no bottom percent: its 200 on the bottom of 1 080, not at 20
    CHECK(controls[0].rect.left == 0);
    CHECK(controls[0].rect.top == 880);
    CHECK(controls[0].rect.width == 300);
    // the label, mode 3 across with a left percent of 50: from 150 to the
    // right edge of the panel; down by its pixel fields
    CHECK(controls[1].across.start == 150);
    CHECK(controls[1].across.size == 150);
    CHECK(controls[1].rect.left == 150);
    CHECK(controls[1].rect.top == 880);
    // no alignment fields: the pixel fields, added to the place of the parent
    CHECK(controls[2].control->name == "Pic");
    CHECK(controls[2].parent == 0);
    CHECK(controls[2].depth == 1);
    CHECK(controls[2].rect.left == 5);
    CHECK(controls[2].rect.top == 880);
    CHECK(controls[4].control->name == "VScrollBar");
    CHECK(controls[4].parent == 3);
    CHECK(controls[4].rect.top == 940);
    CHECK(app::placedElsewhere(controls) == 2);
    // the image carries no field 27: it does not show, and neither would its children
    CHECK(controls[0].shown);
    CHECK_FALSE(controls[2].ownVisible);
    CHECK_FALSE(controls[2].shown);

    // a click takes the last control drawn under it among those that show
    CHECK(app::controlAt(controls, 280, 1000, false) == 0u);
    CHECK(app::controlAt(controls, 200, 890, false) == 1u); // the label, drawn after the panel
    CHECK(app::controlAt(controls, 20, 890, false) == 0u);
    CHECK(app::controlAt(controls, 20, 890, true) == 2u);   // the hidden image lies there
    CHECK(app::controlAt(controls, 15, 1000, false) == 4u); // the scroll bar of the memo
    CHECK_FALSE(app::controlAt(controls, 5, 5, true));
}

TEST_CASE("a control of no size is a point, and field 154 = 1 keeps a control off the PC", "[window]")
{
    const Bytes pack = interfacePack(
        {layoutRecord("[16281]0\\0", "Win", {consoleLabel("Hint", 1), consoleLabel("Pc", 2), sizelessModel("Logo")})});
    const ui::Layout layout = testLayout(pack);
    const std::vector<app::ViewControl> controls = app::viewControls(layout);
    REQUIRE(controls.size() == 3);
    CHECK(controls[0].consoleOnly);
    CHECK_FALSE(controls[0].shown);
    CHECK(controls[0].ownVisible);
    CHECK_FALSE(controls[1].consoleOnly);
    CHECK(controls[1].shown);
    // centred across, 20 % down: the middle of a box of 120
    CHECK_FALSE(controls[2].sized);
    CHECK(controls[2].across.start == 960);
    CHECK(controls[2].down.start == 216);
    CHECK(controls[2].rect.left == 900);
    CHECK(controls[2].rect.top == 156);
    CHECK(controls[2].rect.width == app::kUnsizedBox);
}

TEST_CASE("a control draws the frame of 50 and the ground of 51 where they carry a chunk", "[window]")
{
    const Bytes pack = interfacePack({testWindow()});
    const ui::Layout layout = testLayout(pack);
    // the panel names its frame by name alone in 50 and with the chunk in 54:
    // the game draws neither (OptionsPnl at gates 8 and 10)
    CHECK(app::drawnPictures(layout.roots.front()).empty());
    CHECK(ui::pictureDrawnText(layout.roots.front(), 50) ==
          "not drawn: a name alone, the game draws a reference with its chunk");
    CHECK(ui::pictureDrawnText(layout.roots.front(), 54) == "not drawn: the game draws 50");
    // an image draws its picture stretched where the reference carries its
    // chunk (all 332 of the game do), nothing of a name alone
    CHECK(app::drawnPictures(layout.roots.front().children[1]).empty());
    const Bytes picturePack =
        interfacePack({layoutRecord("[16281]0\\0", "Win", {imageRecord("Pic", "[X]IMG\\0", "Frame.TIF")})});
    const ui::Layout pictureLayout = testLayout(picturePack);
    const std::vector<app::PictureUse> image = app::drawnPictures(pictureLayout.roots.front());
    REQUIRE(image.size() == 1);
    CHECK(image[0].field == 50);
    CHECK(image[0].fill == app::PictureFill::Stretch);
    CHECK(app::drawnPictures(layout.roots.front().children[0]).empty()); // a label draws its text alone

    const app::TextLook look = app::textLook(layout.roots.front().children[0]);
    CHECK(look.font == "Subtitle");
    CHECK(look.height == 40);
    CHECK(look.colour == 0xFFFFFFu);
    // 28 of the style is 2 and 53 is absent: the text stands left
    CHECK(look.align == app::TextAlign::Left);
}

TEST_CASE("a frame is eight pieces: four corners at their size and four edges stretched", "[window]")
{
    const std::optional<std::array<std::string, 8>> names = app::framePieceNames("Main_Window_Frame.TIF[0]");
    REQUIRE(names);
    CHECK((*names)[0] == "Main_Window_Frame.TIF[0]");
    CHECK((*names)[7] == "Main_Window_Frame.TIF[7]");
    CHECK((*app::framePieceNames("MainInt_ButStretch2.TIF[9]"))[7] == "MainInt_ButStretch2.TIF[16]");
    CHECK_FALSE(app::framePieceNames("Text_Black35%.TIF"));
    CHECK_FALSE(app::framePieceNames("Odd[x]"));

    // the pieces of Main_Window_Frame.TIF, and those of a row of three
    const std::array<app::PictureSize, 8> frame{
        {{56, 50}, {402, 50}, {56, 50}, {56, 402}, {56, 402}, {56, 50}, {402, 50}, {56, 50}}};
    CHECK(app::isFrame(frame));
    const std::array<app::PictureSize, 8> row{
        {{28, 43}, {136, 43}, {32, 43}, {28, 43}, {136, 43}, {32, 43}, {28, 43}, {136, 43}}};
    CHECK_FALSE(app::isFrame(row));

    const std::array<app::DesignRect, 8> rects = app::frameRects(app::DesignRect{100, 0, 600, 1080}, frame);
    CHECK(rects[0].left == 100);
    CHECK(rects[0].width == 56);
    CHECK(rects[1].left == 156);
    CHECK(rects[1].width == 488);
    CHECK(rects[2].left == 644);
    CHECK(rects[3].top == 50);
    CHECK(rects[3].height == 980);
    CHECK(rects[7].top == 1030);
    CHECK(rects[7].left == 644);
}

TEST_CASE("a button and a root of a menu are framed by their chunks, a text set by 63", "[window]")
{
    const Bytes pack = interfacePack(
        {layoutRecord("[16281]0\\0", "Win",
                      {menuRootRecord({buttonRecord("Btn"), framedButtonRecord("Framed", 2),
                                       framedButtonRecord("Left", std::nullopt), framedButtonRecord("Mid", 1)},
                                      1),
                       menuRootRecord({}, std::nullopt)})});
    const ui::Layout layout = testLayout(pack);
    // a button naming its pictures alone draws its text alone
    const ui::Control& plain = layout.roots[0].children[0];
    CHECK(app::drawnPictures(plain).empty());
    CHECK(plain.reference(54) != nullptr);
    // one with chunks in 50 and 51: its ground inside its frame; 55 is not drawn
    const std::vector<app::PictureUse> framed = app::drawnPictures(layout.roots[0].children[1]);
    REQUIRE(framed.size() == 2);
    CHECK(framed[0].field == 51);
    CHECK(framed[0].fill == app::PictureFill::Inside);
    CHECK(framed[1].field == 50);
    CHECK(framed[1].fill == app::PictureFill::Frame);
    CHECK(ui::pictureDrawnText(layout.roots[0].children[1], 50) == "drawn: the frame");
    CHECK(ui::pictureDrawnText(layout.roots[0].children[1], 51) == "drawn: the ground");
    CHECK(ui::pictureDrawnText(layout.roots[0].children[1], 54) == "no picture");
    CHECK(ui::pictureDrawnText(layout.roots[0].children[1], 55) == "not drawn: the game draws 51");
    CHECK(app::textLook(layout.roots[0].children[1]).align == app::TextAlign::Right);
    CHECK(app::textLook(layout.roots[0].children[2]).align == app::TextAlign::Left);
    CHECK(app::textLook(layout.roots[0].children[3]).align == app::TextAlign::Centre);
    // field 63 of a panel does not say: both roots draw the frame of 50 (a
    // chunk), neither the ground of 51 (a name alone) nor 54 and 55
    for (const ui::Control& root : layout.roots) {
        const std::vector<app::PictureUse> panel = app::drawnPictures(root);
        REQUIRE(panel.size() == 1);
        CHECK(panel[0].field == 50);
        CHECK(panel[0].fill == app::PictureFill::Frame);
    }
    const std::array<app::PictureSize, 8> frame{
        {{56, 50}, {402, 50}, {56, 50}, {56, 402}, {56, 402}, {56, 50}, {402, 50}, {56, 50}}};
    const app::DesignRect inside = app::insideFrame(app::DesignRect{1210, -20, 550, 1130}, frame);
    CHECK(inside.left == 1266);
    CHECK(inside.top == 30);
    CHECK(inside.width == 438);
    CHECK(inside.height == 1030);
}

TEST_CASE("a mark <I=n> of a text is a run of its own", "[window]")
{
    const std::vector<app::TextRun> back = app::textRuns("<I=11> Back");
    REQUIRE(back.size() == 2);
    CHECK(back[0].icon == 11);
    CHECK(back[1].icon == -1);
    CHECK(back[1].text == " Back");
    const std::vector<app::TextRun> two = app::textRuns("Press <I=3><I=14> now");
    REQUIRE(two.size() == 4);
    CHECK(two[0].text == "Press ");
    CHECK(two[1].icon == 3);
    CHECK(two[2].icon == 14);
    CHECK(two[3].text == " now");
    // no number, no closing bracket: words
    REQUIRE(app::textRuns("a <I=x> b <I=12").size() == 1);
    CHECK(app::textRuns("a <I=x> b <I=12")[0].text == "a <I=x> b <I=12");
    CHECK(app::textRuns("").empty());
}

namespace {

app::WindowSource sourceOf(const std::filesystem::path& root, const std::string& pack, const std::string& chunk)
{
    app::WindowSource source;
    source.pack = root / "Resources" / pack;
    source.chunk = chunk;
    source.gameRoot = root;
    source.open = [](const std::filesystem::path& path) -> Result<std::shared_ptr<const container::Pack>> {
        Result<container::Pack> pack = container::Pack::open(path);
        if (!pack) {
            return pack.error();
        }
        return std::make_shared<const container::Pack>(std::move(*pack));
    };
    return source;
}

const app::ViewControl& named(const app::OpenWindow& window, std::string_view name)
{
    for (const app::ViewControl& view : window.controls) {
        if (view.control->name == name) {
            return view;
        }
    }
    FAIL("no control " << name);
    return window.controls.front();
}

size_t indexOf(const app::OpenWindow& window, std::string_view name)
{
    return static_cast<size_t>(&named(window, name) - window.controls.data());
}

} // namespace

TEST_CASE("the window Options laid out where the game showed it at 1920 x 1080", "[window][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    app::OpenWindow patch;
    REQUIRE(app::readWindow(sourceOf(root, "Interface Patch.prp", "[29081]0\\19"), patch));
    CHECK(patch.layout.name == "Options");
    REQUIRE(patch.controls.size() == 20);
    CHECK(patch.readByGame);
    // the column 7 % from the right, the buttons at 40, 46 and 52 % plus 10,
    // Back 15 % from the right of the column, the logo about 20 %
    CHECK(named(patch, "OptionsPnl").rect.left == 1185);
    CHECK(named(patch, "Column").rect.left == 1210);
    CHECK(named(patch, "Column").rect.top == -20);
    CHECK(named(patch, "AudioBtn").rect.top == 442);
    CHECK(named(patch, "DisplayBtn").rect.top == 506);
    CHECK(named(patch, "ControlsBtn").rect.top == 571);
    CHECK(named(patch, "BackBtn").rect.left == 1395);
    CHECK(named(patch, "BackBtn").rect.top == 927);
    CHECK(named(patch, "OverlordLogo").rect.left == 1485 - app::kUnsizedBox / 2);
    CHECK(named(patch, "OverlordLogo").rect.top == 216 - app::kUnsizedBox / 2);
    CHECK(app::placedElsewhere(patch.controls) == 7);
    // shown on the PC: the three buttons; kept to the console: the save device
    CHECK(named(patch, "ControlsBtn").shown);
    CHECK_FALSE(named(patch, "SaveDeviceBtn").shown);
    CHECK(named(patch, "SaveDeviceBtn").consoleOnly);
    // nothing of OptionsPnl (a name alone in 50 and 51) nor of a button of the
    // column; Column: the ground 51 names inside the frame of eight pieces 50 names
    CHECK(patch.pictures[indexOf(patch, "OptionsPnl")].empty());
    CHECK(patch.pictures[indexOf(patch, "AudioBtn")].empty());
    CHECK(patch.pictures[indexOf(patch, "BackBtn")].empty());
    const std::vector<app::DrawnPicture>& column = patch.pictures[indexOf(patch, "Column")];
    REQUIRE(column.size() == 2);
    CHECK(column[0].use.field == 51);
    CHECK(column[0].name == "Text_Black35%.TIF");
    CHECK(column[1].use.field == 50);
    CHECK(column[1].frame);
    CHECK(column[1].keys[7] == "Interface.prp|[MAIN_FRAMES]IMG\\7");
    CHECK(patch.images.at(column[1].keys[0]).rgba.size() == 56u * 50u * 4u);
    CHECK(patch.otherPack == "Interface.prp");
    CHECK(patch.difference.removed == 1);
    CHECK(patch.fonts.contains("title"));
    // the buttons centred (63 = 1), Back right (2), the title centred (53 = 1)
    CHECK(app::textLook(*named(patch, "AudioBtn").control).align == app::TextAlign::Centre);
    CHECK(app::textLook(*named(patch, "BackBtn").control).align == app::TextAlign::Right);
    CHECK(app::textLook(*named(patch, "Options").control).align == app::TextAlign::Centre);
}

TEST_CASE("the display options drawn as the game showed them at the tenth gate", "[window][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    app::OpenWindow window;
    REQUIRE(app::readWindow(sourceOf(root, "Interface Patch.prp", "[29081]0\\56"), window));
    REQUIRE(window.layout.name == "DisplayOptions");
    // the root panel, 63 = 1, draws the Dark2 frame of 50 and the ground of 51
    // inside it (54 and 55 name Main_Window_Frame.TIF[0] and Text_Black35%.TIF)
    const app::ViewControl& panel = named(window, "DisplayPnl");
    CHECK(panel.rect.left == 410);
    CHECK(panel.rect.top == 240);
    CHECK(panel.rect.width == 1100);
    CHECK(panel.rect.height == 600);
    const std::vector<app::DrawnPicture>& drawn = window.pictures[indexOf(window, "DisplayPnl")];
    REQUIRE(drawn.size() == 2);
    CHECK(drawn[0].use.field == 51);
    CHECK(drawn[0].name == "Main_Window_Frame_Dark2_Text.TIF");
    CHECK(drawn[0].resolved);
    CHECK(drawn[1].use.field == 50);
    CHECK(drawn[1].name == "Main_Window_Frame_Dark2.TIF[0]");
    CHECK(drawn[1].frame);
    // Accept (no 63) left, Back (2) right, Brightness (53 = 2) right, the title (1) centred
    CHECK(window.pictures[indexOf(window, "AcceptBtn")].empty());
    CHECK(window.pictures[indexOf(window, "BackBtn")].empty());
    CHECK(app::textLook(*named(window, "AcceptBtn").control).align == app::TextAlign::Left);
    CHECK(app::textLook(*named(window, "BackBtn").control).align == app::TextAlign::Right);
    CHECK(app::textLook(*named(window, "BrightnessLbl").control).align == app::TextAlign::Right);
    CHECK(app::textLook(*named(window, "SubtitlesLbl").control).align == app::TextAlign::Right);
    CHECK(app::textLook(*named(window, "Options").control).align == app::TextAlign::Centre);
    // the rectangles the frame of the gate measured: Brightness 498 to 872, Back to 1 422
    CHECK(named(window, "BrightnessLbl").rect.left == 498);
    CHECK(named(window, "BrightnessLbl").rect.left + named(window, "BrightnessLbl").rect.width == 872);
    CHECK(named(window, "AcceptBtn").rect.left == 498);
    CHECK(named(window, "BackBtn").rect.left + named(window, "BackBtn").rect.width == 1422);
    // the ems the frame of the gate fits the fonts of the game at: Brightness
    // 36 (its height 38), the title 57 (60), Back 27 (no height, 38 high)
    CHECK(app::textEm(app::textLook(*named(window, "BrightnessLbl").control)) == 36);
    CHECK(app::textEm(app::textLook(*named(window, "Options").control)) == 57);
    CHECK(app::textLook(*named(window, "BackBtn").control).height == 0);
    CHECK(app::textEm(app::textLook(*named(window, "BackBtn").control)) == 27);
}

TEST_CASE("the fields of a control say where the game places it, the base copy says it is not read", "[window][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    app::OpenWindow patch;
    REQUIRE(app::readWindow(sourceOf(root, "Interface Patch.prp", "[29081]0\\19"), patch));
    const std::vector<app::FieldRow> rows = app::fieldRows(patch, *named(patch, "OptionsPnl").control, {});
    std::map<std::string, std::string> rowNotes;
    for (const app::FieldRow& row : rows) {
        if (row.path == "23") {
            CHECK(row.value == "706");
        }
        if (!row.note.empty()) {
            rowNotes[row.path] = row.note;
        }
    }
    // the place the game uses, and what it draws of each picture field
    CHECK(rowNotes == std::map<std::string, std::string>{
                          {"23", "not what the game uses: it places 1185 by alignWidth 2"},
                          {"50", "not drawn: a name alone, the game draws a reference with its chunk"},
                          {"51", "not drawn: a name alone, the game draws a reference with its chunk"},
                          {"54", "not drawn: the game draws 50"},
                          {"55", "not drawn: the game draws 51"}});
    const auto noteOf = [&patch](std::string_view control, std::string_view path) {
        for (const app::FieldRow& row : app::fieldRows(patch, *named(patch, control).control, {})) {
            if (row.path == path) {
                return row.note;
            }
        }
        return std::string("no field");
    };
    CHECK(noteOf("Column", "50") == "drawn: the frame");
    CHECK(noteOf("Column", "51") == "drawn: the ground");
    CHECK(noteOf("AudioBtn", "64") ==
          "not drawn: the highlighted state, which the game shows by the colour of the text");
    CHECK(noteOf("AudioBtn", "78") == "not known: the selected state");
    CHECK(noteOf("BackBtn", "63") == "the text stands right");
    CHECK(noteOf("Options", "53") == "the text stands centred");
    CHECK(noteOf("X360BackGroupPnl", "51") == "no picture");
    std::vector<std::string> notes = app::windowNotes(patch);
    CHECK(notes.front().find("Interface.prp carries this window too") == 0);
    CHECK(notes[1].find("7 of the 20 controls stand elsewhere") != std::string::npos);

    app::OpenWindow base;
    REQUIRE(app::readWindow(sourceOf(root, "Interface.prp", "[16281]0\\19"), base));
    CHECK(base.layout.name == "Options");
    CHECK_FALSE(base.readByGame);
    notes = app::windowNotes(base);
    CHECK(notes[1] == "The game reads the copy of Interface Patch.prp: this copy is shown and takes no edit.");
}
