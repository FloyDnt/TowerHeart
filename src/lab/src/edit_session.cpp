#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/address.hpp>
#include <th/lab/edit_session.hpp>
#include <th/map/map_file.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>

namespace th::lab {

namespace {

constexpr std::string_view kRecordPrefix = "record=";
constexpr std::string_view kEntityPrefix = "entity=";
constexpr std::string_view kWalkPrefix = "walk=";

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
/// holds the new bytes of the file in result.file.
Result<SessionEdit> setRequest(const EditableFile& file, const std::filesystem::path& relative,
                               const EditRequest& request)
{
    SessionEdit out;
    out.request = request;
    Result<FieldPlace> place = Error("no field");
    switch (request.locator.kind) {
    case EditLocator::Kind::Record: {
        Result<container::AssetRecord> record = recordIn(file, request.locator.chunk);
        if (!record) {
            return record.error();
        }
        Result<RecordPlace> found = findRecord(file, record->span, Scope::Pack);
        if (!found) {
            return found.error();
        }
        place = placeInRecord(file, *found, request.field);
        out.subject = record->name.empty() ? record->chunk : record->name;
        break;
    }
    case EditLocator::Kind::Entity: {
        Result<Span> span = entitySpanIn(file, request.locator.entity);
        if (!span) {
            return span.error();
        }
        Result<RecordPlace> found = findRecord(file, *span, Scope::Map);
        if (!found) {
            return found.error();
        }
        place = placeInRecord(file, *found, request.field);
        out.subject = entitySubject(file.bytes(), *span, request.locator.entity);
        break;
    }
    case EditLocator::Kind::Walk:
        place = placeInFile(file, request.locator.path);
        out.subject = fileNameOf(relative);
        out.request.field.clear();
        break;
    }
    if (!place) {
        return place.error();
    }
    Result<FieldEdit> edit = setField(file, *place, request.value);
    if (!edit) {
        return edit.error();
    }
    if (request.locator.kind == EditLocator::Kind::Walk) {
        out.request.locator.path = place->path;
    } else {
        out.request.field = place->path;
    }
    out.fieldName = std::string(place->field->name);
    out.className = std::string(place->schema->name);
    out.result = std::move(*edit);
    return out;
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

json::Value editJson(const SessionEdit& edit)
{
    const EditRequest& request = edit.request;
    json::Value out = json::Value::object();
    switch (request.locator.kind) {
    case EditLocator::Kind::Record: out.set("record", request.locator.chunk); break;
    case EditLocator::Kind::Entity: out.set("entity", static_cast<unsigned>(request.locator.entity)); break;
    case EditLocator::Kind::Walk: out.set("walk", request.locator.path); break;
    }
    if (request.locator.kind != EditLocator::Kind::Walk) {
        out.set("field", request.field);
    }
    if (request.value.fromFile) {
        const bool text = str::isUtf8(request.value.text);
        out.set("file", text ? "text" : "hex");
        const ByteSpan raw(reinterpret_cast<const u8*>(request.value.text.data()), request.value.text.size());
        out.set("value", text ? request.value.text : hexOf(raw));
    } else {
        out.set("value", request.value.text);
    }
    return out;
}

Result<EditRequest> requestOf(const json::Value& object, size_t number)
{
    const std::string what = str::format("edit {} of the recipe", number);
    if (!object.isObject()) {
        return Error(what + " is not an object");
    }
    const int locators = (object.has("record") ? 1 : 0) + (object.has("entity") ? 1 : 0) + (object.has("walk") ? 1 : 0);
    if (locators != 1) {
        return Error(what + " names no place, or more than one: give one of \"record\", \"entity\" and \"walk\"");
    }
    EditRequest request;
    if (object.has("record")) {
        Result<std::string> chunk = stringMember(object, "record", what);
        if (!chunk) {
            return chunk.error();
        }
        request.locator = EditLocator::record(std::move(*chunk));
    } else if (object.has("entity")) {
        Result<u64> id = numberMember(object, "entity", what, 0xFFFFFFFFu);
        if (!id) {
            return id.error();
        }
        request.locator = EditLocator::ofEntity(static_cast<u32>(*id));
    } else {
        Result<std::string> path = stringMember(object, "walk", what);
        if (!path) {
            return path.error();
        }
        request.locator = EditLocator::walk(std::move(*path));
    }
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

std::string EditLocator::text() const
{
    switch (kind) {
    case Kind::Record: return std::string(kRecordPrefix) + chunk;
    case Kind::Entity: return std::string(kEntityPrefix) + std::to_string(entity);
    case Kind::Walk: break;
    }
    return std::string(kWalkPrefix) + path;
}

Result<EditLocator> EditLocator::parse(std::string_view text)
{
    if (str::startsWith(text, kRecordPrefix) && text.size() > kRecordPrefix.size()) {
        return record(std::string(text.substr(kRecordPrefix.size())));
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
    return Error(str::format("{} is no place of a file: record=<chunk>, entity=<id> or walk=<field path>", text));
}

Result<EditRequest> parseEditRequest(std::string_view text)
{
    const auto token = [&text]() {
        while (!text.empty() && text.front() == ' ') {
            text.remove_prefix(1);
        }
        const size_t space = text.find(' ');
        const std::string_view out = text.substr(0, space);
        text.remove_prefix(space == std::string_view::npos ? text.size() : space + 1);
        return out;
    };
    EditRequest request;
    Result<EditLocator> locator = EditLocator::parse(token());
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

Result<SessionEdit> EditSession::apply(const EditRequest& request)
{
    Result<SessionEdit> edit = setRequest(m_file, m_relative, request);
    if (!edit) {
        return edit.error();
    }
    Result<EditableFile> next = reopened(*edit, m_file.extension);
    if (!next) {
        return next.error();
    }
    m_file = std::move(*next);
    // the state last written out lay among the undone edits, which go now
    if (m_savedAt != kNeverSaved && m_savedAt > m_edits.size()) {
        m_savedAt = kNeverSaved;
    }
    m_undone.clear();
    m_edits.push_back(*edit);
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
    // the original, then every request but the last once more, each resolved
    // on the bytes the one before it left, as it was the first time
    for (size_t i = 0; i + 1 < m_edits.size(); ++i) {
        Result<SessionEdit> again = setRequest(*file, m_relative, m_edits[i].request);
        if (!again) {
            return Error(
                str::format("edit {} ({}) does not apply again: {}", i + 1, m_edits[i].label(), again.error().message));
        }
        file = reopened(*again, m_file.extension);
        if (!file) {
            return file.error();
        }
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
    Result<SessionEdit> edit = setRequest(m_file, m_relative, m_undone.back().request);
    if (!edit) {
        return edit.error();
    }
    Result<EditableFile> next = reopened(*edit, m_file.extension);
    if (!next) {
        return next.error();
    }
    m_file = std::move(*next);
    m_undone.pop_back();
    m_edits.push_back(*edit);
    return edit;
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
    json::Value edits = json::Value::array();
    for (const SessionEdit& edit : session.edits()) {
        // typed text comes from the command line or a field of the window,
        // both UTF-8; anything else would not survive the JSON text
        if (!edit.request.value.fromFile && !str::isUtf8(edit.request.value.text)) {
            return Error(str::format("the value of {} is not UTF-8 text", edit.label()));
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

Result<EditSession> applyRecipe(const json::Value& recipe, const std::filesystem::path& gameRoot)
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
    size_t number = 0;
    for (const json::Value& object : edits.asArray()) {
        ++number;
        Result<EditRequest> request = requestOf(object, number);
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

Result<EditSession> applyRecipeFile(const std::filesystem::path& recipe, const std::filesystem::path& gameRoot)
{
    Result<Bytes> text = file::readAll(recipe);
    if (!text) {
        return text.error();
    }
    Result<json::Value> parsed =
        json::parse(std::string_view(reinterpret_cast<const char*>(text->data()), text->size()));
    if (!parsed) {
        return Error(str::format("{} is not JSON: {}", file::toUtf8(recipe), parsed.error().message));
    }
    return applyRecipe(*parsed, gameRoot);
}

} // namespace th::lab
