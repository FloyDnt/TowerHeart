// The window layouts of the interface packs: a record of item 39 per window,
// a tree of control records under it. The synthetic cases build a window by
// hand and read it back through the module, the JSON and the exporter; the
// [game] case walks all 160 windows of the two packs and pins what the survey
// of 11.10 found.

#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/export/export_job.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/interface/layout.hpp>
#include <th/lab/schema.hpp>
#include <th/project/catalog.hpp>
#include <th/text/localisation.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

/// The empty wrapped record list a leaf control carries in field 20.
Bytes emptyChildren()
{
    return Bytes{1, 1, 0, 0};
}

/// {1 -> records}: the children of a control, the roots of a window.
Bytes wrapped(const std::vector<Bytes>& records)
{
    ListBuilder inner;
    for (size_t i = 0; i < records.size(); ++i) {
        inner.add(static_cast<u32>(i), ByteSpan(records[i]));
    }
    ListBuilder outer;
    outer.addList(1, inner);
    return outer.build();
}

Bytes reference(std::string_view chunk, std::string_view name)
{
    ListBuilder block;
    if (!chunk.empty()) {
        block.add(20, chunk);
    }
    if (!name.empty()) {
        block.add(21, name);
    }
    return block.build();
}

Bytes labelRecord(std::string_view name, std::string_view text)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(25, i32Bytes(100));
    fields.add(26, i32Bytes(40));
    fields.add(27, u8Bytes(1));
    fields.add(33, i32Bytes(12));
    fields.add(50, reference("Subtitle", "Subtitle"));
    ListBuilder style;
    style.add(20, i32Bytes(0xFFFFFF));
    style.add(21, i32Bytes(0x0000FF));
    style.add(28, i32Bytes(2));
    style.add(31, i32Bytes(40));
    fields.addList(52, style);
    fields.add(54, reference(text, ""));
    fields.add(140, i32Bytes(3));
    fields.add(148, f32Bytes(50.0f));
    return recordBytes(ui::recordClass::kLabel, fields);
}

Bytes imageRecord(std::string_view name, std::string_view chunk, std::string_view picture)
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, name);
    fields.add(23, i32Bytes(5));
    fields.add(25, i32Bytes(64));
    fields.add(26, i32Bytes(64));
    fields.add(33, i32Bytes(13));
    fields.add(50, reference(chunk, picture));
    return recordBytes(ui::recordClass::kImage, fields);
}

Bytes scrollBarRecord()
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, "VScrollBar");
    fields.add(25, i32Bytes(36));
    fields.add(26, i32Bytes(200));
    fields.add(27, u8Bytes(1));
    fields.add(50, reference("[X]IMG\\0", "Frame.TIF"));
    return recordBytes(ui::recordClass::kVScrollBar, fields);
}

Bytes memoRecord()
{
    ListBuilder fields;
    fields.add(20, emptyChildren());
    fields.add(22, "Memo");
    fields.add(24, i32Bytes(60));
    fields.add(25, i32Bytes(250));
    fields.add(26, i32Bytes(120));
    fields.add(27, u8Bytes(1));
    fields.add(60, reference("Overlord", "Overlord"));
    fields.add(68, wrapped({scrollBarRecord()}));
    return recordBytes(ui::recordClass::kMemo, fields);
}

Bytes panelRecord(const std::vector<Bytes>& children)
{
    ListBuilder fields;
    fields.add(20, wrapped(children));
    fields.add(22, "Pnl");
    fields.add(23, i32Bytes(10));
    fields.add(24, i32Bytes(20));
    fields.add(25, i32Bytes(300));
    fields.add(26, i32Bytes(200));
    fields.add(27, u8Bytes(1));
    fields.add(33, i32Bytes(7));
    fields.add(40, i32Bytes(-1));
    fields.add(50, reference("", "Frame.TIF"));
    fields.add(54, reference("[X]IMG\\0", "Frame.TIF"));
    fields.add(140, i32Bytes(1));
    fields.add(141, i32Bytes(2));
    fields.add(146, f32Bytes(12.5f));
    return recordBytes(ui::recordClass::kPanel, fields);
}

Bytes layoutRecord(std::string_view chunk, std::string_view name, const std::vector<Bytes>& roots,
                   bool withPayload = true)
{
    ListBuilder fields;
    fields.add(20, chunk);
    fields.add(21, name);
    fields.add(22, i32Bytes(532676609));
    fields.add(23, u8Bytes(1));
    fields.add(19, i32Bytes(-1));
    if (withPayload) {
        ListBuilder payload;
        payload.add(30, wrapped(roots));
        fields.addList(1, payload);
    }
    return recordBytes(ui::recordClass::kLayout, fields);
}

Bytes pictureRecord(std::string_view chunk, std::string_view name)
{
    ListBuilder fields;
    fields.add(20, chunk);
    fields.add(21, name);
    fields.add(32, i32Bytes(2));
    fields.add(33, i32Bytes(1));
    fields.add(19, i32Bytes(-1));
    ListBuilder payload;
    payload.add(30, Bytes(16, u8{0x80}));
    fields.addList(1, payload);
    return recordBytes({152, 0, 65, 0}, fields);
}

/// A pack with one picture in its main list and the layouts in item 39,
/// shaped like the namespace items of the game: {20 number, 21 -> {1 -> records}}.
Bytes interfacePack(const std::vector<Bytes>& layouts)
{
    ListBuilder pictures;
    pictures.add(0, pictureRecord("[X]IMG\\0", "Frame.TIF"));
    ListBuilder item26;
    item26.addList(1, pictures);

    ListBuilder item39;
    item39.add(20, "16281");
    item39.add(21, wrapped(layouts));

    ListBuilder top;
    top.addList(container::packItem::kRecords, item26);
    top.addList(ui::kLayoutItem, item39);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(1);
    w.u32v(0);
    w.fixedString("Interface", container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

Bytes testWindow()
{
    return layoutRecord("[16281]0\\0", "TestWin",
                        {panelRecord({labelRecord("Lbl", "SYSTEM_RPK@TEST@TITLE"), imageRecord("Pic", "", "frame.tif"),
                                      memoRecord()})});
}

std::filesystem::path makeOutputDir(std::string_view name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

} // namespace

TEST_CASE("a window layout parses into its tree of controls", "[layout]")
{
    const Bytes bytes = interfacePack({testWindow()});
    const Result<container::Pack> pack = container::Pack::fromMemory(bytes, "Interface.prp");
    REQUIRE(pack);
    const ui::LayoutLoader loader(*pack);
    REQUIRE(loader.layouts().size() == 1);
    CHECK(loader.find("TestWin").size() == 1);
    CHECK(loader.find("testwin").size() == 1);
    CHECK(loader.find("[16281]0\\0").size() == 1);
    CHECK(loader.find("Nothing").empty());

    const Result<ui::Layout> layout = loader.load(loader.layouts().front());
    REQUIRE(layout);
    CHECK(layout->chunk == "[16281]0\\0");
    CHECK(layout->name == "TestWin");
    CHECK(layout->globalId == 532676609u);
    CHECK(layout->flag == 1);
    REQUIRE(layout->roots.size() == 1);
    CHECK(layout->controlCount() == 5);
    CHECK(layout->depth() == 3);

    const ui::Control& panel = layout->roots.front();
    CHECK(panel.kind == ui::ControlKind::Panel);
    CHECK(panel.name == "Pnl");
    CHECK(panel.left == 10);
    CHECK(panel.top == 20);
    CHECK(panel.width == 300);
    CHECK(panel.height == 200);
    CHECK(panel.hasLeft);
    CHECK(panel.hasTop);
    CHECK(panel.visible);
    CHECK(panel.serial == 7);
    CHECK(panel.parentField == 0);
    CHECK(panel.number(ui::controlField::kAlignWidth) == 1);
    CHECK(panel.number(ui::controlField::kAlignHeight) == 2);
    REQUIRE(panel.field(146) != nullptr);
    CHECK(panel.field(146)->asFloat == Approx(12.5f));
    REQUIRE(panel.children.size() == 3);
    // the frame named by name alone and by chunk
    REQUIRE(panel.reference(50) != nullptr);
    CHECK_FALSE(panel.reference(50)->hasChunk);
    CHECK(panel.reference(50)->name == "Frame.TIF");
    REQUIRE(panel.reference(54) != nullptr);
    CHECK(panel.reference(54)->chunk == "[X]IMG\\0");
    CHECK(ui::referenceKind(panel.kind, 54) == ui::ReferenceKind::Picture);

    const ui::Control& label = panel.children[0];
    CHECK(label.kind == ui::ControlKind::Label);
    CHECK_FALSE(label.hasLeft); // left out of the record: zero
    CHECK(label.left == 0);
    CHECK(label.width == 100);
    CHECK(label.parentField == ui::controlField::kChildren);
    REQUIRE(label.font() != nullptr);
    CHECK(label.font()->name == "Subtitle");
    REQUIRE(label.text() != nullptr);
    CHECK(label.text()->chunk == "SYSTEM_RPK@TEST@TITLE");
    CHECK(ui::isTextKey(label.text()->chunk));
    CHECK_FALSE(ui::isTextKey("Hello There!!!"));
    CHECK_FALSE(ui::isTextKey("user@host"));
    // the style block is read one level deep
    const ui::Field* style = label.field(52);
    REQUIRE(style != nullptr);
    CHECK(style->kind == ui::Field::Kind::List);
    REQUIRE(style->entries.size() == 4);
    CHECK(style->entries[0].id == 20);
    CHECK(style->entries[0].asInt == 0xFFFFFF);
    CHECK(style->entries[3].id == 31);
    CHECK(style->entries[3].asInt == 40);

    const ui::Control& image = panel.children[1];
    CHECK(image.kind == ui::ControlKind::Image);
    CHECK(image.hasLeft);
    CHECK(image.left == 5);
    CHECK_FALSE(image.visible); // no field 27

    const ui::Control& memo = panel.children[2];
    CHECK(memo.kind == ui::ControlKind::Memo);
    REQUIRE(memo.children.size() == 1);
    CHECK(memo.children[0].kind == ui::ControlKind::VScrollBar);
    CHECK(memo.children[0].parentField == ui::controlField::kScrollBar);
    CHECK(memo.children[0].name == "VScrollBar");
    CHECK(memo.count() == 2);

    CHECK(layout->find("Lbl") == &label);
    CHECK(layout->find("VScrollBar") == &memo.children[0]);
    CHECK(layout->find("Nobody") == nullptr);
    size_t visited = 0;
    size_t deepest = 0;
    ui::forEachControl(*layout, [&](const ui::Control&, size_t depth) {
        ++visited;
        deepest = std::max(deepest, depth);
    });
    CHECK(visited == 5);
    CHECK(deepest == 2);

    // pictures resolve by chunk, and by name when the chunk is missing
    const ui::PictureIndex pictures(*pack);
    CHECK(pictures.size() == 1);
    REQUIRE(pictures.resolve(*panel.reference(54)));
    CHECK(pictures.resolve(*panel.reference(54))->record->name == "Frame.TIF");
    REQUIRE(pictures.resolve(*panel.reference(50)));
    REQUIRE(image.reference(50) != nullptr);
    CHECK(pictures.resolve(*image.reference(50))); // frame.tif, case ignored
    CHECK_FALSE(pictures.resolve(ui::Reference{"[Y]IMG\\9", "Other.TIF", true, true}));
}

TEST_CASE("the control classes and the roles of their references are named", "[layout]")
{
    CHECK(ui::controlKind(ui::recordClass::kPanel) == ui::ControlKind::Panel);
    CHECK(ui::controlKind(ui::recordClass::kTabControl) == ui::ControlKind::TabControl);
    CHECK(ui::controlKind(std::array<u8, 4>{99, 0, 113, 0}) == ui::ControlKind::Unknown);
    CHECK(ui::controlKind(ui::recordClass::kLayout) == ui::ControlKind::Unknown);
    CHECK(ui::controlKind(std::array<u8, 4>{4, 0, 65, 0}) == ui::ControlKind::Unknown);
    CHECK(ui::recordClass::isControl(ui::recordClass::kLabel));
    CHECK_FALSE(ui::recordClass::isControl(ui::recordClass::kLayout));
    CHECK(std::string_view(ui::controlKindName(ui::ControlKind::HScrollBar)) == "HScrollBar");
    CHECK(std::string_view(ui::controlKindName(ui::ControlKind::Unknown)) == "Control");

    CHECK(ui::referenceKind(ui::ControlKind::Label, 50) == ui::ReferenceKind::Font);
    CHECK(ui::referenceKind(ui::ControlKind::Label, 54) == ui::ReferenceKind::Text);
    CHECK(ui::referenceKind(ui::ControlKind::Button, 167) == ui::ReferenceKind::Text);
    CHECK(ui::referenceKind(ui::ControlKind::Button, 60) == ui::ReferenceKind::Font);
    CHECK(ui::referenceKind(ui::ControlKind::Button, 78) == ui::ReferenceKind::Picture);
    CHECK(ui::referenceKind(ui::ControlKind::Model, 50) == ui::ReferenceKind::Animation);
    CHECK(ui::referenceKind(ui::ControlKind::Model, 51) == ui::ReferenceKind::Model);
    CHECK(ui::referenceKind(ui::ControlKind::Effect, 83) == ui::ReferenceKind::Effect);
    CHECK(ui::referenceKind(ui::ControlKind::TabControl, 54) == ui::ReferenceKind::Font);
    CHECK(ui::referenceKind(ui::ControlKind::TabControl, 60) == ui::ReferenceKind::Picture);
    CHECK(ui::referenceKind(ui::ControlKind::Image, 51) == ui::ReferenceKind::Unknown);
    CHECK(ui::isPictureClass(std::array<u8, 4>{152, 0, 65, 0}));
    CHECK(ui::isPictureClass(std::array<u8, 4>{119, 0, 65, 0}));
    CHECK_FALSE(ui::isPictureClass(std::array<u8, 4>{53, 0, 65, 0}));

    // the schema names the classes and the shared fields
    const lab::ClassSchema* layout = lab::classSchema(ui::recordClass::kLayout);
    REQUIRE(layout != nullptr);
    CHECK(layout->name == "interfaceLayout");
    const lab::ClassSchema* label = lab::classSchema(ui::recordClass::kLabel);
    REQUIRE(label != nullptr);
    CHECK(label->name == "uiLabel");
    CHECK(label->outer == "interfaceLayout");
    CHECK(label->childPaths == "20/1/*");
    CHECK(lab::fieldName(ui::recordClass::kLabel, "23") == "left");
    CHECK(lab::fieldName(ui::recordClass::kLabel, "54") == "text");
    CHECK(lab::fieldName(ui::recordClass::kLabel, "52/31") == "textHeight");
    CHECK(lab::fieldName(ui::recordClass::kButton, "167") == "text");
    CHECK(lab::fieldName(ui::recordClass::kMemo, "68") == "scrollBar");
    REQUIRE(lab::classSchema(ui::recordClass::kTabControl) != nullptr);
    CHECK(lab::classSchema(ui::recordClass::kTabControl)->childPaths == "20/1/* 61/1/*");

    // the catalog files the records of item 39 under a kind of their own
    CHECK(project::classifyNamespaceRecord(ui::recordClass::kLayout) == AssetKind::Layout);
    CHECK(project::classifyNamespaceRecord(ui::recordClass::kPanel) == AssetKind::Editor);
    CHECK(std::string_view(assetKindName(AssetKind::Layout)) == "layout");
}

TEST_CASE("a broken layout record is refused with a reason", "[layout]")
{
    const Bytes bytes =
        interfacePack({layoutRecord("[16281]0\\0", "NoPayload", {}, false), layoutRecord("[16281]0\\1", "Empty", {})});
    const Result<container::Pack> pack = container::Pack::fromMemory(bytes, "Interface.prp");
    REQUIRE(pack);
    const ui::LayoutLoader loader(*pack);
    REQUIRE(loader.layouts().size() == 2);
    const Result<ui::Layout> broken = loader.load(loader.layouts()[0]);
    REQUIRE_FALSE(broken);
    CHECK(broken.error().message.find("no field 1") != std::string::npos);
    const Result<ui::Layout> empty = loader.load(loader.layouts()[1]);
    REQUIRE(empty);
    CHECK(empty->roots.empty());
    CHECK(empty->controlCount() == 0);
    CHECK(empty->depth() == 0);

    // a record of another class is not a layout
    const container::AssetRecord* picture = pack->findRecord("[X]IMG\\0");
    REQUIRE(picture != nullptr);
    const Result<ui::Layout> wrong = ui::parseLayout(pack->bytes(), *picture);
    REQUIRE_FALSE(wrong);
    CHECK(wrong.error().message.find("not a window layout") != std::string::npos);
}

TEST_CASE("the json of a layout names the fields after the schema and resolves the references", "[layout]")
{
    const Bytes bytes = interfacePack({testWindow()});
    const Result<container::Pack> pack = container::Pack::fromMemory(bytes, "Interface.prp");
    REQUIRE(pack);
    const ui::LayoutLoader loader(*pack);
    const Result<ui::Layout> layout = loader.load(loader.layouts().front());
    REQUIRE(layout);
    const ui::PictureIndex pictures(*pack);
    exporter::LayoutResolver resolver;
    resolver.pictures = &pictures;

    const json::Value doc = exporter::layoutJson(*layout, resolver);
    CHECK(doc.get("name").asString() == "TestWin");
    CHECK(doc.get("designWidth").asInt() == 1920);
    CHECK(doc.get("controls").asInt() == 5);
    REQUIRE(doc.get("roots").asArray().size() == 1);
    const json::Value& panel = doc.get("roots").asArray()[0];
    CHECK(panel.get("class").asString() == "Panel");
    CHECK(panel.get("flag").asString() == "(4,0,113,0)");
    CHECK(panel.get("left").asInt() == 10);
    CHECK(panel.get("visible").asBool());
    const json::Value& panelFields = panel.get("fields");
    CHECK(panelFields.get("alignWidth").asInt() == 1);
    CHECK(panelFields.get("topPercent").asNumber() == Approx(12.5));
    CHECK(panelFields.get("owner").asInt() == -1);
    CHECK(panelFields.has("frame"));
    CHECK(panelFields.get("frame").get("kind").asString() == "picture");
    CHECK(panelFields.get("frame").get("chunk").asString() == "[X]IMG\\0");
    CHECK(panelFields.get("frame").get("resolved").asBool());
    CHECK(panelFields.get("frame").get("target").asString() == "Interface.prp|[X]IMG\\0");
    CHECK(panelFields.get("frameName").get("resolved").asBool());
    CHECK_FALSE(panelFields.has("children"));
    REQUIRE(panel.get("children").asArray().size() == 3);

    const json::Value& label = panel.get("children").asArray()[0];
    CHECK(label.get("class").asString() == "Label");
    const json::Value& labelFields = label.get("fields");
    CHECK(labelFields.get("font").get("kind").asString() == "font");
    CHECK(labelFields.get("font").get("resolved").asBool());
    CHECK(labelFields.get("font").get("target").asString() == "Language/ENGLISH/Subtitle.ttf");
    // a key stays a key without the string tables, and says so
    CHECK(labelFields.get("text").get("key").asString() == "SYSTEM_RPK@TEST@TITLE");
    CHECK_FALSE(labelFields.get("text").get("resolved").asBool());
    CHECK_FALSE(labelFields.get("text").has("text"));
    CHECK(labelFields.get("style").get("color").asInt() == 0xFFFFFF);
    CHECK(labelFields.get("style").get("colorHighlighted").asInt() == 0x0000FF);
    CHECK(labelFields.get("style").get("alignHorizontal").asInt() == 2);
    CHECK(labelFields.get("style").get("textHeight").asInt() == 40);
    CHECK(labelFields.get("leftPercent").asNumber() == Approx(50.0));

    const json::Value& memo = panel.get("children").asArray()[2];
    REQUIRE(memo.get("children").asArray().size() == 1);
    CHECK(memo.get("children").asArray()[0].get("parentField").asInt() == 68);
    CHECK(memo.get("children").asArray()[0].get("class").asString() == "VScrollBar");

    // a literal text is its own resolution
    const ui::Control literal = [] {
        ui::Control control;
        control.kind = ui::ControlKind::Label;
        return control;
    }();
    const exporter::ResolvedReference plain =
        exporter::resolveReference(literal, 54, ui::Reference{"0", "", true, false}, resolver);
    CHECK(plain.kind == ui::ReferenceKind::Text);
    CHECK_FALSE(plain.isKey);
    CHECK(plain.resolved);
    CHECK(plain.text == "0");

    // the JSON round trips through the parser of the project
    const Result<json::Value> parsed = json::parse(json::stringify(doc));
    REQUIRE(parsed);
    CHECK(parsed->get("controls").asInt() == 5);
}

TEST_CASE("the layout exporter writes one json file per window", "[layout][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_layout_export");
    const std::filesystem::path packPath = dir / "Resources" / "Interface.prp";
    REQUIRE(file::ensureDirectory(packPath.parent_path()));
    REQUIRE(file::writeAll(packPath, interfacePack({testWindow()})));

    exporter::LayoutExporter layoutExporter;
    CHECK(layoutExporter.name() == "layout");
    CHECK(layoutExporter.accepts(AssetKind::Layout));
    CHECK_FALSE(layoutExporter.accepts(AssetKind::Editor));

    exporter::ExportContext context;
    context.gameRoot = dir;
    AssetRef asset;
    asset.kind = AssetKind::Layout;
    asset.file = "Resources/Interface.prp";
    asset.chunk = "[16281]0\\0";
    asset.name = "TestWin";
    exporter::ExportTarget target;
    target.directory = dir / "out";
    target.baseName = "TestWin";
    exporter::ExportOptions options;
    options.outputDir = dir / "out";
    const CancelToken idle;
    const Result<exporter::ExportOutput> output =
        layoutExporter.run(asset, target, options, context, [](const JobProgress&) {}, idle);
    REQUIRE(output);
    REQUIRE(output->written.size() == 1);
    CHECK(output->written[0].filename() == "TestWin.json");
    const Result<Bytes> written = file::readAll(output->written[0]);
    REQUIRE(written);
    const Result<json::Value> doc =
        json::parse(std::string_view(reinterpret_cast<const char*>(written->data()), written->size()));
    REQUIRE(doc);
    CHECK(doc->get("name").asString() == "TestWin");
    CHECK(doc->get("roots").asArray()[0].get("fields").get("frame").get("resolved").asBool());

    // the planned name of the file is the window, not the chunk
    const exporter::ExportTarget planned = exporter::exportTargetFor(asset, dir / "plan", exporter::ExportLayout::Flat);
    CHECK(planned.baseName == "TestWin");

    // a chunk the pack does not hold is refused
    asset.chunk = "[16281]0\\7";
    const Result<exporter::ExportOutput> missing =
        layoutExporter.run(asset, target, options, context, [](const JobProgress&) {}, idle);
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message.find("no window layout") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("every window of the two interface packs parses and the survey numbers hold", "[layout][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<container::Pack> base = container::Pack::open(root / "Resources" / "Interface.prp");
    const Result<container::Pack> patch = container::Pack::open(root / "Resources" / "Interface Patch.prp");
    REQUIRE(base);
    REQUIRE(patch);
    ui::PictureIndex pictures(*base);
    pictures.add(*patch);
    // 233 interface pictures of the three IMG classes and 8 textures
    CHECK(pictures.size() == 241);

    std::map<ui::ControlKind, size_t> classes;
    std::map<std::string, size_t> namesBase;
    std::map<std::string, size_t> namesPatch;
    std::set<std::string> fonts;
    size_t windows = 0;
    size_t controls = 0;
    size_t deepest = 0;
    size_t maxRight = 0;
    size_t maxBottom = 0;
    size_t uniqueSerials = 0;
    size_t textKeys = 0;
    size_t textLiterals = 0;
    size_t pictureRefs = 0;
    size_t picturesResolved = 0;
    std::set<std::string> keys;
    size_t unnamed = 0;

    const auto survey = [&](const container::Pack& pack, std::map<std::string, size_t>& names) {
        const ui::LayoutLoader loader(pack);
        for (const container::AssetRecord& record : loader.layouts()) {
            INFO(record.chunk);
            const Result<ui::Layout> layout = loader.load(record);
            REQUIRE(layout);
            ++windows;
            names[layout->name] += 1;
            controls += layout->controlCount();
            deepest = std::max(deepest, layout->depth());
            CHECK(layout->flag == 1);
            CHECK_FALSE(layout->roots.empty());
            CHECK(layout->roots.size() <= 4);
            for (const ui::Control& rootControl : layout->roots) {
                maxRight = std::max<size_t>(maxRight, static_cast<size_t>(rootControl.left + rootControl.width));
                maxBottom = std::max<size_t>(maxBottom, static_cast<size_t>(rootControl.top + rootControl.height));
            }
            std::set<i32> serials;
            size_t counted = 0;
            ui::forEachControl(*layout, [&](const ui::Control& control, size_t) {
                ++counted;
                classes[control.kind] += 1;
                CHECK(control.kind != ui::ControlKind::Unknown);
                if (control.name.empty()) {
                    ++unnamed;
                }
                serials.insert(control.serial);
                if (const ui::Reference* font = control.font()) {
                    fonts.insert(font->hasName ? font->name : font->chunk);
                }
                if (const ui::Reference* text = control.text()) {
                    if (ui::isTextKey(text->chunk)) {
                        ++textKeys;
                        keys.insert(text->chunk);
                    } else {
                        ++textLiterals;
                    }
                }
                for (const ui::Field& field : control.fields) {
                    if (field.kind != ui::Field::Kind::Reference ||
                        ui::referenceKind(control.kind, field.id) != ui::ReferenceKind::Picture) {
                        continue;
                    }
                    ++pictureRefs;
                    if (pictures.resolve(field.reference)) {
                        ++picturesResolved;
                    }
                }
            });
            CHECK(counted == layout->controlCount());
            if (serials.size() == counted) {
                ++uniqueSerials;
            }
        }
    };
    survey(*base, namesBase);
    survey(*patch, namesPatch);

    // the survey of the bench: 69 + 91 windows, 3 574 controls, five levels,
    // the roots reaching 1920 x 1080
    CHECK(windows == 160);
    CHECK(namesBase.size() == 69);
    // 91 records, one name twice: the patch holds P2MultiPlayerScore two times
    CHECK(namesPatch.size() == 90);
    CHECK(namesPatch["P2MultiPlayerScore"] == 2);
    CHECK(controls == 3574);
    CHECK(deepest == 5);
    CHECK(maxRight == 1920);
    CHECK(maxBottom == 1080);
    CHECK(unnamed == 0);
    CHECK(uniqueSerials == 139);
    CHECK(classes[ui::ControlKind::Label] == 1213);
    CHECK(classes[ui::ControlKind::Panel] == 817);
    CHECK(classes[ui::ControlKind::Button] == 743);
    CHECK(classes[ui::ControlKind::Image] == 332);
    CHECK(classes[ui::ControlKind::Model] == 185);
    CHECK(classes[ui::ControlKind::Memo] == 75);
    CHECK(classes[ui::ControlKind::TabControl] == 70);
    CHECK(classes[ui::ControlKind::ListBox] == 40);
    CHECK(classes[ui::ControlKind::Gauge] == 28);
    CHECK(classes[ui::ControlKind::Edit] == 22);
    CHECK(classes[ui::ControlKind::HScrollBar] == 22);
    CHECK(classes[ui::ControlKind::VScrollBar] == 18);
    CHECK(classes[ui::ControlKind::Effect] == 9);
    CHECK(classes.size() == 13);

    // every window of the base pack is in the patch; the patch adds the
    // split screen copies for players 2 to 4 and the difficulty window
    size_t patchOnly = 0;
    for (const auto& [name, count] : namesPatch) {
        if (!namesBase.contains(name)) {
            ++patchOnly;
            CHECK((name == "DifficultyWin" || name.starts_with("P2") || name.starts_with("P3") ||
                   name.starts_with("P4")));
        }
    }
    CHECK(patchOnly == 21);
    for (const auto& [name, count] : namesBase) {
        CHECK(namesPatch.contains(name));
    }

    // the fonts are the three TrueType files of Language/ENGLISH, by stem
    CHECK(fonts == std::set<std::string>{"Overlord", "Subtitle", "Title"});
    for (const char* file : {"Overlord.TTF", "Subtitle.ttf", "Title.TTF"}) {
        CHECK(std::filesystem::exists(root / "Language" / "ENGLISH" / file));
    }

    // 704 labels and 527 buttons key into the string tables, 87 carry a literal
    CHECK(textKeys == 1231);
    CHECK(textLiterals == 87);
    // the pictures resolve by chunk, then by name, inside the two packs; the
    // rest name records neither pack holds (MainInt_Frames.TIF[8], a bmp of
    // the title screen)
    CHECK(pictureRefs == 7387);
    CHECK(picturesResolved == 7131);

    // the keys resolve against the string tables of the installation
    const Result<text::LocalizationIndex> strings = text::LocalizationIndex::build(root);
    REQUIRE(strings);
    size_t resolved = 0;
    std::set<std::string> dead;
    for (const std::string& key : keys) {
        if (strings->find(key) != nullptr) {
            ++resolved;
        } else {
            dead.insert(key);
        }
    }
    // 246 distinct keys over 1 231 references; nine name rows no table carries
    CHECK(keys.size() == 246);
    CHECK(resolved == 237);
    CHECK(dead.size() == 9);
}
