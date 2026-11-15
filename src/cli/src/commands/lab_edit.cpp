#include "commands/lab_edit.hpp"

#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/asset.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/lab/report.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace th::cli {

namespace {

/// The copy of lab set --text read as the index reads a file, and the string
/// of the key of the edit looked up in it.
Result<std::string> readBackText(const std::filesystem::path& out, const std::filesystem::path& relative,
                                 const lab::SessionEdit& edit)
{
    Result<Bytes> written = file::readAll(out);
    if (!written) {
        return written.error();
    }
    Result<std::vector<text::StringTable>> tables = text::readStringTables(*written, relative, out);
    if (!tables) {
        return Error("the copy does not read back: " + tables.error().message);
    }
    const text::LocalizationIndex index = text::LocalizationIndex::fromTables(
        std::move(*tables), text::languageFromName(edit.request.language).value_or(text::Language::English));
    const text::StringRow* row = index.find(edit.subject);
    if (row == nullptr) {
        return Error("the copy does not read back: no table of it carries " + edit.subject);
    }
    return row->in(index.language());
}

/// The document of lab set --text: the file, the edit, the copy written and
/// the string read back from it.
json::Value textSetJson(const std::filesystem::path& path, const lab::SessionEdit& edit,
                        const std::filesystem::path& out, const std::string& readBack)
{
    json::Value doc = json::Value::object();
    doc.set("file", file::toUtf8(path));
    addTextEdit(doc, edit);
    json::Value written = json::Value::array();
    written.push(writtenFile(out));
    doc.set("written", std::move(written));
    doc.set("readBack", readBack);
    return doc;
}

/// lab set <file> --text <key> --language <name> --value <text> --out
/// <copy>: one string of the table a pack or a Language/*.8ld file carries,
/// set through a session of one request; the copy is read back.
int labSetText(const Args& args)
{
    const std::filesystem::path path = std::filesystem::absolute(file::fromUtf8(args.positional[1]));
    const std::filesystem::path gameRoot = installationOf(path);
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (!gameRoot.empty() && file::liesUnder(out, gameRoot)) {
        return fail("--out lies inside the game folder " + file::toUtf8(gameRoot) +
                    "; the tool never writes into the game, so the copy goes elsewhere and is carried in by hand");
    }
    if (file::samePath(out, path)) {
        return fail("--out names the file being edited; the edit writes a copy");
    }
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return fail(data.error().message);
    }
    // the path below the root names the file in the session; a copy elsewhere
    // goes by its file name, which still tells System.psp and a .8ld file
    const std::filesystem::path relative =
        !gameRoot.empty() && file::liesUnder(path, gameRoot) ? path.lexically_relative(gameRoot) : path.filename();
    Result<lab::EditSession> session = lab::EditSession::open(std::move(*data), relative);
    if (!session) {
        return fail(session.error().message);
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Text;
    request.key = args.get("text");
    request.language = args.get("language");
    request.value.text = args.get("value");
    Result<lab::SessionEdit> edit = session->apply(request);
    if (!edit) {
        return fail(edit.error().message);
    }
    if (Status status = file::writeAll(out, session->bytes()); !status) {
        return fail(status.error().message);
    }
    const bool asJson = args.has("json");
    if (!asJson) {
        line("file       : {}", file::toUtf8(path));
        printTextEdit(*edit);
        line("written    : {}", file::toUtf8(out));
    }
    // the copy read as the index reads a file, and the key looked up in it
    const Result<std::string> readBack = readBackText(out, relative, *edit);
    if (!readBack) {
        return fail(readBack.error().message);
    }
    if (asJson) {
        printJson(textSetJson(path, *edit, out, *readBack));
    } else {
        line("read back  : {}", valueLine(*readBack));
    }
    return 0;
}

/// Where lab copy and lab remove work: the file under the game root, the
/// entity (by id or script name) or the record (by chunk) in it.
struct LabPlace
{
    std::filesystem::path gameRoot;
    std::filesystem::path path;
    std::filesystem::path relative; // below the game root, or the file name of a copy elsewhere
    lab::EditLocator locator;
    std::string description;
};

/// An entity of a map and the group whose list holds it.
struct EntityMatch
{
    const map::Entity* entity = nullptr;
    const map::EntityGroup* group = nullptr;
};

/// The one entity of the map with the id or the script name `wanted`; a
/// script name more than one entity carries is refused with their ids.
Result<EntityMatch> findEntity(const map::Map& parsed, const std::string& wanted)
{
    u32 wantedId = 0;
    const char* end = wanted.data() + wanted.size();
    const bool byId = !wanted.empty() && std::from_chars(wanted.data(), end, wantedId).ptr == end;
    std::vector<EntityMatch> matches;
    for (const map::EntityGroup& group : parsed.groups) {
        for (const map::Entity& entity : group.entities) {
            if (byId ? entity.id == wantedId : str::iequals(entity.scriptName, wanted)) {
                matches.push_back({&entity, &group});
            }
        }
    }
    if (matches.empty()) {
        return Error("no entity of the map carries the id or the script name " + wanted);
    }
    if (matches.size() > 1) {
        std::string ids;
        for (const EntityMatch& match : matches) {
            ids += " " + std::to_string(match.entity->id);
        }
        return Error(
            str::format("{} entities carry the script name {}; name one by its id:{}", matches.size(), wanted, ids));
    }
    return matches.front();
}

/// The entity as the lab commands report it: id, script name, group, template.
std::string entityDescription(const EntityMatch& match)
{
    const map::Entity& entity = *match.entity;
    return str::format("entity {} {} of group {}, template {}", entity.id,
                       entity.scriptName.empty() ? std::string("(no script name)") : entity.scriptName,
                       match.group->name, entity.templateId);
}

/// --out refused when it lies inside the game folder or names the file being
/// edited.
Status checkCopyPath(const std::filesystem::path& out, const std::filesystem::path& gameRoot,
                     const std::filesystem::path& path)
{
    if (file::liesUnder(out, gameRoot)) {
        return Error("--out lies inside the game folder " + file::toUtf8(gameRoot) +
                     "; the tool never writes into the game, so the copy goes elsewhere and is carried in by hand");
    }
    if (file::samePath(out, path)) {
        return Error("--out names the file being edited; the edit writes a copy");
    }
    return Status::success();
}

/// The path that names the file of the place in a session.
std::filesystem::path sessionPath(const LabPlace& place)
{
    // the path below the root names the file in the session; a copy elsewhere
    // goes by its file name
    return file::liesUnder(place.path, place.gameRoot) ? place.path.lexically_relative(place.gameRoot)
                                                       : place.path.filename();
}

/// The map `<map.omp>` and the entity --entity names in it, by id or script
/// name, as the place of lab copy and lab remove.
Status placeEntity(const Args& args, LabPlace& place)
{
    const std::filesystem::path given = file::fromUtf8(args.positional[2]);
    place.path = given.is_absolute() ? given : place.gameRoot / given;
    Result<map::Map> parsed = map::loadMap(place.path);
    if (!parsed) {
        return parsed.error();
    }
    Result<EntityMatch> match = findEntity(*parsed, args.get("entity"));
    if (!match) {
        return match.error();
    }
    place.locator = lab::EditLocator::ofEntity(match->entity->id);
    place.description = entityDescription(*match);
    return Status::success();
}

/// A script key of the catalog ("script:<path>") names a record outside the
/// main list and the namespaces, the lists an edit by chunk writes into; a
/// walk from the top list reaches its fields.
Status refuseScriptRecord(const std::string& key)
{
    const std::string chunk = AssetRef::fromString(key).chunk;
    const std::string_view path = project::scriptChunkPath(chunk);
    if (path.empty()) {
        return Status::success();
    }
    return Error(str::format("{} names a script record of the pack, outside the main list and the namespaces an edit "
                             "by chunk writes into; lab set <file> --walk {}/<field> changes a field of it",
                             chunk, path));
}

/// The record `<file>|<chunk>` names, as the place of lab copy and lab
/// remove; a console pack is refused.
Status placeRecord(const Args& args, LabPlace& place)
{
    const std::string key = args.positional[2];
    if (key.find('|') == std::string::npos) {
        return Error("a record is addressed as <file>|<chunk>, the file relative to the game root or a copy "
                     "given by its full path; an entity by --entity <id|name>");
    }
    if (Status script = refuseScriptRecord(key); !script) {
        return script;
    }
    Result<lab::Target> target = lab::openKey(place.gameRoot, key);
    if (!target) {
        return target.error();
    }
    if (!target->record) {
        return Error("the bytes of " + target->label() + " are not a record");
    }
    place.path = target->address.file;
    place.locator = lab::EditLocator::record(target->address.chunk);
    place.description = str::format("{}  {}", target->address.chunk, target->address.name);
    Result<Bytes> head = file::readHead(place.path, 64);
    if (head && container::isPackedPack(*head)) {
        return Error("a console pack cannot be written back: there is no compressor for its packed form");
    }
    return Status::success();
}

/// `<root> <map.omp> --entity <id|name>` or `<root> <file>|<chunk>`, the way
/// lab set reads them; --out must not lie in the game or be the file itself.
Result<LabPlace> resolveLabPlace(const Args& args)
{
    LabPlace place;
    place.gameRoot = std::filesystem::absolute(file::fromUtf8(args.positional[1]));
    if (!ContentRoot{place.gameRoot}.valid()) {
        return Error("not a game installation (Resources/ and Maps/ expected): " + args.positional[1]);
    }
    const bool byEntity = args.fits("lab.copy.entity") || args.fits("lab.remove.entity");
    const Status found = byEntity ? placeEntity(args, place) : placeRecord(args, place);
    if (!found) {
        return found.error();
    }
    if (Status checked = checkCopyPath(file::fromUtf8(args.get("out")), place.gameRoot, place.path); !checked) {
        return checked.error();
    }
    place.relative = sessionPath(place);
    return place;
}

/// What the text of lab copy, lab remove and lab add says of the copy written.
constexpr std::string_view kRecordReadBack = "the copy opens again and holds the records of the list";

/// The document of lab copy, lab remove and lab add: the file, the record,
/// the edit, the copy written and its check.
json::Value recordRequestJson(const LabPlace& place, const lab::SessionEdit& edit, const std::filesystem::path& out)
{
    json::Value doc = json::Value::object();
    doc.set("file", file::toUtf8(place.path));
    doc.set("record", place.description);
    addRecordEdit(doc, edit);
    json::Value written = json::Value::array();
    written.push(writtenFile(out));
    doc.set("written", std::move(written));
    doc.set("readBack", kRecordReadBack);
    return doc;
}

/// The request applied in a session over the file and the result written to
/// --out, with the report of the edit.
int runRecordRequest(const LabPlace& place, const lab::EditRequest& request, const Args& args)
{
    Result<Bytes> data = file::readAll(place.path);
    if (!data) {
        return fail(data.error().message);
    }
    Result<lab::EditSession> session = lab::EditSession::open(std::move(*data), place.relative);
    if (!session) {
        return fail(session.error().message);
    }
    session->setTemplateLookup(templateLookupOf(place.gameRoot));
    Result<lab::SessionEdit> edit = session->apply(request);
    if (!edit) {
        return fail(edit.error().message);
    }
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (Status status = file::writeAll(out, session->bytes()); !status) {
        return fail(status.error().message);
    }
    if (args.has("json")) {
        printJson(recordRequestJson(place, *edit, out));
        return 0;
    }
    line("file       : {}", file::toUtf8(place.path));
    line("record     : {}", place.description);
    printRecordEdit(*edit);
    line("written    : {}", file::toUtf8(out));
    line("read back  : {}", kRecordReadBack);
    return 0;
}

/// A file written back from what the parser holds, and the image it is
/// compared with.
struct RewrittenFile
{
    Bytes original;
    Bytes written;
};

/// What lab rewrite found: the kind of the file, the bytes read, and where
/// the copy first differs from the image it is compared with, if it does.
struct RewriteOutcome
{
    container::FileKind kind = container::FileKind::Unknown;
    u64 read = 0;
    std::optional<u64> differsAt;
};

/// What the copy is compared with: a console pack is written as the plain
/// pack inside it.
std::string_view comparedWith(container::FileKind kind)
{
    return kind == container::FileKind::PackedPack ? "unpacked image" : "original";
}

/// The document of lab rewrite: the file and its kind, the bytes read, the
/// copy written and whether it is identical to what it is compared with.
json::Value rewriteJson(const std::filesystem::path& path, const std::filesystem::path& out,
                        const RewriteOutcome& outcome)
{
    json::Value doc = json::Value::object();
    doc.set("file", file::toUtf8(path));
    doc.set("kind", container::fileKindName(outcome.kind));
    doc.set("read", static_cast<unsigned long long>(outcome.read));
    json::Value written = json::Value::array();
    written.push(writtenFile(out));
    doc.set("written", std::move(written));
    doc.set("comparedWith", comparedWith(outcome.kind));
    doc.set("identical", !outcome.differsAt.has_value());
    doc.set("differsAt",
            outcome.differsAt ? json::Value(static_cast<unsigned long long>(*outcome.differsAt)) : json::Value());
    return doc;
}

/// The file written back by the writer of its kind.
Result<RewrittenFile> rewriteFile(const Bytes& data, const std::filesystem::path& path, container::FileKind kind)
{
    const ByteSpan bytes(data);
    RewrittenFile rewritten;
    Result<Bytes> written = Error("no writer for this kind of file");
    switch (kind) {
    case container::FileKind::ResourcePack:
    case container::FileKind::PackedPack: {
        // a console pack opens as the pack inside it, and that image is what
        // is written and compared: there is no compressor
        Result<container::Pack> pack = container::Pack::fromMemory(data, path);
        if (!pack) {
            return pack.error();
        }
        rewritten.original.assign(pack->bytes().begin(), pack->bytes().end());
        written = container::writePack(*pack);
        break;
    }
    case container::FileKind::MapFile: {
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        if (!layout) {
            return layout.error();
        }
        rewritten.original = data;
        written = map::writeMapFile(*layout, bytes);
        break;
    }
    case container::FileKind::BareList: {
        std::optional<container::List> list = container::parseList(bytes, Span{0, bytes.size()});
        if (!list) {
            return Error("the file does not parse as a list");
        }
        rewritten.original = data;
        written = container::writeBareList(*list, bytes);
        break;
    }
    default: break;
    }
    if (!written) {
        return written.error();
    }
    rewritten.written = std::move(*written);
    return rewritten;
}

/// The value of lab set: the text of --value, or the bytes of the file
/// --value-file names.
Result<lab::EditValue> labSetValue(const Args& args)
{
    lab::EditValue value;
    if (args.has("value-file")) {
        Result<Bytes> bytes = file::readAll(file::fromUtf8(args.get("value-file")));
        if (!bytes) {
            return bytes.error();
        }
        value.text.assign(bytes->begin(), bytes->end());
        value.fromFile = true;
    } else {
        value.text = args.get("value");
    }
    return value;
}

/// What lab set edits: the file, the record in it (none for a walk), and the
/// bytes of the file when finding the record read them.
struct SetTarget
{
    std::filesystem::path path;
    std::filesystem::path gameRoot;
    Span record;
    lab::Scope scope = lab::Scope::Pack;
    std::string recordText;
    Bytes data;
    /// The record or the entity as a recipe names it; a walk names its field
    /// by the path it resolves to.
    lab::EditLocator locator;
};

/// The map `<map.omp>` and the entity lab set --entity names in it, by id or
/// script name.
Status setEntityTarget(const Args& args, SetTarget& target)
{
    const std::filesystem::path relative = file::fromUtf8(args.positional[2]);
    target.path = relative.is_absolute() ? relative : target.gameRoot / relative;
    Result<Bytes> bytes = file::readAll(target.path);
    if (!bytes) {
        return bytes.error();
    }
    Result<map::Map> parsed = map::parseMap(*bytes, target.path);
    if (!parsed) {
        return parsed.error();
    }
    Result<EntityMatch> match = findEntity(*parsed, args.get("entity"));
    if (!match) {
        return match.error();
    }
    target.record = match->entity->span;
    target.scope = lab::Scope::Map;
    target.recordText = entityDescription(*match);
    target.locator = lab::EditLocator::ofEntity(match->entity->id);
    target.data = std::move(*bytes);
    return Status::success();
}

/// The record `<file>|<chunk>` lab set names; a console pack is refused.
Status setRecordTarget(const Args& args, SetTarget& target)
{
    // the record is found the way `lab tree` finds one: the file under
    // the root, or a copy anywhere, then the chunk in the main list and
    // in the namespaces of the pack
    const std::string key = args.positional[2];
    if (key.find('|') == std::string::npos) {
        return Error("a record is addressed as <file>|<chunk>, the file relative to the game root or a copy "
                     "given by its full path");
    }
    if (Status script = refuseScriptRecord(key); !script) {
        return script;
    }
    Result<lab::Target> found = lab::openKey(target.gameRoot, key);
    if (!found) {
        return found.error();
    }
    if (!found->record) {
        return Error("the bytes of " + found->label() + " are not a record");
    }
    target.path = found->address.file;
    target.record = found->span;
    target.recordText = str::format("{}  {}", found->address.chunk, found->address.name);
    target.locator = lab::EditLocator::record(found->address.chunk);
    // a console pack is opened as the pack inside it; the edit refuses
    // the file itself, which has no compressor to go back through
    Result<Bytes> head = file::readHead(target.path, 64);
    if (head && container::isPackedPack(*head)) {
        return Error("a console pack cannot be written back: there is no compressor for its packed form");
    }
    target.data = std::move(found->data);
    return Status::success();
}

/// What lab set edits: the file a walk starts from, or the entity or the
/// record under the game root.
Result<SetTarget> findSetTarget(const Args& args)
{
    SetTarget target;
    if (args.fits("lab.set.walk")) {
        target.path = std::filesystem::absolute(file::fromUtf8(args.positional[1]));
        target.gameRoot = installationOf(target.path);
        return target;
    }
    target.gameRoot = file::fromUtf8(args.positional[1]);
    const ContentRoot root{target.gameRoot};
    if (!root.valid()) {
        return Error("not a game installation (Resources/ and Maps/ expected): " + args.positional[1]);
    }
    const Status found = args.fits("lab.set.entity") ? setEntityTarget(args, target) : setRecordTarget(args, target);
    if (!found) {
        return found.error();
    }
    return target;
}

/// The file of the target opened for the edit, read now when finding the
/// target did not read it; --out must not lie in the game or be the file.
Result<lab::EditableFile> openSetTarget(SetTarget& target, const std::filesystem::path& out)
{
    if (!target.gameRoot.empty() && file::liesUnder(out, target.gameRoot)) {
        return Error("--out lies inside the game folder " + file::toUtf8(target.gameRoot) +
                     "; the tool never writes into the game, so the copy goes elsewhere and is carried in by hand");
    }
    if (file::samePath(out, target.path)) {
        return Error("--out names the file being edited; the edit writes a copy");
    }
    if (target.data.empty()) {
        Result<Bytes> bytes = file::readAll(target.path);
        if (!bytes) {
            return bytes.error();
        }
        target.data = std::move(*bytes);
    }
    return lab::openEditable(std::move(target.data), file::extension(target.path));
}

/// The field lab set changed, and the edit of the file.
struct SetFieldEdit
{
    const lab::ClassSchema* schema = nullptr;
    const lab::FieldEntry* field = nullptr;
    std::string fieldPath;
    std::array<u8, 4> flag{};
    lab::FieldEdit edit;
};

/// The field --walk names set to the value.
Result<SetFieldEdit> setOnWalk(const lab::EditableFile& editable, const Args& args, const lab::EditValue& value)
{
    Result<lab::WalkField> walked = lab::placeOnWalk(editable, args.get("walk"));
    if (!walked) {
        return walked.error();
    }
    Result<lab::FieldEdit> edit = lab::setField(editable, walked->place, value);
    if (!edit) {
        return edit.error();
    }
    SetFieldEdit result;
    result.schema = walked->place.schema;
    result.field = walked->place.field;
    result.fieldPath = walked->path;
    result.edit = std::move(*edit);
    return result;
}

/// The field --field names in the record of the target set to the value.
Result<SetFieldEdit> setInRecord(const lab::EditableFile& editable, const SetTarget& target, const Args& args,
                                 const lab::EditValue& value)
{
    Result<lab::RecordPlace> found = lab::findRecord(editable, target.record, target.scope);
    if (!found) {
        return found.error();
    }
    Result<lab::FieldLookup> lookup = lab::lookupField(editable, *found, args.get("field"));
    if (!lookup) {
        return lookup.error();
    }
    Result<lab::FieldEdit> edit = lookup->place ? lab::setField(editable, *lookup->place, value)
                                                : lab::insertField(editable, *found, *lookup, value);
    if (!edit) {
        return edit.error();
    }
    SetFieldEdit result;
    result.schema = lookup->schema;
    result.field = lookup->field;
    result.fieldPath = lookup->path;
    result.flag = found->flag;
    result.edit = std::move(*edit);
    return result;
}

/// What the text of lab set says of the copy written.
constexpr std::string_view kSetReadBack = "the copy opens again and the field reads the new value";

/// The report of lab set: the file, the record, the field and its edit, and
/// the copy written.
void printSetEdit(const SetTarget& target, const SetFieldEdit& edit, const std::filesystem::path& out)
{
    line("file       : {}", file::toUtf8(target.path));
    if (!target.recordText.empty()) {
        line("record     : {}  {} ({},{},{},{})", target.recordText, edit.schema->name, static_cast<int>(edit.flag[0]),
             static_cast<int>(edit.flag[1]), static_cast<int>(edit.flag[2]), static_cast<int>(edit.flag[3]));
    }
    line("field      : {} {} ({})", edit.fieldPath, edit.field->name, lab::typeName(edit.field->type));
    printFieldEdit(edit.edit);
    line("written    : {}", file::toUtf8(out));
    line("read back  : {}", kSetReadBack);
}

/// The edit of lab set as a recipe keeps it: the record, the entity or the
/// walk, the field by its schema path and the value.
json::Value setRecipeJson(const SetTarget& target, const SetFieldEdit& edit, const lab::EditValue& value)
{
    lab::SessionEdit asLogged;
    asLogged.request.locator = target.locator;
    if (target.locator.kind == lab::EditLocator::Kind::Walk) {
        asLogged.request.locator.path = edit.fieldPath;
    } else {
        asLogged.request.field = edit.fieldPath;
    }
    asLogged.request.value = value;
    return lab::recipeEditJson(asLogged);
}

/// The document of lab set: what the report says, the edit as a recipe keeps
/// it and the copy written.
json::Value setJson(const SetTarget& target, const SetFieldEdit& edit, const lab::EditValue& value,
                    const std::filesystem::path& out)
{
    const bool inRecord = !target.recordText.empty();
    json::Value doc = json::Value::object();
    doc.set("file", file::toUtf8(target.path));
    doc.set("record", inRecord ? json::Value(target.recordText) : json::Value());
    doc.set("class", std::string(edit.schema->name));
    const std::string flag = str::format("{},{},{},{}", static_cast<int>(edit.flag[0]), static_cast<int>(edit.flag[1]),
                                         static_cast<int>(edit.flag[2]), static_cast<int>(edit.flag[3]));
    doc.set("flag", inRecord ? json::Value(flag) : json::Value());
    json::Value field = json::Value::object();
    field.set("path", edit.fieldPath);
    field.set("name", std::string(edit.field->name));
    field.set("type", std::string(lab::typeName(edit.field->type)));
    doc.set("field", std::move(field));
    doc.set("edit", setRecipeJson(target, edit, value));
    addFieldEdit(doc, edit.edit);
    json::Value written = json::Value::array();
    written.push(writtenFile(out));
    doc.set("written", std::move(written));
    doc.set("readBack", kSetReadBack);
    return doc;
}

/// The map of lab add under the game root, with --out checked against both.
Result<LabPlace> resolveAddPlace(const Args& args)
{
    LabPlace place;
    place.gameRoot = std::filesystem::absolute(file::fromUtf8(args.positional[1]));
    if (!ContentRoot{place.gameRoot}.valid()) {
        return Error("not a game installation (Resources/ and Maps/ expected): " + args.positional[1]);
    }
    const std::filesystem::path given = file::fromUtf8(args.positional[2]);
    place.path = given.is_absolute() ? given : place.gameRoot / given;
    if (Status checked = checkCopyPath(file::fromUtf8(args.get("out")), place.gameRoot, place.path); !checked) {
        return checked.error();
    }
    place.relative = sessionPath(place);
    return place;
}

/// The global id of the template --template names: the id itself, which a
/// pack of the installation must hold, or the one template of that name.
Result<u32> findTemplateId(const map::TemplateIndex& index, const std::string& wanted)
{
    u32 templateId = 0;
    const char* end = wanted.data() + wanted.size();
    if (!wanted.empty() && std::from_chars(wanted.data(), end, templateId).ptr == end) {
        if (index.find(templateId) == nullptr) {
            return Error(str::format("no pack of the installation holds a template with the global id {}", templateId));
        }
        return templateId;
    }
    std::vector<const map::ObjectTemplate*> matches;
    for (const auto& [id, tpl] : index.templates()) {
        if (str::iequals(tpl.name, wanted)) {
            matches.push_back(&tpl);
        }
    }
    if (matches.empty()) {
        return Error("no template of the installation is named " + wanted);
    }
    if (matches.size() > 1) {
        std::string ids;
        for (const map::ObjectTemplate* match : matches) {
            ids += str::format(" {} ({})", match->id, file::toUtf8(match->sourceFile.filename()));
        }
        return Error(
            str::format("{} templates are named {}; name one by its global id:{}", matches.size(), wanted, ids));
    }
    return matches.front()->id;
}

/// The template as lab add reports it: global id, name, class flag and the
/// pack that holds it.
std::string templateDescription(const map::ObjectTemplate& tpl)
{
    return str::format("template {} {} ({},{},{},{}) of {}", tpl.id, tpl.name, static_cast<int>(tpl.flag[0]),
                       static_cast<int>(tpl.flag[1]), static_cast<int>(tpl.flag[2]), static_cast<int>(tpl.flag[3]),
                       file::toUtf8(tpl.sourceFile.filename()));
}

/// --rotation as the request stores it.
Result<std::string> rotationOption(const std::string& text)
{
    // yaw, pitch and roll in degrees, as the inspector shows them
    const std::vector<std::string> parts = str::split(text, ',');
    std::array<f32, 3> angles{};
    bool valid = parts.size() == 3;
    for (size_t i = 0; valid && i < 3; ++i) {
        const std::string number = str::trim(parts[i]);
        const char* numberEnd = number.data() + number.size();
        valid = !number.empty() && std::from_chars(number.data(), numberEnd, angles[i]).ptr == numberEnd;
    }
    if (!valid) {
        return Error("--rotation takes yaw,pitch,roll in degrees");
    }
    return lab::rotationText(lab::rotationFromAngles(angles[0], angles[1], angles[2]));
}

/// --seed: a number from 0 to 255.
Result<int> seedOption(const std::string& text)
{
    const std::optional<long long> seed = readNumber(text);
    if (!seed || *seed < 0 || *seed > 255) {
        return Error("--seed takes a number from 0 to 255");
    }
    return static_cast<int>(*seed);
}

/// --id of lab copy and lab add: a number above zero that an id of 32 bits holds.
Result<u32> idOption(const std::string& text)
{
    const std::optional<long long> id = readNumber(text);
    if (!id || *id <= 0 || *id > 0xFFFFFFFFLL) {
        return Error("--id takes a number above zero");
    }
    return static_cast<u32>(*id);
}

/// --rotation, --seed and --id of lab add put into the request.
Status addOptions(const Args& args, lab::EditRequest& request)
{
    if (args.has("rotation")) {
        Result<std::string> rotation = rotationOption(args.get("rotation"));
        if (!rotation) {
            return rotation.error();
        }
        request.rotation = std::move(*rotation);
    }
    if (args.has("seed")) {
        Result<int> seed = seedOption(args.get("seed"));
        if (!seed) {
            return seed.error();
        }
        request.seed = *seed;
    }
    if (args.has("id")) {
        Result<u32> id = idOption(args.get("id"));
        if (!id) {
            return id.error();
        }
        request.newId = *id;
    }
    return Status::success();
}

constexpr Option kOut{.name = "out",
                      .kind = Kind::OutFile,
                      .placeholder = "<copy>",
                      .required = true,
                      .meaning = "the copy of the file with the edit; refused inside the game and on the file itself"};
constexpr Argument kMapOmp{
    .name = "map.omp", .kind = Kind::File, .meaning = "a map below the root, or a copy given by its full path"};
constexpr Option kEntity{.name = "entity",
                         .kind = Kind::Text,
                         .placeholder = "<id|name>",
                         .required = true,
                         .meaning = "id or script name of the map entity"};

constexpr Argument kRewriteArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a pack, map, .env or .spf"},
};
constexpr Option kRewriteOptions[] = {kOut, kJsonOption};
constexpr Form kRewriteForms[] = {
    {.id = "lab.rewrite",
     .usage = "thcli lab rewrite <file> --out <copy> [--json]",
     .description = "a pack, map, .env or .spf written back from what the parser holds, byte for byte; a console "
                    "pack comes out as the plain pack inside it",
     .arguments = kRewriteArguments,
     .options = kRewriteOptions,
     .writes = true},
};

constexpr Option kField{.name = "field",
                        .kind = Kind::Text,
                        .placeholder = "<path>",
                        .required = true,
                        .meaning = "the field by its schema path or name"};
constexpr Option kValue{.name = "value",
                        .kind = Kind::Text,
                        .placeholder = "<text>",
                        .group = "value",
                        .meaning = "the new value of the field"};
constexpr Option kValueFile{.name = "value-file",
                            .kind = Kind::File,
                            .placeholder = "<f>",
                            .group = "value",
                            .meaning = "a file whose bytes are the new value"};
constexpr Argument kSetRecordArguments[] = {kLabRoot, kLabRecord};
constexpr Argument kSetEntityArguments[] = {kLabRoot, kMapOmp};
constexpr Argument kSetWalkArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "the file the walk starts in: a pack, map, .env or .spf"},
};
constexpr Argument kSetTextArguments[] = {
    {.name = "pack|file.8ld", .kind = Kind::File, .meaning = "a pack or a Language/*.8ld file"},
};
constexpr Option kSetRecordOptions[] = {kField, kValue, kValueFile, kOut, kJsonOption};
constexpr Option kSetEntityOptions[] = {kEntity, kField, kValue, kValueFile, kOut, kJsonOption};
constexpr Option kSetWalkOptions[] = {
    {.name = "walk",
     .kind = Kind::Text,
     .placeholder = "<path>",
     .required = true,
     .meaning = "the field path from the top list: field ids, #<id> or #'<name>' for a record, :<type> a type"},
    kValue,
    kValueFile,
    kOut,
    kJsonOption,
};
constexpr Option kSetTextOptions[] = {
    {.name = "text",
     .kind = Kind::Text,
     .placeholder = "<key>",
     .required = true,
     .meaning = "the key of the string, TAG@SCENE ID@TEXT ID"},
    {.name = "language",
     .kind = Kind::Choice,
     .placeholder = "<name>",
     .choices = kLanguageNames,
     .required = true,
     .meaning = "the language of the string --text names"},
    {.name = "value", .kind = Kind::Text, .placeholder = "<text>", .required = true, .meaning = "the new text"},
    kOut,
    kJsonOption,
};
constexpr Form kSetForms[] = {
    {.id = "lab.set.record",
     .usage =
         "thcli lab set <root> <file>|<chunk> --field <path> --value <text> | --value-file <f> --out <copy> [--json]",
     .description = "one field of one record changed in a copy of the file: the record found as lab tree finds it "
                    "(main list and namespaces; <file> may be a copy given by its full path), the field by its "
                    "schema path or name, the value read by its schema type (int32, float, a vec3 as three numbers, "
                    "a string, bytes as hex); every list above the field is laid out again, string lengths and the "
                    "size 28/11 of a text block are recomputed; --out inside the game is refused; a value starting "
                    "with two dashes goes as --value=--x",
     .arguments = kSetRecordArguments,
     .options = kSetRecordOptions,
     .writes = true},
    {.id = "lab.set.entity",
     .usage = "thcli lab set <root> <map.omp> --entity <id|name> --field <path> --value <text> | --value-file <f> "
              "--out <copy> [--json]",
     .description = "one field of the record of the map --entity names by its id or name, changed in a copy of "
                    "the file: the field by its schema path or name, the value read by its schema type; --out "
                    "inside the game is refused",
     .arguments = kSetEntityArguments,
     .options = kSetEntityOptions,
     .writes = true},
    {.id = "lab.set.walk",
     .usage = "thcli lab set <file> --walk <path> --value <text> | --value-file <f> --out <copy> [--json]",
     .description = "the field --walk names from the top list changed in a copy of the file (28/12, its value from "
                    "a file); #<id> a record of a list of records by its field 1 (70/92/#7/44, the cost of the "
                    "buyable with id 7; #'<name>' by its name), :<type> types a field the schema does not name "
                    "(66/41:float32); --out inside the game is refused; a value starting with two dashes goes as "
                    "--value=--x",
     .arguments = kSetWalkArguments,
     .options = kSetWalkOptions,
     .writes = true},
    {.id = "lab.set.text",
     .usage = "thcli lab set <pack|file.8ld> --text <key> --language <name> --value <text> --out <copy> [--json]",
     .description = "one string of a string table: the cell of the key in the column of the language rewritten in "
                    "the XML, every other byte kept; 28/11 (82-85, 90 of System.psp) set, a .8ld enciphered again "
                    "with its seed; the copy read back",
     .arguments = kSetTextArguments,
     .options = kSetTextOptions,
     .writes = true},
};

constexpr Argument kGetArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "the file the walk starts in: a pack, map, .env or .spf"},
};
constexpr Option kGetOptions[] = {
    {.name = "walk",
     .kind = Kind::Text,
     .placeholder = "<path>",
     .required = true,
     .meaning = "the field path from the top list, as lab set takes it"},
    kJsonOption,
};
constexpr Form kGetForms[] = {
    {.id = "lab.get",
     .usage = "thcli lab get <file> --walk <path> [--json]",
     .description = "the field a walk path names, as lab set finds it: its class, name, type, confidence and "
                    "meaning, and the value as lab set takes it back",
     .arguments = kGetArguments,
     .options = kGetOptions},
};

constexpr Option kNewId{.name = "id",
                        .kind = Kind::Number,
                        .placeholder = "<id>",
                        .meaning = "the id of the copy: an entity id, the global id of a record; the next free one "
                                   "unless given"};
constexpr Option kCopyEntityOptions[] = {
    kEntity,
    {.name = "position",
     .kind = Kind::Text,
     .placeholder = "<x,y,z>",
     .meaning = "x,y,z where the copy of an entity stands; the place of the original unless given"},
    kNewId,
    {.name = "keep-name", .meaning = "the copy of an entity keeps the script name"},
    kOut,
    kJsonOption,
};
constexpr Option kCopyRecordOptions[] = {
    {.name = "chunk",
     .kind = Kind::Text,
     .placeholder = "<chunk>",
     .meaning = "the chunk of the copy of a record; the next index of its namespace and kind unless given"},
    kNewId,
    kOut,
    kJsonOption,
};
constexpr Form kCopyForms[] = {
    {.id = "lab.copy.entity",
     .usage = "thcli lab copy <root> <map.omp> --entity <id|name> [--position <x,y,z>] [--id <id>] [--keep-name] "
              "--out <copy> [--json]",
     .description = "a copy of an entity at the end of the list of its group, with the next free id of the map (one "
                    "above the highest id of its records), the position given with the navigation cell 22/23 "
                    "following it, and no script name unless kept",
     .arguments = kSetEntityArguments,
     .options = kCopyEntityOptions,
     .writes = true},
    {.id = "lab.copy.record",
     .usage = "thcli lab copy <root> <file>|<chunk> [--chunk <chunk>] [--id <id>] --out <copy> [--json]",
     .description = "a copy of a record of a pack: the next chunk index of its namespace and kind, the global id "
                    "from item 19, which goes up by one",
     .arguments = kSetRecordArguments,
     .options = kCopyRecordOptions,
     .writes = true},
};

constexpr Option kRemoveEntityOptions[] = {kEntity, kOut, kJsonOption};
constexpr Option kRemoveRecordOptions[] = {kOut, kJsonOption};
constexpr Form kRemoveForms[] = {
    {.id = "lab.remove.entity",
     .usage = "thcli lab remove <root> <map.omp> --entity <id|name> --out <copy> [--json]",
     .description = "an entity taken out of its list; what refers to an entity by id or by name is listed and left "
                    "as it is",
     .arguments = kSetEntityArguments,
     .options = kRemoveEntityOptions,
     .writes = true},
    {.id = "lab.remove.record",
     .usage = "thcli lab remove <root> <file>|<chunk> --out <copy> [--json]",
     .description = "a record of a pack taken out of its list",
     .arguments = kSetRecordArguments,
     .options = kRemoveRecordOptions,
     .writes = true},
};

constexpr Option kAddOptions[] = {
    {.name = "template",
     .kind = Kind::Text,
     .placeholder = "<global id|name>",
     .required = true,
     .meaning = "the global id or the name of the template"},
    {.name = "position",
     .kind = Kind::Text,
     .placeholder = "<x,y,z>",
     .required = true,
     .meaning = "x,y,z where the new entity stands"},
    {.name = "group",
     .kind = Kind::Text,
     .placeholder = "<name>",
     .meaning = "the group of the map the entity goes into, BASE unless named"},
    {.name = "rotation", .kind = Kind::Text, .placeholder = "<yaw,pitch,roll>", .meaning = "yaw,pitch,roll in degrees"},
    {.name = "seed", .kind = Kind::Number, .placeholder = "<0..255>", .meaning = "the seed byte of field 41, 0 to 255"},
    {.name = "id",
     .kind = Kind::Number,
     .placeholder = "<id>",
     .meaning = "the id of the new entity; the next free id of the map unless given"},
    kOut,
    kJsonOption,
};
constexpr Form kAddForms[] = {
    {.id = "lab.add",
     .usage = "thcli lab add <root> <map.omp> --template <global id|name> --position <x,y,z> [--group <name>] "
              "[--rotation <yaw,pitch,roll>] [--seed <0..255>] [--id <id>] --out <copy> [--json]",
     .description = "a new entity from a template at the end of the list of a group (BASE unless named): the class "
                    "bytes from the template's, the fields every entity of its class carries with the values most "
                    "of them hold, the id, template, position, navigation cell and rotation from the request; a "
                    "spawner, a logic entity or a point light is refused",
     .arguments = kSetEntityArguments,
     .options = kAddOptions,
     .writes = true},
};

} // namespace

const Description kLabRewriteDescription{.summary = "a file written back from what the parser holds",
                                         .forms = kRewriteForms};
const Description kLabSetDescription{.summary = "one field or one string changed in a copy of a file",
                                     .forms = kSetForms};
const Description kLabGetDescription{.summary = "the field a walk path names and its value", .forms = kGetForms};
const Description kLabCopyDescription{.summary = "a copy of an entity of a map or of a record of a pack",
                                      .forms = kCopyForms};
const Description kLabRemoveDescription{.summary = "an entity of a map or a record of a pack taken out",
                                        .forms = kRemoveForms};
const Description kLabAddDescription{.summary = "a new entity from a template put into a map", .forms = kAddForms};

/// lab rewrite <file> --out <copy>: the file written back from what the
/// parser holds, so a copy can be compared with the original byte for byte.
int labRewrite(const Args& args)
{
    const std::filesystem::path path = file::fromUtf8(args.positional[1]);
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return fail(data.error().message);
    }
    const ByteSpan bytes(*data);
    const container::FileKind kind =
        container::detectFileKind(bytes.first(std::min<size_t>(bytes.size(), 512)), bytes.size());
    Result<RewrittenFile> rewritten = rewriteFile(*data, path, kind);
    if (!rewritten) {
        return fail(rewritten.error().message);
    }
    const Bytes& written = rewritten->written;
    const Bytes& original = rewritten->original;
    if (Status status = file::writeAll(out, written); !status) {
        return fail(status.error().message);
    }
    const auto mismatch = std::mismatch(written.begin(), written.end(), original.begin(), original.end());
    RewriteOutcome outcome{kind, data->size(), std::nullopt};
    if (mismatch.first != written.end() || mismatch.second != original.end()) {
        outcome.differsAt = static_cast<u64>(mismatch.first - written.begin());
    }
    if (args.has("json")) {
        printJson(rewriteJson(path, out, outcome));
    } else {
        line("{}: {} bytes read, {} bytes written to {}", container::fileKindName(kind), data->size(), written.size(),
             file::toUtf8(out));
        if (!outcome.differsAt) {
            line("identical to the {}", comparedWith(kind));
        } else {
            line("differs from the {} at byte {}", comparedWith(kind), *outcome.differsAt);
        }
    }
    if (outcome.differsAt) {
        return fail(str::format("the copy differs from the {} at byte {}", comparedWith(kind), *outcome.differsAt));
    }
    return 0;
}

/// lab set: one field of one record changed in a copy of the file, found
/// through the catalog, through the entities of a map, or by a field path
/// from the top list of the file; with --text one string of a string table.
int labSet(const Args& args)
{
    if (args.fits("lab.set.text")) {
        return labSetText(args);
    }
    const bool byWalk = args.fits("lab.set.walk");
    Result<lab::EditValue> value = labSetValue(args);
    if (!value) {
        return fail(value.error().message);
    }
    Result<SetTarget> target = findSetTarget(args);
    if (!target) {
        return fail(target.error().message);
    }
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    Result<lab::EditableFile> editable = openSetTarget(*target, out);
    if (!editable) {
        return fail(editable.error().message);
    }
    // the field of the schema, set where the record carries it and put in at
    // its place where it does not
    Result<SetFieldEdit> edit =
        byWalk ? setOnWalk(*editable, args, *value) : setInRecord(*editable, *target, args, *value);
    if (!edit) {
        return fail(edit.error().message);
    }
    if (Status status = file::writeAll(out, edit->edit.file); !status) {
        return fail(status.error().message);
    }
    if (args.has("json")) {
        printJson(setJson(*target, *edit, *value, out));
        return 0;
    }
    printSetEdit(*target, *edit, out);
    return 0;
}

/// thcli lab get <file> --walk <path>: the field a walk path names and the
/// value it holds, found the way lab set finds it.
int labGet(const Args& args)
{
    const std::filesystem::path path = file::fromUtf8(args.positional[1]);
    Result<Bytes> bytes = file::readAll(path);
    if (!bytes) {
        return fail(bytes.error().message);
    }
    Result<lab::EditableFile> editable = lab::openEditable(std::move(*bytes), file::extension(path));
    if (!editable) {
        return fail(editable.error().message);
    }
    Result<lab::WalkField> walked = lab::placeOnWalk(*editable, args.get("walk"));
    if (!walked) {
        return fail(walked.error().message);
    }
    const lab::FieldPlace& place = walked->place;
    Result<Bytes> stored = lab::fieldBytes(*editable, place);
    Result<std::string> value = stored ? lab::valueText(lab::codecOf(*place.schema, *place.field), *stored)
                                       : Result<std::string>(stored.error());
    if (!value) {
        return fail(value.error().message);
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("walk", walked->path);
        out.set("names", walked->names);
        out.set("subject", walked->subject);
        out.set("class", std::string(place.schema->name));
        out.set("field", walked->fieldName);
        out.set("type", std::string(lab::typeName(place.field->type)));
        out.set("confidence", std::string(lab::confidenceName(place.field->confidence)));
        out.set("value", *value);
        printJson(out);
        return 0;
    }
    line("file       : {}", file::toUtf8(path));
    line("walk       : {}  {}", walked->path, walked->names);
    line("subject    : {}", walked->subject.empty() ? file::toUtf8(path.filename()) : walked->subject);
    line("field      : {} of {} ({}, {})", walked->fieldName, place.schema->name, lab::typeName(place.field->type),
         lab::confidenceName(place.field->confidence));
    line("meaning    : {}", place.field->meaning);
    line("value      : {}", valueLine(*value));
    return 0;
}

/// lab copy: a copy of an entity of a map or of a record of a pack, written
/// into a copy of the file.
int labCopy(const Args& args)
{
    Result<LabPlace> place = resolveLabPlace(args);
    if (!place) {
        return fail(place.error().message);
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Copy;
    request.locator = place->locator;
    request.position = args.get("position");
    request.newChunk = args.get("chunk");
    request.keepName = args.has("keep-name");
    if (args.has("id")) {
        Result<u32> id = idOption(args.get("id"));
        if (!id) {
            return fail(id.error().message);
        }
        request.newId = *id;
    }
    return runRecordRequest(*place, request, args);
}

/// lab add: a new entity from a template put into a group of a map, written
/// into a copy of the file.
int labAdd(const Args& args)
{
    Result<LabPlace> place = resolveAddPlace(args);
    if (!place) {
        return fail(place.error().message);
    }
    // the template by its global id, or by its name through the index
    std::string failure;
    const std::shared_ptr<map::TemplateIndex> index = templateIndexOf(place->gameRoot, failure);
    if (!index) {
        return fail(failure);
    }
    Result<u32> templateId = findTemplateId(*index, args.get("template"));
    if (!templateId) {
        return fail(templateId.error().message);
    }
    place->description = templateDescription(*index->find(*templateId));
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Add;
    request.locator =
        lab::EditLocator::ofGroup(args.has("group") ? args.get("group") : std::string(map::kBaseGroupName));
    request.templateId = *templateId;
    request.position = args.get("position");
    if (Status options = addOptions(args, request); !options) {
        return fail(options.error().message);
    }
    return runRecordRequest(*place, request, args);
}

/// lab remove: an entity of a map or a record of a pack taken out, written
/// into a copy of the file.
int labRemove(const Args& args)
{
    Result<LabPlace> place = resolveLabPlace(args);
    if (!place) {
        return fail(place.error().message);
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Remove;
    request.locator = place->locator;
    return runRecordRequest(*place, request, args);
}

} // namespace th::cli
