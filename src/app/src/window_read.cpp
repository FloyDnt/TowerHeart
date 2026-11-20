// The window document's read of a window and the rows of its inspector: the
// work of a worker, free of Qt.

#include "window_view.hpp"

#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/image/image.hpp>
#include <th/image/loader.hpp>
#include <th/lab/schema.hpp>

#include <algorithm>
#include <cstdlib>
#include <system_error>

namespace th::app {

namespace {

constexpr std::string_view kBasePack = "Interface.prp";
constexpr std::string_view kPatchPack = "Interface Patch.prp";

/// The key a picture is kept under: the file of its pack and its chunk.
std::string pictureKey(const ui::PictureIndex::Hit& hit)
{
    return file::toUtf8(hit.pack->path().filename()) + "|" + hit.record->chunk;
}

/// Decodes the picture of `hit` once into `out`; its size, or none.
std::optional<PictureSize> decodePicture(const ui::PictureIndex::Hit& hit, std::map<std::string, WindowPicture>& out)
{
    const std::string key = pictureKey(hit);
    if (const auto known = out.find(key); known != out.end()) {
        return PictureSize{known->second.width, known->second.height};
    }
    Result<image::Image> image = image::loadTexture(*hit.record, hit.pack->bytes());
    if (!image || image->levels.empty()) {
        return std::nullopt;
    }
    Result<Bytes> rgba = image::toRgba8(*image, 0);
    if (!rgba) {
        return std::nullopt;
    }
    WindowPicture picture{static_cast<i32>(image->width), static_cast<i32>(image->height), std::move(*rgba)};
    const PictureSize size{picture.width, picture.height};
    out.emplace(key, std::move(picture));
    return size;
}

/// The eight pieces a frame reference opens, when the packs hold them laid
/// out as a frame.
bool resolveFrame(OpenWindow& window, DrawnPicture& drawn)
{
    const std::optional<std::array<std::string, 8>> names = framePieceNames(drawn.name);
    if (!names) {
        return false;
    }
    std::array<PictureSize, 8> sizes{};
    std::array<std::string, 8> keys;
    for (size_t i = 0; i < 8; ++i) {
        ui::Reference piece;
        piece.name = (*names)[i];
        piece.hasName = true;
        const std::optional<ui::PictureIndex::Hit> hit = window.pictureIndex.resolve(piece);
        const std::optional<PictureSize> size = hit ? decodePicture(*hit, window.images) : std::nullopt;
        if (!size) {
            return false;
        }
        sizes[i] = *size;
        keys[i] = pictureKey(*hit);
    }
    if (!isFrame(sizes)) {
        return false;
    }
    drawn.keys = keys;
    drawn.sizes = sizes;
    return true;
}

DrawnPicture resolvePicture(OpenWindow& window, const PictureUse& use)
{
    DrawnPicture drawn;
    drawn.use = use;
    drawn.name = use.reference.hasName ? use.reference.name : use.reference.chunk;
    const std::optional<ui::PictureIndex::Hit> hit = window.pictureIndex.resolve(use.reference);
    if (!hit) {
        return drawn;
    }
    drawn.name = hit->record->name;
    if (use.fill == PictureFill::Frame && resolveFrame(window, drawn)) {
        drawn.resolved = true;
        drawn.frame = true;
        return drawn;
    }
    if (const std::optional<PictureSize> size = decodePicture(*hit, window.images)) {
        drawn.resolved = true;
        drawn.keys[0] = pictureKey(*hit);
        drawn.sizes[0] = *size;
    }
    return drawn;
}

/// The window of `chunk` in the pack.
Result<ui::Layout> loadWindow(const container::Pack& pack, const std::string& chunk)
{
    const ui::LayoutLoader loader(pack);
    for (const container::AssetRecord& record : loader.layouts()) {
        if (record.chunk == chunk) {
            return loader.load(record);
        }
    }
    return Error("no window " + chunk + " in " + file::toUtf8(pack.path().filename()));
}

/// The copies of the window the other interface pack beside this one carries.
void readOtherCopy(const WindowSource& source, OpenWindow& out)
{
    const bool patch = str::iequals(out.packName, kPatchPack);
    const bool base = str::iequals(out.packName, kBasePack);
    if (!patch && !base) {
        return;
    }
    const std::filesystem::path other =
        source.pack.parent_path() / std::filesystem::path(patch ? kBasePack : kPatchPack);
    std::error_code ec;
    if (!std::filesystem::exists(other, ec)) {
        return;
    }
    Result<std::shared_ptr<const container::Pack>> pack = source.open(other);
    if (!pack) {
        return;
    }
    out.packs.push_back(*pack);
    if (patch) {
        out.pictureIndex.add(**pack); // the patch names pictures of the base pack
    }
    const ui::LayoutLoader loader(**pack);
    const std::vector<const container::AssetRecord*> copies = loader.find(out.layout.name);
    out.otherPack = file::toUtf8(other.filename());
    out.otherCopies = copies.size();
    out.readByGame = patch || copies.empty();
    if (copies.empty()) {
        return;
    }
    if (Result<ui::Layout> copy = loader.load(*copies.front())) {
        out.difference = patch ? ui::compareLayouts(*copy, out.layout) : ui::compareLayouts(out.layout, *copy);
    }
}

/// The TrueType files of Language/ENGLISH, by stem in lower case.
std::map<std::string, std::filesystem::path> gameFonts(const std::filesystem::path& gameRoot)
{
    std::map<std::string, std::filesystem::path> out;
    std::error_code ec;
    const std::filesystem::path folder = gameRoot / "Language" / "ENGLISH";
    for (const auto& item : std::filesystem::directory_iterator(folder, ec)) {
        if (item.is_regular_file(ec) && file::extension(item.path()) == "ttf") {
            out.emplace(str::toLower(file::toUtf8(item.path().stem())), item.path());
        }
    }
    return out;
}

} // namespace

Status readWindow(const WindowSource& source, OpenWindow& out)
{
    Result<std::shared_ptr<const container::Pack>> pack = source.open(source.pack);
    if (!pack) {
        return Status(pack.error());
    }
    Result<ui::Layout> layout = loadWindow(**pack, source.chunk);
    if (!layout) {
        return Status(layout.error());
    }
    out.packPath = source.pack;
    out.packName = file::toUtf8(source.pack.filename());
    out.gameRoot = source.gameRoot;
    out.chunks = source.chunks;
    out.layout = std::move(*layout);
    out.packs.push_back(*pack);
    out.pictureIndex.add(**pack);
    readOtherCopy(source, out);
    out.controls = viewControls(out.layout);
    out.pictures.reserve(out.controls.size());
    for (const ViewControl& view : out.controls) {
        std::vector<DrawnPicture> drawn;
        for (const PictureUse& use : drawnPictures(*view.control)) {
            drawn.push_back(resolvePicture(out, use));
        }
        out.pictures.push_back(std::move(drawn));
    }
    out.fonts = gameFonts(source.gameRoot);
    return Status::success();
}

ShownText shownText(const ui::Control& control, const StringLookup& lookup)
{
    ShownText out;
    const ui::Reference* text = control.text();
    if (text == nullptr || !text->hasChunk) {
        return out;
    }
    if (!ui::isTextKey(text->chunk)) {
        out.text = text->chunk;
        return out;
    }
    out.key = text->chunk;
    const std::string* line = lookup ? lookup(text->chunk) : nullptr;
    out.resolved = line != nullptr;
    out.text = line != nullptr ? *line : text->chunk;
    return out;
}

namespace {

/// The name and the standing the schema gives a field of the control.
void nameRow(const ui::Control& control, const std::string& path, FieldRow& row)
{
    row.path = path;
    const lab::FieldEntry* entry = lab::fieldEntry(control.flag, path, lab::Scope::Pack);
    if (entry == nullptr) {
        row.name = "f" + path;
        row.standing = "not named";
        return;
    }
    row.name = std::string(entry->name);
    row.standing = lab::confidenceName(entry->confidence);
}

std::string numberText(const ui::Control& control, const std::string& path, const ui::Field& field)
{
    const lab::FieldEntry* entry = lab::fieldEntry(control.flag, path, lab::Scope::Pack);
    if (entry != nullptr && entry->type == lab::FieldType::Float32) {
        return str::format("{}", field.asFloat);
    }
    if (entry != nullptr && entry->type == lab::FieldType::Color) {
        // stored 0x00BBGGRR, red the first byte; written #RRGGBB
        const u32 value = static_cast<u32>(field.asInt);
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::string out = "#";
        for (const u32 shift : {0u, 8u, 16u}) {
            const u32 byte = (value >> shift) & 0xFFu;
            out += kHex[byte >> 4];
            out += kHex[byte & 0xFu];
        }
        return out;
    }
    return std::to_string(field.asInt);
}

std::string referenceText(const OpenWindow& window, const ui::Control& control, const ui::Field& field,
                          const StringLookup& lookup)
{
    const ui::Reference& reference = field.reference;
    exporter::LayoutResolver resolver;
    resolver.pictures = &window.pictureIndex;
    resolver.chunks = window.chunks.get();
    resolver.gameRoot = window.gameRoot;
    const exporter::ResolvedReference resolved = exporter::resolveReference(control, field.id, reference, resolver);
    if (resolved.kind == ui::ReferenceKind::Text) {
        if (!resolved.isKey) {
            return "\"" + reference.chunk + "\" (a literal)";
        }
        const std::string* line = lookup ? lookup(reference.chunk) : nullptr;
        return reference.chunk + (line != nullptr ? " -> \"" + *line + "\"" : " -> no line of the tables");
    }
    std::string named = reference.hasChunk ? reference.chunk : std::string();
    if (reference.hasName) {
        named += (named.empty() ? "" : " ") + reference.name;
    }
    return named + (resolved.resolved ? " -> " + resolved.target : " -> no record of the installation");
}

/// What the game makes of a pixel field the alignment fields of the control
/// override: empty where the two agree or the mode keeps the pixels.
std::string placeNote(const ViewControl& view, u32 fieldId)
{
    using namespace ui::controlField;
    const bool across = fieldId == kLeft || fieldId == kWidth;
    const ui::Axis axis = across ? ui::Axis::Across : ui::Axis::Down;
    const ui::AlignMode mode = ui::alignMode(*view.control, axis);
    if (mode == ui::AlignMode::Pixels) {
        return {};
    }
    const ui::Span& span = across ? view.across : view.down;
    const bool start = fieldId == kLeft || fieldId == kTop;
    const i32 placed = start ? span.start : span.size;
    if (std::abs(placed - view.control->number(fieldId).value_or(0)) <= 1) {
        return {};
    }
    return str::format("not what the game uses: it places {} by {} {}", placed, across ? "alignWidth" : "alignHeight",
                       static_cast<int>(mode));
}

/// What the game makes of a field that is no place: the picture it draws
/// or not, where the text stands.
std::string gameNote(const ui::Control& control, u32 fieldId)
{
    if (ui::pictureStanding(control.kind, fieldId) != ui::PictureStanding::None) {
        return ui::pictureDrawnText(control, fieldId);
    }
    const bool alignment = (control.kind == ui::ControlKind::Label && fieldId == 53) ||
                           (control.kind == ui::ControlKind::Button && fieldId == 63);
    if (!alignment) {
        return {};
    }
    switch (textLook(control).align) {
    case TextAlign::Left: return "the text stands left";
    case TextAlign::Centre: return "the text stands centred";
    case TextAlign::Right: return "the text stands right";
    }
    return {};
}

FieldRow fieldRow(const OpenWindow& window, const ui::Control& control, const ui::Field& field,
                  const StringLookup& lookup)
{
    FieldRow row;
    nameRow(control, std::to_string(field.id), row);
    row.note = gameNote(control, field.id);
    if (field.id >= ui::controlField::kLeft && field.id <= ui::controlField::kHeight) {
        for (const ViewControl& view : window.controls) {
            if (view.control == &control) {
                row.note = placeNote(view, field.id);
            }
        }
    }
    switch (field.kind) {
    case ui::Field::Kind::Number: row.value = numberText(control, row.path, field); break;
    case ui::Field::Kind::Byte: row.value = std::to_string(field.byte); break;
    case ui::Field::Kind::Text: row.value = field.text; break;
    case ui::Field::Kind::Vec3: row.value = str::format("{}, {}, {}", field.vec3.x, field.vec3.y, field.vec3.z); break;
    case ui::Field::Kind::Reference: row.value = referenceText(window, control, field, lookup); break;
    case ui::Field::Kind::Children:
        row.value =
            std::to_string(std::count_if(control.children.begin(), control.children.end(),
                                         [&field](const ui::Control& c) { return c.parentField == field.id; })) +
            " controls";
        break;
    case ui::Field::Kind::List:
        row.value = std::to_string(field.entries.size()) + " entries";
        for (const ui::Field& entry : field.entries) {
            FieldRow inner;
            nameRow(control, lab::joinPath(row.path, entry.id), inner);
            inner.value = entry.kind == ui::Field::Kind::Number ? numberText(control, inner.path, entry)
                          : entry.kind == ui::Field::Kind::Byte ? std::to_string(entry.byte)
                                                                : entry.text;
            row.entries.push_back(std::move(inner));
        }
        break;
    case ui::Field::Kind::Raw: row.value = std::to_string(field.size) + " bytes"; break;
    }
    return row;
}

} // namespace

std::vector<FieldRow> fieldRows(const OpenWindow& window, const ui::Control& control, const StringLookup& lookup)
{
    std::vector<FieldRow> out;
    out.reserve(control.fields.size());
    for (const ui::Field& field : control.fields) {
        out.push_back(fieldRow(window, control, field, lookup));
    }
    return out;
}

std::vector<std::string> windowNotes(const OpenWindow& window)
{
    std::vector<std::string> out;
    if (window.otherCopies == 0 && !window.otherPack.empty()) {
        out.push_back(window.otherPack + " carries no copy of this window.");
    } else if (window.otherCopies > 0) {
        const ui::LayoutDifference& d = window.difference;
        out.push_back(str::format("{} carries this window too{}: from the copy of the base to the copy of the patch "
                                  "{} controls differ ({} added, {} taken out, {} changed, {} of them moved or sized).",
                                  window.otherPack, window.otherCopies > 1 ? " (twice, the first compared)" : "",
                                  d.differing(), d.added, d.removed, d.changed, d.moved));
    }
    if (!window.readByGame) {
        out.push_back(
            str::format("The game reads the copy of {}: this copy is shown and takes no edit.", window.otherPack));
    }
    out.push_back(str::format("Placed by the alignment fields 140 to 151 as the game places a control at 1920 x 1080: "
                              "{} of the {} controls stand elsewhere than their pixel fields 23 to 26 say, which the "
                              "game does not use where the two differ.",
                              placedElsewhere(window.controls), window.controls.size()));
    out.push_back("Of a panel, a button, a list, a memo and an edit the frame of 50 and the ground of 51 are drawn, "
                  "the ground inside the frame, each where its reference carries a chunk, as the game drew them; a "
                  "reference naming a picture alone, 54 and 55 are not drawn, nor the highlighted and selected states "
                  "of a button. Field 154 = 1 keeps a control to the console: hidden here as on the PC. A mark <I=n> "
                  "is the icon n of PC Pack.prp.");
    out.push_back("Overlapping controls are drawn in file order, the later on top; the order the game draws them in "
                  "is not known (field 28 never says otherwise). A text stands where field 53 of a label and 63 of a "
                  "button say (absent left, 1 centred, 2 right); its colour and height are read from its style, "
                  "unproven.");
    return out;
}

} // namespace th::app
