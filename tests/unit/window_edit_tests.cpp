// The edits of a control of a window as walks, free of Qt: a place written
// as the game reads it (the percent of the edge the mode keeps, the pixel
// fields following), a picture set in the field chosen alone, a text key, a
// number of the field list, and the refusals. Applied in an edit session in memory and read
// back by the reader; the game folder is only read.

#include "cli_builders.hpp"
#include "layout_builders.hpp"
#include "test_env.hpp"
#include "window_edit.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/lab/edit_session.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using namespace th::test::layouts;
using th::test::cli::dispatched;

namespace {

/// A second window whose controls carry the alignment fields the test window
/// lacks, in the order of their class: what tells an edit where a field it
/// puts in goes.
Bytes witnessWindow()
{
    ListBuilder panel;
    panel.add(20, emptyChildren());
    panel.add(22, "Witness");
    panel.add(25, i32Bytes(10));
    panel.add(26, i32Bytes(10));
    ListBuilder label;
    label.add(20, emptyChildren());
    label.add(22, "WitnessLbl");
    label.add(23, i32Bytes(10));
    label.add(24, i32Bytes(10));
    label.add(25, i32Bytes(10));
    label.add(26, i32Bytes(10));
    for (ListBuilder* fields : {&panel, &label}) {
        fields->add(140, i32Bytes(1));
        fields->add(141, i32Bytes(1));
        fields->add(146, f32Bytes(1.0f));
        fields->add(147, f32Bytes(1.0f));
        fields->add(148, f32Bytes(1.0f));
        fields->add(149, f32Bytes(1.0f));
    }
    return layoutRecord("[16281]0\\1", "Witness",
                        {recordBytes(ui::recordClass::kPanel, panel), recordBytes(ui::recordClass::kLabel, label)});
}

/// Reads the window `chunk` of a pack held in memory as if it lay at `path`.
std::unique_ptr<app::OpenWindow> openFrom(const Bytes& bytes, const std::filesystem::path& path,
                                          const std::string& chunk)
{
    app::WindowSource source;
    source.pack = path;
    source.chunk = chunk;
    source.gameRoot = path.parent_path().parent_path();
    source.open = [&bytes, path](const std::filesystem::path& asked) -> Result<std::shared_ptr<const container::Pack>> {
        Result<container::Pack> pack =
            asked == path ? container::Pack::fromMemory(bytes, asked) : container::Pack::open(asked);
        if (!pack) {
            return pack.error();
        }
        return std::make_shared<const container::Pack>(std::move(*pack));
    };
    auto window = std::make_unique<app::OpenWindow>();
    REQUIRE(app::readWindow(source, *window));
    return window;
}

size_t indexOf(const app::OpenWindow& window, std::string_view name)
{
    for (size_t i = 0; i < window.controls.size(); ++i) {
        if (window.controls[i].control->name == name) {
            return i;
        }
    }
    FAIL("no control " << name);
    return 0;
}

const app::ViewControl& named(const app::OpenWindow& window, std::string_view name)
{
    return window.controls[indexOf(window, name)];
}

/// The bytes after the edit, applied as one step of a session over `bytes`.
Bytes applied(const Bytes& bytes, const app::WindowEdit& edit)
{
    Result<lab::EditSession> session = lab::EditSession::open(bytes, "Resources/Interface.prp");
    REQUIRE(session);
    const Result<lab::SessionEdit> step = session->applyBatch(edit.label, edit.requests);
    INFO((step ? std::string() : step.error().message));
    REQUIRE(step);
    const ByteSpan out = session->bytes();
    return Bytes(out.begin(), out.end());
}

std::vector<std::string> walksOf(const app::WindowEdit& edit)
{
    std::vector<std::string> out;
    for (const lab::EditRequest& request : edit.requests) {
        out.push_back(request.locator.path + " = " + request.value.text);
    }
    return out;
}

} // namespace

TEST_CASE("a move writes the percent of the edge the mode keeps and the pixel fields follow", "[window][edit]")
{
    const std::filesystem::path path = "Game/Resources/Interface.prp";
    const Bytes pack = interfacePack({testWindow(), witnessWindow()});
    const std::unique_ptr<app::OpenWindow> window = openFrom(pack, path, "[16281]0\\0");
    // Pnl: the left edge by mode 1 across, the bottom edge by mode 2 down
    const Result<app::WindowEdit> move =
        app::placeRequest(*window, indexOf(*window, "Pnl"), ui::Span{100, 300}, ui::Span{500, 200});
    REQUIRE(move);
    CHECK(move->label == "place of Pnl");
    const std::string pnl = "39/21/#\"TestWin\"/1/30/#\"Pnl\"/";
    CHECK(walksOf(*move) == std::vector<std::string>{pnl + "23 = 100", pnl + "24 = 500", pnl + "147 = 35.185184",
                                                     pnl + "148 = 5.2083335"});
    const Bytes after = applied(pack, *move);
    const std::unique_ptr<app::OpenWindow> moved = openFrom(after, path, "[16281]0\\0");
    // it lands on the pixel asked for by the rule, its children with it
    const app::ViewControl& panel = named(*moved, "Pnl");
    CHECK(panel.rect.left == 100);
    CHECK(panel.rect.top == 500);
    CHECK(panel.rect.width == 300);
    CHECK(named(*moved, "Lbl").rect.left == 250);
    // every other field of every control as it was
    CHECK(ui::compareLayouts(window->layout, moved->layout).changed == 1);
    CHECK(app::placedElsewhere(moved->controls) == 1); // the label alone, as before the move

    // a size: the label of mode 3 across writes both of its percents
    const Result<app::WindowEdit> size =
        app::placeRequest(*window, indexOf(*window, "Lbl"), ui::Span{30, 200}, ui::Span{0, 50});
    REQUIRE(size);
    CHECK(size->label == "size of Lbl");
    const std::unique_ptr<app::OpenWindow> sized = openFrom(applied(pack, *size), path, "[16281]0\\0");
    CHECK(named(*sized, "Lbl").across.start == 30);
    CHECK(named(*sized, "Lbl").across.size == 200);
    CHECK(named(*sized, "Lbl").down.size == 50);
    CHECK(named(*sized, "Lbl").control->number(149).has_value());
}

TEST_CASE("an edit of a window is refused where the game would not take it", "[window][edit]")
{
    const std::filesystem::path path = "Game/Resources/Interface.prp";
    const Bytes pack = interfacePack({testWindow(), witnessWindow()});
    std::unique_ptr<app::OpenWindow> window = openFrom(pack, path, "[16281]0\\0");
    const size_t pnl = indexOf(*window, "Pnl");
    const Result<app::WindowEdit> tiny = app::placeRequest(*window, pnl, ui::Span{0, 0}, ui::Span{880, 200});
    REQUIRE_FALSE(tiny);
    CHECK(tiny.error().message == "a width under 1 is refused: Pnl asked for 0");
    const Result<app::WindowEdit> same = app::placeRequest(*window, pnl, ui::Span{0, 300}, ui::Span{880, 200});
    REQUIRE_FALSE(same);
    CHECK(same.error().message == "Pnl stands there already");
    const Result<app::WindowEdit> nowhere = app::pictureRequest(*window, pnl, 54, "Nowhere.TIF");
    REQUIRE_FALSE(nowhere);
    CHECK(nowhere.error().message == "no pack of the interface holds a picture Nowhere.TIF");
    CHECK(app::pictureRequest(*window, pnl, 54, "Frame.TIF").error().message ==
          "Pnl names Frame.TIF already in field 54");
    CHECK_FALSE(app::textRequest(*window, pnl, "SYSTEM_RPK@X@Y", {}));
    CHECK(app::fieldRequest(*window, indexOf(*window, "Lbl"), 140, "x").error().message == "x is no whole number");
    CHECK(app::fieldRequest(*window, indexOf(*window, "Lbl"), 140, "3").error().message ==
          "alignWidth of Lbl holds 3 already");
    // the copy the game does not read takes nothing
    window->readByGame = false;
    window->otherPack = "Interface Patch.prp";
    const Result<app::WindowEdit> base = app::placeRequest(*window, pnl, ui::Span{10, 300}, ui::Span{880, 200});
    REQUIRE_FALSE(base);
    CHECK(base.error().message == "TestWin of Interface.prp takes no edit: the game reads the copy of Interface "
                                  "Patch.prp");
}

TEST_CASE("a text key and a number of the field list are one walk each", "[window][edit]")
{
    const std::filesystem::path path = "Game/Resources/Interface.prp";
    const Bytes pack = interfacePack({testWindow(), witnessWindow()});
    const std::unique_ptr<app::OpenWindow> window = openFrom(pack, path, "[16281]0\\0");
    const size_t label = indexOf(*window, "Lbl");
    const std::string held = "SYSTEM_RPK@TEST@OTHER";
    const app::StringLookup lookup = [&held](std::string_view key) { return key == held ? &held : nullptr; };
    const Result<app::WindowEdit> key = app::textRequest(*window, label, "SYSTEM_RPK@TEST@OTHER", lookup);
    REQUIRE(key);
    CHECK(key->note.empty());
    CHECK(walksOf(*key) ==
          std::vector<std::string>{"39/21/#\"TestWin\"/1/30/#\"Pnl\"/20/#\"Lbl\"/54 = SYSTEM_RPK@TEST@OTHER"});
    CHECK(app::textRequest(*window, label, "SYSTEM_RPK@TEST@NONE", lookup)->note ==
          "no string table carries the key SYSTEM_RPK@TEST@NONE");
    CHECK(app::textRequest(*window, label, "10000", lookup)->note ==
          "\"10000\" is a literal: the game shows it as it is written");
    const std::unique_ptr<app::OpenWindow> keyed = openFrom(applied(pack, *key), path, "[16281]0\\0");
    CHECK(named(*keyed, "Lbl").control->text()->chunk == "SYSTEM_RPK@TEST@OTHER");

    // a number: the mode of the label, and a top typed is a place
    const Result<app::WindowEdit> mode = app::fieldRequest(*window, label, 141, "1");
    REQUIRE(mode);
    CHECK(mode->label == "alignHeight of Lbl");
    const std::unique_ptr<app::OpenWindow> moded = openFrom(applied(pack, *mode), path, "[16281]0\\0");
    CHECK(named(*moded, "Lbl").control->number(141) == 1);
    const Result<app::WindowEdit> top = app::fieldRequest(*window, label, ui::controlField::kTop, "12");
    REQUIRE(top);
    CHECK(top->label == "place of Lbl");
    CHECK(named(*openFrom(applied(pack, *top), path, "[16281]0\\0"), "Lbl").down.start == 12);
    CHECK_FALSE(app::fieldRequest(*window, label, 152, "1"));
}

namespace {

/// A window whose root carries a reference with its chunk in 50 and 54 and a
/// name alone in 51: what says where a key put into a block goes.
Bytes referenceWitness()
{
    return layoutRecord("[16281]0\\2", "Refs", {menuRootRecord({}, std::nullopt)});
}

/// A field of the panel of the test window as the reader holds it: its
/// kind, its size and, for a reference, its chunk and its name.
std::string panelField(const Bytes& pack, u32 field)
{
    const Result<container::Pack> opened = container::Pack::fromMemory(pack, "Interface.prp");
    REQUIRE(opened);
    const ui::LayoutLoader loader(*opened);
    Result<ui::Layout> layout = loader.load(loader.layouts().front());
    REQUIRE(layout);
    const ui::Field* held = layout->roots.front().field(field);
    REQUIRE(held != nullptr);
    std::string out = std::string(ui::fieldKindName(held->kind)) + " " + std::to_string(held->size);
    if (held->kind == ui::Field::Kind::Reference) {
        out += " " + (held->reference.hasChunk ? held->reference.chunk : std::string("-")) + " " + held->reference.name;
    }
    if (held->kind == ui::Field::Kind::Byte) {
        out += " " + std::to_string(held->byte);
    }
    return out;
}

} // namespace

TEST_CASE("a picture edit sets the field chosen alone and writes a reference the game draws", "[window][edit]")
{
    const std::filesystem::path path = "Game/Resources/Interface.prp";
    const Bytes pack = interfacePack({testWindow(), witnessWindow(), referenceWitness()});
    const std::unique_ptr<app::OpenWindow> window = openFrom(pack, path, "[16281]0\\0");
    const size_t pnl = indexOf(*window, "Pnl");
    // 50 names its frame alone: the chunk goes in front of the name, 54 stays
    const Result<app::WindowEdit> frame = app::pictureRequest(*window, pnl, 50, "[X]IMG\\0");
    REQUIRE(frame);
    CHECK(frame->label == "frame of Pnl");
    CHECK(frame->note == "the reference gains its chunk: the game draws a picture so");
    CHECK(walksOf(*frame) == std::vector<std::string>{"39/21/#\"TestWin\"/1/30/#\"Pnl\"/50 = [X]IMG\\0"});
    const Bytes framed = applied(pack, *frame);
    const std::unique_ptr<app::OpenWindow> after = openFrom(framed, path, "[16281]0\\0");
    const ui::Reference* gained = named(*after, "Pnl").control->reference(50);
    REQUIRE(gained != nullptr);
    CHECK(gained->chunk == "[X]IMG\\0");
    CHECK(gained->name == "Frame.TIF");
    CHECK(ui::drawsPicture(*named(*after, "Pnl").control, 50));
    CHECK(after->pictures[pnl].size() == 1);
    CHECK(panelField(framed, 54) == panelField(pack, 54));
    CHECK(app::pictureRequest(*after, pnl, 50, "Frame.TIF").error().message ==
          "Pnl names Frame.TIF already in field 50");

    // 54 taken off: the zero byte; then given a picture again, a chunk and a name
    const Result<app::WindowEdit> off = app::pictureRequest(*after, pnl, 54, "");
    REQUIRE(off);
    CHECK(off->label == "undrawnFrame of Pnl taken off");
    const Bytes bare = applied(framed, *off);
    CHECK(panelField(bare, 54) == "byte 1 0");
    CHECK(panelField(bare, 50) == panelField(framed, 50));
    const std::unique_ptr<app::OpenWindow> without = openFrom(bare, path, "[16281]0\\0");
    CHECK(app::pictureRequest(*without, pnl, 54, "").error().message == "Pnl holds no picture in field 54");
    const Result<app::WindowEdit> again = app::pictureRequest(*without, pnl, 54, "Frame.TIF");
    REQUIRE(again);
    CHECK(again->note == "the game does not draw field 54: it draws 50");
    CHECK(walksOf(*again).size() == 2);
    const Bytes back = applied(bare, *again);
    CHECK(panelField(back, 54) == panelField(pack, 54));

    // a name alone taken off, and the refusals
    const Result<app::WindowEdit> nameOff = app::pictureRequest(*window, pnl, 50, "");
    REQUIRE(nameOff);
    CHECK(panelField(applied(pack, *nameOff), 50) == "byte 1 0");
    CHECK(app::pictureRequest(*window, pnl, 51, "Frame.TIF").error().message == "Pnl does not carry field 51");
    CHECK(app::pictureRequest(*window, pnl, 52, "Frame.TIF").error().message == "field 52 of a Panel names no picture");
    CHECK(app::pictureRequest(*window, indexOf(*window, "Lbl"), 54, "Frame.TIF").error().message ==
          "field 54 of a Label names no picture");
}

namespace {

const std::string kOptions = "[29081]0\\19";

/// The windows of a pack in memory, by their place.
std::vector<ui::Layout> windowsIn(const Bytes& bytes)
{
    const Result<container::Pack> pack = container::Pack::fromMemory(bytes, "Interface Patch.prp");
    REQUIRE(pack);
    const ui::LayoutLoader loader(*pack);
    std::vector<ui::Layout> out;
    for (const container::AssetRecord& record : loader.layouts()) {
        Result<ui::Layout> layout = loader.load(record);
        REQUIRE(layout);
        out.push_back(std::move(*layout));
    }
    return out;
}

/// The edits of gate 10 on Options: the column into the left third, Display
/// under Game, the title another key, Column another background.
std::vector<app::WindowEdit> gateEdits(const app::OpenWindow& window)
{
    std::vector<app::WindowEdit> out;
    const app::ViewControl& column = named(window, "OptionsPnl");
    out.push_back(*app::placeRequest(window, indexOf(window, "OptionsPnl"), ui::Span{40, 600}, column.down));
    const app::ViewControl& display = named(window, "DisplayBtn");
    out.push_back(*app::placeRequest(window, indexOf(window, "DisplayBtn"), display.across, ui::Span{636, 45}));
    out.push_back(*app::textRequest(window, indexOf(window, "Options"), "SYSTEM_RPK@MAINMENU@EXTRAS", {}));
    out.push_back(*app::pictureRequest(window, indexOf(window, "Column"), 51, "Text_Red35%.TIF"));
    return out;
}

} // namespace

TEST_CASE("Options edited in a copy of the patch pack: each edit read back, the rest as it was", "[window][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path path = root / "Resources" / "Interface Patch.prp";
    const Result<Bytes> installed = file::readAll(path);
    REQUIRE(installed);
    const std::unique_ptr<app::OpenWindow> window = openFrom(*installed, path, kOptions);
    // the pictures a picture request takes: those of both packs, one per chunk
    const std::vector<app::PictureChoice> choices = app::pictureChoices(*window);
    CHECK(choices.size() > 200);
    CHECK(std::any_of(choices.begin(), choices.end(), [](const app::PictureChoice& choice) {
        return choice.pack == "Interface.prp" && choice.name == "Text_Red35%.TIF";
    }));
    const std::vector<app::WindowEdit> edits = gateEdits(*window);
    REQUIRE(edits.size() == 4);
    CHECK(edits[0].label == "place of OptionsPnl");
    // a move down leaves the percents across as the record holds them
    REQUIRE(walksOf(edits[1]).size() == 2);
    CHECK(walksOf(edits[1])[0].ends_with("/#\"DisplayBtn\"/24 = 636"));
    CHECK(walksOf(edits[1])[1].ends_with("/#\"DisplayBtn\"/146 = 57.962963"));
    CHECK(walksOf(edits[3]).size() == 2); // the chunk and the name of 51; 55 stays
    Bytes current = *installed;
    for (const app::WindowEdit& edit : edits) {
        current = applied(current, edit);
    }
    const std::unique_ptr<app::OpenWindow> after = openFrom(current, path, kOptions);
    CHECK(named(*after, "OptionsPnl").rect.left == 40);
    CHECK(named(*after, "DisplayBtn").rect.top == 636);
    CHECK(named(*after, "Options").control->text()->chunk == "SYSTEM_RPK@MAINMENU@EXTRAS");
    CHECK(named(*after, "Column").control->reference(51)->name == "Text_Red35%.TIF");
    CHECK(named(*after, "Column").control->reference(51)->chunk == "[MAIN_TEXT]IMG\\1");
    CHECK(named(*after, "Column").control->reference(55)->name == "Text_Trans.TIF");
    // in Options the four controls alone, every other window as installed
    const std::vector<ui::Layout> before = windowsIn(*installed);
    const std::vector<ui::Layout> edited = windowsIn(current);
    REQUIRE(before.size() == edited.size());
    for (size_t i = 0; i < before.size(); ++i) {
        const ui::LayoutDifference difference = ui::compareLayouts(before[i], edited[i]);
        CHECK(difference.changed == (before[i].name == "Options" ? 4u : 0u));
        CHECK(difference.added + difference.removed == 0);
    }
    // the writer gives the edited file back byte for byte
    const std::filesystem::path scratch = scratchFolder("th_window_edit");
    const std::filesystem::path written = scratch / "Interface Patch.prp";
    REQUIRE(file::writeAll(written, current));
    const std::filesystem::path rewritten = scratch / "rewritten.prp";
    REQUIRE(dispatched({"lab", "rewrite", file::toUtf8(written), "--out", file::toUtf8(rewritten)}).code == 0);
    CHECK(file::readAll(rewritten).value() == current);
}

namespace {

/// The edits of gate 11 on Options: Audio given the frame and the ground of
/// a button, the root panel a red ground, the caption of Game to the right.
std::vector<app::WindowEdit> gate11Edits(const app::OpenWindow& window)
{
    std::vector<app::WindowEdit> out;
    const size_t audio = indexOf(window, "AudioBtn");
    out.push_back(*app::pictureRequest(window, audio, 50, "MainInt_ButStretch2.TIF[0]"));
    out.push_back(*app::pictureRequest(window, audio, 51, "MainInt_ButStretch2.TIF[8]"));
    out.push_back(*app::pictureRequest(window, indexOf(window, "OptionsPnl"), 51, "Text_Red35%.TIF"));
    out.push_back(*app::fieldRequest(window, indexOf(window, "ControlsBtn"), 63, "2"));
    return out;
}

} // namespace

TEST_CASE("Options framed by the document as gate 11 asks: each edit read back, the rest as it was",
          "[window][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path path = root / "Resources" / "Interface Patch.prp";
    const Result<Bytes> installed = file::readAll(path);
    REQUIRE(installed);
    const std::unique_ptr<app::OpenWindow> window = openFrom(*installed, path, kOptions);
    const std::vector<app::WindowEdit> edits = gate11Edits(*window);
    REQUIRE(edits.size() == 4);
    // a name alone gains its chunk, the name as it was
    CHECK(walksOf(edits[0]) ==
          std::vector<std::string>{
              "39/21/#\"Options\"/1/30/#\"OptionsPnl\"/20/#\"AudioBtn\"/50 = [MAIN_BTNSTRETCH]IMG\\0"});
    CHECK(edits[0].note == "the reference gains its chunk: the game draws a picture so");
    CHECK(walksOf(edits[2]).size() == 2);
    CHECK(edits[3].label == "textAlignment of ControlsBtn");
    Bytes current = *installed;
    for (const app::WindowEdit& edit : edits) {
        current = applied(current, edit);
    }
    const std::unique_ptr<app::OpenWindow> after = openFrom(current, path, kOptions);
    const ui::Control& audio = *named(*after, "AudioBtn").control;
    CHECK(ui::drawsPicture(audio, 50));
    CHECK(ui::drawsPicture(audio, 51));
    CHECK(audio.reference(51)->name == "MainInt_ButStretch2.TIF[8]");
    CHECK(after->pictures[indexOf(*after, "AudioBtn")].size() == 2);
    CHECK(after->pictures[indexOf(*after, "AudioBtn")][1].frame);
    const ui::Control& panel = *named(*after, "OptionsPnl").control;
    CHECK(ui::drawsPicture(panel, 51));
    CHECK(panel.reference(51)->name == "Text_Red35%.TIF");
    CHECK_FALSE(ui::drawsPicture(panel, 50));
    CHECK(panel.reference(55)->name == "Text_Black35%.TIF");
    CHECK(app::textLook(*named(*after, "ControlsBtn").control).align == app::TextAlign::Right);
    // the fields of Audio the edit did not name are the installed ones
    const ui::Control& was = *named(*window, "AudioBtn").control;
    for (const u32 id : {54u, 55u, 64u, 65u, 77u, 78u}) {
        CHECK(audio.reference(id)->name == was.reference(id)->name);
        CHECK(audio.reference(id)->hasChunk == was.reference(id)->hasChunk);
    }
    const std::vector<ui::Layout> before = windowsIn(*installed);
    const std::vector<ui::Layout> edited = windowsIn(current);
    REQUIRE(before.size() == edited.size());
    for (size_t i = 0; i < before.size(); ++i) {
        const ui::LayoutDifference difference = ui::compareLayouts(before[i], edited[i]);
        CHECK(difference.changed == (before[i].name == "Options" ? 3u : 0u));
    }
    const std::filesystem::path scratch = scratchFolder("th_window_gate11");
    const std::filesystem::path written = scratch / "Interface Patch.prp";
    REQUIRE(file::writeAll(written, current));
    const std::filesystem::path rewritten = scratch / "rewritten.prp";
    REQUIRE(dispatched({"lab", "rewrite", file::toUtf8(written), "--out", file::toUtf8(rewritten)}).code == 0);
    CHECK(file::readAll(rewritten).value() == current);
}

TEST_CASE("every control of Options moved lands where it was asked by the rule of its modes", "[window][edit][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path path = root / "Resources" / "Interface Patch.prp";
    const Result<Bytes> installed = file::readAll(path);
    REQUIRE(installed);
    const std::unique_ptr<app::OpenWindow> window = openFrom(*installed, path, kOptions);
    size_t landed = 0;
    for (size_t i = 0; i < window->controls.size(); ++i) {
        const app::ViewControl& view = window->controls[i];
        INFO(view.control->name);
        const ui::Span across{view.across.start + 13, view.across.size};
        const ui::Span down{view.down.start - 7, view.down.size};
        const Result<app::WindowEdit> move = app::placeRequest(*window, i, across, down);
        REQUIRE(move);
        const std::unique_ptr<app::OpenWindow> moved = openFrom(applied(*installed, *move), path, kOptions);
        const app::ViewControl& now = moved->controls[i];
        // an axis the game centres stays centred
        const bool centredAcross = ui::alignMode(*view.control, ui::Axis::Across) == ui::AlignMode::Centre;
        const bool centredDown = ui::alignMode(*view.control, ui::Axis::Down) == ui::AlignMode::Centre;
        CHECK(now.across.start == (centredAcross ? view.across.start : across.start));
        CHECK(now.down.start == (centredDown ? view.down.start : down.start));
        CHECK(now.across.size == view.across.size);
        landed += 1;
    }
    CHECK(landed == 20);
    // the copy of the base pack, which the game does not read, takes no edit
    const std::filesystem::path basePath = root / "Resources" / "Interface.prp";
    const Result<Bytes> base = file::readAll(basePath);
    REQUIRE(base);
    const std::unique_ptr<app::OpenWindow> baseWindow = openFrom(*base, basePath, "[16281]0\\19");
    CHECK_FALSE(baseWindow->readByGame);
    CHECK_FALSE(app::placeRequest(*baseWindow, 0, ui::Span{0, 600}, ui::Span{0, 1080}));
}
