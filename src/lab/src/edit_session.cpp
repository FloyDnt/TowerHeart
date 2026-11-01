#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/address.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/references.hpp>
#include <th/map/script_index.hpp>
#include <th/text/localisation.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

namespace th::lab {

namespace {

constexpr std::string_view kRecordPrefix = "record=";
constexpr std::string_view kEntityPrefix = "entity=";
constexpr std::string_view kWalkPrefix = "walk=";
constexpr std::string_view kGroupPrefix = "group=";
constexpr std::string_view kTextPrefix = "text=";

/// Bytes of the original the recipe keeps at each end as its check.
constexpr size_t kCheckBytes = 16;

std::string hexOf(ByteSpan bytes)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const u8 byte : bytes) {
        out.push_back(kDigits[byte >> 4]);
        out.push_back(kDigits[byte & 15]);
    }
    return out;
}

Result<std::string> bytesOfHex(std::string_view digits)
{
    if (digits.size() % 2 != 0) {
        return Error("hex bytes come in pairs of digits");
    }
    std::string out;
    out.reserve(digits.size() / 2);
    for (size_t i = 0; i < digits.size(); i += 2) {
        u8 byte = 0;
        const char* end = digits.data() + i + 2;
        if (std::from_chars(digits.data() + i, end, byte, 16).ptr != end) {
            return Error(str::format("{} is not a hex byte", digits.substr(i, 2)));
        }
        out.push_back(static_cast<char>(byte));
    }
    return out;
}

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
/// entity lacks is put in at its place (insertField).
Result<SessionEdit> setRequest(const EditableFile& file, const std::filesystem::path& relative,
                               const EditRequest& request)
{
    SessionEdit out;
    out.request = request;
    if (request.locator.kind == EditLocator::Kind::Walk) {
        Result<WalkField> walked = placeOnWalk(file, request.locator.path);
        if (!walked) {
            return walked.error();
        }
        Result<FieldEdit> edit = setField(file, walked->place, request.value);
        if (!edit) {
            return edit.error();
        }
        // the record a walk entered, or the table that holds the field
        out.subject = walked->subject.empty() ? fileNameOf(relative) : walked->subject;
        out.request.field.clear();
        out.request.locator.path = walked->path;
        out.fieldName = walked->fieldName;
        out.className = std::string(walked->place.schema->name);
        out.result = std::move(*edit);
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
        Result<Span> span = entitySpanIn(file, request.locator.entity);
        if (!span) {
            return span.error();
        }
        Result<map::Map> parsed = parsedMap(file);
        if (!parsed) {
            return parsed.error();
        }
        u32 id = request.newId;
        if (id == 0) {
            id = map::nextFreeId(*parsed);
        } else if (map::carriesId(*parsed, id)) {
            return Error(str::format("a record of the map already carries the id {}", id));
        }
        EntityCopy copy;
        copy.id = id;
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
        out.request.newId = id;
        out.subject = entitySubject(file.bytes(), *span, request.locator.entity);
        out.className = std::string(found->classes.front()->name);
        takeRecordEdit(out, *inserted, str::format("entity {}", request.locator.entity), str::format("entity {}", id));
        if (request.keepName) {
            out.result.warnings.push_back(str::format(
                "the copy keeps the script name {}, so the scripts that name the original address both", out.subject));
        }
        return out;
    }
    if (request.locator.kind == EditLocator::Kind::Record) {
        Result<container::AssetRecord> record = recordIn(file, request.locator.chunk);
        if (!record) {
            return record.error();
        }
        std::string chunk = request.newChunk;
        if (chunk.empty()) {
            Result<std::string> next = nextChunkBeside(file, request.locator.chunk);
            if (!next) {
                return next.error();
            }
            chunk = std::move(*next);
        } else if (recordByChunk(file.bytes(), file.tops.front(), chunk)) {
            return Error(str::format("the pack already holds a record with the chunk {}", chunk));
        }
        RecordCopy copy;
        copy.chunk = chunk;
        std::optional<NewGlobalId> counter;
        const container::Entry* globalId = record->record.list.find(22);
        if (globalId != nullptr && globalId->size() == 4) {
            copy.hasGlobalId = true;
            Result<NewGlobalId> next = nextGlobalId(file);
            if (!next) {
                return next.error();
            }
            // the id the pack would hand out next, asked for or given by hand
            // (a replay gives the id the first run took), moves the counter;
            // any other id leaves it
            copy.globalId = request.newId != 0 ? request.newId : next->id;
            if (copy.globalId == next->id) {
                counter = *next;
            }
        } else if (request.newId != 0) {
            return Error(str::format("the record {} carries no global id in field 22 to set", request.locator.chunk));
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
        // the pack counts the ids it hands out in item 19: the next one goes up
        if (counter && counter->fromCounter) {
            Result<EditableFile> bumped = openEditable(std::move(inserted->file), file.extension);
            if (!bumped) {
                return Error("the edited file does not open again: " + bumped.error().message);
            }
            Result<FieldPlace> place = placeInFile(*bumped, "19");
            if (!place) {
                return place.error();
            }
            Result<FieldEdit> set = setField(*bumped, *place, EditValue{std::to_string(counter->counter + 1)});
            if (!set) {
                return set.error();
            }
            inserted->file = std::move(set->file);
            inserted->newSize = inserted->file.size();
            out.result.recomputed.push_back(str::format("19 {} -> {}", counter->counter, counter->counter + 1));
        }
        out.request.newChunk = chunk;
        out.request.newId = copy.hasGlobalId ? copy.globalId : 0;
        out.subject = record->name.empty() ? record->chunk : record->name;
        out.className = std::string(found->classes.front()->name);
        takeRecordEdit(out, *inserted, record->chunk, chunk);
        return out;
    }
    return Error("a copy is made of an entity of a map (entity=<id>) or of a record of a pack (record=<chunk>)");
}

/// A new entity from a template put at the end of the entity list of a group
/// of the map, its record built by the rule of its class (entityRecordBytes)
/// with the id the rule gives when the request names none.
Result<SessionEdit> addRequest(const EditableFile& file, const EditRequest& request, const TemplateLookup& templates)
{
    if (request.locator.kind != EditLocator::Kind::Group) {
        return Error("a new entity goes into a group of a map (group=<name>)");
    }
    if (!templates) {
        return Error("the session has no template index to find the template by its global id");
    }
    if (request.templateId == 0 || request.templateId == 0xFFFFFFFFu) {
        return Error("add takes the global id of a template (template=<id>)");
    }
    const std::optional<TemplateFacts> facts = templates(request.templateId);
    if (!facts) {
        return Error(
            str::format("no pack of the installation holds a template with the global id {}", request.templateId));
    }
    const std::optional<std::array<u8, 4>> flag = entityClassOfTemplate(facts->flag);
    if (!flag) {
        return Error(str::format("no entity of the 37 maps of the game was placed from a template of class "
                                 "({},{},{},{}), so the class of the entity is not known",
                                 static_cast<int>(facts->flag[0]), static_cast<int>(facts->flag[1]),
                                 static_cast<int>(facts->flag[2]), static_cast<int>(facts->flag[3])));
    }
    Result<map::Map> parsed = parsedMap(file);
    if (!parsed) {
        return parsed.error();
    }
    NewEntity entity;
    entity.templateId = request.templateId;
    entity.flag = *flag;
    entity.id = request.newId;
    if (entity.id == 0) {
        entity.id = map::nextFreeId(*parsed);
    } else if (map::carriesId(*parsed, entity.id)) {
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
    if (request.seed >= 0) {
        if (request.seed > 255) {
            return Error(str::format("the seed {} does not fit the byte of field 41 (0 to 255)", request.seed));
        }
        entity.seed = static_cast<u8>(request.seed);
    }
    Result<NewEntityRecord> record = entityRecordBytes(entity);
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
    out.request.newId = entity.id;
    out.fieldName = "add";
    out.subject = facts->name.empty() ? str::format("template {}", facts->id) : facts->name;
    out.className = record->scope;
    out.fields = record->fields;
    for (const std::string& left : record->leftOut) {
        out.fields.push_back("left out: " + left);
    }
    takeRecordEdit(out, *inserted, "none", str::format("entity {}", entity.id));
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

Result<std::string> stringMember(const json::Value& object, std::string_view key, std::string_view what)
{
    const json::Value& value = object.get(key);
    if (!value.isString()) {
        return Error(str::format("{} has no text \"{}\"", what, key));
    }
    return value.asString();
}

Result<u64> numberMember(const json::Value& object, std::string_view key, std::string_view what, u64 high)
{
    const json::Value& value = object.get(key);
    const double number = value.asNumber(-1.0);
    if (!value.isNumber() || number < 0.0 || number > static_cast<double>(high) || std::floor(number) != number) {
        return Error(str::format("{} has no whole number \"{}\" between 0 and {}", what, key, high));
    }
    return static_cast<u64>(number);
}

/// The locator as the key of an object: "record", "entity", "walk" or
/// "group".
void setLocator(json::Value& object, const EditLocator& locator)
{
    switch (locator.kind) {
    case EditLocator::Kind::Record: object.set("record", locator.chunk); break;
    case EditLocator::Kind::Entity: object.set("entity", static_cast<unsigned>(locator.entity)); break;
    case EditLocator::Kind::Walk: object.set("walk", locator.path); break;
    case EditLocator::Kind::Group: object.set("group", locator.group); break;
    }
}

json::Value editJson(const SessionEdit& edit)
{
    const EditRequest& request = edit.request;
    json::Value out = json::Value::object();
    if (edit.isBatch()) {
        out.set("batch", edit.batch);
        json::Value parts = json::Value::array();
        for (const SessionEdit& part : edit.parts) {
            parts.push(editJson(part));
        }
        out.set("edits", std::move(parts));
        return out;
    }
    if (request.kind == EditRequest::Kind::Text) {
        // the request as it was given: the key and the string, never the text
        // of the whole table
        out.set("text", request.key);
        out.set("language", request.language);
        out.set("value", request.value.text);
        return out;
    }
    if (request.kind == EditRequest::Kind::Add) {
        json::Value from = json::Value::object();
        from.set("template", static_cast<unsigned>(request.templateId));
        out.set("add", std::move(from));
        json::Value to = json::Value::object();
        to.set("group", request.locator.group);
        to.set("position", request.position);
        to.set("id", static_cast<unsigned>(request.newId));
        if (!request.rotation.empty()) {
            to.set("rotation", request.rotation);
        }
        if (request.seed >= 0) {
            to.set("seed", request.seed);
        }
        out.set("to", std::move(to));
        return out;
    }
    if (request.kind != EditRequest::Kind::Set) {
        json::Value from = json::Value::object();
        setLocator(from, request.locator);
        out.set(request.kind == EditRequest::Kind::Copy ? "copy" : "remove", std::move(from));
        if (request.kind == EditRequest::Kind::Copy) {
            json::Value to = json::Value::object();
            if (request.locator.kind == EditLocator::Kind::Record) {
                to.set("chunk", request.newChunk);
            }
            if (request.newId != 0 || request.locator.kind == EditLocator::Kind::Entity) {
                to.set("id", static_cast<unsigned>(request.newId));
            }
            if (!request.position.empty()) {
                to.set("position", request.position);
            }
            if (request.keepName) {
                to.set("keepName", true);
            }
            out.set("to", std::move(to));
        }
        return out;
    }
    setLocator(out, request.locator);
    if (request.locator.kind != EditLocator::Kind::Walk) {
        out.set("field", request.field);
    }
    if (request.value.fromFile) {
        const bool text = str::isUtf8(request.value.text);
        out.set("file", text ? "text" : "hex");
        const ByteSpan raw = asBytes(request.value.text);
        out.set("value", text ? request.value.text : hexOf(raw));
    } else {
        out.set("value", request.value.text);
    }
    return out;
}

/// The one locator an object names: "record", "entity" or, when a field is
/// set, "walk".
Result<EditLocator> locatorOf(const json::Value& object, const std::string& what, bool withWalk)
{
    if (!object.isObject()) {
        return Error(what + " is not an object");
    }
    const int locators =
        (object.has("record") ? 1 : 0) + (object.has("entity") ? 1 : 0) + (withWalk && object.has("walk") ? 1 : 0);
    if (locators != 1) {
        return Error(what + (withWalk ? " names no place, or more than one: give one of \"record\", \"entity\" and "
                                        "\"walk\""
                                      : " names no record or entity, or both: give one of \"record\" and \"entity\""));
    }
    if (object.has("record")) {
        Result<std::string> chunk = stringMember(object, "record", what);
        if (!chunk) {
            return chunk.error();
        }
        return EditLocator::record(std::move(*chunk));
    }
    if (object.has("entity")) {
        Result<u64> id = numberMember(object, "entity", what, 0xFFFFFFFFu);
        if (!id) {
            return id.error();
        }
        return EditLocator::ofEntity(static_cast<u32>(*id));
    }
    Result<std::string> path = stringMember(object, "walk", what);
    if (!path) {
        return path.error();
    }
    return EditLocator::walk(std::move(*path));
}

Result<EditRequest> requestOf(const json::Value& object, const std::string& what)
{
    if (!object.isObject()) {
        return Error(what + " is not an object");
    }
    EditRequest request;
    if (object.has("text")) {
        if (object.has("add") || object.has("copy") || object.has("remove")) {
            return Error(what + " is a string and another edit at once");
        }
        request.kind = EditRequest::Kind::Text;
        for (const auto& [key, member] : {std::pair{"text", &request.key}, std::pair{"language", &request.language},
                                          std::pair{"value", &request.value.text}}) {
            Result<std::string> text = stringMember(object, key, what);
            if (!text) {
                return text.error();
            }
            *member = std::move(*text);
        }
        return request;
    }
    if (object.has("add")) {
        if (object.has("copy") || object.has("remove")) {
            return Error(what + " is an add and a copy or a removal at once");
        }
        request.kind = EditRequest::Kind::Add;
        const json::Value& from = object.get("add");
        if (!from.isObject()) {
            return Error(what + ": \"add\" is not an object");
        }
        Result<u64> templateId = numberMember(from, "template", what, 0xFFFFFFFFu);
        if (!templateId) {
            return templateId.error();
        }
        request.templateId = static_cast<u32>(*templateId);
        const json::Value& to = object.get("to");
        if (!to.isObject()) {
            return Error(what + ": \"to\" is not an object");
        }
        request.locator = EditLocator::ofGroup(to.has("group") ? std::string() : std::string(map::kBaseGroupName));
        for (const auto& [key, member] :
             {std::pair{"group", &request.locator.group}, std::pair{"position", &request.position},
              std::pair{"rotation", &request.rotation}}) {
            if (to.has(key)) {
                Result<std::string> text = stringMember(to, key, what);
                if (!text) {
                    return text.error();
                }
                *member = std::move(*text);
            }
        }
        if (to.has("id")) {
            Result<u64> id = numberMember(to, "id", what, 0xFFFFFFFFu);
            if (!id) {
                return id.error();
            }
            request.newId = static_cast<u32>(*id);
        }
        if (to.has("seed")) {
            Result<u64> seed = numberMember(to, "seed", what, 255);
            if (!seed) {
                return seed.error();
            }
            request.seed = static_cast<int>(*seed);
        }
        return request;
    }
    if (object.has("copy") || object.has("remove")) {
        const bool copy = object.has("copy");
        if (copy && object.has("remove")) {
            return Error(what + " is a copy and a removal at once");
        }
        request.kind = copy ? EditRequest::Kind::Copy : EditRequest::Kind::Remove;
        Result<EditLocator> locator = locatorOf(object.get(copy ? "copy" : "remove"), what, false);
        if (!locator) {
            return locator.error();
        }
        request.locator = std::move(*locator);
        const json::Value& to = object.get("to");
        if (copy && !to.isNull()) {
            if (!to.isObject()) {
                return Error(what + ": \"to\" is not an object");
            }
            if (to.has("id")) {
                Result<u64> id = numberMember(to, "id", what, 0xFFFFFFFFu);
                if (!id) {
                    return id.error();
                }
                request.newId = static_cast<u32>(*id);
            }
            for (const auto& [key, member] :
                 {std::pair{"chunk", &request.newChunk}, std::pair{"position", &request.position}}) {
                if (to.has(key)) {
                    Result<std::string> text = stringMember(to, key, what);
                    if (!text) {
                        return text.error();
                    }
                    *member = std::move(*text);
                }
            }
            if (to.has("keepName")) {
                if (!to.get("keepName").isBool()) {
                    return Error(what + ": \"keepName\" is true or false");
                }
                request.keepName = to.get("keepName").asBool();
            }
        }
        return request;
    }
    Result<EditLocator> locator = locatorOf(object, what, true);
    if (!locator) {
        return locator.error();
    }
    request.locator = std::move(*locator);
    if (request.locator.kind != EditLocator::Kind::Walk) {
        Result<std::string> field = stringMember(object, "field", what);
        if (!field) {
            return field.error();
        }
        request.field = std::move(*field);
    }
    Result<std::string> value = stringMember(object, "value", what);
    if (!value) {
        return value.error();
    }
    const json::Value& source = object.get("file");
    if (source.isNull()) {
        request.value.text = std::move(*value);
    } else if (source.isString() && source.asString() == "text") {
        request.value.text = std::move(*value);
        request.value.fromFile = true;
    } else if (source.isString() && source.asString() == "hex") {
        Result<std::string> raw = bytesOfHex(*value);
        if (!raw) {
            return Error(what + ": " + raw.error().message);
        }
        request.value.text = std::move(*raw);
        request.value.fromFile = true;
    } else {
        return Error(what + ": \"file\" is \"text\" or \"hex\"");
    }
    return request;
}

} // namespace

EditLocator EditLocator::record(std::string chunk)
{
    EditLocator out;
    out.kind = Kind::Record;
    out.chunk = std::move(chunk);
    return out;
}

EditLocator EditLocator::ofEntity(u32 id)
{
    EditLocator out;
    out.kind = Kind::Entity;
    out.entity = id;
    return out;
}

EditLocator EditLocator::walk(std::string path)
{
    EditLocator out;
    out.kind = Kind::Walk;
    out.path = std::move(path);
    return out;
}

EditLocator EditLocator::ofGroup(std::string group)
{
    EditLocator out;
    out.kind = Kind::Group;
    out.group = std::move(group);
    return out;
}

std::string EditLocator::text() const
{
    switch (kind) {
    case Kind::Record: return std::string(kRecordPrefix) + chunk;
    case Kind::Entity: return std::string(kEntityPrefix) + std::to_string(entity);
    case Kind::Group: return std::string(kGroupPrefix) + group;
    case Kind::Walk: break;
    }
    return std::string(kWalkPrefix) + path;
}

Result<EditLocator> EditLocator::parse(std::string_view text)
{
    if (str::startsWith(text, kRecordPrefix) && text.size() > kRecordPrefix.size()) {
        return record(std::string(text.substr(kRecordPrefix.size())));
    }
    if (str::startsWith(text, kGroupPrefix) && text.size() > kGroupPrefix.size()) {
        return ofGroup(std::string(text.substr(kGroupPrefix.size())));
    }
    if (str::startsWith(text, kWalkPrefix) && text.size() > kWalkPrefix.size()) {
        return walk(std::string(text.substr(kWalkPrefix.size())));
    }
    if (str::startsWith(text, kEntityPrefix)) {
        const std::string_view digits = text.substr(kEntityPrefix.size());
        u32 id = 0;
        const char* end = digits.data() + digits.size();
        const std::from_chars_result result = std::from_chars(digits.data(), end, id);
        if (!digits.empty() && result.ec == std::errc() && result.ptr == end) {
            return ofEntity(id);
        }
        return Error(str::format("{} names no entity: entity= takes the id of field 10 in decimal", text));
    }
    return Error(str::format("{} is no place of a file: record=<chunk>, entity=<id>, walk=<field path> or "
                             "group=<name>",
                             text));
}

namespace {

/// The first space of `text` outside a quoted name, from a double or a
/// single quote to the next of the same: a walk step #"SlaveCamp - Halfling"
/// stays one word of the line.
size_t wordEnd(std::string_view text)
{
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '"' || text[i] == '\'') {
            quote = quote == 0 ? text[i] : (quote == text[i] ? char{0} : quote);
        }
        if (text[i] == ' ' && quote == 0) {
            return i;
        }
    }
    return std::string_view::npos;
}

} // namespace

Result<EditRequest> parseEditRequest(std::string_view text)
{
    const auto token = [&text]() {
        while (!text.empty() && text.front() == ' ') {
            text.remove_prefix(1);
        }
        const size_t space = wordEnd(text);
        const std::string_view out = text.substr(0, space);
        text.remove_prefix(space == std::string_view::npos ? text.size() : space + 1);
        return out;
    };
    EditRequest request;
    const std::string_view first = token();
    if (str::startsWith(first, kTextPrefix)) {
        // "text=<key> <language> <text>": the key runs to the first word that
        // names a language, since a tag may hold spaces
        request.kind = EditRequest::Kind::Text;
        request.key = std::string(first.substr(kTextPrefix.size()));
        for (std::string_view word = token();; word = token()) {
            if (word.empty()) {
                return Error("text names no language: text=<key> <english|french|german|spanish|italian> <text>");
            }
            if (text::languageFromName(word)) {
                request.language = str::toLower(word);
                break;
            }
            request.key += " " + std::string(word);
        }
        if (request.key.empty()) {
            return Error("text names no key: text=<TAG@SCENE ID@TEXT ID> <language> <text>");
        }
        request.value.text = std::string(text);
        return request;
    }
    if (first == "add") {
        // "add template=<global id> position=<x,y,z> [group=<name>] [id=<id>]
        // [rotation=<x,y,z,w>] [seed=<0..255>]": words without spaces
        request.kind = EditRequest::Kind::Add;
        request.locator = EditLocator::ofGroup(map::kBaseGroupName);
        const auto number = [](std::string_view word, size_t prefix, u64 high, u64& out) {
            const std::string_view digits = word.substr(prefix);
            u64 value = 0;
            const char* end = digits.data() + digits.size();
            const std::from_chars_result parsed = std::from_chars(digits.data(), end, value);
            if (digits.empty() || parsed.ec != std::errc() || parsed.ptr != end || value > high) {
                return false;
            }
            out = value;
            return true;
        };
        for (std::string_view word = token(); !word.empty(); word = token()) {
            u64 value = 0;
            if (str::startsWith(word, "template=")) {
                if (!number(word, 9, 0xFFFFFFFFu, value) || value == 0) {
                    return Error(str::format("{} is no global id: template= takes a number above zero", word));
                }
                request.templateId = static_cast<u32>(value);
            } else if (str::startsWith(word, "position=")) {
                request.position = std::string(word.substr(9));
            } else if (str::startsWith(word, kGroupPrefix) && word.size() > kGroupPrefix.size()) {
                request.locator.group = std::string(word.substr(kGroupPrefix.size()));
            } else if (str::startsWith(word, "id=")) {
                if (!number(word, 3, 0xFFFFFFFFu, value) || value == 0) {
                    return Error(str::format("{} is no id: id= takes a number above zero", word));
                }
                request.newId = static_cast<u32>(value);
            } else if (str::startsWith(word, "rotation=")) {
                request.rotation = std::string(word.substr(9));
            } else if (str::startsWith(word, "seed=")) {
                if (!number(word, 5, 255, value)) {
                    return Error(str::format("{} is no seed: seed= takes a number from 0 to 255", word));
                }
                request.seed = static_cast<int>(value);
            } else {
                return Error(str::format("{} is no part of an add: template=<global id>, position=<x,y,z>, "
                                         "group=<name>, id=<id>, rotation=<x,y,z,w>, seed=<0..255>",
                                         word));
            }
        }
        if (request.templateId == 0) {
            return Error("add names no template: template=<global id>");
        }
        if (request.position.empty()) {
            return Error("add names no position: position=<x,y,z>");
        }
        return request;
    }
    if (first == "copy" || first == "remove") {
        // "copy entity=<id> [position=<x,y,z>] [id=<new id>] [keep-name]",
        // "copy record=<chunk> [chunk=<new chunk>] [id=<global id>]",
        // "remove entity=<id>", "remove record=<chunk>": words without spaces
        request.kind = first == "copy" ? EditRequest::Kind::Copy : EditRequest::Kind::Remove;
        bool located = false;
        for (std::string_view word = token(); !word.empty(); word = token()) {
            if (str::startsWith(word, kEntityPrefix) || str::startsWith(word, kRecordPrefix)) {
                Result<EditLocator> locator = EditLocator::parse(word);
                if (!locator) {
                    return locator.error();
                }
                if (located) {
                    return Error(str::format("{} names a second place: {}", first, word));
                }
                request.locator = std::move(*locator);
                located = true;
            } else if (request.kind == EditRequest::Kind::Copy && str::startsWith(word, "position=")) {
                request.position = std::string(word.substr(9));
            } else if (request.kind == EditRequest::Kind::Copy && str::startsWith(word, "chunk=")) {
                request.newChunk = std::string(word.substr(6));
            } else if (request.kind == EditRequest::Kind::Copy && str::startsWith(word, "id=")) {
                const std::string_view digits = word.substr(3);
                u32 id = 0;
                const char* end = digits.data() + digits.size();
                const std::from_chars_result parsed = std::from_chars(digits.data(), end, id);
                if (digits.empty() || parsed.ec != std::errc() || parsed.ptr != end || id == 0) {
                    return Error(str::format("{} is no id: id= takes a number above zero", word));
                }
                request.newId = id;
            } else if (request.kind == EditRequest::Kind::Copy && word == "keep-name") {
                request.keepName = true;
            } else {
                return Error(str::format("{} is no part of a {}: entity=<id> or record=<chunk>{}", word, first,
                                         request.kind == EditRequest::Kind::Copy
                                             ? ", position=<x,y,z>, chunk=<chunk>, id=<id>, keep-name"
                                             : ""));
            }
        }
        if (!located) {
            return Error(str::format("{} names no entity or record: entity=<id> or record=<chunk>", first));
        }
        return request;
    }
    Result<EditLocator> locator = EditLocator::parse(first);
    if (!locator) {
        return locator.error();
    }
    request.locator = std::move(*locator);
    if (request.locator.kind != EditLocator::Kind::Walk) {
        request.field = std::string(token());
        if (request.field.empty()) {
            return Error("no field follows " + request.locator.text());
        }
    }
    if (text.size() > 1 && text[0] == '@' && text[1] == '@') {
        request.value.text = std::string(text.substr(1));
    } else if (!text.empty() && text[0] == '@') {
        const std::string_view path = text.substr(1);
        if (!str::isUtf8(path)) {
            return Error("the path of the value file is not UTF-8 text");
        }
        Result<Bytes> bytes = file::readAll(file::fromUtf8(path));
        if (!bytes) {
            return bytes.error();
        }
        request.value.text.assign(bytes->begin(), bytes->end());
        request.value.fromFile = true;
    } else {
        request.value.text = std::string(text);
    }
    return request;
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

Result<json::Value> recipeOf(const EditSession& session)
{
    const ByteSpan original = session.original();
    json::Value recipe = json::Value::object();
    recipe.set("version", kRecipeVersion);
    recipe.set("file", file::toUtf8(session.relativePath()));
    recipe.set("size", static_cast<unsigned long long>(original.size()));
    recipe.set("head", hexOf(headOf(original)));
    recipe.set("tail", hexOf(tailOf(original)));
    // typed text comes from the command line or a field of the window, both
    // UTF-8; anything else would not survive the JSON text
    const auto utf8 = [](const SessionEdit& edit) {
        const EditRequest& request = edit.request;
        return (request.value.fromFile || str::isUtf8(request.value.text)) && str::isUtf8(request.position) &&
               str::isUtf8(request.newChunk) && str::isUtf8(request.locator.group) && str::isUtf8(request.rotation) &&
               str::isUtf8(request.key);
    };
    json::Value edits = json::Value::array();
    for (const SessionEdit& edit : session.edits()) {
        if (!str::isUtf8(edit.batch)) {
            return Error("the name of a batch is not UTF-8 text");
        }
        for (const SessionEdit& part : edit.isBatch() ? edit.parts : std::vector<SessionEdit>{edit}) {
            if (!utf8(part)) {
                return Error(str::format("the value of {} is not UTF-8 text", part.label()));
            }
        }
        edits.push(editJson(edit));
    }
    recipe.set("edits", std::move(edits));
    return recipe;
}

std::filesystem::path recipePathOf(const std::filesystem::path& file)
{
    std::filesystem::path out = file;
    out += ".recipe.json";
    return out;
}

Result<std::filesystem::path> gameRelativePath(std::string_view text)
{
    // the path type refuses bytes that are no UTF-8 by throwing
    if (!str::isUtf8(text)) {
        return Error("the path of the file is not UTF-8 text");
    }
    const std::filesystem::path path = file::fromUtf8(text);
    if (text.empty() || path.has_root_name() || path.has_root_directory()) {
        return Error(str::format("{} is not a path relative to the game root", text));
    }
    for (const std::filesystem::path& part : path) {
        if (part == "..") {
            return Error(str::format("{} climbs out of the game root", text));
        }
    }
    if (!path.has_filename()) {
        return Error(str::format("{} names no file", text));
    }
    return path.lexically_normal();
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
    return saved;
}

Result<EditSession> applyRecipe(const json::Value& recipe, const std::filesystem::path& gameRoot,
                                TemplateLookup templates)
{
    if (!recipe.isObject()) {
        return Error("the recipe is not a JSON object");
    }
    Result<u64> version = numberMember(recipe, "version", "the recipe", std::numeric_limits<u32>::max());
    if (!version || *version != static_cast<u64>(kRecipeVersion)) {
        return Error(str::format("the recipe is not of version {}", kRecipeVersion));
    }
    Result<std::string> fileText = stringMember(recipe, "file", "the recipe");
    if (!fileText) {
        return fileText.error();
    }
    Result<std::filesystem::path> relative = gameRelativePath(*fileText);
    if (!relative) {
        return relative.error();
    }
    Result<u64> size = numberMember(recipe, "size", "the recipe", std::numeric_limits<u64>::max() >> 11);
    Result<std::string> head = stringMember(recipe, "head", "the recipe");
    Result<std::string> tail = stringMember(recipe, "tail", "the recipe");
    if (!size || !head || !tail) {
        return Error("the recipe carries no size, head or tail of the file it was made for");
    }
    const json::Value& edits = recipe.get("edits");
    if (!edits.isArray()) {
        return Error("the recipe has no list of edits");
    }

    const std::filesystem::path path = gameRoot / *relative;
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    const ByteSpan bytes(*data);
    if (bytes.size() != *size) {
        return Error(str::format("{} of this installation holds {} bytes, the file the recipe was made for {}",
                                 file::toUtf8(*relative), str::groupDigits(bytes.size()), str::groupDigits(*size)));
    }
    if (hexOf(headOf(bytes)) != *head || hexOf(tailOf(bytes)) != *tail) {
        return Error(str::format("{} of this installation has the size the recipe names but other first or last "
                                 "bytes: it is not the file the recipe was made for",
                                 file::toUtf8(*relative)));
    }
    Result<EditSession> session = EditSession::open(std::move(*data), *relative);
    if (!session) {
        return session.error();
    }
    session->setTemplateLookup(std::move(templates));
    size_t number = 0;
    for (const json::Value& object : edits.asArray()) {
        ++number;
        const std::string what = str::format("edit {} of the recipe", number);
        if (object.isObject() && object.has("batch")) {
            // a batch: its edits replayed as one, as the session logged them
            Result<std::string> label = stringMember(object, "batch", what);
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
                Result<EditRequest> request = requestOf(part, partWhat);
                if (!request) {
                    return request.error();
                }
                requests.push_back(std::move(*request));
            }
            Result<SessionEdit> applied = session->applyBatch(*label, requests);
            if (!applied) {
                return Error(str::format("{} ({}) does not apply: {}", what, *label, applied.error().message));
            }
            continue;
        }
        Result<EditRequest> request = requestOf(object, what);
        if (!request) {
            return request.error();
        }
        Result<SessionEdit> applied = session->apply(*request);
        if (!applied) {
            return Error(str::format("edit {} of the recipe ({} {}) does not apply: {}", number,
                                     request->locator.text(), request->field, applied.error().message));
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
    return applyRecipe(*parsed, gameRoot, std::move(templates));
}

} // namespace th::lab
