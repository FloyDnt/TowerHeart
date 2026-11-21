#include "edit_json.hpp"

#include <th/core/strings.hpp>
#include <th/map/map.hpp>

#include <charconv>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <utility>

namespace th::lab::edit_json {

namespace {

/// Members of an object that each fill a text of the request.
using TextMembers = std::initializer_list<std::pair<const char*, std::string*>>;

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

/// Every member named, each a text.
Status textsOf(const json::Value& object, TextMembers members, std::string_view what)
{
    for (const auto& [key, member] : members) {
        Result<std::string> text = stringMember(object, key, what);
        if (!text) {
            return text.error();
        }
        *member = std::move(*text);
    }
    return Status::success();
}

/// The members of those named that the object holds, each a text.
Status presentTextsOf(const json::Value& object, TextMembers members, std::string_view what)
{
    for (const auto& [key, member] : members) {
        if (object.has(key)) {
            Result<std::string> text = stringMember(object, key, what);
            if (!text) {
                return text.error();
            }
            *member = std::move(*text);
        }
    }
    return Status::success();
}

/// A whole number from 0 to `high` in a member the object may leave out.
Result<std::optional<u64>> presentNumberOf(const json::Value& object, std::string_view key, std::string_view what,
                                           u64 high)
{
    if (!object.has(key)) {
        return std::optional<u64>();
    }
    Result<u64> number = numberMember(object, key, what, high);
    if (!number) {
        return number.error();
    }
    return std::optional<u64>(*number);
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

json::Value batchJson(const SessionEdit& edit, const PictureNamer& names)
{
    json::Value out = json::Value::object();
    out.set("batch", edit.batch);
    json::Value parts = json::Value::array();
    for (const SessionEdit& part : edit.parts) {
        parts.push(editJson(part, names));
    }
    out.set("edits", std::move(parts));
    return out;
}

/// The request as it was given: the key and the string, never the text of
/// the whole table.
json::Value textJson(const EditRequest& request)
{
    json::Value out = json::Value::object();
    out.set("text", request.key);
    out.set("language", request.language);
    out.set("value", request.value.text);
    return out;
}

/// The request as it was given: the name and the whole source.
json::Value scriptJson(const EditRequest& request)
{
    json::Value out = json::Value::object();
    out.set("script", request.script);
    out.set("source", request.value.text);
    return out;
}

/// One picture: a file by the path the namer gives it.
std::string picturePath(const TexturePicture& picture, const PictureNamer& names)
{
    return names ? names(picture) : picture.path;
}

/// The texture by its chunk and the picture: a file by the path the namer
/// gives it, a texture of the game by its pack and chunk, six faces by their
/// paths; the words of a form asked.
json::Value textureJson(const EditRequest& request, const PictureNamer& names)
{
    json::Value out = json::Value::object();
    out.set("texture", request.locator.chunk);
    if (!request.form.words().empty()) {
        json::Value form = json::Value::array();
        for (const std::string& word : request.form.words()) {
            form.push(word);
        }
        out.set("form", std::move(form));
    }
    if (!request.faces.empty()) {
        json::Value faces = json::Value::array();
        for (const TexturePicture* face : request.pictures()) {
            faces.push(picturePath(*face, names));
        }
        out.set("faces", std::move(faces));
        return out;
    }
    if (!request.picture) {
        return out;
    }
    const TexturePicture& picture = *request.picture;
    if (picture.origin == TexturePicture::Origin::File) {
        out.set("picture", picturePath(picture, names));
        return out;
    }
    json::Value from = json::Value::object();
    from.set("pack", picture.pack);
    from.set("chunk", picture.chunk);
    out.set("from", std::move(from));
    return out;
}

/// {"slot": "<material>", "field": "<id>", "texture": {"chunk", "name", "pack"}}.
json::Value slotJson(const EditRequest& request)
{
    json::Value out = json::Value::object();
    out.set("slot", request.locator.chunk);
    out.set("field", request.field);
    json::Value texture = json::Value::object();
    texture.set("chunk", request.slotTexture.chunk);
    texture.set("name", request.slotTexture.name);
    if (!request.slotTexture.pack.empty()) {
        texture.set("pack", request.slotTexture.pack);
    }
    out.set("texture", std::move(texture));
    return out;
}

json::Value addJson(const EditRequest& request)
{
    json::Value out = json::Value::object();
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

json::Value copyTargetJson(const EditRequest& request)
{
    json::Value to = json::Value::object();
    if (request.locator.kind == EditLocator::Kind::Record) {
        to.set("chunk", request.newChunk);
    }
    if (!request.newName.empty()) {
        to.set("name", request.newName);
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
    return to;
}

json::Value copyOrRemoveJson(const EditRequest& request)
{
    json::Value out = json::Value::object();
    json::Value from = json::Value::object();
    setLocator(from, request.locator);
    const bool copy = request.kind == EditRequest::Kind::Copy;
    out.set(copy ? "copy" : "remove", std::move(from));
    if (copy) {
        out.set("to", copyTargetJson(request));
    }
    return out;
}

json::Value setJson(const EditRequest& request)
{
    json::Value out = json::Value::object();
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

/// {"script": "<name>", "source": "<text>"}.
Result<EditRequest> scriptRequestOf(const json::Value& object, const std::string& what)
{
    EditRequest request;
    request.kind = EditRequest::Kind::Script;
    if (Status status = textsOf(object, {{"script", &request.script}, {"source", &request.value.text}}, what);
        !status) {
        return status.error();
    }
    return request;
}

/// The words of "form", each one a word addFormWord() takes.
Status takeForm(const json::Value& object, const std::string& what, TextureForm& form)
{
    if (!object.has("form")) {
        return Status::success();
    }
    const json::Value& words = object.get("form");
    if (!words.isArray()) {
        return Error(what + ": \"form\" is a list of words");
    }
    for (size_t i = 0; i < words.size(); ++i) {
        if (!words.asArray()[i].isString()) {
            return Error(what + ": a word of \"form\" is no text");
        }
        if (Status status = addFormWord(form, words.asArray()[i].asString()); !status) {
            return Error(what + ": " + status.error().message);
        }
    }
    return Status::success();
}

/// The six paths of "faces", each a picture file the replay reads.
Status takeFaces(const json::Value& object, const std::string& what, EditRequest& request)
{
    const json::Value& faces = object.get("faces");
    if (!faces.isArray() || faces.size() != 6) {
        return Error(what + ": \"faces\" names six pictures, +X, -X, +Y, -Y, +Z, -Z");
    }
    for (size_t i = 0; i < faces.size(); ++i) {
        if (!faces.asArray()[i].isString()) {
            return Error(what + ": a face is no path");
        }
        auto face = std::make_shared<TexturePicture>();
        face->path = faces.asArray()[i].asString();
        request.faces.push_back(std::move(face));
    }
    return Status::success();
}

/// {"texture": "<chunk>", "picture": "<path>"}, {"texture": "<chunk>",
/// "from": {"pack": "<path>", "chunk": "<chunk>"}} or {"texture": "<chunk>",
/// "faces": [six paths]}, with "form" when one was asked; the pictures are
/// read by the replay.
Result<EditRequest> textureRequestOf(const json::Value& object, const std::string& what)
{
    EditRequest request;
    request.kind = EditRequest::Kind::Texture;
    Result<std::string> chunk = stringMember(object, "texture", what);
    if (!chunk) {
        return chunk.error();
    }
    request.locator = EditLocator::record(std::move(*chunk));
    if (Status status = takeForm(object, what, request.form); !status) {
        return status.error();
    }
    const int sources = (object.has("picture") ? 1 : 0) + (object.has("from") ? 1 : 0) + (object.has("faces") ? 1 : 0);
    if (sources != 1) {
        return Error(what + " names its picture by \"picture\" (a file), \"from\" (a texture of the game) or "
                            "\"faces\" (six files), one of them");
    }
    if (object.has("faces")) {
        Status status = takeFaces(object, what, request);
        return status ? Result<EditRequest>(std::move(request)) : Result<EditRequest>(status.error());
    }
    auto picture = std::make_shared<TexturePicture>();
    if (object.has("picture")) {
        Result<std::string> path = stringMember(object, "picture", what);
        if (!path) {
            return path.error();
        }
        picture->path = std::move(*path);
    } else {
        picture->origin = TexturePicture::Origin::Texture;
        if (Status status = textsOf(object.get("from"), {{"pack", &picture->pack}, {"chunk", &picture->chunk}}, what);
            !status) {
            return status.error();
        }
    }
    request.picture = std::move(picture);
    return request;
}

/// {"slot": "<material>", "field": "<id>", "texture": {"chunk": ..., "name":
/// ..., "pack": ...}}; a system pack's texture without a name takes it from
/// the installation when the recipe is replayed.
Result<EditRequest> slotRequestOf(const json::Value& object, const std::string& what)
{
    EditRequest request;
    request.kind = EditRequest::Kind::Slot;
    std::string material;
    if (Status status = textsOf(object, {{"slot", &material}, {"field", &request.field}}, what); !status) {
        return status.error();
    }
    request.locator = EditLocator::record(std::move(material));
    const json::Value& texture = object.get("texture");
    if (!texture.isObject()) {
        return Error(what + ": \"texture\" is no object");
    }
    if (Status status = textsOf(texture, {{"chunk", &request.slotTexture.chunk}}, what); !status) {
        return status.error();
    }
    if (Status status =
            presentTextsOf(texture, {{"name", &request.slotTexture.name}, {"pack", &request.slotTexture.pack}}, what);
        !status) {
        return status.error();
    }
    return request;
}

/// {"text": "<key>", "language": "<language>", "value": "<text>"}.
Result<EditRequest> textRequestOf(const json::Value& object, const std::string& what)
{
    if (object.has("add") || object.has("copy") || object.has("remove")) {
        return Error(what + " is a string and another edit at once");
    }
    EditRequest request;
    request.kind = EditRequest::Kind::Text;
    if (Status status = textsOf(
            object, {{"text", &request.key}, {"language", &request.language}, {"value", &request.value.text}}, what);
        !status) {
        return status.error();
    }
    return request;
}

/// {"add": {"template": <id>}, "to": {"group", "position", "id", "rotation",
/// "seed"}}, the group BASE unless named.
Result<EditRequest> addRequestOf(const json::Value& object, const std::string& what)
{
    if (object.has("copy") || object.has("remove")) {
        return Error(what + " is an add and a copy or a removal at once");
    }
    EditRequest request;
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
    if (Status status = presentTextsOf(
            to, {{"group", &request.locator.group}, {"position", &request.position}, {"rotation", &request.rotation}},
            what);
        !status) {
        return status.error();
    }
    Result<std::optional<u64>> id = presentNumberOf(to, "id", what, 0xFFFFFFFFu);
    if (!id) {
        return id.error();
    }
    request.newId = id->has_value() ? static_cast<u32>(**id) : request.newId;
    Result<std::optional<u64>> seed = presentNumberOf(to, "seed", what, 255);
    if (!seed) {
        return seed.error();
    }
    request.seed = seed->has_value() ? static_cast<int>(**seed) : request.seed;
    return request;
}

/// The "to" of a copy: "id", "chunk", "position", "keepName".
Status takeCopyTarget(const json::Value& to, const std::string& what, EditRequest& request)
{
    if (!to.isObject()) {
        return Error(what + ": \"to\" is not an object");
    }
    Result<std::optional<u64>> id = presentNumberOf(to, "id", what, 0xFFFFFFFFu);
    if (!id) {
        return id.error();
    }
    request.newId = id->has_value() ? static_cast<u32>(**id) : request.newId;
    if (Status status = presentTextsOf(
            to, {{"chunk", &request.newChunk}, {"position", &request.position}, {"name", &request.newName}}, what);
        !status) {
        return status;
    }
    if (to.has("keepName")) {
        if (!to.get("keepName").isBool()) {
            return Error(what + ": \"keepName\" is true or false");
        }
        request.keepName = to.get("keepName").asBool();
    }
    return Status::success();
}

/// {"copy": {<locator>}, "to": {...}} or {"remove": {<locator>}}.
Result<EditRequest> copyOrRemoveRequestOf(const json::Value& object, const std::string& what)
{
    const bool copy = object.has("copy");
    if (copy && object.has("remove")) {
        return Error(what + " is a copy and a removal at once");
    }
    EditRequest request;
    request.kind = copy ? EditRequest::Kind::Copy : EditRequest::Kind::Remove;
    Result<EditLocator> locator = locatorOf(object.get(copy ? "copy" : "remove"), what, false);
    if (!locator) {
        return locator.error();
    }
    request.locator = std::move(*locator);
    const json::Value& to = object.get("to");
    if (copy && !to.isNull()) {
        if (Status status = takeCopyTarget(to, what, request); !status) {
            return status.error();
        }
    }
    return request;
}

/// The value of a field set: the text as typed, or with "file" the bytes of
/// a file, stored as UTF-8 text or as hex digits.
Result<EditValue> valueOf(const json::Value& source, std::string value, const std::string& what)
{
    EditValue out;
    if (source.isNull()) {
        out.text = std::move(value);
    } else if (source.isString() && source.asString() == "text") {
        out.text = std::move(value);
        out.fromFile = true;
    } else if (source.isString() && source.asString() == "hex") {
        Result<std::string> raw = bytesOfHex(value);
        if (!raw) {
            return Error(what + ": " + raw.error().message);
        }
        out.text = std::move(*raw);
        out.fromFile = true;
    } else {
        return Error(what + ": \"file\" is \"text\" or \"hex\"");
    }
    return out;
}

/// {<locator>, "field": "<path>", "value": "<text>"}, a walk without the field.
Result<EditRequest> setRequestOf(const json::Value& object, const std::string& what)
{
    EditRequest request;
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
    Result<EditValue> typed = valueOf(object.get("file"), std::move(*value), what);
    if (!typed) {
        return typed.error();
    }
    request.value = std::move(*typed);
    return request;
}

} // namespace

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
    return editJson(edit, PictureNamer());
}

json::Value editJson(const SessionEdit& edit, const PictureNamer& names)
{
    if (edit.isBatch()) {
        return batchJson(edit, names);
    }
    const EditRequest& request = edit.request;
    switch (request.kind) {
    case EditRequest::Kind::Texture: return textureJson(request, names);
    case EditRequest::Kind::Slot: return slotJson(request);
    case EditRequest::Kind::Text: return textJson(request);
    case EditRequest::Kind::Script: return scriptJson(request);
    case EditRequest::Kind::Add: return addJson(request);
    case EditRequest::Kind::Copy:
    case EditRequest::Kind::Remove: return copyOrRemoveJson(request);
    case EditRequest::Kind::Set: break;
    }
    return setJson(request);
}

Result<EditRequest> requestOf(const json::Value& object, const std::string& what)
{
    if (!object.isObject()) {
        return Error(what + " is not an object");
    }
    if (object.has("text")) {
        return textRequestOf(object, what);
    }
    if (object.has("script")) {
        return scriptRequestOf(object, what);
    }
    if (object.has("slot")) {
        return slotRequestOf(object, what);
    }
    if (object.has("texture")) {
        return textureRequestOf(object, what);
    }
    if (object.has("add")) {
        return addRequestOf(object, what);
    }
    if (object.has("copy") || object.has("remove")) {
        return copyOrRemoveRequestOf(object, what);
    }
    return setRequestOf(object, what);
}

} // namespace th::lab::edit_json
