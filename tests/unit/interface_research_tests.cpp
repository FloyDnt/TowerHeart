// The windows of the two interface packs looked at as a whole: how the pixel
// fields of a control meet its percent fields, how a picture fills the
// control that names it, what the patch pack changes in a window the base
// pack carries, which siblings overlap and share a name, and the order the
// fields of a class keep. The numbers are those of the installation.

#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/image/loader.hpp>
#include <th/interface/layout.hpp>
#include <th/text/localisation.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace th;
using th::test::gameRootOrSkip;

namespace {

/// The windows of one pack, in the order the pack lists them.
struct PackWindows
{
    container::Pack pack;
    std::vector<ui::Layout> layouts;
};

PackWindows windowsOf(const std::filesystem::path& file)
{
    Result<container::Pack> pack = container::Pack::open(file);
    REQUIRE(pack);
    PackWindows out{std::move(*pack), {}};
    const ui::LayoutLoader loader(out.pack);
    for (const container::AssetRecord& record : loader.layouts()) {
        Result<ui::Layout> layout = loader.load(record);
        REQUIRE(layout);
        out.layouts.push_back(std::move(*layout));
    }
    return out;
}

/// A control with the size of the list it sits in: its parent's, or the
/// design space for a root.
using ControlVisit = std::function<void(const ui::Control&, i32 parentWidth, i32 parentHeight)>;

void visitSized(const std::vector<ui::Control>& controls, i32 width, i32 height, const ControlVisit& visit)
{
    for (const ui::Control& control : controls) {
        visit(control, width, height);
        visitSized(control.children, control.width, control.height, visit);
    }
}

void visitAll(const std::vector<const PackWindows*>& packs, const ControlVisit& visit)
{
    for (const PackWindows* windows : packs) {
        for (const ui::Layout& layout : windows->layouts) {
            visitSized(layout.roots, ui::kDesignWidth, ui::kDesignHeight, visit);
        }
    }
}

/// The percent fields and the pixels each one stands for: the edge or the
/// gap it names, and the size of the parent it is a percentage of.
struct PercentField
{
    u32 id;
    i32 pixels;
    i32 parentSize;
};

std::array<PercentField, 6> percentFields(const ui::Control& c, i32 width, i32 height)
{
    return {PercentField{146, c.top, height},  PercentField{147, height - c.top - c.height, height},
            PercentField{148, c.left, width},  PercentField{149, width - c.left - c.width, width},
            PercentField{150, c.width, width}, PercentField{151, c.height, height}};
}

/// The percent fields a mode of 140 (the width) or 141 (the height) keeps in
/// step with the pixels: 1 the near edge and the size, 2 the far edge and the
/// size, 3 both edges, 4 the size alone.
std::set<u32> fieldsOfMode(u32 axis, i32 mode)
{
    const bool width = axis == ui::controlField::kAlignWidth;
    switch (mode) {
    case 1: return width ? std::set<u32>{148, 150} : std::set<u32>{146, 151};
    case 2: return width ? std::set<u32>{149, 150} : std::set<u32>{147, 151};
    case 3: return width ? std::set<u32>{148, 149} : std::set<u32>{146, 147};
    case 4: return width ? std::set<u32>{150} : std::set<u32>{151};
    default: return {};
    }
}

/// How the stored percentage meets the pixels: the difference in pixels of
/// the parent, percentage * parent / 100 - pixels.
std::optional<double> percentGap(const ui::Control& control, const PercentField& field)
{
    const ui::Field* stored = control.field(field.id);
    if (stored == nullptr || stored->kind != ui::Field::Kind::Number || field.parentSize == 0) {
        return std::nullopt;
    }
    return static_cast<double>(stored->asFloat) * field.parentSize / 100.0 - field.pixels;
}

/// What the percentages of the game do against the pixels, over every control.
struct PercentTally
{
    size_t usedWithin = 0;  // a field the mode keeps, within one pixel of the parent
    size_t usedFloor = 0;   // of those, the pixels the whole part of percentage * parent / 100
    size_t usedDiffer = 0;  // a field the mode keeps, farther off
    size_t otherWithin = 0; // a field the mode does not keep, within one pixel
    size_t otherDiffer = 0;
    std::map<std::pair<u32, i32>, std::pair<size_t, size_t>> perMode; // (axis, mode) -> (within, differ)
};

void tallyPercents(const ui::Control& control, i32 width, i32 height, PercentTally& tally)
{
    for (const u32 axis : {ui::controlField::kAlignWidth, ui::controlField::kAlignHeight}) {
        const i32 mode = control.number(axis).value_or(0);
        const std::set<u32> used = fieldsOfMode(axis, mode);
        const bool widthAxis = axis == ui::controlField::kAlignWidth;
        for (const PercentField& field : percentFields(control, width, height)) {
            const bool fieldOfAxis = (field.id == 148 || field.id == 149 || field.id == 150) == widthAxis;
            const std::optional<double> gap = fieldOfAxis ? percentGap(control, field) : std::nullopt;
            if (!gap) {
                continue;
            }
            const bool within = std::abs(*gap) <= 1.0;
            const bool keeps = used.contains(field.id);
            (keeps ? (within ? tally.usedWithin : tally.usedDiffer)
                   : (within ? tally.otherWithin : tally.otherDiffer)) += 1;
            if (keeps && within && *gap >= 0.0 && *gap < 1.0) {
                ++tally.usedFloor;
            }
            auto& cell = tally.perMode[{field.id, mode}];
            (within ? cell.first : cell.second) += 1;
        }
    }
}

} // namespace

TEST_CASE("the percent fields follow the pixel fields the alignment mode keeps", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    PercentTally tally;
    size_t controls = 0;
    visitAll({&base, &patch}, [&](const ui::Control& control, i32 width, i32 height) {
        ++controls;
        tallyPercents(control, width, height, tally);
    });
    CHECK(controls == 3574);
    // a field the mode keeps is the pixels over the size of the direct parent
    // (the design space for a root) within a pixel in 5 759 of 6 622 values;
    // the pixels are the whole part of percentage * parent / 100 in 5 293
    CHECK(tally.usedWithin == 5759);
    CHECK(tally.usedDiffer == 863);
    CHECK(tally.usedFloor == 5293);
    // the far edge of a control kept by its near edge, and the reverse, never
    // meets the pixels: a stale value of another mode
    CHECK(tally.perMode[{149, 1}] == std::pair<size_t, size_t>{0, 332});
    CHECK(tally.perMode[{148, 2}] == std::pair<size_t, size_t>{0, 116});
    CHECK(tally.perMode[{147, 1}] == std::pair<size_t, size_t>{0, 83});
    CHECK(tally.perMode[{146, 2}] == std::pair<size_t, size_t>{0, 166});
    // the near edge under mode 1, the far edge under 2, both under 3, the size under 4
    CHECK(tally.perMode[{148, 1}] == std::pair<size_t, size_t>{840, 76});
    CHECK(tally.perMode[{149, 2}] == std::pair<size_t, size_t>{179, 138});
    CHECK(tally.perMode[{148, 3}] == std::pair<size_t, size_t>{448, 159});
    CHECK(tally.perMode[{149, 3}] == std::pair<size_t, size_t>{520, 85});
    CHECK(tally.perMode[{150, 4}] == std::pair<size_t, size_t>{215, 26});
    CHECK(tally.perMode[{146, 1}] == std::pair<size_t, size_t>{1151, 234});
    CHECK(tally.perMode[{147, 2}] == std::pair<size_t, size_t>{157, 56});
    CHECK(tally.perMode[{151, 4}] == std::pair<size_t, size_t>{93, 5});
}

namespace {

/// The size of a picture the index resolves to: fields 32 and 33 of an
/// interface image, the top level of a texture.
std::pair<i32, i32> pictureSize(const ui::PictureIndex::Hit& hit)
{
    const ByteSpan bytes = hit.pack->bytes();
    const container::List& list = hit.record->record.list;
    if (const container::Entry* width = list.find(32); width != nullptr) {
        const container::Entry* height = list.find(33);
        REQUIRE(height != nullptr);
        return {container::readI32(bytes, *width), container::readI32(bytes, *height)};
    }
    Result<std::vector<image::StoredLevel>> levels = image::storedLevels(*hit.record, bytes);
    REQUIRE(levels);
    REQUIRE_FALSE(levels->empty());
    return {static_cast<i32>(levels->front().width), static_cast<i32>(levels->front().height)};
}

/// The fields a control is framed by: the frame of a panel, a list, a memo
/// and an edit, and the frames of the three states of a button.
bool isFrameField(ui::ControlKind kind, u32 id)
{
    switch (kind) {
    case ui::ControlKind::Panel:
    case ui::ControlKind::ListBox:
    case ui::ControlKind::Memo:
    case ui::ControlKind::Edit: return id == 50 || id == 54;
    case ui::ControlKind::Button: return id == 50 || id == 54 || id == 64 || id == 77;
    default: return false;
    }
}

/// Whether the picture `Name[k]` opens eight pieces `Name[k]` to `Name[k+7]`
/// laid out as a frame: three across the top of one height, a left and a right
/// side, three across the bottom, the corners as wide as the sides.
bool opensFrame(const ui::PictureIndex& pictures, const std::string& name)
{
    const size_t open = name.rfind('[');
    if (open == std::string::npos || name.back() != ']') {
        return false;
    }
    const int first = std::stoi(name.substr(open + 1));
    std::array<std::pair<i32, i32>, 8> piece{};
    for (int i = 0; i < 8; ++i) {
        ui::Reference reference;
        reference.name = name.substr(0, open + 1) + std::to_string(first + i) + "]";
        reference.hasName = true;
        const std::optional<ui::PictureIndex::Hit> hit = pictures.resolve(reference);
        if (!hit) {
            return false;
        }
        piece[static_cast<size_t>(i)] = pictureSize(*hit);
    }
    const auto w = [&piece](size_t i) { return piece[i].first; };
    const auto h = [&piece](size_t i) { return piece[i].second; };
    return h(0) == h(1) && h(1) == h(2) && h(5) == h(6) && h(6) == h(7) && w(0) == w(3) && w(3) == w(5) &&
           w(2) == w(4) && w(4) == w(7) && w(1) == w(6) && h(3) == h(4);
}

/// How the pictures of the windows meet the controls that name them.
struct PictureTally
{
    size_t frames = 0;                    // resolved references in a frame field
    size_t framePieces = 0;               // of those, the first of eight pieces laid out as a frame
    std::map<std::string, size_t> images; // the picture of an Image control against its size
};

std::string fit(std::pair<i32, i32> picture, const ui::Control& control)
{
    if (picture.first == control.width && picture.second == control.height) {
        return "equal";
    }
    if (picture.first <= control.width && picture.second <= control.height) {
        return "smaller";
    }
    return picture.first >= control.width && picture.second >= control.height ? "larger" : "mixed";
}

void tallyPictures(const ui::PictureIndex& pictures, const ui::Control& control, PictureTally& tally)
{
    for (const ui::Field& field : control.fields) {
        if (field.kind != ui::Field::Kind::Reference ||
            ui::referenceKind(control.kind, field.id) != ui::ReferenceKind::Picture) {
            continue;
        }
        const std::optional<ui::PictureIndex::Hit> hit = pictures.resolve(field.reference);
        if (control.kind == ui::ControlKind::Image) {
            tally.images[hit ? fit(pictureSize(*hit), control) : std::string("dead")] += 1;
        }
        if (hit && isFrameField(control.kind, field.id)) {
            ++tally.frames;
            tally.framePieces += opensFrame(pictures, hit->record->name) ? 1 : 0;
        }
    }
}

} // namespace

TEST_CASE("a frame names the first of eight pieces and a picture fills its control", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    ui::PictureIndex pictures(base.pack);
    pictures.add(patch.pack);
    PictureTally tally;
    visitAll({&base, &patch}, [&](const ui::Control& control, i32, i32) { tallyPictures(pictures, control, tally); });
    // a frame field that resolves names the first of eight pieces laid out as
    // a frame (Main_Window_Frame.TIF[0] to [7], MainInt_ButStretch2.TIF[9] to
    // [16]) in 2 032 of 2 062; the 30 others name a piece in the middle of one
    // (Fr_Double.BMP[1] on 20 list boxes, MainInt_ButStretch2.TIF[17] on 4
    // buttons), a row of three (Button_Line.TIF[0]) or a single picture
    CHECK(tally.frames == 2062);
    CHECK(tally.framePieces == 2032);
    // an Image control is as large as its picture on 59 of 298, the rest
    // stretch it, shrink it or both: the picture is drawn to the control
    CHECK(tally.images["equal"] == 59);
    CHECK(tally.images["larger"] == 134);
    CHECK(tally.images["smaller"] == 49);
    CHECK(tally.images["mixed"] == 56);
    CHECK(tally.images["dead"] == 34);
}

namespace {

/// The bytes of field 1 of a window record, the tree of its controls.
ByteSpan payloadOf(const container::Pack& pack, std::string_view chunk)
{
    const container::AssetRecord* record = nullptr;
    for (const container::AssetRecord& candidate : pack.recordsOf(ui::kLayoutItem)) {
        if (candidate.chunk == chunk) {
            record = &candidate;
        }
    }
    REQUIRE(record != nullptr);
    const container::Entry* payload = record->record.list.find(ui::layoutField::kPayload);
    REQUIRE(payload != nullptr);
    return pack.bytes().subspan(static_cast<size_t>(payload->offset()), static_cast<size_t>(payload->size()));
}

void addDifference(ui::LayoutDifference& total, const ui::LayoutDifference& one)
{
    total.added += one.added;
    total.removed += one.removed;
    total.changed += one.changed;
    total.moved += one.moved;
    total.reordered += one.reordered;
}

} // namespace

TEST_CASE("the patch pack carries every window of the base pack again, changed", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    size_t pairs = 0;
    size_t sameBytes = 0;
    size_t sameControls = 0;
    size_t unchanged = 0;
    ui::LayoutDifference total;
    for (const ui::Layout& first : base.layouts) {
        for (const ui::Layout& second : patch.layouts) {
            if (second.name != first.name) {
                continue;
            }
            ++pairs;
            const ByteSpan a = payloadOf(base.pack, first.chunk);
            const ByteSpan b = payloadOf(patch.pack, second.chunk);
            sameBytes += std::equal(a.begin(), a.end(), b.begin(), b.end()) ? 1 : 0;
            const ui::LayoutDifference difference = ui::compareLayouts(first, second);
            sameControls += difference.added == 0 && difference.removed == 0 ? 1 : 0;
            unchanged += difference.differing() == 0 ? 1 : 0;
            addDifference(total, difference);
        }
    }
    // 69 windows in both packs; the bytes of none are equal, 59 keep their set
    // of controls (the patch adds 83 controls to 9 windows and takes 5 out of
    // 4: one of the two OverlordLogo of Options among them), one differs in
    // the order of its controls alone (DungeonInterface)
    CHECK(pairs == 69);
    CHECK(sameBytes == 0);
    CHECK(sameControls == 59);
    CHECK(unchanged == 1);
    CHECK(total.added == 83);
    CHECK(total.removed == 5);
    CHECK(total.changed == 556);
    CHECK(total.moved == 541);
    CHECK(total.reordered == 657);
}

namespace {

/// Siblings: the controls of one list, the contents, the tab pages or the
/// scroll bar of one parent.
using SiblingVisit = std::function<void(const std::vector<const ui::Control*>&)>;

void visitSiblings(const std::vector<ui::Control>& controls, const SiblingVisit& visit)
{
    std::map<u32, std::vector<const ui::Control*>> lists;
    for (const ui::Control& control : controls) {
        lists[control.parentField].push_back(&control);
        visitSiblings(control.children, visit);
    }
    for (const auto& [field, list] : lists) {
        visit(list);
    }
}

bool overlap(const ui::Control& a, const ui::Control& b)
{
    if (a.width <= 0 || a.height <= 0 || b.width <= 0 || b.height <= 0) {
        return false;
    }
    return a.left < b.left + b.width && b.left < a.left + a.width && a.top < b.top + b.height &&
           b.top < a.top + a.height;
}

/// Overlapping siblings and what field 28 says of each pair, the second one
/// the later in the file.
struct OverlapTally
{
    size_t pairs = 0;
    size_t lists = 0;
    std::map<std::string, size_t> depth;
};

const char* depthVerdict(const ui::Control& earlier, const ui::Control& later)
{
    const std::optional<i32> first = earlier.number(28);
    const std::optional<i32> second = later.number(28);
    if (!first || !second) {
        return "missing";
    }
    if (*first == *second) {
        return "equal";
    }
    return *first < *second ? "grows" : "falls";
}

void tallyOverlaps(const std::vector<const ui::Control*>& list, OverlapTally& tally)
{
    bool any = false;
    for (size_t i = 0; i < list.size(); ++i) {
        for (size_t j = i + 1; j < list.size(); ++j) {
            if (overlap(*list[i], *list[j])) {
                any = true;
                ++tally.pairs;
                tally.depth[depthVerdict(*list[i], *list[j])] += 1;
            }
        }
    }
    tally.lists += any ? 1 : 0;
}

/// How many controls of the list carry a name another one of it carries.
size_t sharedNames(const std::vector<const ui::Control*>& list)
{
    std::map<std::string, size_t> names;
    for (const ui::Control* control : list) {
        names[control->name] += 1;
    }
    size_t shared = 0;
    for (const auto& [name, count] : names) {
        shared += count > 1 ? count : 0;
    }
    return shared;
}

} // namespace

TEST_CASE("overlapping siblings and the names they share", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    OverlapTally overlaps;
    size_t sharing = 0;
    size_t sharingLists = 0;
    std::set<std::string> sharingWindows;
    for (const PackWindows* windows : {&base, &patch}) {
        for (const ui::Layout& layout : windows->layouts) {
            visitSiblings(layout.roots, [&](const std::vector<const ui::Control*>& list) {
                tallyOverlaps(list, overlaps);
                const size_t shared = sharedNames(list);
                sharing += shared;
                sharingLists += shared > 0 ? 1 : 0;
                if (shared > 0) {
                    sharingWindows.insert(windows->pack.path().filename().string() + "|" + layout.chunk);
                }
            });
        }
    }
    // 2 277 pairs of siblings overlap, in 309 lists; field 28 of the later one
    // is never below the earlier one's: the file order and field 28 agree on
    // what lies on top wherever both are there
    CHECK(overlaps.pairs == 2277);
    CHECK(overlaps.lists == 309);
    CHECK(overlaps.depth["missing"] == 1234);
    CHECK(overlaps.depth["equal"] == 601);
    CHECK(overlaps.depth["grows"] == 442);
    CHECK(overlaps.depth["falls"] == 0);
    // 186 controls carry a name another control of their list carries
    // (Line_Top, OverlordLogo, ActionSlotLeftB), in 73 lists of 49 windows
    CHECK(sharing == 186);
    CHECK(sharingLists == 73);
    CHECK(sharingWindows.size() == 49);
}

namespace {

/// The order the fields of each class keep, as pairs seen one in front of
/// the other in some record of the class.
struct OrderTally
{
    std::map<std::array<u8, 4>, std::set<std::pair<u32, u32>>> before;
    size_t zeros = 0;         // a stored 0 in 23 to 26
    size_t lacksLeft = 0;     // records without 23
    size_t lacksTop = 0;      // records without 24
    size_t leftAfterName = 0; // records with 23 straight behind 22
    size_t withLeft = 0;
};

bool storesZeroPlace(const ui::Field& field)
{
    return field.id >= ui::controlField::kLeft && field.id <= ui::controlField::kHeight &&
           field.kind == ui::Field::Kind::Number && field.asInt == 0;
}

void tallyOrder(const ui::Control& control, OrderTally& tally)
{
    std::set<std::pair<u32, u32>>& seen = tally.before[control.flag];
    for (size_t i = 0; i < control.fields.size(); ++i) {
        const u32 id = control.fields[i].id;
        tally.zeros += storesZeroPlace(control.fields[i]) ? 1 : 0;
        if (id == ui::controlField::kLeft) {
            ++tally.withLeft;
            tally.leftAfterName += i > 0 && control.fields[i - 1].id == ui::controlField::kName ? 1 : 0;
        }
        for (size_t j = i + 1; j < control.fields.size(); ++j) {
            seen.insert({id, control.fields[j].id});
        }
    }
    tally.lacksLeft += control.field(ui::controlField::kLeft) == nullptr ? 1 : 0;
    tally.lacksTop += control.field(ui::controlField::kTop) == nullptr ? 1 : 0;
}

} // namespace

TEST_CASE("the records of one control class keep one order of fields", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    OrderTally tally;
    visitAll({&base, &patch}, [&](const ui::Control& control, i32, i32) { tallyOrder(control, tally); });
    size_t clashes = 0;
    for (const auto& [flag, pairs] : tally.before) {
        for (const auto& [a, b] : pairs) {
            clashes += pairs.contains({b, a}) ? 1 : 0;
        }
    }
    // in the order the bytes lie no two fields of a class stand both ways
    CHECK(tally.before.size() == 13);
    CHECK(clashes == 0);
    // a left or a top of 0 is never stored: 1 067 records lack 23, 813 lack 24
    CHECK(tally.zeros == 0);
    CHECK(tally.lacksLeft == 1067);
    CHECK(tally.lacksTop == 813);
    // where 23 is there it follows the name, 22
    CHECK(tally.leftAfterName == tally.withLeft);
}

namespace {

// The place the alignment fields give a control against its pixel fields,
// per axis and mode, in a parent of the size its pixel fields give.

struct PlaceTally
{
    /// (axis, mode) -> controls whose place meets the pixel fields, those it does not
    std::map<std::pair<ui::Axis, ui::AlignMode>, std::pair<size_t, size_t>> byMode;
    size_t differ = 0; // controls whose place differs along either axis
    size_t windows = 0;
    bool windowDiffers = false; // the window walked holds such a control
};

bool meetsPixels(const ui::Control& control, ui::Axis axis, i32 parent)
{
    const ui::Span span = ui::placeAlong(control, axis, parent);
    const bool across = axis == ui::Axis::Across;
    const i32 start = across ? control.left : control.top;
    const i32 size = across ? control.width : control.height;
    return std::abs(span.start - start) <= 1 && std::abs(span.size - size) <= 1;
}

void tallyPlaces(const std::vector<ui::Control>& controls, i32 width, i32 height, PlaceTally& tally)
{
    for (const ui::Control& control : controls) {
        bool own = false;
        for (const auto& [axis, parent] : {std::pair{ui::Axis::Across, width}, std::pair{ui::Axis::Down, height}}) {
            const bool meets = meetsPixels(control, axis, parent);
            auto& count = tally.byMode[{axis, ui::alignMode(control, axis)}];
            (meets ? count.first : count.second) += 1;
            own = own || !meets;
        }
        tally.differ += own ? 1 : 0;
        tally.windowDiffers = tally.windowDiffers || own;
        tallyPlaces(control.children, control.width, control.height, tally);
    }
}

using Place = std::pair<ui::Axis, ui::AlignMode>;
using Counts = std::pair<size_t, size_t>;

} // namespace

TEST_CASE("the alignment fields place a control where its pixel fields often do not", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    PlaceTally tally;
    for (const PackWindows* windows : {&base, &patch}) {
        for (const ui::Layout& layout : windows->layouts) {
            tally.windowDiffers = false;
            tallyPlaces(layout.roots, ui::kDesignWidth, ui::kDesignHeight, tally);
            tally.windows += tally.windowDiffers ? 1 : 0;
        }
    }
    using enum ui::AlignMode;
    constexpr ui::Axis across = ui::Axis::Across;
    constexpr ui::Axis down = ui::Axis::Down;
    // the place and the size by the rule of the mode, in a parent as long as
    // its pixel fields say, meet the pixel fields within one pixel or not
    CHECK(tally.byMode[Place{across, Pixels}] == Counts{6, 0});
    CHECK(tally.byMode[Place{across, Near}] == Counts{1067, 116});
    CHECK(tally.byMode[Place{across, Far}] == Counts{323, 195});
    CHECK(tally.byMode[Place{across, Both}] == Counts{1192, 191});
    CHECK(tally.byMode[Place{across, Centre}] == Counts{326, 158});
    CHECK(tally.byMode[Place{down, Pixels}] == Counts{14, 0});
    CHECK(tally.byMode[Place{down, Near}] == Counts{2132, 120});
    CHECK(tally.byMode[Place{down, Far}] == Counts{442, 115});
    CHECK(tally.byMode[Place{down, Both}] == Counts{421, 11});
    CHECK(tally.byMode[Place{down, Centre}] == Counts{263, 56});
    // the controls placed elsewhere than their pixel fields say, and every
    // window holds one: the pixel fields of a root were saved at a width of
    // its own (1 391 on 15 roots of mode 3, 1 388 on 11, 1 558 on 6)
    CHECK(tally.differ == 704);
    CHECK(tally.windows == 160);
}

namespace {

ui::Span along(const ui::Layout& layout, std::string_view name, ui::Axis axis, i32 parent)
{
    const ui::Control* control = layout.find(name);
    REQUIRE(control != nullptr);
    return ui::placeAlong(*control, axis, parent);
}

bool operator==(const ui::Span& a, const ui::Span& b)
{
    return a.start == b.start && a.size == b.size;
}

} // namespace

TEST_CASE("the window Options placed by its alignment fields as the game showed it", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    const auto options = std::find_if(patch.layouts.begin(), patch.layouts.end(),
                                      [](const ui::Layout& layout) { return layout.name == "Options"; });
    REQUIRE(options != patch.layouts.end());
    using ui::Axis;
    // the column: 1 920 less 7 % and its 600, from 1 185.6 (the pixel field 706)
    CHECK(along(*options, "OptionsPnl", Axis::Across, 1920) == ui::Span{1185, 600});
    CHECK(along(*options, "OptionsPnl", Axis::Down, 1080) == ui::Span{0, 1080});
    // inside the 600 x 1 080 of the column: the dark band of Column, centred,
    // its top and bottom offsets past the screen
    CHECK(along(*options, "Column", Axis::Across, 600) == ui::Span{25, 550});
    CHECK(along(*options, "Column", Axis::Down, 1080) == ui::Span{-20, 1130});
    // the title at 28 % (its middle at about 340 in the frame of the game)
    CHECK(along(*options, "Options", Axis::Across, 600) == ui::Span{75, 450});
    CHECK(along(*options, "Options", Axis::Down, 1080) == ui::Span{302, 90});
    // the buttons at 40, 46 and 52 % with an offset of 10, the whole width
    CHECK(along(*options, "AudioBtn", Axis::Down, 1080) == ui::Span{442, 45});
    CHECK(along(*options, "DisplayBtn", Axis::Down, 1080) == ui::Span{506, 45});
    CHECK(along(*options, "ControlsBtn", Axis::Down, 1080) == ui::Span{571, 45});
    CHECK(along(*options, "AudioBtn", Axis::Across, 600) == ui::Span{0, 600});
    // Back at 15 % from the right of the column and 10 % from its bottom
    CHECK(along(*options, "BackBtn", Axis::Across, 600) == ui::Span{210, 300});
    CHECK(along(*options, "BackBtn", Axis::Down, 1080) == ui::Span{927, 45});
    // the logo, a model without a size: a point, the middle of the column at 20 %
    CHECK(along(*options, "OverlordLogo", Axis::Across, 600) == ui::Span{300, 0});
    CHECK(along(*options, "OverlordLogo", Axis::Down, 1080) == ui::Span{216, 0});
}

namespace {

struct OrderAndPlatforms
{
    std::map<i32, size_t> tabOrder;  // 153
    std::map<i32, size_t> platforms; // 154
    std::map<std::string, i32> cheats;
    std::map<std::string, i32> options; // 154 of the controls of Options
};

void tallyOrder(const ui::Layout& layout, OrderAndPlatforms& tally)
{
    ui::forEachControl(layout, [&](const ui::Control& control, size_t) {
        if (const std::optional<i32> order = control.number(153)) {
            ++tally.tabOrder[*order];
            if (control.name.starts_with("CheatBtn")) {
                tally.cheats[control.name] = *order;
            }
        }
        if (const std::optional<i32> platform = control.number(ui::controlField::kPlatforms)) {
            ++tally.platforms[*platform];
            if (layout.name == "Options") {
                tally.options[control.name] = *platform;
            }
        }
    });
}

} // namespace

TEST_CASE("field 154 keeps a control to one platform and 153 numbers the tab order", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    OrderAndPlatforms tally;
    for (const PackWindows* windows : {&base, &patch}) {
        for (const ui::Layout& layout : windows->layouts) {
            tallyOrder(layout, tally);
        }
    }
    // 153 runs 1 to 24 through the buttons and tabs of a window, -1 out of
    // the order: CheatBtn1 to CheatBtn15 carry 10 to 24
    size_t ordered = 0;
    for (const auto& [value, count] : tally.tabOrder) {
        ordered += count;
    }
    CHECK(ordered == 740);
    CHECK(tally.tabOrder.begin()->first == -1);
    CHECK(tally.tabOrder.rbegin()->first == 24);
    CHECK(tally.tabOrder[1] == 151);
    REQUIRE(tally.cheats.size() == 15);
    for (const auto& [name, order] : tally.cheats) {
        CHECK(order == 9 + std::stoi(name.substr(8)));
    }
    // 154: 1 the console alone (the gamepad hints AcceptLbl, SelectLbl,
    // ChangeLbl, vibration, the save device), 2 the PC alone (display mode,
    // refresh rate, detail): the game showed ControlsBtn and not SaveDeviceBtn
    CHECK(tally.platforms == std::map<i32, size_t>{{1, 47}, {2, 17}});
    CHECK(tally.options == std::map<std::string, i32>{{"AcceptLbl", 1}, {"ControlsBtn", 2}, {"SaveDeviceBtn", 1}});
}

namespace {

/// The numbers of the marks <I=n> in a text, in order.
std::vector<int> iconMarks(std::string_view text)
{
    std::vector<int> out;
    for (size_t at = text.find("<I="); at != std::string_view::npos; at = text.find("<I=", at + 3)) {
        const size_t close = text.find('>', at);
        const std::string_view digits = text.substr(at + 3, close == std::string_view::npos ? 0 : close - at - 3);
        if (!digits.empty() && std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            out.push_back(std::stoi(std::string(digits)));
        }
    }
    return out;
}

} // namespace

TEST_CASE("a mark <I=n> of a text names the picture n of the icons of the PC pack", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<text::LocalizationIndex> index = text::LocalizationIndex::build(root);
    REQUIRE(index);
    std::map<int, size_t> marks;
    size_t strings = 0;
    for (const text::StringTable& table : index->tables()) {
        for (const text::StringRow& row : table.lines) {
            for (const std::string& line : row.text) {
                const std::vector<int> found = iconMarks(line);
                strings += found.empty() ? 0 : 1;
                for (const int number : found) {
                    ++marks[number];
                }
            }
        }
    }
    // 449 strings of the five languages hold a mark: 0 and 2 to 14
    CHECK(strings == 449);
    CHECK(marks.size() == 14);
    CHECK(marks.count(1) == 0);
    CHECK(marks[11] == 80);
    // the pictures [PCMOUSE_ICONS]IMG\0 to \20 of PC Pack.prp: 11 is the red
    // arrow the game drew in front of Back (ICON_B_PC.TIF)
    Result<container::Pack> pc = container::Pack::open(root / "Resources" / "PC Pack.prp");
    REQUIRE(pc);
    const ui::PictureIndex pictures(*pc);
    for (const auto& [number, count] : marks) {
        ui::Reference icon;
        icon.chunk = "[PCMOUSE_ICONS]IMG\\" + std::to_string(number);
        icon.hasChunk = true;
        INFO(icon.chunk);
        CHECK(pictures.resolve(icon).has_value());
    }
    ui::Reference arrow;
    arrow.chunk = "[PCMOUSE_ICONS]IMG\\11";
    arrow.hasChunk = true;
    REQUIRE(pictures.resolve(arrow).has_value());
    CHECK(pictures.resolve(arrow)->record->name == "ICON_B_PC.TIF");
}

TEST_CASE("field 63 of a panel stands on the roots of the menus alone", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    size_t carrying = 0;
    size_t roots = 0;
    size_t rootPanels = 0;
    for (const PackWindows* windows : {&base, &patch}) {
        for (const ui::Layout& layout : windows->layouts) {
            for (const ui::Control& top : layout.roots) {
                rootPanels += top.kind == ui::ControlKind::Panel ? 1 : 0;
            }
            ui::forEachControl(layout, [&](const ui::Control& control, size_t depth) {
                if (control.kind == ui::ControlKind::Panel && control.field(63) != nullptr) {
                    ++carrying;
                    const ui::Field* style = control.field(29);
                    roots += depth == 0 && style != nullptr && style->byte == 2 ? 1 : 0;
                }
            });
        }
    }
    // OptionsPnl and DisplayPnl carry it; the game drew nothing of the one and
    // the frame and ground of the other: 63 does not say what is drawn
    CHECK(carrying == 93);
    CHECK(roots == 93);
    CHECK(rootPanels == 189);
}

namespace {

/// The form a picture field of a control is stored in: a reference with a
/// chunk (key 20) and a name (21), a name alone, the zero byte the game
/// writes where a control has no picture, or none at all.
enum class PictureForm : u8
{
    Chunk,
    NameAlone,
    ZeroByte,
    Absent,
    Other
};

PictureForm pictureForm(const ui::Control& control, u32 id)
{
    const ui::Field* field = control.field(id);
    if (field == nullptr) {
        return PictureForm::Absent;
    }
    if (field->kind == ui::Field::Kind::Byte && field->byte == 0) {
        return PictureForm::ZeroByte;
    }
    if (field->kind != ui::Field::Kind::Reference || !field->reference.hasName) {
        return PictureForm::Other;
    }
    return field->reference.hasChunk ? PictureForm::Chunk : PictureForm::NameAlone;
}

/// Per form, in the order of PictureForm.
using FormCounts = std::array<size_t, 5>;

struct FormRow
{
    ui::ControlKind kind;
    u32 field;
    FormCounts counts; // with a chunk, a name alone, a zero byte, absent, other
};

/// The forms of the picture fields over the controls of both packs.
constexpr std::array<FormRow, 25> kForms{{
    {ui::ControlKind::Panel, 50, {145, 90, 582, 0, 0}},  {ui::ControlKind::Panel, 51, {404, 197, 216, 0, 0}},
    {ui::ControlKind::Panel, 54, {255, 10, 552, 0, 0}},  {ui::ControlKind::Panel, 55, {652, 39, 126, 0, 0}},
    {ui::ControlKind::Button, 50, {62, 380, 301, 0, 0}}, {ui::ControlKind::Button, 51, {136, 571, 36, 0, 0}},
    {ui::ControlKind::Button, 54, {81, 119, 543, 0, 0}}, {ui::ControlKind::Button, 55, {668, 39, 36, 0, 0}},
    {ui::ControlKind::Button, 64, {590, 117, 36, 0, 0}}, {ui::ControlKind::Button, 65, {672, 35, 36, 0, 0}},
    {ui::ControlKind::Button, 77, {85, 113, 545, 0, 0}}, {ui::ControlKind::Button, 78, {658, 45, 40, 0, 0}},
    {ui::ControlKind::ListBox, 50, {0, 2, 38, 0, 0}},    {ui::ControlKind::ListBox, 51, {20, 18, 2, 0, 0}},
    {ui::ControlKind::ListBox, 54, {2, 20, 18, 0, 0}},   {ui::ControlKind::ListBox, 55, {28, 12, 0, 0, 0}},
    {ui::ControlKind::Memo, 50, {0, 12, 63, 0, 0}},      {ui::ControlKind::Memo, 51, {14, 20, 41, 0, 0}},
    {ui::ControlKind::Memo, 54, {12, 2, 61, 0, 0}},      {ui::ControlKind::Memo, 55, {44, 2, 29, 0, 0}},
    {ui::ControlKind::Edit, 50, {0, 2, 20, 0, 0}},       {ui::ControlKind::Edit, 51, {20, 0, 2, 0, 0}},
    {ui::ControlKind::Edit, 54, {2, 0, 20, 0, 0}},       {ui::ControlKind::Edit, 55, {20, 0, 2, 0, 0}},
    {ui::ControlKind::Image, 50, {332, 0, 0, 0, 0}},
}};

} // namespace

TEST_CASE("the form of every picture reference of the controls of both packs", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    std::map<std::pair<ui::ControlKind, u32>, FormCounts> forms;
    visitAll({&base, &patch}, [&](const ui::Control& control, i32, i32) {
        for (const FormRow& row : kForms) {
            if (row.kind == control.kind) {
                ++forms[{row.kind, row.field}][static_cast<size_t>(pictureForm(control, row.field))];
            }
        }
    });
    // every control of these classes carries every one of these fields; the
    // game drew a frame or a ground only where the reference carries a chunk
    for (const FormRow& row : kForms) {
        INFO(ui::controlKindName(row.kind) << " " << row.field);
        CHECK(forms[{row.kind, row.field}] == row.counts);
    }
}

namespace {

/// What the game draws of the root panels with field 63 and of the buttons,
/// by the forms of their fields 50 and 51.
struct RootsAndButtons
{
    std::map<std::pair<PictureForm, PictureForm>, size_t> roots63;
    std::map<std::string, size_t> framedButtons; // "<pack>:<window>" -> buttons with a chunk in 50 or 51
    std::vector<std::string> framedOfOptions;
};

void tallyRootsAndButtons(const std::string& pack, const ui::Layout& layout, RootsAndButtons& tally)
{
    for (const ui::Control& top : layout.roots) {
        if (top.kind == ui::ControlKind::Panel && top.field(63) != nullptr) {
            ++tally.roots63[{pictureForm(top, 50), pictureForm(top, 51)}];
        }
    }
    ui::forEachControl(layout, [&](const ui::Control& control, size_t) {
        if (control.kind != ui::ControlKind::Button ||
            (pictureForm(control, 50) != PictureForm::Chunk && pictureForm(control, 51) != PictureForm::Chunk)) {
            return;
        }
        ++tally.framedButtons[pack + ":" + layout.name];
        if (layout.name == "Options") {
            tally.framedOfOptions.push_back(control.name);
        }
    });
}

} // namespace

TEST_CASE("the root panels with 63 and the buttons whose 50 or 51 carries a chunk", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    RootsAndButtons tally;
    for (const auto& [pack, windows] : {std::pair{"base", &base}, std::pair{"patch", &patch}}) {
        for (const ui::Layout& layout : windows->layouts) {
            tallyRootsAndButtons(pack, layout, tally);
        }
    }
    using enum PictureForm;
    // DisplayPnl (a chunk in both) was drawn at gate 10, OptionsPnl (a name
    // alone in both) was not, at gates 8 and 10
    CHECK(tally.roots63[{Chunk, Chunk}] == 24);
    CHECK(tally.roots63[{ZeroByte, Chunk}] == 6);
    CHECK(tally.roots63[{NameAlone, NameAlone}] == 10);
    CHECK(tally.roots63[{ZeroByte, ZeroByte}] == 23);
    CHECK(tally.roots63[{NameAlone, ZeroByte}] == 4);
    CHECK(tally.roots63[{ZeroByte, NameAlone}] == 26);
    CHECK(tally.roots63.size() == 6);
    // 136 buttons in ten windows of each pack; the one of Options is hidden
    size_t buttons = 0;
    for (const auto& [window, count] : tally.framedButtons) {
        buttons += count;
    }
    CHECK(buttons == 136);
    CHECK(tally.framedButtons.size() == 20);
    for (const char* pack : {"base", "patch"}) {
        const std::string at = std::string(pack) + ":";
        CHECK(tally.framedButtons[at + "Save"] == 32);
        CHECK(tally.framedButtons[at + "Load"] == 9);
        CHECK(tally.framedButtons[at + "Language"] == 7);
        CHECK(tally.framedButtons[at + "ControlsOptions"] == 7);
        CHECK(tally.framedButtons[at + "SubDomainPortal"] == 5);
        CHECK(tally.framedButtons[at + "PauseMenuScreen"] == 3);
    }
    CHECK(tally.framedOfOptions == std::vector<std::string>{"PCBack_Btn", "PCBack_Btn"});
}

namespace {

/// A frame and a ground a control is drawn with: the field and the picture
/// record it resolves to; an empty name for none.
struct Drawing
{
    u32 frameField = 0;
    std::string frame;
    u32 groundField = 0;
    std::string ground;
};

bool framedKind(ui::ControlKind kind)
{
    return kind == ui::ControlKind::Panel || kind == ui::ControlKind::ListBox || kind == ui::ControlKind::Memo ||
           kind == ui::ControlKind::Edit;
}

/// The picture a field names when it resolves; empty otherwise.
std::string resolvedName(const ui::PictureIndex& pictures, const ui::Control& control, u32 id)
{
    const ui::Reference* reference = control.reference(id);
    const std::optional<ui::PictureIndex::Hit> hit = reference != nullptr ? pictures.resolve(*reference) : std::nullopt;
    return hit ? hit->record->name : std::string();
}

/// What the window document of interface-2 drew: of a panel without 63, a
/// list, a memo and an edit the ground of 51 (else 55) and the frame of 54
/// (else 50), whatever form the reference has; nothing of a button.
Drawing interface2Drawing(const ui::PictureIndex& pictures, const ui::Control& control)
{
    Drawing out;
    if (!framedKind(control.kind) || (control.kind == ui::ControlKind::Panel && control.field(63) != nullptr)) {
        return out;
    }
    const u32 ground = control.reference(51) != nullptr ? 51 : 55;
    const u32 frame = control.reference(54) != nullptr ? 54 : 50;
    out.groundField = ground;
    out.ground = resolvedName(pictures, control, ground);
    out.frameField = frame;
    out.frame = resolvedName(pictures, control, frame);
    return out;
}

/// The rule of gate 10 (ui::drawsPicture): of a panel, a button, a list, a
/// memo and an edit the frame of 50 and the ground of 51, each where its
/// reference carries a chunk.
Drawing gate10Drawing(const ui::PictureIndex& pictures, const ui::Control& control)
{
    Drawing out;
    if (!framedKind(control.kind) && control.kind != ui::ControlKind::Button) {
        return out;
    }
    CHECK(ui::drawsPicture(control, 50) == (pictureForm(control, 50) == PictureForm::Chunk));
    CHECK(ui::drawsPicture(control, 51) == (pictureForm(control, 51) == PictureForm::Chunk));
    if (ui::drawsPicture(control, 50)) {
        out.frameField = 50;
        out.frame = resolvedName(pictures, control, 50);
    }
    if (ui::drawsPicture(control, 51)) {
        out.groundField = 51;
        out.ground = resolvedName(pictures, control, 51);
    }
    return out;
}

/// How the controls change from the one drawing to the other.
struct DrawingChange
{
    std::map<std::string, size_t> counts;  // "frame gained", "ground lost", "frame changed" ...
    std::map<std::string, size_t> windows; // "<pack>:<window>" -> controls that change
    std::map<std::string, size_t> byKind;  // "<kind> frame gained" ...
};

/// `drawings` the drawing of interface-2 and the one of gate 10.
void tallyChange(const std::string& window, const ui::Control& control, const std::pair<Drawing, Drawing>& drawings,
                 DrawingChange& change)
{
    const auto& [before, after] = drawings;
    bool changed = false;
    for (const auto& [what, was, now] :
         {std::tuple{"frame", before.frame, after.frame}, std::tuple{"ground", before.ground, after.ground}}) {
        const char* verdict = was == now ? nullptr : was.empty() ? " gained" : now.empty() ? " lost" : " changed";
        if (verdict == nullptr) {
            continue;
        }
        changed = true;
        ++change.counts[std::string(what) + verdict];
        ++change.byKind[std::string(ui::controlKindName(control.kind)) + " " + what + verdict];
    }
    change.windows[window] += changed ? 1 : 0;
}

} // namespace

TEST_CASE("the rule of gate 10 against what the window document of interface-2 drew", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    // the pictures a window of the patch names come from both packs, its own first
    ui::PictureIndex basePictures(base.pack);
    ui::PictureIndex patchPictures(patch.pack);
    patchPictures.add(base.pack);
    DrawingChange change;
    for (const auto& [pack, windows, pictures] :
         {std::tuple{"base", &base, &basePictures}, std::tuple{"patch", &patch, &patchPictures}}) {
        for (const ui::Layout& layout : windows->layouts) {
            ui::forEachControl(layout, [&](const ui::Control& control, size_t) {
                tallyChange(std::string(pack) + ":" + layout.name, control,
                            {interface2Drawing(*pictures, control), gate10Drawing(*pictures, control)}, change);
            });
        }
    }
    // buttons gain the frame and the ground their chunks name (Save, Load, the
    // pause menu); the panels, lists and memos whose 50 and 51 name a picture
    // alone or nothing lose what 54 and 55 named
    CHECK(change.counts == std::map<std::string, size_t>{{"frame changed", 4},
                                                         {"frame gained", 86},
                                                         {"frame lost", 140},
                                                         {"ground gained", 150},
                                                         {"ground lost", 257}});
    CHECK(change.byKind["Button frame gained"] == 62);
    CHECK(change.byKind["Button ground gained"] == 122);
    CHECK(change.byKind["Panel frame lost"] == 104);
    CHECK(change.byKind["Panel ground lost"] == 205);
    CHECK(change.byKind["Panel frame gained"] == 24);
    CHECK(change.byKind["Panel ground gained"] == 28);
    CHECK(change.byKind["ListBox frame lost"] + change.byKind["Memo frame lost"] == 36);
    CHECK(change.byKind["ListBox ground lost"] + change.byKind["Memo ground lost"] == 52);
    size_t controls = 0;
    size_t windowsChanged = 0;
    for (const auto& [window, count] : change.windows) {
        controls += count;
        windowsChanged += count > 0 ? 1 : 0;
    }
    CHECK(controls == 446);
    CHECK(windowsChanged == 102);
    CHECK(change.windows["base:Save"] == 34);
    CHECK(change.windows["patch:Save"] == 34);
    CHECK(change.windows["patch:DomainExitStats"] == 17);
    CHECK(change.windows["patch:Ingame_StatOverviewScreen"] == 16);
    CHECK(change.windows["patch:Forge"] == 12);
    CHECK(change.windows["patch:Load"] == 10);
    CHECK(change.windows["patch:SpawningNexus"] == 10);
    // Options: the hidden PCBack_Btn gains both, the two X360 panels (a zero
    // byte in 51) lose the red ground of 55; DisplayPnl gains its frame and ground
    CHECK(change.windows["patch:Options"] == 3);
    CHECK(change.windows["patch:DisplayOptions"] == 1);
}

namespace {

/// The values of one field over the controls of each class: -1 for absent.
using FieldValues = std::map<std::string, std::map<i32, size_t>>;

void tallyAlignment(const ui::Control& control, FieldValues& values)
{
    for (const u32 id : {53u, 63u}) {
        const ui::Field* field = control.field(id);
        const i32 value = field == nullptr                         ? -1
                          : field->kind == ui::Field::Kind::Number ? field->asInt
                          : field->kind == ui::Field::Kind::Byte   ? field->byte
                                                                   : -2;
        ++values[std::string(ui::controlKindName(control.kind)) + " " + std::to_string(id)][value];
    }
}

} // namespace

TEST_CASE("the alignment of a text is field 53 of a label and 63 of a button", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows base = windowsOf(root / "Resources" / "Interface.prp");
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    FieldValues values;
    visitAll({&base, &patch}, [&](const ui::Control& control, i32, i32) { tallyAlignment(control, values); });
    // absent left, 1 centred, 2 right (gate 10: Accept, Back, Brightness and
    // the titles); 53 of a button is a zero byte on all of them
    CHECK(values["Label 53"] == std::map<i32, size_t>{{-1, 241}, {1, 696}, {2, 276}});
    CHECK(values["Button 63"] == std::map<i32, size_t>{{-1, 78}, {1, 600}, {2, 65}});
    CHECK(values["Button 53"] == std::map<i32, size_t>{{0, 743}});
    CHECK(values["Label 63"] == std::map<i32, size_t>{{-1, 1213}});
    // the other classes that carry 63: lists and memos 1 or none (their text
    // is not seen), a panel 1 on the 93 roots, a gauge 50 or 100
    CHECK(values["ListBox 63"] == std::map<i32, size_t>{{-1, 10}, {1, 30}});
    CHECK(values["Memo 63"] == std::map<i32, size_t>{{-1, 34}, {1, 41}});
    CHECK(values["Edit 63"] == std::map<i32, size_t>{{-1, 22}});
    CHECK(values["Panel 63"] == std::map<i32, size_t>{{-1, 724}, {1, 93}});
    CHECK(values["Gauge 63"] == std::map<i32, size_t>{{50, 2}, {100, 26}});
}

TEST_CASE("the pictures of the states of the buttons of Options", "[interface][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const PackWindows patch = windowsOf(root / "Resources" / "Interface Patch.prp");
    const auto options = std::find_if(patch.layouts.begin(), patch.layouts.end(),
                                      [](const ui::Layout& layout) { return layout.name == "Options"; });
    REQUIRE(options != patch.layouts.end());
    // the form of 50, 51, 54, 55, 64, 65, 77, 78: C a chunk, N a name alone, 0 a zero byte
    const auto forms = [&options](std::string_view name) {
        const ui::Control* button = options->find(name);
        REQUIRE(button != nullptr);
        std::string out;
        for (const u32 id : {50u, 51u, 54u, 55u, 64u, 65u, 77u, 78u}) {
            const PictureForm form = pictureForm(*button, id);
            out += form == PictureForm::Chunk ? 'C' : form == PictureForm::NameAlone ? 'N' : '0';
        }
        return out;
    };
    // Display and Audio carry a chunk in the highlighted and the selected
    // state, Game in none: Game under the pointer showed no frame at gate 8,
    // Display and Audio were not seen highlighted
    CHECK(forms("DisplayBtn") == "NNCCCCCC");
    CHECK(forms("ControlsBtn") == "NNNNNNNN");
    CHECK(forms("AudioBtn") == "NNNNCCCC");
    CHECK(forms("BackBtn") == "NNNNNNNN");
    CHECK(forms("PCBack_Btn") == "CCCCCCCC");
}
