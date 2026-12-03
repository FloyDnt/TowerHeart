// A control of a window is no record of its pack: it lies inside the record
// of its window, so a walk reaches it. Every control carries its walk, by its
// name where no other record of its list carries the name and by its place
// where one does; the walks are followed by the edit, field by field, on built
// windows and on every control of the two interface packs.

#include "cli_builders.hpp"
#include "layout_builders.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/interface/layout.hpp>
#include <th/lab/edit.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using namespace th::test::layouts;
using th::test::cli::dispatched;
using th::test::cli::Ran;

namespace {

/// A label with a left edge, unlike labelRecord(): the witness that tells
/// where a left goes in a record of its class.
Bytes placedLabel(std::string_view name, i32 left = 15)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(23, i32Bytes(left));
    fields.add(25, i32Bytes(100));
    fields.add(26, i32Bytes(40));
    fields.add(33, i32Bytes(12));
    return recordBytes(ui::recordClass::kLabel, fields);
}

/// A label without a left: field 22 then 25, as 469 labels of the game.
Bytes unplacedLabel(std::string_view name, i32 width)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(25, i32Bytes(width));
    fields.add(26, i32Bytes(40));
    fields.add(33, i32Bytes(12));
    return recordBytes(ui::recordClass::kLabel, fields);
}

ui::Layout loadFirst(const container::Pack& pack, size_t index = 0)
{
    const ui::LayoutLoader loader(pack);
    REQUIRE(loader.layouts().size() > index);
    Result<ui::Layout> layout = loader.load(loader.layouts()[index]);
    REQUIRE(layout);
    return std::move(*layout);
}

/// The text the field a walk names holds, as lab get reads it.
std::string valueOnWalk(const lab::EditableFile& file, const std::string& walk)
{
    INFO(walk);
    Result<lab::WalkField> walked = lab::placeOnWalk(file, walk);
    REQUIRE(walked);
    Result<Bytes> stored = lab::fieldBytes(file, walked->place);
    REQUIRE(stored);
    Result<std::string> value = lab::valueText(lab::codecOf(*walked->place.schema, *walked->place.field), *stored);
    REQUIRE(value);
    return *value;
}

lab::EditableFile editable(const Bytes& bytes)
{
    Result<lab::EditableFile> file = lab::openEditable(Bytes(bytes), "prp");
    REQUIRE(file);
    return std::move(*file);
}

} // namespace

TEST_CASE("a control is walked to by its name, or by its place where a sibling shares the name", "[layout][walk]")
{
    const Bytes bytes = interfacePack({layoutRecord("[16281]0\\0", "TestWin",
                                                    {panelRecord({placedLabel("Line"), placedLabel("Line"),
                                                                  placedLabel("Say \"hi\""), memoRecord()})}),
                                       layoutRecord("[16281]0\\1", "TestWin", {placedLabel("Other")})});
    const Result<container::Pack> pack = container::Pack::fromMemory(bytes, "Interface.prp");
    REQUIRE(pack);
    const ui::Layout first = loadFirst(*pack, 0);
    const ui::Layout second = loadFirst(*pack, 1);
    // two windows of one name: each by its place among the records of 39/21
    CHECK(first.walk == "39/21/#@0");
    CHECK(second.walk == "39/21/#@1");
    const ui::Control& panel = first.roots.front();
    CHECK(panel.walk == "1/30/#\"Pnl\"");
    REQUIRE(panel.children.size() == 4);
    CHECK(panel.children[0].walk == "1/30/#\"Pnl\"/20/#@0");
    CHECK(panel.children[1].walk == "1/30/#\"Pnl\"/20/#@1");
    CHECK(panel.children[2].walk == "1/30/#\"Pnl\"/20/#'Say \"hi\"'");
    CHECK(panel.children[3].walk == "1/30/#\"Pnl\"/20/#\"Memo\"");
    REQUIRE(panel.children[3].children.size() == 1);
    CHECK(panel.children[3].children[0].walk == "1/30/#\"Pnl\"/20/#\"Memo\"/68/#\"VScrollBar\"");
    CHECK(ui::layoutWalk(first, panel.children[1], "left") == "39/21/#@0/1/30/#\"Pnl\"/20/#@1/left");
    CHECK(ui::recordStep("A'b\"c", 3, false) == "#@3");

    // every control read back through its walk
    const lab::EditableFile file = editable(bytes);
    ui::forEachControl(first, [&](const ui::Control& control, size_t) {
        CHECK(valueOnWalk(file, ui::layoutWalk(first, control, "name")) == control.name);
    });
    CHECK(valueOnWalk(file, ui::layoutWalk(second, second.roots.front(), "left")) == "15");

    // a name two records carry, and a place past the last one, are refused
    const Result<lab::WalkField> shared = lab::placeOnWalk(file, "39/21/#@0/1/30/#\"Pnl\"/20/#\"Line\"/left");
    REQUIRE_FALSE(shared);
    CHECK(shared.error().message.find("#@<place> names one by its place") != std::string::npos);
    const Result<lab::WalkField> past = lab::placeOnWalk(file, "39/21/#@0/1/30/#\"Pnl\"/20/#@4/left");
    REQUIRE_FALSE(past);
    CHECK(past.error().message.find("holds 4 records, 0 to 3") != std::string::npos);
}

TEST_CASE("a left a control lacks goes where the controls of its class keep it, in any window", "[layout][walk]")
{
    // the two labels of the first window lack a left, and so do their
    // siblings; the label of the second window says where 23 goes
    const Bytes withWitness = interfacePack(
        {layoutRecord("[16281]0\\0", "Bare", {panelRecord({unplacedLabel("A", 120), unplacedLabel("B", 100)})}),
         layoutRecord("[16281]0\\1", "Placed", {placedLabel("Witness")})});
    const lab::EditableFile file = editable(withWitness);
    Result<lab::WalkEdit> put =
        lab::setOnWalk(file, "39/21/#\"Bare\"/1/30/#\"Pnl\"/20/#\"B\"/left", lab::EditValue{"30"});
    REQUIRE(put);
    const Result<container::Pack> edited = container::Pack::fromMemory(put->edit.file, "Interface.prp");
    REQUIRE(edited);
    const ui::Layout bare = loadFirst(*edited, 0);
    const ui::Control& b = bare.roots.front().children[1];
    CHECK(b.left == 30);
    CHECK(b.hasLeft);
    REQUIRE(b.fields.size() == 6);
    CHECK(b.fields[1].id == 22);
    CHECK(b.fields[2].id == 23);
    CHECK(b.fields[3].id == 25);
    // the windows read as the ones built with the label holding the field
    const Result<container::Pack> built = container::Pack::fromMemory(
        interfacePack(
            {layoutRecord("[16281]0\\0", "Bare", {panelRecord({unplacedLabel("A", 120), placedLabel("B", 30)})}),
             layoutRecord("[16281]0\\1", "Placed", {placedLabel("Witness")})}),
        "Interface.prp");
    REQUIRE(built);
    CHECK(ui::compareLayouts(loadFirst(*built, 0), bare).differing() == 0);
    CHECK(ui::compareLayouts(loadFirst(*built, 1), loadFirst(*edited, 1)).differing() == 0);
    const ui::Control& a = bare.roots.front().children[0];
    CHECK_FALSE(a.hasLeft);
    CHECK(a.width == 120);

    // with no label anywhere carrying 23 nothing says where it goes
    const lab::EditableFile alone =
        editable(interfacePack({layoutRecord("[16281]0\\0", "Bare", {panelRecord({unplacedLabel("A", 100)})})}));
    const Result<lab::WalkEdit> refused =
        lab::setOnWalk(alone, "39/21/#\"Bare\"/1/30/#\"Pnl\"/20/#\"A\"/left", lab::EditValue{"30"});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("no control of the class (8,0,113,0) in the windows of the pack carries "
                                       "field 23") != std::string::npos);
}

TEST_CASE("a reference naming a picture alone gains its chunk by its walk, an empty key takes it out", "[layout][walk]")
{
    // the panel of TestWin names its frame alone in 50 and with its chunk in 54;
    // the root of Refs keeps the chunk 20 in front of the name 21
    const Bytes pack =
        interfacePack({testWindow(), layoutRecord("[16281]0\\1", "Refs", {menuRootRecord({}, std::nullopt)})});
    const lab::EditableFile file = editable(pack);
    const std::string frame = "39/21/#\"TestWin\"/1/30/#\"Pnl\"/50";
    const Result<lab::WalkEdit> chunk = lab::setOnWalk(file, frame, lab::EditValue{"[X]IMG\\0"});
    REQUIRE(chunk);
    CHECK(chunk->edit.inserted);
    CHECK(chunk->edit.insertIndex == 0);
    CHECK(chunk->edit.oldValue == "none");
    const Result<container::Pack> gained = container::Pack::fromMemory(chunk->edit.file, "Interface.prp");
    REQUIRE(gained);
    const ui::Layout window = loadFirst(*gained, 0);
    const ui::Control& panel = window.roots.front();
    REQUIRE(panel.reference(50) != nullptr);
    CHECK(panel.reference(50)->chunk == "[X]IMG\\0");
    CHECK(panel.reference(50)->name == "Frame.TIF");
    CHECK(panel.field(50)->size == panel.field(54)->size);
    CHECK(valueOnWalk(editable(chunk->edit.file), frame) == "[X]IMG\\0");

    // an empty key takes the block back to its zero byte, whichever keys it holds
    const Result<lab::WalkEdit> off = lab::setOnWalk(editable(chunk->edit.file), frame, lab::EditValue{});
    REQUIRE(off);
    CHECK(off->edit.oldValue == "[X]IMG\\0");
    CHECK(off->edit.newValue == "none");
    const Result<lab::WalkEdit> nameOff = lab::setOnWalk(file, frame, lab::EditValue{});
    REQUIRE(nameOff);
    CHECK(nameOff->edit.oldValue == "Frame.TIF");
    CHECK(nameOff->edit.file == off->edit.file);
    // from the zero byte: the chunk, then the name behind it, the same file again
    const Result<lab::WalkEdit> key = lab::setOnWalk(editable(off->edit.file), frame, lab::EditValue{"[X]IMG\\0"});
    REQUIRE(key);
    const Result<lab::WalkEdit> name =
        lab::setOnWalk(editable(key->edit.file), frame + "/21:string", lab::EditValue{"Frame.TIF"});
    REQUIRE(name);
    CHECK(name->edit.file == chunk->edit.file);
    // a key no block of the class carries
    const Result<lab::WalkEdit> stray = lab::setOnWalk(file, frame + "/22:string", lab::EditValue{"x"});
    REQUIRE_FALSE(stray);
    CHECK(stray.error().message.find("carries key 22 in field 50") != std::string::npos);
}

TEST_CASE("every control of the two interface packs is reached by its walk", "[layout][walk][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    size_t reached = 0;
    size_t byPlace = 0;
    for (const char* name : {"Interface.prp", "Interface Patch.prp"}) {
        Result<Bytes> bytes = file::readAll(root / "Resources" / name);
        REQUIRE(bytes);
        const lab::EditableFile file = editable(*bytes);
        const Result<container::Pack> pack = container::Pack::fromMemory(*bytes, name);
        REQUIRE(pack);
        const ui::LayoutLoader loader(*pack);
        for (const container::AssetRecord& record : loader.layouts()) {
            Result<ui::Layout> layout = loader.load(record);
            REQUIRE(layout);
            CHECK(valueOnWalk(file, layout->walk + "/name") == layout->name);
            byPlace += layout->walk.find("#@") != std::string::npos ? 1 : 0;
            ui::forEachControl(*layout, [&](const ui::Control& control, size_t) {
                CHECK(valueOnWalk(file, ui::layoutWalk(*layout, control, "name")) == control.name);
                ++reached;
            });
        }
    }
    CHECK(reached == 3574);
    // the two records of P2MultiPlayerScore in the patch pack go by their place
    CHECK(byPlace == 2);
}

namespace {

/// The walks of the edits of the copies: a left a control holds, a left a
/// control and its siblings lack, a top, a text key and a frame by its chunk.
const std::string kOptions = "39/21/#\"Options\"/1/30/#\"OptionsPnl\"";

struct WalkSet
{
    std::string walk;
    std::string value;
};

const std::vector<WalkSet>& copyEdits()
{
    static const std::vector<WalkSet> edits{
        {kOptions + "/left", "40"},
        {kOptions + "/20/#\"X360BackGroupPnl\"/20/#\"X360BackTextLbl\"/left", "12"},
        {kOptions + "/20/#\"Options\"/top", "250"},
        {kOptions + "/20/#\"Options\"/text", "SYSTEM_RPK@GENERIC_MENU@BACK"},
        {kOptions + "/20/#\"DisplayBtn\"/undrawnFrame", "[PLACEHOLDER]IMG\\100"},
    };
    return edits;
}

/// The windows of a pack file by their place.
std::vector<ui::Layout> windowsIn(const std::filesystem::path& file)
{
    const Result<container::Pack> pack = container::Pack::open(file);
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

void checkEditedOptions(const ui::Layout& before, const ui::Layout& after)
{
    const ui::LayoutDifference difference = ui::compareLayouts(before, after);
    CHECK(difference.changed == 4);
    CHECK(difference.moved == 3);
    CHECK(difference.added == 0);
    CHECK(difference.removed == 0);
    const ui::Control& panel = after.roots.front();
    CHECK(panel.left == 40);
    const ui::Control* label = after.find("X360BackTextLbl");
    REQUIRE(label != nullptr);
    CHECK(label->left == 12);
    CHECK(label->fields[2].id == ui::controlField::kLeft);
    const ui::Control* title = after.find("Options");
    REQUIRE(title != nullptr);
    CHECK(title->top == 250);
    REQUIRE(title->text() != nullptr);
    CHECK(title->text()->chunk == "SYSTEM_RPK@GENERIC_MENU@BACK");
    const ui::Control* button = after.find("DisplayBtn");
    REQUIRE(button != nullptr);
    REQUIRE(button->reference(54) != nullptr);
    CHECK(button->reference(54)->chunk == "[PLACEHOLDER]IMG\\100");
}

} // namespace

TEST_CASE("a left, a top, a text key and a picture set by their walks in copies of the interface packs",
          "[layout][walk][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path scratch = scratchFolder("th_interface_walk_edits");
    for (const char* name : {"Interface.prp", "Interface Patch.prp"}) {
        INFO(name);
        const std::filesystem::path installed = root / "Resources" / name;
        std::filesystem::path current = scratch / (std::string("0 ") + name);
        std::filesystem::copy_file(installed, current);
        int step = 0;
        for (const WalkSet& edit : copyEdits()) {
            const std::filesystem::path next = scratch / (std::to_string(++step) + " " + name);
            const Ran set = dispatched({"lab", "set", file::toUtf8(current), "--walk", edit.walk, "--value", edit.value,
                                        "--out", file::toUtf8(next)});
            INFO(set.error);
            REQUIRE(set.code == 0);
            current = next;
        }
        // the reader finds the edits, and every other window and control as it was
        const std::vector<ui::Layout> before = windowsIn(installed);
        const std::vector<ui::Layout> after = windowsIn(current);
        REQUIRE(after.size() == before.size());
        for (size_t i = 0; i < before.size(); ++i) {
            if (before[i].name == "Options") {
                checkEditedOptions(before[i], after[i]);
            } else {
                CHECK(ui::compareLayouts(before[i], after[i]).differing() == 0);
            }
        }
        // the edited file is one the writer gives back byte for byte
        const std::filesystem::path rewritten = scratch / (std::string("rewritten ") + name);
        const Ran rewrite = dispatched({"lab", "rewrite", file::toUtf8(current), "--out", file::toUtf8(rewritten)});
        REQUIRE(rewrite.code == 0);
        const Result<Bytes> given = file::readAll(rewritten);
        const Result<Bytes> edited = file::readAll(current);
        REQUIRE(given);
        REQUIRE(edited);
        CHECK(*given == *edited);
    }
}

TEST_CASE("thcli layout says which copy of a window the game reads", "[layout][walk][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    // every window of the base pack is carried again by the patch, which the game reads
    const Ran base = dispatched({"layout", file::toUtf8(root / "Resources" / "Interface.prp"), "--json"});
    REQUIRE(base.code == 0);
    const Result<json::Value> listed = json::parse(base.out);
    REQUIRE(listed);
    size_t fromPatch = 0;
    for (const json::Value& window : listed->get("layouts").asArray()) {
        fromPatch += window.get("gameReads").asString() == "Interface Patch.prp" ? 1 : 0;
    }
    CHECK(listed->get("layouts").size() == 69);
    CHECK(fromPatch == 69);
    // a window of the patch pack is read where it lies; the text says it in a head line
    const Ran patch = dispatched({"layout", file::toUtf8(root / "Resources" / "Interface Patch.prp"), "Options"});
    REQUIRE(patch.code == 0);
    CHECK(patch.out.find("game reads : this copy\n") != std::string::npos);
    const Ran baseOne = dispatched({"layout", file::toUtf8(root / "Resources" / "Interface.prp"), "Options"});
    REQUIRE(baseOne.code == 0);
    CHECK(baseOne.out.find("game reads : the copy of Interface Patch.prp, which carries this window again\n") !=
          std::string::npos);
}

namespace {

size_t countOf(const std::string& text, std::string_view word)
{
    size_t count = 0;
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + word.size())) {
        ++count;
    }
    return count;
}

} // namespace

TEST_CASE("thcli layout of a patch pack in a mod folder takes the pictures of the base pack of --root",
          "[layout][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path mod = scratchFolder("th_layout_mod_copy") / "Resources";
    std::filesystem::create_directories(mod);
    std::filesystem::copy_file(root / "Resources" / "Interface Patch.prp", mod / "Interface Patch.prp");
    const std::string copy = file::toUtf8(mod / "Interface Patch.prp");

    const Ran game = dispatched({"layout", file::toUtf8(root / "Resources" / "Interface Patch.prp"), "Options"});
    REQUIRE(game.code == 0);
    const Ran given = dispatched({"layout", copy, "Options", "--root", file::toUtf8(root)});
    REQUIRE(given.code == 0);
    // the copy reads as the game's own file: the same pictures resolved
    CHECK(countOf(given.out, "(unresolved)") == countOf(game.out, "(unresolved)"));
    CHECK(given.out.find("base pack  : " + file::toUtf8(root / "Resources" / "Interface.prp")) != std::string::npos);

    // with no installation the head says why the pictures stay unresolved
    const Ran alone = dispatched({"layout", copy, "Options"});
    REQUIRE(alone.code == 0);
    CHECK(alone.out.find("base pack  : not found beside the pack and no installation found above it") !=
          std::string::npos);
    CHECK(countOf(alone.out, "(unresolved)") > countOf(game.out, "(unresolved)"));
}

namespace {

/// The control of a window document of thcli layout --json by its name, depth first.
const json::Value* controlNamed(const json::Value& controls, std::string_view name)
{
    for (const json::Value& control : controls.asArray()) {
        if (control.get("name").asString() == name) {
            return &control;
        }
        if (const json::Value* below = controlNamed(control.get("children"), name)) {
            return below;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("thcli layout gives the place by the rule and what the game draws of every picture", "[layout][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::string patch = file::toUtf8(root / "Resources" / "Interface Patch.prp");
    const Ran ran = dispatched({"layout", patch, "Options", "--json"});
    REQUIRE(ran.code == 0);
    const Result<json::Value> document = json::parse(ran.out);
    REQUIRE(document);
    const json::Value& roots = document->get("layouts").asArray().front().get("roots");
    // OptionsPnl: 706 in its pixel field, 1 185 by its far percent; Column centred in it
    const json::Value* panel = controlNamed(roots, "OptionsPnl");
    REQUIRE(panel != nullptr);
    CHECK(panel->get("left").asInt() == 706);
    CHECK(panel->get("place").get("left").asInt() == 1185);
    CHECK(panel->get("screen").get("width").asInt() == 600);
    const json::Value* column = controlNamed(roots, "Column");
    REQUIRE(column != nullptr);
    CHECK(column->get("place").get("left").asInt() == 25);
    CHECK(column->get("screen").get("left").asInt() == 1210);
    CHECK(column->get("screen").get("top").asInt() == -20);
    CHECK(controlNamed(roots, "BackBtn")->get("screen").get("left").asInt() == 1395);
    // the picture fields: drawn where 50 and 51 carry their chunk
    CHECK(column->get("fields").get("frame").get("drawn").asString() == "yes");
    CHECK(column->get("fields").get("undrawnBackground").get("drawn").asString() == "no");
    CHECK(panel->get("fields").get("frame").get("drawn").asString() == "no");
    // the highlighted state is not drawn (gate 11), the selected one not known
    const json::Value* audio = controlNamed(roots, "AudioBtn");
    CHECK(audio->get("fields").get("highlightName").get("drawn").asString() == "no");
    CHECK(audio->get("fields").get("highlight").get("drawn").asString() == "no");
    CHECK(audio->get("fields").get("selectedName").get("drawn").asString() == "not known");
    // the text listing: the place by the rule, the pixel fields beside it
    const Ran text = dispatched({"layout", patch, "Options"});
    REQUIRE(text.code == 0);
    CHECK(text.out.find("OptionsPnl                     1185,0 600x1080     pixels 706,0 600x1080") !=
          std::string::npos);
    CHECK(text.out.find("50 Main_Window_Frame.TIF[0] (drawn)") != std::string::npos);
    CHECK(text.out.find("50 Main_Window_Frame.TIF[0] (not drawn)") != std::string::npos);
}
