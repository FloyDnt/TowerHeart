#include "commands.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/lab/report.hpp>

#include <filesystem>
#include <utility>

namespace th::cli {

namespace {

/// An edit of a session the way lab set reports one.
void printSessionEdit(size_t number, const lab::SessionEdit& edit)
{
    if (edit.isBatch()) {
        // one edit of the session, undone as one, its parts as each was applied
        line("{}: batch \"{}\" of {} requests, one edit", pad("edit " + std::to_string(number), 11), edit.batch,
             edit.parts.size());
        line("file size  : {} -> {} bytes", str::groupDigits(edit.result.oldSize),
             str::groupDigits(edit.result.newSize));
        for (size_t i = 0; i < edit.parts.size(); ++i) {
            // a string names its key in the label and has no place of its own
            const bool text = edit.parts[i].request.kind == lab::EditRequest::Kind::Text ||
                              edit.parts[i].request.kind == lab::EditRequest::Kind::Script;
            line("{}: {}{}", pad(str::format("part {}.{}", number, i + 1), 11),
                 text ? std::string() : edit.parts[i].request.locator.text() + "  ", edit.parts[i].label());
            if (!edit.parts[i].result.oldValue.empty() || !edit.parts[i].result.newValue.empty()) {
                line("value      : {} -> {}", valueLine(edit.parts[i].result.oldValue),
                     valueLine(edit.parts[i].result.newValue));
            }
            for (const std::string& recomputed : edit.parts[i].result.recomputed) {
                line("recomputed : {}", recomputed);
            }
            for (const std::string& warning : edit.parts[i].result.warnings) {
                line("warning    : {}", warning);
            }
        }
        return;
    }
    if (edit.request.kind == lab::EditRequest::Kind::Text) {
        line("{}: {}", pad("edit " + std::to_string(number), 11), edit.label());
        printTextEdit(edit);
        return;
    }
    if (edit.request.kind == lab::EditRequest::Kind::Script) {
        line("{}: {}", pad("edit " + std::to_string(number), 11), edit.label());
        printScriptEdit(edit);
        return;
    }
    if (edit.request.kind == lab::EditRequest::Kind::Texture) {
        line("{}: {}", pad("edit " + std::to_string(number), 11), edit.label());
        printTextureEdit(edit);
        return;
    }
    line("{}: {}  {}", pad("edit " + std::to_string(number), 11), edit.request.locator.text(), edit.subject);
    if (edit.request.kind != lab::EditRequest::Kind::Set && edit.request.kind != lab::EditRequest::Kind::Slot) {
        printRecordEdit(edit);
        return;
    }
    if (edit.request.locator.kind != lab::EditLocator::Kind::Walk) {
        line("field      : {} {} of {}", edit.request.field, edit.fieldName, edit.className);
    } else {
        line("field      : {} {} of {}", edit.request.locator.path, edit.fieldName, edit.className);
    }
    printFieldEdit(edit.result);
}

/// The game root of the mod commands: --game, which has to be an installation
/// that --out does not lie in.
Result<std::filesystem::path> modGameRoot(const Args& args)
{
    const std::filesystem::path root = std::filesystem::absolute(file::fromUtf8(args.get("game")));
    if (!ContentRoot{root}.valid()) {
        return Error("not a game installation (Resources/ and Maps/ expected): " + args.get("game"));
    }
    if (file::liesUnder(file::fromUtf8(args.get("out")), root)) {
        return Error("--out lies inside the game folder " + file::toUtf8(root) +
                     "; the tool never writes into the game, so the mod goes elsewhere and is carried in by hand");
    }
    return root;
}

/// An edit of a session as printSessionEdit() reports it: its label, the
/// request as a recipe keeps it and what it did; a batch with its parts.
json::Value editReportJson(const lab::SessionEdit& edit)
{
    json::Value out = json::Value::object();
    out.set("label", edit.label());
    if (edit.isBatch()) {
        out.set("batch", edit.batch);
        out.set("edit", lab::recipeEditJson(edit));
        addFieldEdit(out, edit.result);
        json::Value parts = json::Value::array();
        for (const lab::SessionEdit& part : edit.parts) {
            parts.push(editReportJson(part));
        }
        out.set("parts", std::move(parts));
        return out;
    }
    if (edit.request.kind == lab::EditRequest::Kind::Text) {
        addTextEdit(out, edit);
        return out;
    }
    if (edit.request.kind == lab::EditRequest::Kind::Script) {
        addScriptEdit(out, edit);
        return out;
    }
    if (edit.request.kind == lab::EditRequest::Kind::Texture) {
        addTextureEdit(out, edit);
        return out;
    }
    out.set("locator", edit.request.locator.text());
    if (edit.request.kind != lab::EditRequest::Kind::Set && edit.request.kind != lab::EditRequest::Kind::Slot) {
        addRecordEdit(out, edit);
        return out;
    }
    const bool walk = edit.request.locator.kind == lab::EditLocator::Kind::Walk;
    json::Value field = json::Value::object();
    field.set("path", walk ? edit.request.locator.path : edit.request.field);
    field.set("name", edit.fieldName);
    field.set("class", edit.className);
    out.set("subject", edit.subject);
    out.set("field", std::move(field));
    out.set("edit", lab::recipeEditJson(edit));
    addFieldEdit(out, edit.result);
    return out;
}

/// The document of mod recipe and mod apply: the file and its sizes, every
/// edit of the session, the recipe and the two files written.
json::Value modJson(const lab::EditSession& session, const lab::SavedMod& saved)
{
    json::Value doc = json::Value::object();
    doc.set("file", file::toUtf8(session.relativePath()));
    json::Value size = json::Value::object();
    size.set("old", static_cast<unsigned long long>(session.original().size()));
    size.set("new", static_cast<unsigned long long>(session.bytes().size()));
    doc.set("size", std::move(size));
    json::Value edits = json::Value::array();
    for (const lab::SessionEdit& edit : session.edits()) {
        edits.push(editReportJson(edit));
    }
    doc.set("edits", std::move(edits));
    Result<json::Value> recipe = lab::recipeOf(session);
    doc.set("recipe", recipe ? std::move(*recipe) : json::Value());
    json::Value written = json::Value::array();
    written.push(writtenFile(saved.file));
    written.push(writtenFile(saved.recipe));
    for (const std::filesystem::path& picture : saved.pictures) {
        written.push(writtenFile(picture));
    }
    doc.set("written", std::move(written));
    return doc;
}

/// What the mod commands answer once the mod is written: the file, its sizes
/// and the two files, or the document with --json.
int answerSavedMod(const Args& args, const lab::EditSession& session, const lab::SavedMod& saved)
{
    if (args.has("json")) {
        printJson(modJson(session, saved));
        return 0;
    }
    line("file       : {}", file::toUtf8(session.relativePath()));
    line("file size  : {} -> {} bytes", str::groupDigits(session.original().size()),
         str::groupDigits(session.bytes().size()));
    line("written    : {}", file::toUtf8(saved.file));
    line("recipe     : {}", file::toUtf8(saved.recipe));
    for (const std::filesystem::path& picture : saved.pictures) {
        line("picture    : {}", file::toUtf8(picture));
    }
    return 0;
}

/// How mod recipe reports an edit as it is applied: printed, or with --json
/// left to the document.
using EditReport = void (*)(size_t number, const lab::SessionEdit& edit);

void reportNothing(size_t /*number*/, const lab::SessionEdit& /*edit*/) {}

/// The requests of the --set lines; a texture of the game a line names, and
/// the texture of a system pack a slot names, are read from the installation
/// at `root`. A line that does not parse refuses
/// them all.
Result<std::vector<lab::EditRequest>> requestsOf(const std::vector<std::string>& sets,
                                                 const std::filesystem::path& root)
{
    std::vector<lab::EditRequest> requests;
    for (size_t i = 0; i < sets.size(); ++i) {
        Result<lab::EditRequest> request = lab::parseEditRequest(sets[i]);
        if (request && request->picture && !request->picture->loaded()) {
            lab::TexturePicture picture = *request->picture;
            if (Status status = lab::loadGameTexture(picture, root); !status) {
                return Error(str::format("--set {}: {}", i + 1, status.error().message));
            }
            request->picture = std::make_shared<const lab::TexturePicture>(std::move(picture));
        }
        if (!request) {
            return Error(str::format("--set {}: {}", i + 1, request.error().message));
        }
        if (Status status = lab::loadSlotTexture(*request, root); !status) {
            return Error(str::format("--set {}: {}", i + 1, status.error().message));
        }
        requests.push_back(std::move(*request));
    }
    return requests;
}

/// The requests of mod recipe applied as one batch named `label`, and the
/// batch reported as edit 1.
Status applySetsAsBatch(lab::EditSession& session, const std::vector<lab::EditRequest>& requests,
                        const std::string& label, EditReport report)
{
    Result<lab::SessionEdit> edit = session.applyBatch(label, requests);
    if (!edit) {
        return Error(str::format("--batch \"{}\": {}", label, edit.error().message));
    }
    report(1, *edit);
    return Status::success();
}

/// The requests of mod recipe applied one by one, each reported as it is
/// applied; the first refused line stops the rest.
Status applySets(lab::EditSession& session, const std::vector<lab::EditRequest>& requests, EditReport report)
{
    for (size_t i = 0; i < requests.size(); ++i) {
        Result<lab::SessionEdit> edit = session.apply(requests[i]);
        if (!edit) {
            return Error(str::format("--set {} ({}): {}", i + 1, lab::lineHead(requests[i]), edit.error().message));
        }
        report(i + 1, *edit);
    }
    return Status::success();
}

/// mod recipe <file> --game <root> --set "<locator> <field> <value>" ...
/// [--batch "<label>"] --out <folder>: the edits applied in one session (with
/// --batch all of them as one batch of that name), the file and its recipe
/// written into the mod folder in the layout of the game.
int modRecipe(const Args& args)
{
    const std::vector<std::string> sets = args.getAll("set");
    Result<std::filesystem::path> root = modGameRoot(args);
    if (!root) {
        return fail(root.error().message);
    }
    std::filesystem::path path = file::fromUtf8(args.positional[1]);
    path = path.is_absolute() ? path : *root / path;
    if (!file::liesUnder(path, *root)) {
        return fail(args.positional[1] + " lies outside the game folder; a recipe names a file of the installation");
    }
    // both resolved, so the spelling the file system keeps decides the case
    std::error_code pathError;
    std::error_code rootError;
    const std::filesystem::path resolved = std::filesystem::weakly_canonical(path, pathError);
    const std::filesystem::path resolvedRoot = std::filesystem::weakly_canonical(*root, rootError);
    if (pathError || rootError) {
        return fail(str::format("cannot resolve {}: {}", file::toUtf8(pathError ? path : *root),
                                (pathError ? pathError : rootError).message()));
    }
    const std::filesystem::path relative = resolved.lexically_relative(resolvedRoot);
    if (Result<std::filesystem::path> checked = lab::gameRelativePath(file::toUtf8(relative)); !checked) {
        return fail(args.positional[1] + " has no path relative to the game folder");
    }
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return fail(data.error().message);
    }
    Result<lab::EditSession> session = lab::EditSession::open(std::move(*data), relative);
    if (!session) {
        return fail(session.error().message);
    }
    session->setTemplateLookup(templateLookupOf(*root));
    const EditReport report = args.has("json") ? reportNothing : printSessionEdit;
    Result<std::vector<lab::EditRequest>> requests = requestsOf(sets, *root);
    if (!requests) {
        return fail(requests.error().message);
    }
    const Status applied = args.has("batch") ? applySetsAsBatch(*session, *requests, args.get("batch"), report)
                                             : applySets(*session, *requests, report);
    if (!applied) {
        return fail(applied.error().message);
    }
    Result<lab::SavedMod> saved = lab::saveAsMod(*session, file::fromUtf8(args.get("out")), *root);
    if (!saved) {
        return fail(saved.error().message);
    }
    return answerSavedMod(args, *session, *saved);
}

/// mod apply <recipe.json> --game <root> --out <folder>: the edits of a
/// recipe replayed on the file of this installation and written into the mod
/// folder with the recipe beside it.
int modApply(const Args& args)
{
    Result<std::filesystem::path> root = modGameRoot(args);
    if (!root) {
        return fail(root.error().message);
    }
    Result<lab::EditSession> session =
        lab::applyRecipeFile(file::fromUtf8(args.positional[1]), *root, templateLookupOf(*root));
    if (!session) {
        return fail(session.error().message);
    }
    for (size_t i = 0; i < session->edits().size() && !args.has("json"); ++i) {
        printSessionEdit(i + 1, session->edits()[i]);
    }
    Result<lab::SavedMod> saved = lab::saveAsMod(*session, file::fromUtf8(args.get("out")), *root);
    if (!saved) {
        return fail(saved.error().message);
    }
    return answerSavedMod(args, *session, *saved);
}

constexpr Option kGame{.name = "game",
                       .kind = Kind::GameRoot,
                       .placeholder = "<root>",
                       .required = true,
                       .meaning = "the game root the edits are made to"};
constexpr Option kModOut{.name = "out",
                         .kind = Kind::OutFolder,
                         .placeholder = "<folder>",
                         .required = true,
                         .meaning =
                             "the mod folder the file and its recipe are written under; refused inside the game"};

constexpr Argument kRecipeArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a file of the installation, by its path below the game root"},
};
constexpr Option kRecipeOptions[] = {
    kGame,
    {.name = "set",
     .kind = Kind::Text,
     .placeholder = "\"<locator> <field> <value>\"",
     .required = true,
     .repeatable = true,
     .meaning = "one edit: a locator, a field and a value, or a line of copy, remove, add or text; once per edit"},
    {.name = "batch",
     .kind = Kind::Text,
     .placeholder = "\"<label>\"",
     .meaning = "every --set line as one batch of that name"},
    kModOut,
    kJsonOption,
};
constexpr Form kRecipeForms[] = {
    {.id = "mod.recipe",
     .usage = "thcli mod recipe <file> --game <root> --set \"<locator> <field> <value>\" [--set ...] "
              "[--batch \"<label>\"] --out <folder> [--json]",
     .description = "edits of one file in one session, written under <folder> as <file> and <file>.recipe.json; "
                    "the locator is record=<chunk>, entity=<id> or walk=<field path> (a walk is followed by the "
                    "value alone), a value @<path> is the bytes of a file; a field the record lacks is put in at "
                    "its place; \"copy entity=<id> [position=<x,y,z>] [id=<id>] [keep-name]\", \"copy record=<chunk> "
                    "[chunk=<chunk>] [name=<name>] [id=<id>]\", \"remove entity=<id>\", \"remove "
                    "record=<chunk>\" and \"add template=<global id> position=<x,y,z> [group=<name>] [id=<id>] "
                    "[rotation=<x,y,z,w>] [seed=<0..255>]\" are lines as well; \"text=<key> "
                    "<language> <text>\" sets a string (a pack or Language/<name>.8ld); \"texture=<chunk> @<picture>\" "
                    "or \"texture=<chunk> <pack>|<chunk>\" replaces the picture of a texture, the picture file "
                    "kept beside the recipe; --batch: every --set line "
                    "as one batch: one edit of the session, written to the recipe as one; a refused line refuses "
                    "them all; <folder> inside the game is refused",
     .arguments = kRecipeArguments,
     .options = kRecipeOptions,
     .writes = true},
};
constexpr Description kRecipeDescription{.summary = "edits of one file written into a mod folder with their recipe",
                                         .forms = kRecipeForms};

constexpr Argument kApplyArguments[] = {
    {.name = "recipe.json", .kind = Kind::File, .meaning = "a recipe mod recipe wrote"},
};
constexpr Option kApplyOptions[] = {kGame, kModOut, kJsonOption};
constexpr Form kApplyForms[] = {
    {.id = "mod.apply",
     .usage = "thcli mod apply <recipe.json> --game <root> --out <folder> [--json]",
     .description = "the edits of a recipe replayed on the file of this installation, refused when its size or "
                    "first and last bytes are not the ones the recipe was made for",
     .arguments = kApplyArguments,
     .options = kApplyOptions,
     .writes = true},
};
constexpr Description kApplyDescription{.summary = "the edits of a recipe replayed on this installation",
                                        .forms = kApplyForms};

/// The subcommands in the order of the help.
constexpr Command kModSubcommands[] = {
    {"recipe", modRecipe, &kRecipeDescription},
    {"apply", modApply, &kApplyDescription},
};

} // namespace

const Description kModDescription{
    .summary = "mod folders: edited files in the layout of the game, each with a recipe of its edits",
    .subcommands = kModSubcommands,
    .heading = "mod folders - edited files in the layout of the game, outside it, each with a recipe of its edits:"};

int runMod(const Args& args)
{
    return runSubcommand(*findCommand("mod"), args);
}

} // namespace th::cli
