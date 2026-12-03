#include "edit_json.hpp"

#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/address.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/lab/picture_edit.hpp>
#include <th/lab/script_edit.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/references.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/text/localisation.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <span>

namespace th::lab {

namespace {

/// Bytes of the original the recipe keeps at each end as its check.
constexpr size_t kCheckBytes = 16;

ByteSpan headOf(ByteSpan bytes)
{
    return bytes.first(std::min(bytes.size(), kCheckBytes));
}

ByteSpan tailOf(ByteSpan bytes)
{
    return bytes.last(std::min(bytes.size(), kCheckBytes));
}

std::string fileNameOf(const std::filesystem::path& relative)
{
    return file::toUtf8(relative.filename());
}

/// The text of a string field of a record, when the field holds a counted
/// string; empty otherwise (field 60 of an entity is a vector on most classes).
std::string stringIn(ByteSpan file, const container::List& list, u32 id)
{
    const container::Entry* entry = list.find(id);
    if (entry == nullptr || entry->size() < 5) {
        return {};
    }
    try {
        const i32 length = container::readI32(file, *entry);
        if (length <= 0 || static_cast<u64>(length) + 4 != entry->size()) {
            return {};
        }
        return container::readLengthString(file, *entry);
    } catch (const ReadError&) {
        return {};
    }
}

/// How an edit of an entity is named: the name the scripts address it by, the
/// label of a logical entity, or its id.
std::string entitySubject(ByteSpan file, Span span, u32 id)
{
    if (const std::optional<container::Record> record = container::parseRecord(file, span)) {
        for (const u32 field : {u32{12}, u32{60}}) {
            if (std::string name = stringIn(file, record->list, field); !name.empty()) {
                return name;
            }
        }
    }
    return str::format("entity {}", id);
}

Result<Span> entitySpanIn(const EditableFile& file, u32 id)
{
    if (file.kind != container::FileKind::MapFile || file.tops.size() < 2) {
        return Error("an entity is addressed by its id in a map; this file is no map");
    }
    const std::vector<Span> spans = map::entitySpans(file.bytes(), file.tops[1], id);
    if (spans.empty()) {
        return Error(str::format("no entity of the map carries the id {}", id));
    }
    if (spans.size() > 1) {
        return Error(
            str::format("{} entities of the map carry the id {}, so the id names none of them", spans.size(), id));
    }
    return spans.front();
}

Result<container::AssetRecord> recordIn(const EditableFile& file, std::string_view chunk)
{
    if (file.kind != container::FileKind::ResourcePack || file.tops.empty()) {
        return Error("a record is addressed by its chunk in a pack; this file is no pack");
    }
    std::optional<container::AssetRecord> record = recordByChunk(file.bytes(), file.tops.front(), chunk);
    if (!record) {
        return Error(str::format("no record of the pack carries the chunk {}", chunk));
    }
    return std::move(*record);
}

/// The request resolved on the bytes of `file` and the field set: the result
/// holds the new bytes of the file in result.file. A field a record or an
/// entity lacks is put in at its place (insertField, setOnWalk for a walk).
Result<SessionEdit> setRequest(const EditableFile& file, const std::filesystem::path& relative,
                               const EditRequest& request)
{
    SessionEdit out;
    out.request = request;
    if (request.locator.kind == EditLocator::Kind::Walk) {
        Result<WalkEdit> done = setOnWalk(file, request.locator.path, request.value);
        if (!done) {
            return done.error();
        }
        const WalkField& walked = done->walked;
        // the record a walk entered, or the table that holds the field
        out.subject = walked.subject.empty() ? fileNameOf(relative) : walked.subject;
        out.request.field.clear();
        out.request.locator.path = walked.path;
        out.fieldName = walked.fieldName;
        out.className = std::string(walked.place.schema->name);
        out.result = std::move(done->edit);
        return out;
    }
    Result<RecordPlace> found = Error("no record");
    if (request.locator.kind == EditLocator::Kind::Record) {
        Result<container::AssetRecord> record = recordIn(file, request.locator.chunk);
        if (!record) {
            return record.error();
        }
        found = findRecord(file, record->span, Scope::Pack);
        out.subject = record->name.empty() ? record->chunk : record->name;
    } else if (request.locator.kind == EditLocator::Kind::Entity) {
        Result<Span> span = entitySpanIn(file, request.locator.entity);
        if (!span) {
            return span.error();
        }
        found = findRecord(file, *span, Scope::Map);
        out.subject = entitySubject(file.bytes(), *span, request.locator.entity);
    } else {
        return Error("a field is set on a record (record=<chunk>), an entity (entity=<id>) or the top list "
                     "(walk=<path>)");
    }
    if (!found) {
        return found.error();
    }
    Result<FieldLookup> lookup = lookupField(file, *found, request.field);
    if (!lookup) {
        return lookup.error();
    }
    Result<FieldEdit> edit = lookup->place ? setField(file, *lookup->place, request.value)
                                           : insertField(file, *found, *lookup, request.value);
    if (!edit) {
        return edit.error();
    }
    out.request.field = lookup->path;
    out.fieldName = std::string(lookup->field->name);
    out.className = std::string(lookup->schema->name);
    out.result = std::move(*edit);
    return out;
}

/// The locator of a request as the subject of an error: "entity 33554756",
/// "record [15]0\0".
std::string locatorText(const EditLocator& locator)
{
    switch (locator.kind) {
    case EditLocator::Kind::Record: return "record " + locator.chunk;
    case EditLocator::Kind::Entity: return str::format("entity {}", locator.entity);
    case EditLocator::Kind::Group: return "group " + locator.group;
    case EditLocator::Kind::Walk: break;
    }
    return "field " + locator.path;
}

Result<map::Map> parsedMap(const EditableFile& file)
{
    Result<map::Map> parsed = map::parseMap(file.bytes());
    if (!parsed) {
        return Error("the map does not parse: " + parsed.error().message);
    }
    return parsed;
}

/// What a record edit did, in the shape of a field edit: the sizes, the lists
/// laid out again, the values naming the record that came or went.
void takeRecordEdit(SessionEdit& out, RecordEdit& edit, std::string oldValue, std::string newValue)
{
    out.result.file = std::move(edit.file);
    out.result.oldSize = edit.oldSize;
    out.result.newSize = edit.newSize;
    out.result.lists = std::move(edit.lists);
    out.result.oldValue = std::move(oldValue);
    out.result.newValue = std::move(newValue);
}

/// The id of a copy of an entity: the one asked for, refused when a record of
/// the map carries it, or the next free one.
Result<u32> copyIdIn(const map::Map& parsed, u32 asked)
{
    if (asked == 0) {
        return map::nextFreeId(parsed);
    }
    if (map::carriesId(parsed, asked)) {
        return Error(str::format("a record of the map already carries the id {}", asked));
    }
    return asked;
}

/// A copy of an entity put at the end of the list of the original.
Result<SessionEdit> copyEntityRequest(const EditableFile& file, const EditRequest& request, SessionEdit out)
{
    Result<Span> span = entitySpanIn(file, request.locator.entity);
    if (!span) {
        return span.error();
    }
    Result<map::Map> parsed = parsedMap(file);
    if (!parsed) {
        return parsed.error();
    }
    Result<u32> id = copyIdIn(*parsed, request.newId);
    if (!id) {
        return id.error();
    }
    EntityCopy copy;
    copy.id = *id;
    copy.position = request.position;
    copy.keepName = request.keepName;
    Result<Bytes> bytes = entityCopyBytes(file, *span, copy);
    if (!bytes) {
        return bytes.error();
    }
    Result<RecordPlace> found = findRecord(file, *span, Scope::Map);
    if (!found) {
        return found.error();
    }
    Result<RecordEdit> inserted = insertRecordBeside(file, *found, *bytes);
    if (!inserted) {
        return inserted.error();
    }
    out.request.newId = *id;
    out.subject = entitySubject(file.bytes(), *span, request.locator.entity);
    out.className = std::string(found->classes.front()->name);
    takeRecordEdit(out, *inserted, str::format("entity {}", request.locator.entity), str::format("entity {}", *id));
    if (request.keepName) {
        out.result.warnings.push_back(str::format(
            "the copy keeps the script name {}, so the scripts that name the original address both", out.subject));
    }
    return out;
}

/// The chunk of a copy of a record: the one asked for, refused when the pack
/// holds it, or the next one beside the original.
Result<std::string> copyChunkIn(const EditableFile& file, const EditRequest& request)
{
    if (request.newChunk.empty()) {
        return nextChunkBeside(file, request.locator.chunk);
    }
    if (recordByChunk(file.bytes(), file.tops.front(), request.newChunk)) {
        return Error(str::format("the pack already holds a record with the chunk {}", request.newChunk));
    }
    return request.newChunk;
}

/// Whether a record of the pack carries `id` in field 22: the records of every
/// top level item but the five with a meaning of their own (no record of a
/// main list carries a field 22).
bool globalIdInUse(const EditableFile& file, u32 id)
{
    for (const container::Entry& item : file.tops.front().entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kRecords ||
            item.id == container::packItem::kEditorXml) {
            continue;
        }
        for (const container::AssetRecord& record : container::recordsInItem(file.bytes(), item)) {
            const container::Entry* globalId = record.record.list.find(22);
            if (globalId != nullptr && globalId->size() == 4 && container::readU32(file.bytes(), *globalId) == id) {
                return true;
            }
        }
    }
    return false;
}

/// The global id of field 22 of a copy of a record, set in `copy`; the
/// counter of item 19 when the copy takes the id the pack would hand out
/// next. Refused when the request names an id for a record without one, or
/// one a record of the pack carries.
Result<std::optional<NewGlobalId>> takeCopyGlobalId(const EditableFile& file, const container::AssetRecord& record,
                                                    const EditRequest& request, RecordCopy& copy)
{
    const container::Entry* globalId = record.record.list.find(22);
    if (globalId == nullptr || globalId->size() != 4) {
        if (request.newId != 0) {
            return Error(str::format("the record {} carries no global id in field 22 to set", request.locator.chunk));
        }
        return std::optional<NewGlobalId>();
    }
    if (request.newId != 0 && globalIdInUse(file, request.newId)) {
        return Error(str::format("a record of the pack already carries the global id {}", request.newId));
    }
    copy.hasGlobalId = true;
    Result<NewGlobalId> next = nextGlobalId(file);
    if (!next) {
        return next.error();
    }
    // the id the pack would hand out next, asked for or given by hand (a
    // replay gives the id the first run took), moves the counter; any other
    // id leaves it
    copy.globalId = request.newId != 0 ? request.newId : next->id;
    return copy.globalId == next->id ? std::optional<NewGlobalId>(*next) : std::optional<NewGlobalId>();
}

/// The pack counts the ids it hands out in item 19: the next one goes up in
/// the file `inserted` holds.
Status bumpGlobalIdCounter(const EditableFile& file, const NewGlobalId& counter, RecordEdit& inserted, SessionEdit& out)
{
    Result<EditableFile> bumped = openEditable(std::move(inserted.file), file.extension);
    if (!bumped) {
        return Error("the edited file does not open again: " + bumped.error().message);
    }
    Result<FieldPlace> place = placeInFile(*bumped, "19");
    if (!place) {
        return place.error();
    }
    Result<FieldEdit> set = setField(*bumped, *place, EditValue{std::to_string(counter.counter + 1)});
    if (!set) {
        return set.error();
    }
    inserted.file = std::move(set->file);
    inserted.newSize = inserted.file.size();
    out.result.recomputed.push_back(str::format("19 {} -> {}", counter.counter, counter.counter + 1));
    return Status::success();
}

/// A copy of a record of a pack put at the end of the list of the original.
Result<SessionEdit> copyRecordRequest(const EditableFile& file, const EditRequest& request, SessionEdit out)
{
    Result<container::AssetRecord> record = recordIn(file, request.locator.chunk);
    if (!record) {
        return record.error();
    }
    Result<std::string> chunk = copyChunkIn(file, request);
    if (!chunk) {
        return chunk.error();
    }
    RecordCopy copy;
    copy.chunk = *chunk;
    copy.name = request.newName;
    if (!std::all_of(copy.name.begin(), copy.name.end(), [](char c) { return c >= 0x20 && c < 0x7f; })) {
        return Error(str::format("{} is no name of a record: a name of the copy is plain ASCII text", copy.name));
    }
    Result<std::optional<NewGlobalId>> counter = takeCopyGlobalId(file, *record, request, copy);
    if (!counter) {
        return counter.error();
    }
    Result<Bytes> bytes = recordCopyBytes(file, record->span, copy);
    if (!bytes) {
        return bytes.error();
    }
    Result<RecordPlace> found = findRecord(file, record->span, Scope::Pack);
    if (!found) {
        return found.error();
    }
    Result<RecordEdit> inserted = insertRecordBeside(file, *found, *bytes);
    if (!inserted) {
        return inserted.error();
    }
    if (*counter && (*counter)->fromCounter) {
        if (Status status = bumpGlobalIdCounter(file, **counter, *inserted, out); !status) {
            return status.error();
        }
    }
    out.request.newChunk = *chunk;
    out.request.newId = copy.hasGlobalId ? copy.globalId : 0;
    out.subject = record->name.empty() ? record->chunk : record->name;
    out.className = std::string(found->classes.front()->name);
    takeRecordEdit(out, *inserted, record->chunk, *chunk);
    return out;
}

/// A copy of an entity of a map or of a record of a pack put at the end of the
/// list of the original, with the id and the chunk the rule gives when the
/// request names none.
Result<SessionEdit> copyRequest(const EditableFile& file, const EditRequest& request)
{
    SessionEdit out;
    out.request = request;
    out.request.field.clear();
    out.request.value = EditValue{};
    out.fieldName = "copy";
    if (request.locator.kind == EditLocator::Kind::Entity) {
        return copyEntityRequest(file, request, std::move(out));
    }
    if (request.locator.kind == EditLocator::Kind::Record) {
        return copyRecordRequest(file, request, std::move(out));
    }
    return Error("a copy is made of an entity of a map (entity=<id>) or of a record of a pack (record=<chunk>)");
}

std::string classBytesText(const std::array<u8, 4>& flag)
{
    return str::format("({},{},{},{})", static_cast<int>(flag[0]), static_cast<int>(flag[1]), static_cast<int>(flag[2]),
                       static_cast<int>(flag[3]));
}

/// The template an add names, through the lookup of the session; refused for
/// an id that records of two classes carry, since the record the index keeps
/// may not be the one the request means.
Result<TemplateFacts> addTemplate(const EditRequest& request, const TemplateLookup& templates)
{
    if (!templates) {
        return Error("the session has no template index to find the template by its global id");
    }
    if (request.templateId == 0 || request.templateId == 0xFFFFFFFFu) {
        return Error("add takes the global id of a template (template=<id>)");
    }
    std::optional<TemplateFacts> facts = templates(request.templateId);
    if (!facts) {
        return Error(
            str::format("no pack of the installation holds a template with the global id {}", request.templateId));
    }
    if (!facts->otherClasses.empty()) {
        std::string records = str::format("{} {} in {}", facts->name, classBytesText(facts->flag), facts->pack);
        for (const std::string& other : facts->otherClasses) {
            records += "; " + other;
        }
        return Error(str::format("records of two classes carry the global id {} ({}), so add builds no entity from "
                                 "it; an entity of that template is made by a copy of one that stands (copy "
                                 "entity=<id>)",
                                 request.templateId, records));
    }
    return std::move(*facts);
}

/// What the new entity of an add is made from: the class by the table, the
/// id asked for or the next free one, the position, rotation and seed of the
/// request, the light block of a point light template.
Result<NewEntity> newEntityOf(const EditRequest& request, const TemplateFacts& facts, const map::Map& parsed)
{
    const std::optional<std::array<u8, 4>> flag = entityClassOfTemplate(facts.flag);
    if (!flag) {
        return Error(str::format("no entity of the 37 maps of the game was placed from a template of class {}, so "
                                 "the class of the entity is not known",
                                 classBytesText(facts.flag)));
    }
    NewEntity entity;
    entity.templateId = request.templateId;
    entity.flag = *flag;
    entity.lightBlock = facts.lightBlock;
    entity.id = request.newId != 0 ? request.newId : map::nextFreeId(parsed);
    if (request.newId != 0 && map::carriesId(parsed, entity.id)) {
        return Error(str::format("a record of the map already carries the id {}", entity.id));
    }
    if (request.position.empty()) {
        return Error("add takes the position of the new entity (position=<x,y,z>)");
    }
    Result<Vec3> position = parsePosition(request.position);
    if (!position) {
        return position.error();
    }
    entity.position = *position;
    if (!request.rotation.empty()) {
        Result<Quat> rotation = parseRotation(request.rotation);
        if (!rotation) {
            return rotation.error();
        }
        entity.rotation = *rotation;
    }
    if (request.seed > 255) {
        return Error(str::format("the seed {} does not fit the byte of field 41 (0 to 255)", request.seed));
    }
    if (request.seed >= 0) {
        entity.seed = static_cast<u8>(request.seed);
    }
    return entity;
}

/// A new entity from a template put at the end of the entity list of a group
/// of the map, its record built by the rule of its class (entityRecordBytes)
/// with the id the rule gives when the request names none.
Result<SessionEdit> addRequest(const EditableFile& file, const EditRequest& request, const TemplateLookup& templates)
{
    if (request.locator.kind != EditLocator::Kind::Group) {
        return Error("a new entity goes into a group of a map (group=<name>)");
    }
    Result<TemplateFacts> facts = addTemplate(request, templates);
    if (!facts) {
        return facts.error();
    }
    Result<map::Map> parsed = parsedMap(file);
    if (!parsed) {
        return parsed.error();
    }
    Result<NewEntity> entity = newEntityOf(request, *facts, *parsed);
    if (!entity) {
        return entity.error();
    }
    Result<NewEntityRecord> record = entityRecordBytes(*entity);
    if (!record) {
        return record.error();
    }
    Result<GroupPlace> group = entityListOfGroup(file, request.locator.group);
    if (!group) {
        return group.error();
    }
    Result<RecordEdit> inserted = appendEntityToGroup(file, *group, record->bytes);
    if (!inserted) {
        return inserted.error();
    }
    SessionEdit out;
    out.request = request;
    out.request.field.clear();
    out.request.value = EditValue{};
    out.request.newId = entity->id;
    out.fieldName = "add";
    out.subject = facts->name.empty() ? str::format("template {}", facts->id) : facts->name;
    out.className = record->scope;
    out.fields = record->fields;
    for (const std::string& left : record->leftOut) {
        out.fields.push_back("left out: " + left);
    }
    takeRecordEdit(out, *inserted, "none", str::format("entity {}", entity->id));
    return out;
}

/// An entity of a map or a record of a pack taken out of its list; what
/// referred to an entity is reported and left as it was.
Result<SessionEdit> removeRequest(const EditableFile& file, const EditRequest& request)
{
    SessionEdit out;
    out.request = request;
    out.request.field.clear();
    out.request.value = EditValue{};
    out.fieldName = "removal";
    if (request.locator.kind == EditLocator::Kind::Entity) {
        Result<Span> span = entitySpanIn(file, request.locator.entity);
        if (!span) {
            return span.error();
        }
        Result<map::Map> parsed = parsedMap(file);
        if (!parsed) {
            return parsed.error();
        }
        for (const map::EntityReference& reference :
             map::referencesTo(*parsed, map::MapScriptIndex::build(*parsed), request.locator.entity)) {
            out.references.push_back(str::format("{}: {}", map::referenceKindName(reference.kind), reference.what));
        }
        Result<RecordPlace> found = findRecord(file, *span, Scope::Map);
        if (!found) {
            return found.error();
        }
        Result<RecordEdit> removed = removeRecord(file, *found);
        if (!removed) {
            return removed.error();
        }
        out.subject = entitySubject(file.bytes(), *span, request.locator.entity);
        out.className = std::string(found->classes.front()->name);
        takeRecordEdit(out, *removed, str::format("entity {}", request.locator.entity), "none");
        if (!out.references.empty()) {
            out.result.warnings.push_back(
                str::format("{} of the map {} to the entity by id or by name and {} doing so: {}",
                            out.references.size() == 1 ? "1 record" : str::format("{} records", out.references.size()),
                            out.references.size() == 1 ? "refers" : "refer",
                            out.references.size() == 1 ? "keeps" : "keep", out.references.front()));
        }
        return out;
    }
    if (request.locator.kind == EditLocator::Kind::Record) {
        Result<container::AssetRecord> record = recordIn(file, request.locator.chunk);
        if (!record) {
            return record.error();
        }
        Result<RecordPlace> found = findRecord(file, record->span, Scope::Pack);
        if (!found) {
            return found.error();
        }
        Result<RecordEdit> removed = removeRecord(file, *found);
        if (!removed) {
            return removed.error();
        }
        out.subject = record->name.empty() ? record->chunk : record->name;
        out.className = std::string(found->classes.front()->name);
        takeRecordEdit(out, *removed, record->chunk, "none");
        out.result.warnings.push_back("what refers to the record (entities of the maps by its global id, records by "
                                      "its chunk) is not searched and keeps doing so");
        return out;
    }
    return Error("a removal takes an entity of a map (entity=<id>) or a record of a pack (record=<chunk>)");
}

/// What a text request did to its cell, for the log: the table, the row and
/// the column, the change.
std::string cellLine(const text::StringChange& change, std::string_view where, text::Language language)
{
    return str::format("{}: row {} of the table as written, column {} ({}), {}", where, change.row + 1,
                       change.column + 1, text::languageColumn(language), text::cellChangeName(change.change));
}

/// One string of a table set: in a pack the block of the first item of
/// text::textItemsOf() whose table carries the key, rewritten and set as
/// field 12 of the block (setField(), which recomputes field 11); in a .8ld
/// file the one table, deciphered, rewritten and enciphered again with the
/// seed of the file.
Result<SessionEdit> textRequest(const EditableFile& file, const std::filesystem::path& relative,
                                const EditRequest& request)
{
    const std::optional<text::Language> language = text::languageFromName(request.language);
    if (!language) {
        return Error(str::format("{} is no language of the tables: english, french, german, spanish or italian",
                                 request.language));
    }
    Result<text::KeyParts> parts = text::splitKey(request.key);
    if (!parts) {
        return parts.error();
    }
    SessionEdit out;
    out.request = request;
    out.request.locator = EditLocator{};
    out.request.field.clear();
    out.request.language = str::toLower(text::languageName(*language));
    out.fieldName = "text";
    out.className = "stringTable";
    const auto take = [&](text::StringChange& change) {
        out.subject = change.key;
        out.result.oldValue = std::move(change.oldText);
        out.result.newValue = std::move(change.newText);
    };

    if (isEncryptedText(file)) {
        Result<u8> seed = text::seedOf8ld(file.bytes());
        Result<Bytes> plain = text::decrypt8ld(file.bytes());
        if (!seed || !plain) {
            return Error("the file does not decipher: " + (seed ? plain.error() : seed.error()).message);
        }
        const std::string_view xml = asText(*plain);
        if (!str::isUtf8(xml)) {
            return Error("the deciphered text is not UTF-8, so it cannot be written back as it was");
        }
        Result<text::StringChange> change = text::setString(xml, request.key, *language, request.value.text);
        if (!change) {
            return Error(str::format("{}: {}", fileNameOf(relative), change.error().message));
        }
        out.fields.push_back(cellLine(*change, str::format("{} ({})", parts->tag, fileNameOf(relative)), *language));
        out.result.file = text::encrypt8ld(asBytes(change->xml), *seed);
        out.result.oldSize = file.size();
        out.result.newSize = out.result.file.size();
        out.result.recomputed.push_back(
            str::format("the text enciphered again from the seed {} of the file", static_cast<int>(*seed)));
        take(*change);
        return out;
    }
    if (file.kind != container::FileKind::ResourcePack || file.tops.empty()) {
        return Error("a string is set in a pack or in a Language/*.8ld file");
    }
    std::string why;
    for (const u32 item : text::textItemsOf(fileNameOf(relative))) {
        const std::optional<text::StoredText> block = text::storedTextBlock(file.bytes(), file.tops.front(), item);
        if (!block) {
            continue;
        }
        // the pack stores the text with the NUL its size counts; the edit of
        // the field puts the NUL back
        std::string_view xml = asText(block->text);
        if (!xml.empty() && xml.back() == '\0') {
            xml.remove_suffix(1);
        }
        Result<text::StringTable> table = text::parseStringTable(xml);
        if (!table) {
            why += str::format("; item {} does not read as a table: {}", item, table.error().message);
            continue;
        }
        if (text::normalisedKey(table->tag) != text::normalisedKey(parts->tag)) {
            why += str::format("; item {} carries {}", item, table->tag);
            continue;
        }
        if (table->find(parts->scene, parts->id) == nullptr) {
            why +=
                str::format("; item {} carries {} without the row {} / {}", item, table->tag, parts->scene, parts->id);
            continue;
        }
        Result<text::StringChange> change = text::setString(xml, request.key, *language, request.value.text);
        if (!change) {
            return Error(str::format("item {} of {}: {}", item, fileNameOf(relative), change.error().message));
        }
        Result<FieldPlace> place = placeInFile(file, str::format("{}/12", item));
        if (!place) {
            return place.error();
        }
        Result<FieldEdit> edit = setField(file, *place, EditValue{change->xml, false});
        if (!edit) {
            return edit.error();
        }
        out.result = std::move(*edit);
        out.fields.push_back(cellLine(*change, str::format("item {} ({})", item, table->tag), *language));
        take(*change);
        return out;
    }
    return Error(str::format("no table of {} carries the key {}{}", fileNameOf(relative), request.key,
                             why.empty() ? std::string("; the pack holds no string table") : why));
}

/// The source of a script compiled and written into its block (writeScript()).
Result<SessionEdit> scriptRequest(const EditableFile& file, const EditRequest& request)
{
    Result<ScriptWrite> written = writeScript(file, request.script, request.value.text);
    if (!written) {
        return written.error();
    }
    SessionEdit out;
    out.request = request;
    out.request.locator = EditLocator{};
    out.request.field.clear();
    out.fieldName = "script";
    out.className = scriptPlaceName(written->script.place);
    // a chunk named by a walk is called by its name: "item 36", "CS1 / Script"
    out.subject = namedByWalk(written->script.place) ? written->script.name : request.script;
    out.result.oldSize = file.size();
    out.result.newSize = written->file.size();
    // the block of a map chunk is the item itself
    const std::string block =
        written->script.block.empty() ? std::to_string(written->script.item) : written->script.block;
    if (written->script.place == ScriptPlace::EntityCondition) {
        // the lines are the value: a condition keeps no size and no byte code
        out.result.oldValue = str::format("{} lines of source", written->oldLines.value_or(0));
        out.result.newValue = str::format("{} lines of source", written->newLines.value_or(0));
    } else {
        out.result.oldValue = str::format("{} bytes of byte code", written->oldCode);
        out.result.newValue = str::format("{} bytes of byte code", written->newCode);
        out.result.recomputed.push_back(str::format("{}/22 {} -> {}", block, written->oldCode, written->newCode));
        if (written->oldLines && written->newLines) {
            out.result.recomputed.push_back(
                str::format("{}/21 {} -> {} lines", block, *written->oldLines, *written->newLines));
        }
    }
    out.result.lists = std::move(written->lists);
    out.result.file = std::move(written->file);
    return out;
}

/// The pictures of the request decoded, in their order.
Result<std::vector<image::Image>> decodedPictures(const EditRequest& request)
{
    std::vector<image::Image> out;
    for (const TexturePicture* picture : request.pictures()) {
        Result<image::Image> image = pictureImage(*picture);
        if (!image) {
            return image.error();
        }
        out.push_back(std::move(*image));
    }
    if (out.empty()) {
        return Error(str::format("the picture edit of {} names no picture", request.locator.chunk));
    }
    return out;
}

/// "brick.png", or "6 pictures" for the faces of a cube map.
std::string sourceText(const EditRequest& request)
{
    return request.faces.empty() && request.picture ? request.picture->text()
                                                    : str::format("{} pictures", request.faces.size());
}

SessionEdit pictureEdit(const EditableFile& file, const EditRequest& request, std::string subject,
                        const char* className)
{
    SessionEdit out;
    out.request = request;
    out.request.field.clear();
    out.fieldName = "picture";
    out.className = className;
    out.subject = std::move(subject);
    out.result.oldSize = file.size();
    return out;
}

/// The uses of the texture in the pack, read when a form asks for something or
/// the picture looks like a normal map of the blue kind.
std::set<TextureUse> usesIn(const EditableFile& file, std::string_view chunk)
{
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(file.bytes().begin(), file.bytes().end()));
    return pack ? textureUses(*pack, chunk) : std::set<TextureUse>{};
}

/// The warning of a picture that looks like a normal map of the blue kind
/// going into a texture the pack reads as a normal map, unless it is turned.
/// The format named is the one the levels are written in, the format the form
/// asked or else the one of the target.
std::optional<std::string> blueNormalWarning(const EditableFile& file, const TexturePlan& plan,
                                             const image::Image& picture, const EditRequest& request)
{
    if (request.form.turnNormal) {
        return std::nullopt;
    }
    Result<image::Rgba8Picture> top = image::topPicture(picture);
    const std::string& chunk = plan.target.chunk;
    if (!top || !image::looksLikeBlueNormalMap(*top) || !usesIn(file, chunk).contains(TextureUse::Normal)) {
        return std::nullopt;
    }
    return str::format("{} looks like a normal map of the blue kind (x in red, y in green, z in blue) and the "
                       "materials of the pack read {} as a normal map, which keeps x in the alpha and y in the "
                       "green: normal=turn (thcli texture --turn-normal) turns it into that layout{}",
                       sourceText(request), chunk,
                       holdsAlpha(plan.format) ? std::string()
                                               : str::format(", with a format that holds an alpha ({} holds "
                                                             "none): format=dxt5",
                                                             image::pixelFormatName(plan.format)));
}

/// A texture (61,0,65,0): its levels made from the picture in the shape the
/// form asks (planTextureForm()), written over the stored ones when the shape
/// is kept, else as a level list of its own.
Result<SessionEdit> textureFormRequest(const EditableFile& file, const EditRequest& request,
                                       const image::Image& picture)
{
    Result<TextureTarget> target = textureTarget(file, request.locator.chunk);
    if (!target) {
        return target.error();
    }
    const std::set<TextureUse> uses = request.form.reshapes() ? usesIn(file, target->chunk) : std::set<TextureUse>{};
    Result<TexturePlan> plan = planTextureForm(*target, picture, request.form, uses);
    if (!plan) {
        return Error(
            str::format("{} does not go into {}: {}", sourceText(request), target->chunk, plan.error().message));
    }
    SessionEdit out = pictureEdit(file, request, target->name.empty() ? target->chunk : target->name, "texture");
    if (plan->relaid) {
        Result<container::EntryReplacement> written = writeTextureLevels(file, *plan);
        if (!written) {
            return written.error();
        }
        out.result.file = std::move(written->bytes);
        out.result.lists = std::move(written->lists);
    } else {
        out.result.file = Bytes(file.bytes().begin(), file.bytes().end());
        writeTexturePlan(out.result.file, *plan);
    }
    out.result.newSize = out.result.file.size();
    out.result.oldValue = targetText(*target);
    out.result.newValue = planText(*plan, *request.pictures().front());
    if (std::optional<std::string> warning = blueNormalWarning(file, *plan, picture, request)) {
        out.result.warnings.push_back(std::move(*warning));
    }
    return out;
}

/// A cube map: six faces kept in its size and format (planCube()).
Result<SessionEdit> cubeRequest(const EditableFile& file, const EditRequest& request,
                                const std::vector<image::Image>& faces)
{
    Result<CubeTarget> target = cubeTarget(file, request.locator.chunk);
    Result<CubePlan> plan = target ? planCube(*target, faces) : Result<CubePlan>(target.error());
    if (!plan) {
        return Error(str::format("{} does not go into {}: {}", sourceText(request), request.locator.chunk,
                                 plan.error().message));
    }
    SessionEdit out = pictureEdit(file, request, target->name.empty() ? target->chunk : target->name, "cubeMap");
    out.result.file = Bytes(file.bytes().begin(), file.bytes().end());
    writeCubePlan(out.result.file, *plan);
    out.result.newSize = out.result.file.size();
    out.result.oldValue = str::format("{}x{} {}, six faces of {} levels", target->width, target->height,
                                      image::pixelFormatName(target->format), target->levelsPerFace);
    out.result.newValue = cubePlanText(*plan, sourceText(request));
    return out;
}

/// An interface picture: kept in its size and format (planInterfacePicture()).
Result<SessionEdit> interfaceRequest(const EditableFile& file, const EditRequest& request, const image::Image& picture)
{
    Result<InterfaceTarget> target = interfaceTarget(file, request.locator.chunk);
    Result<InterfacePlan> plan =
        target ? planInterfacePicture(*target, picture) : Result<InterfacePlan>(target.error());
    if (!plan) {
        return Error(str::format("{} does not go into {}: {}", sourceText(request), request.locator.chunk,
                                 plan.error().message));
    }
    SessionEdit out =
        pictureEdit(file, request, target->name.empty() ? target->chunk : target->name, "interfacePicture");
    out.result.file = Bytes(file.bytes().begin(), file.bytes().end());
    writeInterfacePlan(out.result.file, *plan);
    out.result.newSize = out.result.file.size();
    out.result.oldValue = interfaceText(*target);
    out.result.newValue = interfacePlanText(*plan, sourceText(request));
    return out;
}

/// The picture of the request given to the record of its locator, by the
/// class of the record: a texture, a cube map or an interface picture.
Result<SessionEdit> textureRequest(const EditableFile& file, const EditRequest& request)
{
    if (request.locator.kind != EditLocator::Kind::Record) {
        return Error("a texture edit names its texture by its chunk: texture=<chunk>");
    }
    Result<container::AssetRecord> record = recordIn(file, request.locator.chunk);
    if (!record) {
        return record.error();
    }
    Result<std::vector<image::Image>> pictures = decodedPictures(request);
    if (!pictures) {
        return Error(str::format("{} does not go into {}: {}", sourceText(request), request.locator.chunk,
                                 pictures.error().message));
    }
    const std::array<u8, 4>& flag = record->record.flag;
    if (flag != image::recordClass::kTexture && image::recordClass::isPicture(flag) && !request.form.plain()) {
        return Error(str::format("{} is a {}: it keeps its size and its format, which a form of a texture does not "
                                 "change",
                                 request.locator.chunk,
                                 flag == image::recordClass::kReflectionMap ? "cube map" : "interface picture"));
    }
    if (flag == image::recordClass::kReflectionMap) {
        return cubeRequest(file, request, *pictures);
    }
    if (pictures->size() != 1) {
        return Error(
            str::format("{} is no cube map: it takes one picture, not {}", request.locator.chunk, pictures->size()));
    }
    if (flag != image::recordClass::kTexture && image::recordClass::isPicture(flag)) {
        return interfaceRequest(file, request, pictures->front());
    }
    return textureFormRequest(file, request, pictures->front());
}

/// The slot of a material set to a texture by its chunk and its name
/// (setMaterialSlot()).
Result<SessionEdit> slotRequest(const EditableFile& file, const EditRequest& request)
{
    if (request.locator.kind != EditLocator::Kind::Record) {
        return Error("a slot names its material by its chunk: slot=<material chunk>");
    }
    Result<container::AssetRecord> material = recordIn(file, request.locator.chunk);
    Result<MaterialSlot> slot =
        material ? slotOfWord(material->record.flag[0], request.field) : Result<MaterialSlot>(material.error());
    Result<FieldEdit> edit = slot ? setMaterialSlot(file, request.locator.chunk, slot->field, request.slotTexture)
                                  : Result<FieldEdit>(slot.error());
    if (!edit) {
        return edit.error();
    }
    SessionEdit out;
    out.request = request;
    out.request.field = std::to_string(slot->field);
    out.fieldName = slot->role;
    out.className = "material";
    out.subject = material->name.empty() ? material->chunk : material->name;
    out.result = std::move(*edit);
    return out;
}

/// The request applied to the bytes of `file`, whatever its kind.
Result<SessionEdit> applyRequest(const EditableFile& file, const std::filesystem::path& relative,
                                 const EditRequest& request, const TemplateLookup& templates)
{
    if (isEncryptedText(file) && request.kind != EditRequest::Kind::Text) {
        return Error("a .8ld file holds one string table behind a cipher and no list: it takes text requests only");
    }
    switch (request.kind) {
    case EditRequest::Kind::Set: return setRequest(file, relative, request);
    case EditRequest::Kind::Copy: return copyRequest(file, request);
    case EditRequest::Kind::Remove: return removeRequest(file, request);
    case EditRequest::Kind::Add: return addRequest(file, request, templates);
    case EditRequest::Kind::Text: return textRequest(file, relative, request);
    case EditRequest::Kind::Script: return scriptRequest(file, request);
    case EditRequest::Kind::Texture: return textureRequest(file, request);
    case EditRequest::Kind::Slot: return slotRequest(file, request);
    }
    return Error("the request is of no known kind");
}

/// The file the bytes of a request's result make, the bytes moved out of it.
Result<EditableFile> reopened(SessionEdit& edit, std::string_view extension)
{
    auto bytes = std::make_shared<const Bytes>(std::move(edit.result.file));
    edit.result.file = Bytes();
    Result<EditableFile> file = openEditable(std::move(bytes), extension);
    if (!file) {
        return Error("the edited file does not open again: " + file.error().message);
    }
    return file;
}

/// An edit and the file it left.
struct Applied
{
    SessionEdit edit;
    EditableFile file;
};

/// One request applied to `file`.
Result<Applied> applyOne(const EditableFile& file, const std::filesystem::path& relative, const EditRequest& request,
                         const TemplateLookup& templates)
{
    Result<SessionEdit> edit = applyRequest(file, relative, request, templates);
    if (!edit) {
        return edit.error();
    }
    Result<EditableFile> next = reopened(*edit, file.extension);
    if (!next) {
        return next.error();
    }
    return Applied{std::move(*edit), std::move(*next)};
}

/// The requests of a batch applied to `file` one after another, each on the
/// bytes the one before it left; the first that is refused refuses the batch.
Result<Applied> applyParts(const EditableFile& file, const std::filesystem::path& relative, const std::string& label,
                           std::span<const EditRequest> requests, const TemplateLookup& templates)
{
    if (requests.empty()) {
        return Error("a batch holds at least one request");
    }
    Applied out;
    out.edit.batch = label.empty() ? str::format("{} edits", requests.size()) : label;
    out.edit.fieldName = "batch";
    out.edit.subject = out.edit.batch;
    out.edit.result.oldSize = file.size();
    for (size_t i = 0; i < requests.size(); ++i) {
        Result<Applied> part = applyOne(i == 0 ? file : out.file, relative, requests[i], templates);
        if (!part) {
            return Error(str::format("part {} of {} ({} {}) is refused: {}", i + 1, out.edit.batch,
                                     requests[i].locator.text(), requests[i].field, part.error().message));
        }
        out.file = std::move(part->file);
        FieldEdit& result = out.edit.result;
        const FieldEdit& one = part->edit.result;
        result.lists.insert(result.lists.end(), one.lists.begin(), one.lists.end());
        result.recomputed.insert(result.recomputed.end(), one.recomputed.begin(), one.recomputed.end());
        result.warnings.insert(result.warnings.end(), one.warnings.begin(), one.warnings.end());
        out.edit.references.insert(out.edit.references.end(), part->edit.references.begin(),
                                   part->edit.references.end());
        out.edit.parts.push_back(std::move(part->edit));
    }
    out.edit.result.newSize = out.file.size();
    out.edit.result.oldValue = out.edit.parts.front().result.oldValue;
    out.edit.result.newValue = out.edit.parts.back().result.newValue;
    return out;
}

/// A logged edit applied again: its request, or the requests of its parts.
Result<Applied> applyAgain(const EditableFile& file, const std::filesystem::path& relative, const SessionEdit& edit,
                           const TemplateLookup& templates)
{
    if (!edit.isBatch()) {
        return applyOne(file, relative, edit.request, templates);
    }
    std::vector<EditRequest> requests;
    requests.reserve(edit.parts.size());
    for (const SessionEdit& part : edit.parts) {
        requests.push_back(part.request);
    }
    return applyParts(file, relative, edit.batch, requests, templates);
}

} // namespace

std::vector<const TexturePicture*> EditRequest::pictures() const
{
    std::vector<const TexturePicture*> out;
    for (const std::shared_ptr<const TexturePicture>& face : faces) {
        if (face) {
            out.push_back(face.get());
        }
    }
    if (out.empty() && picture) {
        out.push_back(picture.get());
    }
    return out;
}

Status loadSlotTexture(EditRequest& request, const std::filesystem::path& gameRoot)
{
    SlotTexture& texture = request.slotTexture;
    // a texture of a pack that is no system pack is refused by the request itself
    if (request.kind != EditRequest::Kind::Slot || texture.pack.empty() || !isSystemPack(texture.pack)) {
        return Status::success();
    }
    Result<std::filesystem::path> relative = gameRelativePath(texture.pack);
    Result<container::Pack> pack =
        relative ? container::Pack::open(gameRoot / *relative) : Result<container::Pack>(relative.error());
    if (!pack) {
        return Error(str::format("the pack {} does not open: {}", texture.pack, pack.error().message));
    }
    const container::AssetRecord* record = pack->findRecord(texture.chunk);
    if (record == nullptr) {
        return Error(str::format("no record of {} carries the chunk {}", texture.pack, texture.chunk));
    }
    texture.name = texture.name.empty() ? record->name : texture.name;
    texture.flag = record->record.flag;
    return Status::success();
}

std::string SessionEdit::label() const
{
    if (isBatch()) {
        return batch;
    }
    if (request.kind == EditRequest::Kind::Add) {
        return str::format("{} added", subject);
    }
    if (request.kind == EditRequest::Kind::Text) {
        return str::format("text {} {}", subject.empty() ? request.key : subject, request.language);
    }
    if (request.kind == EditRequest::Kind::Script) {
        return str::format("script {}", subject.empty() ? request.script : subject);
    }
    if (request.kind == EditRequest::Kind::Texture) {
        return str::format("picture of {}", subject.empty() ? request.locator.chunk : subject);
    }
    if (request.kind == EditRequest::Kind::Slot) {
        return str::format("{} of {}", fieldName.empty() ? "slot " + request.field : fieldName,
                           subject.empty() ? request.locator.chunk : subject);
    }
    const std::string field = !fieldName.empty()                                ? fieldName
                              : request.locator.kind == EditLocator::Kind::Walk ? request.locator.path
                                                                                : request.field;
    return str::format("{} of {}", field, subject);
}

Result<EditSession> EditSession::open(Bytes original, std::filesystem::path relative)
{
    return open(std::make_shared<const Bytes>(std::move(original)), std::move(relative));
}

Result<EditSession> EditSession::open(std::shared_ptr<const Bytes> original, std::filesystem::path relative)
{
    if (relative.empty()) {
        return Error("an edit session needs the path of its file under the game root");
    }
    Result<EditableFile> file = openEditable(original, file::extension(relative));
    if (!file) {
        return file.error();
    }
    EditSession session;
    session.m_relative = std::move(relative);
    session.m_original = std::move(original);
    session.m_file = std::move(*file);
    return session;
}

void EditSession::commit(SessionEdit edit, EditableFile file)
{
    m_file = std::move(file);
    // the state last written out lay among the undone edits, which go now
    if (m_savedAt != kNeverSaved && m_savedAt > m_edits.size()) {
        m_savedAt = kNeverSaved;
    }
    m_undone.clear();
    m_edits.push_back(std::move(edit));
}

Result<SessionEdit> EditSession::apply(const EditRequest& request)
{
    Result<Applied> applied = applyOne(m_file, m_relative, request, m_templates);
    if (!applied) {
        return applied.error();
    }
    SessionEdit edit = applied->edit;
    commit(std::move(applied->edit), std::move(applied->file));
    return edit;
}

Result<SessionEdit> EditSession::applyBatch(const std::string& label, const std::vector<EditRequest>& requests)
{
    Result<Applied> applied = applyParts(m_file, m_relative, label, requests, m_templates);
    if (!applied) {
        return applied.error();
    }
    SessionEdit edit = applied->edit;
    commit(std::move(applied->edit), std::move(applied->file));
    return edit;
}

Result<SessionEdit> EditSession::undo()
{
    if (m_edits.empty()) {
        return Error("the session holds no edit to undo");
    }
    Result<EditableFile> file = openEditable(m_original, m_file.extension);
    if (!file) {
        return file.error();
    }
    // the original, then every edit but the last once more (a batch with all
    // its parts), each resolved on the bytes the one before it left, as it
    // was the first time
    for (size_t i = 0; i + 1 < m_edits.size(); ++i) {
        Result<Applied> again = applyAgain(*file, m_relative, m_edits[i], m_templates);
        if (!again) {
            return Error(
                str::format("edit {} ({}) does not apply again: {}", i + 1, m_edits[i].label(), again.error().message));
        }
        file = std::move(again->file);
    }
    m_file = std::move(*file);
    SessionEdit taken = std::move(m_edits.back());
    m_edits.pop_back();
    m_undone.push_back(taken);
    return taken;
}

Result<SessionEdit> EditSession::redo()
{
    if (m_undone.empty()) {
        return Error("the session holds no undone edit to redo");
    }
    Result<Applied> again = applyAgain(m_file, m_relative, m_undone.back(), m_templates);
    if (!again) {
        return again.error();
    }
    m_file = std::move(again->file);
    m_undone.pop_back();
    m_edits.push_back(again->edit);
    return std::move(again->edit);
}

Result<container::AssetRecord> EditSession::record(std::string_view chunk) const
{
    return recordIn(m_file, chunk);
}

Result<Span> EditSession::entity(u32 id) const
{
    return entitySpanIn(m_file, id);
}

namespace {

/// The file pictures of a request: its picture or its six faces.
std::vector<const TexturePicture*> filePicturesOf(const EditRequest& request)
{
    std::vector<const TexturePicture*> out;
    if (request.kind != EditRequest::Kind::Texture) {
        return out;
    }
    for (const TexturePicture* picture : request.pictures()) {
        if (picture->origin == TexturePicture::Origin::File && picture->bytes) {
            out.push_back(picture);
        }
    }
    return out;
}

/// "brick (2).png" for the second picture of the name "brick.png".
std::string numbered(const std::string& name, size_t number)
{
    const size_t dot = name.rfind('.');
    const size_t slash = name.rfind('/');
    const bool extension = dot != std::string::npos && (slash == std::string::npos || dot > slash);
    return extension ? str::format("{} ({}){}", name.substr(0, dot), number, name.substr(dot))
                     : str::format("{} ({})", name, number);
}

/// The picture files of the session and the path each one takes.
struct PictureFiles
{
    std::vector<RecipePicture> files;
    std::map<const TexturePicture*, std::string> names;
};

void namePicture(const TexturePicture& picture, const std::string& folder, PictureFiles& out)
{
    if (out.names.contains(&picture)) {
        return;
    }
    // a picture of a replayed recipe keeps the path it was saved under
    const std::string first = str::startsWith(picture.path, folder) ? picture.path : folder + picture.text();
    std::string name = first;
    for (size_t number = 2;; ++number) {
        const auto same = std::find_if(out.files.begin(), out.files.end(),
                                       [&](const RecipePicture& taken) { return taken.path == name; });
        if (same == out.files.end()) {
            out.files.push_back(RecipePicture{name, picture.bytes});
            break;
        }
        if (*same->bytes == *picture.bytes) {
            break;
        }
        name = numbered(first, number);
    }
    out.names.emplace(&picture, name);
}

PictureFiles pictureFilesOf(const EditSession& session)
{
    PictureFiles out;
    std::string folder = file::toUtf8(session.relativePath()) + ".pictures/";
    std::replace(folder.begin(), folder.end(), '\\', '/');
    for (const SessionEdit& edit : session.edits()) {
        for (const SessionEdit& part : edit.isBatch() ? edit.parts : std::vector<SessionEdit>{edit}) {
            for (const TexturePicture* picture : filePicturesOf(part.request)) {
                namePicture(*picture, folder, out);
            }
        }
    }
    return out;
}

} // namespace

namespace {

/// The record of the locator in `file` is a picture or a material: what a
/// picture edit or a slot names.
bool namesPictureOrMaterial(const EditRequest& request, const EditableFile& file)
{
    if (request.locator.kind != EditLocator::Kind::Record) {
        return false;
    }
    Result<container::AssetRecord> record = recordIn(file, request.locator.chunk);
    if (!record) {
        return false;
    }
    const std::array<u8, 4>& flag = record->record.flag;
    return image::recordClass::isPicture(flag) || (flag[1] == 6 && flag[2] == 65 && flag[3] == 0);
}

/// A picture given to a record, a slot of a material pointed at a texture, or
/// a copy of a picture record or a material: what the pictures of a session
/// are made of. A copy is judged on the bytes it meets, which hold the records
/// the edits before it added.
bool isPictureEdit(const EditRequest& request, const EditableFile& file)
{
    if (request.kind == EditRequest::Kind::Texture || request.kind == EditRequest::Kind::Slot) {
        return true;
    }
    return request.kind == EditRequest::Kind::Copy && namesPictureOrMaterial(request, file);
}

/// The chunk a set of the chunk or the name of a record leaves the record
/// with; empty for any other request.
std::string renamedChunk(const EditRequest& request)
{
    if (request.kind != EditRequest::Kind::Set || request.locator.kind != EditLocator::Kind::Record) {
        return {};
    }
    if (request.field == "20" || request.field == "chunk") {
        return request.value.text;
    }
    return request.field == "21" || request.field == "name" ? request.locator.chunk : std::string();
}

/// The renames that go along with the pictures: a set of the chunk or the
/// name of a record whose chunk a picture edit behind it names (a picture
/// given to it, a slot of it or pointed at it, a copy of it), or a rename
/// behind it that goes along, so a chain of renames reaches the picture.
std::vector<bool> renamesAlong(const std::vector<const EditRequest*>& requests)
{
    std::vector<bool> along(requests.size(), false);
    std::set<std::string> named;
    for (size_t i = requests.size(); i-- > 0;) {
        const EditRequest& request = *requests[i];
        const bool picture = request.kind == EditRequest::Kind::Texture || request.kind == EditRequest::Kind::Slot ||
                             request.kind == EditRequest::Kind::Copy;
        if (picture) {
            named.insert(request.locator.chunk);
            named.insert(request.slotTexture.chunk);
        }
        const std::string renamed = renamedChunk(request);
        if (!renamed.empty() && named.contains(renamed)) {
            along[i] = true;
            named.insert(request.locator.chunk);
        }
    }
    return along;
}

/// The requests of the session in their order, the parts of a batch taken
/// one by one.
std::vector<const EditRequest*> requestsOf(const EditSession& session)
{
    std::vector<const EditRequest*> out;
    for (const SessionEdit& edit : session.edits()) {
        if (!edit.isBatch()) {
            out.push_back(&edit.request);
        }
        for (const SessionEdit& part : edit.parts) {
            out.push_back(&part.request);
        }
    }
    return out;
}

} // namespace

namespace {

/// Tells of a picture edit of the session met in the replay; false stops it.
using PictureVisit = std::function<bool(const EditRequest& request)>;

/// The picture edits of the session applied again on its original bytes, each
/// judged on the bytes the ones before it left; a set of the chunk or the name
/// of a picture or a material goes along when a picture edit behind it names
/// that record (renamesAlong()). `visit` hears of each picture edit before it
/// is applied.
Result<EditableFile> replayPictures(const EditSession& session, const PictureVisit& visit)
{
    const ByteSpan original = session.original();
    Result<EditableFile> file =
        openEditable(std::make_shared<const Bytes>(original.begin(), original.end()), session.file().extension);
    if (!file) {
        return file.error();
    }
    const std::vector<const EditRequest*> requests = requestsOf(session);
    const std::vector<bool> along = renamesAlong(requests);
    for (size_t i = 0; i < requests.size(); ++i) {
        const EditRequest* request = requests[i];
        const bool goes = along[i] && namesPictureOrMaterial(*request, *file);
        if (!goes && !isPictureEdit(*request, *file)) {
            continue;
        }
        if (!goes && !visit(*request)) {
            break;
        }
        Result<Applied> applied = applyOne(*file, session.relativePath(), *request, session.templateLookup());
        if (!applied) {
            return Error(str::format("the picture edit of {} does not apply again: {}", request->locator.chunk,
                                     applied.error().message));
        }
        file = std::move(applied->file);
    }
    return file;
}

} // namespace

bool holdsTextureEdits(const EditSession& session)
{
    // a texture or a slot edit is one on any bytes; a copy is judged on the
    // bytes it met, as sessionPictures() judges it
    const std::vector<const EditRequest*> requests = requestsOf(session);
    const bool direct = std::any_of(requests.begin(), requests.end(), [](const EditRequest* request) {
        return request->kind == EditRequest::Kind::Texture || request->kind == EditRequest::Kind::Slot;
    });
    const bool copies = std::any_of(requests.begin(), requests.end(), [](const EditRequest* request) {
        return request->kind == EditRequest::Kind::Copy;
    });
    if (direct || !copies) {
        return direct;
    }
    bool met = false;
    const Result<EditableFile> replayed = replayPictures(session, [&met](const EditRequest&) {
        met = true;
        return false;
    });
    return replayed && met;
}

Result<Bytes> sessionPictures(const EditSession& session)
{
    Result<EditableFile> file = replayPictures(session, [](const EditRequest&) { return true; });
    if (!file) {
        return file.error();
    }
    return Bytes(file->bytes().begin(), file->bytes().end());
}

std::vector<RecipePicture> recipePictures(const EditSession& session)
{
    return pictureFilesOf(session).files;
}

namespace {

/// The texts of the request are UTF-8: typed text comes from the command line
/// or a field of the window, both UTF-8, and anything else would not survive
/// the JSON text of a recipe.
bool requestIsUtf8(const EditRequest& request)
{
    const std::vector<const TexturePicture*> pictures = request.pictures();
    const bool picturesUtf8 = std::all_of(pictures.begin(), pictures.end(), [](const TexturePicture* picture) {
        return str::isUtf8(picture->path) && str::isUtf8(picture->pack) && str::isUtf8(picture->chunk);
    });
    const SlotTexture& slot = request.slotTexture;
    return picturesUtf8 && (request.value.fromFile || str::isUtf8(request.value.text)) &&
           str::isUtf8(request.position) && str::isUtf8(request.newChunk) && str::isUtf8(request.locator.group) &&
           str::isUtf8(request.rotation) && str::isUtf8(request.key) && str::isUtf8(request.script) &&
           str::isUtf8(request.newName) && str::isUtf8(slot.chunk) && str::isUtf8(slot.name) && str::isUtf8(slot.pack);
}

} // namespace

Result<json::Value> recipeOf(const EditSession& session)
{
    const ByteSpan original = session.original();
    json::Value recipe = json::Value::object();
    recipe.set("version", kRecipeVersion);
    recipe.set("file", file::toUtf8(session.relativePath()));
    recipe.set("size", static_cast<unsigned long long>(original.size()));
    recipe.set("head", edit_json::hexOf(headOf(original)));
    recipe.set("tail", edit_json::hexOf(tailOf(original)));
    const PictureFiles pictures = pictureFilesOf(session);
    const edit_json::PictureNamer names = [&pictures](const TexturePicture& picture) {
        const auto found = pictures.names.find(&picture);
        return found != pictures.names.end() ? found->second : picture.path;
    };
    json::Value edits = json::Value::array();
    for (const SessionEdit& edit : session.edits()) {
        if (!str::isUtf8(edit.batch)) {
            return Error("the name of a batch is not UTF-8 text");
        }
        for (const SessionEdit& part : edit.isBatch() ? edit.parts : std::vector<SessionEdit>{edit}) {
            if (!requestIsUtf8(part.request)) {
                return Error(str::format("the value of {} is not UTF-8 text", part.label()));
            }
        }
        edits.push(edit_json::editJson(edit, names));
    }
    recipe.set("edits", std::move(edits));
    return recipe;
}

json::Value recipeEditJson(const SessionEdit& edit)
{
    return edit_json::editJson(edit);
}

std::filesystem::path recipePathOf(const std::filesystem::path& file)
{
    std::filesystem::path out = file;
    out += ".recipe.json";
    return out;
}

namespace {

/// A path relative to `folder` ("the game root", "the mod folder") that stays
/// below it: no root, no "..", a file at its end.
Result<std::filesystem::path> pathBelow(std::string_view text, std::string_view folder)
{
    // the path type refuses bytes that are no UTF-8 by throwing
    if (!str::isUtf8(text)) {
        return Error("the path of the file is not UTF-8 text");
    }
    const std::filesystem::path path = file::fromUtf8(text);
    if (text.empty() || path.has_root_name() || path.has_root_directory()) {
        return Error(str::format("{} is not a path relative to {}", text, folder));
    }
    for (const std::filesystem::path& part : path) {
        if (part == "..") {
            return Error(str::format("{} climbs out of {}", text, folder));
        }
    }
    if (!path.has_filename()) {
        return Error(str::format("{} names no file", text));
    }
    return path.lexically_normal();
}

} // namespace

Result<std::filesystem::path> gameRelativePath(std::string_view text)
{
    return pathBelow(text, "the game root");
}

Result<SavedMod> saveAsMod(const EditSession& session, const std::filesystem::path& modRoot,
                           const std::filesystem::path& gameRoot)
{
    if (modRoot.empty()) {
        return Error("no mod folder was given");
    }
    if (gameRoot.empty()) {
        return Error("no game folder was given to keep the mod folder out of");
    }
    if (file::liesUnder(modRoot, gameRoot)) {
        return Error(str::format("the mod folder {} {} the game folder {}; the tool never writes into the game, so the "
                                 "mod goes elsewhere and is carried in by hand",
                                 file::toUtf8(modRoot), file::samePath(modRoot, gameRoot) ? "is" : "lies inside",
                                 file::toUtf8(gameRoot)));
    }
    Result<std::filesystem::path> relative = gameRelativePath(file::toUtf8(session.relativePath()));
    if (!relative) {
        return relative.error();
    }
    SavedMod saved;
    saved.file = modRoot / *relative;
    saved.recipe = recipePathOf(saved.file);
    if (file::liesUnder(saved.file, gameRoot)) {
        return Error(
            str::format("{} would lie inside the game folder {}", file::toUtf8(saved.file), file::toUtf8(gameRoot)));
    }
    Result<json::Value> recipe = recipeOf(session);
    if (!recipe) {
        return recipe.error();
    }
    if (Status status = file::ensureDirectory(saved.file.parent_path()); !status) {
        return status.error();
    }
    if (Status status = file::writeAll(saved.file, session.bytes()); !status) {
        return status.error();
    }
    if (Status status = file::writeText(saved.recipe, json::stringify(*recipe) + "\n"); !status) {
        return status.error();
    }
    for (const RecipePicture& picture : recipePictures(session)) {
        const std::filesystem::path path = modRoot / file::fromUtf8(picture.path);
        if (file::liesUnder(path, gameRoot)) {
            return Error(
                str::format("{} would lie inside the game folder {}", file::toUtf8(path), file::toUtf8(gameRoot)));
        }
        Status status = file::ensureDirectory(path.parent_path());
        status = status ? file::writeAll(path, *picture.bytes) : status;
        if (!status) {
            return status.error();
        }
        saved.pictures.push_back(path);
    }
    return saved;
}

namespace {

/// One picture a texture edit of a recipe names, read: a file from the mod
/// folder, a texture of the game from the installation.
Status loadOneRecipePicture(std::shared_ptr<const TexturePicture>& slot, const RecipeFolders& folders,
                            const std::string& what)
{
    if (!slot || slot->loaded()) {
        return Status::success();
    }
    TexturePicture picture = *slot;
    if (picture.origin == TexturePicture::Origin::Texture) {
        if (Result<std::filesystem::path> pack = gameRelativePath(picture.pack); !pack) {
            return Error(str::format("{}: {}", what, pack.error().message));
        }
        if (Status status = loadGameTexture(picture, folders.game); !status) {
            return Error(str::format("{}: {}", what, status.error().message));
        }
    } else {
        // a picture file of the recipe lies in the mod folder, a pack of the game
        // below the game root
        Result<std::filesystem::path> relative = pathBelow(picture.path, "the mod folder");
        if (!relative) {
            return Error(str::format("{}: the picture {}", what, relative.error().message));
        }
        std::error_code ignored;
        if (folders.mod.empty() || !std::filesystem::is_regular_file(folders.mod / *relative, ignored)) {
            return Error(str::format("{}: the picture {} is not in the mod folder{}", what, picture.path,
                                     folders.mod.empty() ? std::string() : " " + file::toUtf8(folders.mod)));
        }
        Result<TexturePicture> read = readPictureFile(folders.mod / *relative, picture.path);
        if (!read) {
            return Error(str::format("{}: {}", what, read.error().message));
        }
        picture = std::move(*read);
    }
    slot = std::make_shared<const TexturePicture>(std::move(picture));
    return Status::success();
}

/// The pictures a texture edit of a recipe names, read; a slot request of a
/// system pack takes the name of its texture from the installation.
Status loadRecipePicture(EditRequest& request, const RecipeFolders& folders, const std::string& what)
{
    if (request.kind == EditRequest::Kind::Slot) {
        Status status = loadSlotTexture(request, folders.game);
        return status ? status : Status(Error(str::format("{}: {}", what, status.error().message)));
    }
    if (request.kind != EditRequest::Kind::Texture) {
        return Status::success();
    }
    if (Status status = loadOneRecipePicture(request.picture, folders, what); !status) {
        return status;
    }
    for (std::shared_ptr<const TexturePicture>& face : request.faces) {
        if (Status status = loadOneRecipePicture(face, folders, what); !status) {
            return status;
        }
    }
    return Status::success();
}

/// The session of the file the recipe names, the original read from the
/// installation and checked against the size and the ends the recipe gives.
Result<EditSession> recipeSession(const json::Value& recipe, const std::filesystem::path& gameRoot)
{
    Result<u64> version = edit_json::numberMember(recipe, "version", "the recipe", std::numeric_limits<u32>::max());
    if (!version || *version != static_cast<u64>(kRecipeVersion)) {
        return Error(str::format("the recipe is not of version {}", kRecipeVersion));
    }
    Result<std::string> fileText = edit_json::stringMember(recipe, "file", "the recipe");
    Result<std::filesystem::path> relative =
        fileText ? gameRelativePath(*fileText) : Result<std::filesystem::path>(fileText.error());
    if (!relative) {
        return relative.error();
    }
    Result<u64> size = edit_json::numberMember(recipe, "size", "the recipe", std::numeric_limits<u64>::max() >> 11);
    Result<std::string> head = edit_json::stringMember(recipe, "head", "the recipe");
    Result<std::string> tail = edit_json::stringMember(recipe, "tail", "the recipe");
    if (!size || !head || !tail) {
        return Error("the recipe carries no size, head or tail of the file it was made for");
    }
    if (!recipe.get("edits").isArray()) {
        return Error("the recipe has no list of edits");
    }
    Result<Bytes> data = file::readAll(gameRoot / *relative);
    if (!data) {
        return data.error();
    }
    const ByteSpan bytes(*data);
    if (bytes.size() != *size) {
        return Error(str::format("{} of this installation holds {} bytes, the file the recipe was made for {}",
                                 file::toUtf8(*relative), str::groupDigits(bytes.size()), str::groupDigits(*size)));
    }
    if (edit_json::hexOf(headOf(bytes)) != *head || edit_json::hexOf(tailOf(bytes)) != *tail) {
        return Error(str::format("{} of this installation has the size the recipe names but other first or last "
                                 "bytes: it is not the file the recipe was made for",
                                 file::toUtf8(*relative)));
    }
    return EditSession::open(std::move(*data), *relative);
}

/// The request of one object of the recipe, its picture read.
Result<EditRequest> recipeRequest(const json::Value& object, const RecipeFolders& sources, const std::string& what)
{
    Result<EditRequest> request = edit_json::requestOf(object, what);
    if (!request) {
        return request.error();
    }
    if (Status status = loadRecipePicture(*request, sources, what); !status) {
        return status.error();
    }
    return request;
}

/// A batch of the recipe: its edits replayed as one, as the session logged them.
Status replayBatch(EditSession& session, const json::Value& object, const RecipeFolders& sources,
                   const std::string& what)
{
    Result<std::string> label = edit_json::stringMember(object, "batch", what);
    if (!label) {
        return label.error();
    }
    const json::Value& inner = object.get("edits");
    if (!inner.isArray() || inner.asArray().empty()) {
        return Error(what + " is a batch with no list of edits");
    }
    std::vector<EditRequest> requests;
    for (const json::Value& part : inner.asArray()) {
        const std::string partWhat = str::format("part {} of {}", requests.size() + 1, what);
        if (part.isObject() && part.has("batch")) {
            return Error(partWhat + " is a batch within a batch");
        }
        Result<EditRequest> request = recipeRequest(part, sources, partWhat);
        if (!request) {
            return request.error();
        }
        requests.push_back(std::move(*request));
    }
    Result<SessionEdit> applied = session.applyBatch(*label, requests);
    if (!applied) {
        return Error(str::format("{} ({}) does not apply: {}", what, *label, applied.error().message));
    }
    return Status::success();
}

Status replayEdit(EditSession& session, const json::Value& object, const RecipeFolders& sources, size_t number)
{
    const std::string what = str::format("edit {} of the recipe", number);
    if (object.isObject() && object.has("batch")) {
        return replayBatch(session, object, sources, what);
    }
    Result<EditRequest> request = recipeRequest(object, sources, what);
    if (!request) {
        return request.error();
    }
    Result<SessionEdit> applied = session.apply(*request);
    if (!applied) {
        return Error(str::format("edit {} of the recipe ({} {}) does not apply: {}", number, request->locator.text(),
                                 request->field, applied.error().message));
    }
    return Status::success();
}

} // namespace

Result<EditSession> applyRecipe(const json::Value& recipe, const RecipeFolders& folders, TemplateLookup templates)
{
    if (!recipe.isObject()) {
        return Error("the recipe is not a JSON object");
    }
    Result<EditSession> session = recipeSession(recipe, folders.game);
    if (!session) {
        return session.error();
    }
    session->setTemplateLookup(std::move(templates));
    size_t number = 0;
    for (const json::Value& object : recipe.get("edits").asArray()) {
        if (Status status = replayEdit(*session, object, folders, ++number); !status) {
            return status.error();
        }
    }
    return session;
}

Result<EditSession> applyRecipeFile(const std::filesystem::path& recipe, const std::filesystem::path& gameRoot,
                                    TemplateLookup templates)
{
    Result<Bytes> text = file::readAll(recipe);
    if (!text) {
        return text.error();
    }
    Result<json::Value> parsed = json::parse(asText(*text));
    if (!parsed) {
        return Error(str::format("{} is not JSON: {}", file::toUtf8(recipe), parsed.error().message));
    }
    // the recipe lies beside its file, "<mod folder>/<file>.recipe.json"
    std::filesystem::path modRoot = recipe.parent_path();
    if (parsed->isObject() && parsed->get("file").isString()) {
        if (Result<std::filesystem::path> relative = gameRelativePath(parsed->get("file").asString())) {
            for (const std::filesystem::path& part : relative->parent_path()) {
                static_cast<void>(part);
                modRoot = modRoot.parent_path();
            }
        }
    }
    return applyRecipe(*parsed, RecipeFolders{gameRoot, modRoot}, std::move(templates));
}

std::optional<TemplateFacts> templateFacts(const map::TemplateIndex& index, u32 globalId)
{
    const map::ObjectTemplate* found = index.find(globalId);
    if (found == nullptr) {
        return std::nullopt;
    }
    TemplateFacts facts;
    facts.id = found->id;
    facts.flag = found->flag;
    facts.name = found->name;
    facts.pack = file::toUtf8(found->sourceFile.filename());
    facts.lightBlock = found->lightBlock;
    for (const map::ObjectTemplate* other : index.otherClassesOf(globalId)) {
        facts.otherClasses.push_back(str::format("{} {} in {}", other->name, classBytesText(other->flag),
                                                 file::toUtf8(other->sourceFile.filename())));
    }
    return facts;
}

} // namespace th::lab
