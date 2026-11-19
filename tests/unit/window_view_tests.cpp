// What the window document draws of a window, free of Qt: the rectangles in
// the design space, the controls that show, the control under a point, the
// pictures of a control and the eight pieces of a frame.

#include "layout_builders.hpp"
#include "test_env.hpp"
#include "window_view.hpp"

#include <th/container/pack.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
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

TEST_CASE("the controls of a window are laid out in the design space in file order", "[window]")
{
    const Bytes pack = interfacePack({testWindow()});
    const ui::Layout layout = testLayout(pack);
    const std::vector<app::ViewControl> controls = app::viewControls(layout);
    // the panel, its label, its image, its memo and the scroll bar of the memo
    REQUIRE(controls.size() == 5);
    CHECK(controls[0].control->name == "Pnl");
    CHECK(controls[0].parent == app::ViewControl::kNoParent);
    CHECK(controls[0].rect.left == 10);
    CHECK(controls[0].rect.top == 20);
    CHECK(controls[0].rect.width == 300);
    // a child's place is its own added to its parent's
    CHECK(controls[2].control->name == "Pic");
    CHECK(controls[2].parent == 0);
    CHECK(controls[2].depth == 1);
    CHECK(controls[2].rect.left == 15);
    CHECK(controls[2].rect.top == 20);
    CHECK(controls[4].control->name == "VScrollBar");
    CHECK(controls[4].parent == 3);
    CHECK(controls[4].rect.top == 80);
    // the image carries no field 27: it does not show, and neither would its children
    CHECK(controls[0].shown);
    CHECK_FALSE(controls[2].ownVisible);
    CHECK_FALSE(controls[2].shown);

    // a click takes the last control drawn under it among those that show
    CHECK(app::controlAt(controls, 280, 30, false) == 0u);
    CHECK(app::controlAt(controls, 20, 30, false) == 1u); // the label, drawn after the panel
    CHECK(app::controlAt(controls, 20, 30, true) == 2u);  // the hidden image lies on top of it
    CHECK(app::controlAt(controls, 15, 90, false) == 4u); // the scroll bar of the memo
    CHECK_FALSE(app::controlAt(controls, 5, 5, true));
}

TEST_CASE("a control is drawn with its background, then its frame, the chunk before the name", "[window]")
{
    const Bytes pack = interfacePack({testWindow()});
    const ui::Layout layout = testLayout(pack);
    const std::vector<app::PictureUse> panel = app::drawnPictures(layout.roots.front());
    // the panel names its frame twice (50 by name, 54 with the chunk) and no background
    REQUIRE(panel.size() == 1);
    CHECK(panel[0].field == 54);
    CHECK(panel[0].fill == app::PictureFill::Frame);
    CHECK(panel[0].reference.chunk == "[X]IMG\\0");
    const std::vector<app::PictureUse> image = app::drawnPictures(layout.roots.front().children[1]);
    REQUIRE(image.size() == 1);
    CHECK(image[0].field == 50);
    CHECK(image[0].fill == app::PictureFill::Stretch);
    CHECK(app::drawnPictures(layout.roots.front().children[0]).empty()); // a label draws its text alone

    const app::TextLook look = app::textLook(layout.roots.front().children[0]);
    CHECK(look.font == "Subtitle");
    CHECK(look.height == 40);
    CHECK(look.colour == 0xFFFFFFu);
    CHECK(look.alignment == 2);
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

} // namespace

TEST_CASE("the window Options reads with its pictures, its frames, its fonts and the other copy", "[window][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    app::OpenWindow patch;
    REQUIRE(app::readWindow(sourceOf(root, "Interface Patch.prp", "[29081]0\\19"), patch));
    CHECK(patch.layout.name == "Options");
    REQUIRE(patch.controls.size() == 20);
    CHECK(patch.controls[0].control->name == "OptionsPnl");
    CHECK(patch.controls[0].rect.left == 706);
    // the frame of the panel: eight pieces of Main_Window_Frame.TIF, by its chunk
    REQUIRE(patch.pictures[0].size() == 2);
    const app::DrawnPicture& frame = patch.pictures[0][1];
    CHECK(frame.use.field == 54);
    CHECK(frame.frame);
    CHECK(frame.keys[7] == "Interface.prp|[MAIN_FRAMES]IMG\\7");
    CHECK(frame.sizes[1].width == 402);
    CHECK(patch.images.at(frame.keys[0]).rgba.size() == 56u * 50u * 4u);
    // the copy of the base pack: 21 controls against 20, the hidden image
    // OverlordLogo taken out, the panel moved
    CHECK(patch.otherPack == "Interface.prp");
    CHECK(patch.otherCopies == 1);
    CHECK(patch.difference.removed == 1);
    CHECK(patch.difference.added == 0);
    CHECK(patch.difference.moved >= 1);
    CHECK(patch.fonts.contains("title"));
    CHECK(patch.fonts.contains("overlord"));

    // the inspector names the fields after the schema and says where a reference leads
    const std::vector<app::FieldRow> rows = app::fieldRows(patch, *patch.controls[0].control, {});
    REQUIRE_FALSE(rows.empty());
    bool frameRow = false;
    for (const app::FieldRow& row : rows) {
        if (row.path == "54") {
            frameRow = true;
            CHECK(row.name == "frame");
            CHECK(row.standing == "fact");
            CHECK(row.value == "[MAIN_FRAMES]IMG\\0 Main_Window_Frame.TIF[0] -> Interface.prp|[MAIN_FRAMES]IMG\\0");
        }
    }
    CHECK(frameRow);
    const std::vector<std::string> notes = app::windowNotes(patch);
    CHECK(notes.front().find("Interface.prp carries this window too") == 0);
}
