// The edits of a control of a window as walks, free of Qt: a place written
// as the game reads it (the percent of the edge the mode keeps, the pixel
// fields following), a picture and its twin, a text key, a number of the
// field list, and the refusals. Applied in an edit session in memory and read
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
    CHECK(app::pictureRequest(*window, pnl, 54, "Frame.TIF").error().message == "Pnl names Frame.TIF already");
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
    CHECK(walksOf(edits[3]).size() == 4); // the chunk and the name of 51 and of 55
    Bytes current = *installed;
    for (const app::WindowEdit& edit : edits) {
        current = applied(current, edit);
    }
    const std::unique_ptr<app::OpenWindow> after = openFrom(current, path, kOptions);
    CHECK(named(*after, "OptionsPnl").rect.left == 40);
    CHECK(named(*after, "DisplayBtn").rect.top == 636);
    CHECK(named(*after, "Options").control->text()->chunk == "SYSTEM_RPK@MAINMENU@EXTRAS");
    CHECK(named(*after, "Column").control->reference(51)->name == "Text_Red35%.TIF");
    CHECK(named(*after, "Column").control->reference(55)->name == "Text_Red35%.TIF");
    CHECK(named(*after, "Column").control->reference(55)->chunk == "[MAIN_TEXT]IMG\\1");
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
