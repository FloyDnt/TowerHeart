#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/text_exporter.hpp>
#include <th/interface/layout.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <utility>

namespace th::cli {

namespace {

/// The pack `thcli layout` reads: a pack file as given, or the base interface
/// pack under a game root.
std::filesystem::path layoutPackPath(const std::filesystem::path& given)
{
    if (std::filesystem::is_directory(given)) {
        return given / "Resources" / "Interface.prp";
    }
    return given;
}

/// The references of a control in one column: what each one is and where it
/// leads, the text of a key when the string tables are at hand.
std::string referenceColumn(const ui::Control& control, const exporter::LayoutResolver& resolver)
{
    std::vector<std::string> parts;
    std::vector<std::string> seen;
    for (const ui::Field& field : control.fields) {
        if (field.kind != ui::Field::Kind::Reference) {
            continue;
        }
        const exporter::ResolvedReference resolved =
            exporter::resolveReference(control, field.id, field.reference, resolver);
        const ui::Reference& ref = field.reference;
        if (resolved.kind == ui::ReferenceKind::Text) {
            if (!resolved.isKey) {
                parts.push_back(str::format("text \"{}\"", ref.chunk));
            } else if (resolved.resolved) {
                parts.push_back(str::format("text \"{}\" ({})", resolved.text, ref.chunk));
            } else {
                parts.push_back(str::format("key {}", ref.chunk));
            }
            continue;
        }
        const std::string& shown = ref.hasName ? ref.name : ref.chunk;
        if (resolved.kind == ui::ReferenceKind::Picture) {
            // every picture field by its id, with what the game draws of it
            const std::string drawn = ui::pictureDrawnWord(control, field.id);
            parts.push_back(
                str::format("{} {}{}{}", field.id, shown, resolved.resolved ? "" : " (unresolved)",
                            drawn == "yes" ? " (drawn)" : " (" + (drawn == "no" ? "not drawn" : drawn) + ")"));
            continue;
        }
        const std::string label = std::string(ui::referenceKindName(resolved.kind)) + " " + shown;
        if (std::find(seen.begin(), seen.end(), label) != seen.end()) {
            continue; // the same model or font named twice
        }
        seen.push_back(label);
        parts.push_back(resolved.resolved ? label : label + " (unresolved)");
    }
    std::string out;
    for (const std::string& part : parts) {
        if (!out.empty()) {
            out += "  ";
        }
        out += part;
    }
    return out;
}

void printControl(const ui::Control& control, const ui::ControlPlace* parent, size_t depth,
                  const exporter::LayoutResolver& resolver)
{
    // the place by the rule inside the parent; the pixel fields beside it where they differ
    const ui::ControlPlace placed = ui::placeControl(control, parent);
    const std::string place =
        str::format("{},{} {}x{}", placed.across.start, placed.down.start, placed.across.size, placed.down.size);
    const std::string pixels = str::format("{},{} {}x{}", control.left, control.top, control.width, control.height);
    std::string name = control.name;
    if (control.parentField == ui::controlField::kTabPages) {
        name += " (page)";
    } else if (control.parentField == ui::controlField::kScrollBar) {
        name += " (scroll bar)";
    }
    line("{}{} {} {}{}{}{}", std::string(depth * 2, ' '), pad(ui::controlKindName(control.kind), 11),
         pad(name, std::max<size_t>(1, 30 - std::min<size_t>(28, depth * 2))), pad(place, 20),
         pixels == place ? "" : "pixels " + pixels + "  ", control.visible ? "" : "hidden  ",
         referenceColumn(control, resolver));
    for (const ui::Control& child : control.children) {
        printControl(child, &placed, depth + 1, resolver);
    }
}

/// What the parts of `thcli layout` share: where the pack lies, the installation and the options.
struct LayoutCommand
{
    std::filesystem::path path;
    std::filesystem::path gameRoot;
    std::string wanted;
    bool asJson = false;
    /// The windows the patch pack beside a base pack carries again: the game
    /// reads those from the patch pack (the eighth gate). Empty for any other pack.
    std::set<std::string> patched;
};

constexpr std::string_view kPatchPack = "Interface Patch.prp";

std::set<std::string> patchedWindows(const std::filesystem::path& path)
{
    std::set<std::string> out;
    if (!str::iequals(file::toUtf8(path.filename()), "Interface.prp")) {
        return out;
    }
    Result<container::Pack> patch = container::Pack::open(path.parent_path() / std::filesystem::path(kPatchPack));
    if (!patch) {
        return out;
    }
    const ui::LayoutLoader loader(*patch);
    for (const container::AssetRecord& record : loader.layouts()) {
        if (Result<ui::Layout> layout = loader.load(record)) {
            out.insert(layout->name);
        }
    }
    return out;
}

/// The pack whose copy of the window the game reads.
std::string gameReads(const LayoutCommand& command, const std::string& window)
{
    return command.patched.contains(window) ? std::string(kPatchPack) : file::toUtf8(command.path.filename());
}

/// The entry of one window in the JSON list of every window.
json::Value layoutSummaryJson(const ui::Layout& layout, const std::string& reads)
{
    json::Value entry = json::Value::object();
    entry.set("chunk", layout.chunk);
    entry.set("name", layout.name);
    entry.set("globalId", static_cast<unsigned>(layout.globalId));
    entry.set("controls", static_cast<unsigned long long>(layout.controlCount()));
    entry.set("depth", static_cast<unsigned long long>(layout.depth()));
    entry.set("roots", static_cast<unsigned long long>(layout.roots.size()));
    entry.set("gameReads", reads);
    return entry;
}

/// Prints every window of the pack, one line or one JSON entry each; the exit code.
int listLayouts(const LayoutCommand& command, const ui::LayoutLoader& loader)
{
    json::Value all = json::Value::array();
    size_t controls = 0;
    if (!command.asJson) {
        line("{} {} {} {} {} {} {}", pad("chunk", 14), pad("window", 28), pad("global id", 10), pad("controls", 8),
             pad("depth", 5), pad("roots", 5), "the game reads");
    }
    for (const container::AssetRecord& record : loader.layouts()) {
        Result<ui::Layout> parsed = loader.load(record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        controls += parsed->controlCount();
        const std::string reads = gameReads(command, parsed->name);
        if (command.asJson) {
            all.push(layoutSummaryJson(*parsed, reads));
            continue;
        }
        line("{} {} {} {} {} {} {}", pad(parsed->chunk, 14), pad(parsed->name, 28),
             pad(std::to_string(parsed->globalId), 10), pad(std::to_string(parsed->controlCount()), 8),
             pad(std::to_string(parsed->depth()), 5), pad(std::to_string(parsed->roots.size()), 5), reads);
    }
    if (command.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(command.path));
        out.set("layouts", std::move(all));
        printJson(out);
    } else {
        line("");
        line("{} windows, {} controls in {}; design space {} x {}", loader.layouts().size(), controls,
             file::toUtf8(command.path), ui::kDesignWidth, ui::kDesignHeight);
    }
    return 0;
}

/// Whether a control of the window takes its text from a key of the string tables.
bool keysIntoStrings(const ui::Layout& layout)
{
    bool needsText = false;
    ui::forEachControl(layout, [&needsText](const ui::Control& control, size_t) {
        const ui::Reference* text = control.text();
        if (text != nullptr && text->hasChunk && ui::isTextKey(text->chunk)) {
            needsText = true;
        }
    });
    return needsText;
}

/// Loads the windows found, sets `needsText` when one keys into the string tables; the exit code, or 0.
int loadLayouts(const ui::LayoutLoader& loader, const std::vector<const container::AssetRecord*>& found,
                std::vector<ui::Layout>& layouts, bool& needsText)
{
    for (const container::AssetRecord* record : found) {
        Result<ui::Layout> parsed = loader.load(*record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        if (keysIntoStrings(*parsed)) {
            needsText = true;
        }
        layouts.push_back(std::move(*parsed));
    }
    return 0;
}

/// What the head of a window says beyond its facts: why the keys of the
/// string tables stay as they are, and for the patch pack where the pictures
/// of the base pack come from; each empty when there is nothing to say.
struct HeadNotes
{
    std::string text;
    std::string basePack;
};

constexpr std::string_view kBasePack = "Interface.prp";

/// The base pack whose pictures the controls of the patch pack name by chunk:
/// the Interface.prp beside the patch, else that of the installation (a patch
/// in a mod folder has none beside it). None for any other pack; `note` says
/// which pack was read, or that none was.
std::optional<container::Pack> basePackOf(const std::filesystem::path& path, const std::filesystem::path& gameRoot,
                                          std::string& note)
{
    if (!str::iequals(file::toUtf8(path.filename()), kPatchPack)) {
        return std::nullopt;
    }
    std::vector<std::filesystem::path> places{path.parent_path() / std::filesystem::path(kBasePack)};
    if (!gameRoot.empty()) {
        places.push_back(gameRoot / "Resources" / std::filesystem::path(kBasePack));
    }
    for (const std::filesystem::path& place : places) {
        if (Result<container::Pack> opened = container::Pack::open(place)) {
            note = file::toUtf8(place) + ", whose pictures the controls name by chunk";
            return std::move(*opened);
        }
    }
    note = "not found beside the pack and no installation found above it, so its pictures stay unresolved "
           "(--root <game root>)";
    return std::nullopt;
}

/// Reads the string tables for the resolver; the note why the keys stay as they are, empty when read.
std::string attachStrings(const std::filesystem::path& gameRoot, std::unique_ptr<text::LocalizationIndex>& strings,
                          exporter::LayoutResolver& resolver)
{
    std::string textNote;
    if (gameRoot.empty()) {
        textNote = "no installation found above the pack, the keys stay as they are (--root <game root>)";
    } else if (Result<text::LocalizationIndex> index = text::LocalizationIndex::build(gameRoot)) {
        strings = std::make_unique<text::LocalizationIndex>(std::move(*index));
        resolver.strings = strings.get();
    } else {
        textNote = index.error().message;
    }
    return textNote;
}

/// Prints one window: the file, its head lines and its tree of controls.
void printLayoutTree(const LayoutCommand& command, const ui::Layout& layout, const exporter::LayoutResolver& resolver,
                     const HeadNotes& notes)
{
    line("file       : {}", file::toUtf8(command.path));
    line("window     : {}  ({}, global id {})", layout.name, layout.chunk, layout.globalId);
    const std::string reads = gameReads(command, layout.name);
    line("game reads : {}", reads == file::toUtf8(command.path.filename())
                                ? std::string("this copy")
                                : "the copy of " + reads + ", which carries this window again");
    line("controls   : {} in {} levels, {} at the root; design space {} x {}", layout.controlCount(), layout.depth(),
         layout.roots.size(), ui::kDesignWidth, ui::kDesignHeight);
    line("places     : by the alignment fields, as the game places a control at 1920 x 1080; the pixel fields "
         "beside where they differ");
    line("pictures   : by field; drawn where the game draws them, the frame 50 and the ground 51 with their chunk");
    if (!notes.basePack.empty()) {
        line("base pack  : {}", notes.basePack);
    }
    if (!notes.text.empty()) {
        line("text       : {}", notes.text);
    }
    line("");
    for (const ui::Control& root : layout.roots) {
        printControl(root, nullptr, 0, resolver);
    }
}

/// Prints the windows with their trees of controls, or their JSON document.
void printLayouts(const LayoutCommand& command, const std::vector<ui::Layout>& layouts,
                  const exporter::LayoutResolver& resolver, const HeadNotes& notes)
{
    json::Value all = json::Value::array();
    bool first = true;
    for (const ui::Layout& layout : layouts) {
        if (command.asJson) {
            json::Value one = exporter::layoutJson(layout, resolver);
            one.set("gameReads", gameReads(command, layout.name));
            all.push(std::move(one));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        printLayoutTree(command, layout, resolver, notes);
    }
    if (command.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(command.path));
        if (!notes.text.empty()) {
            out.set("textNote", notes.text);
        }
        out.set("layouts", std::move(all));
        printJson(out);
    }
}

/// Prints the windows the second argument names with their trees of controls; the exit code.
int showLayouts(const LayoutCommand& command, const container::Pack& pack, const ui::LayoutLoader& loader)
{
    const std::filesystem::path& path = command.path;
    const std::vector<const container::AssetRecord*> found = loader.find(command.wanted);
    if (found.empty()) {
        return fail("no window of " + file::toUtf8(path.filename()) + " is named " + command.wanted);
    }

    // the pictures of the pack, and of the base pack when this is the patch,
    // whose controls name records of the base by chunk
    HeadNotes notes;
    ui::PictureIndex pictures(pack);
    const std::optional<container::Pack> base = basePackOf(path, command.gameRoot, notes.basePack);
    if (base) {
        pictures.add(*base);
    }
    exporter::LayoutResolver resolver;
    resolver.pictures = &pictures;
    resolver.gameRoot = command.gameRoot;

    std::vector<ui::Layout> layouts;
    bool needsText = false;
    if (const int code = loadLayouts(loader, found, layouts, needsText); code != 0) {
        return code;
    }

    // the string tables are read only for a window that keys into them
    std::unique_ptr<text::LocalizationIndex> strings;
    if (needsText) {
        notes.text = attachStrings(command.gameRoot, strings, resolver);
    }

    printLayouts(command, layouts, resolver, notes);
    return 0;
}

constexpr Argument kLayoutArguments[] = {
    {.name = "pack|game root",
     .kind = Kind::FileOrRoot,
     .meaning = "an interface pack, or a game root standing for its Resources/Interface.prp"},
    {.name = "window", .required = false, .meaning = "a window of the pack by its name"},
};
constexpr Option kLayoutOptions[] = {
    {.name = "root",
     .kind = Kind::GameRoot,
     .placeholder = "<game root>",
     .meaning = "the installation the string tables are read from, and the base pack whose pictures a patch "
                "pack names when none lies beside it; found above the pack unless given"},
    kJsonOption,
};
constexpr Form kLayoutForms[] = {
    {.id = "layout",
     .usage = "thcli layout <pack|game root> [<window>] [--root <game root>] [--json]",
     .description = "the window layouts of an interface pack (a game root names Interface.prp): one line per "
                    "window, or for one window its tree of controls with their pixel fields in the 1920 x 1080 "
                    "design space, their pictures, fonts and text, and with --json the walk lab set follows to "
                    "each; every window says which copy the game reads (that of Interface Patch.prp where the "
                    "patch carries the window again); a key of the string tables, and a picture the patch pack "
                    "takes from Interface.prp, is read when the installation is found above the pack or by --root",
     .arguments = kLayoutArguments,
     .options = kLayoutOptions},
};

} // namespace

const Description kLayoutDescription{.summary = "the window layouts of an interface pack", .forms = kLayoutForms};

int runLayout(const Args& args)
{
    const std::filesystem::path given = file::fromUtf8(args.positional[0]);
    const std::filesystem::path path = layoutPackPath(given);
    Result<container::Pack> opened = container::Pack::open(path);
    if (!opened) {
        return fail(opened.error().message);
    }
    const ui::LayoutLoader loader(*opened);
    LayoutCommand command;
    command.path = path;
    command.wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    command.asJson = args.has("json");
    command.patched = patchedWindows(path);
    command.gameRoot = args.has("root") ? file::fromUtf8(args.get("root")) : installationOf(path);
    if (args.has("root") && !ContentRoot(command.gameRoot).valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + args.get("root"));
    }

    if (command.wanted.empty()) {
        return listLayouts(command, loader);
    }
    return showLayouts(command, *opened, loader);
}

} // namespace th::cli
