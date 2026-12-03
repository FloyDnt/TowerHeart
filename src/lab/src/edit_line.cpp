#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit_line.hpp>
#include <th/lab/edit_session.hpp>
#include <th/map/map.hpp>
#include <th/text/localisation.hpp>

#include <charconv>
#include <optional>

namespace th::lab {

namespace {

constexpr std::string_view kRecordPrefix = "record=";
constexpr std::string_view kEntityPrefix = "entity=";
constexpr std::string_view kWalkPrefix = "walk=";
constexpr std::string_view kGroupPrefix = "group=";
constexpr std::string_view kTextPrefix = "text=";
constexpr std::string_view kScriptPrefix = "script=";
constexpr std::string_view kTexturePrefix = "texture=";
constexpr std::string_view kSlotPrefix = "slot=";

/// The first space of `text` outside the record name of a walk step, from the
/// double or single quote behind a # to the next of the same: a walk step
/// #"SlaveCamp - Halfling" stays one word of the line. A quote anywhere else
/// is a character of its word.
size_t wordEnd(std::string_view text)
{
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (quote != 0) {
            quote = text[i] == quote ? char{0} : quote;
        } else if (text[i] == ' ') {
            return i;
        } else if ((text[i] == '"' || text[i] == '\'') && i > 0 && text[i - 1] == '#') {
            quote = text[i];
        }
    }
    return std::string_view::npos;
}

/// A decimal number of the whole of `digits` up to `high`; none when the
/// digits are empty, hold anything else or name more.
std::optional<u64> wholeNumber(std::string_view digits, u64 high)
{
    u64 value = 0;
    const char* end = digits.data() + digits.size();
    const std::from_chars_result parsed = std::from_chars(digits.data(), end, value);
    if (digits.empty() || parsed.ec != std::errc() || parsed.ptr != end || value > high) {
        return std::nullopt;
    }
    return value;
}

/// "text=<key> <language> <text>": the key runs to the first word that names
/// a language, since a tag may hold spaces.
Result<EditRequest> textLine(std::string_view first, EditLineReader& line)
{
    EditRequest request;
    request.kind = EditRequest::Kind::Text;
    request.key = std::string(first.substr(kTextPrefix.size()));
    for (std::string_view word = line.word();; word = line.word()) {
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
    request.value.text = std::string(line.rest());
    return request;
}

/// One word of an add line into the request.
Status addPart(std::string_view word, EditRequest& request)
{
    if (str::startsWith(word, "template=")) {
        const std::optional<u64> value = wholeNumber(word.substr(9), 0xFFFFFFFFu);
        if (!value || *value == 0) {
            return Error(str::format("{} is no global id: template= takes a number above zero", word));
        }
        request.templateId = static_cast<u32>(*value);
    } else if (str::startsWith(word, "position=")) {
        request.position = std::string(word.substr(9));
    } else if (str::startsWith(word, kGroupPrefix) && word.size() > kGroupPrefix.size()) {
        request.locator.group = std::string(word.substr(kGroupPrefix.size()));
    } else if (str::startsWith(word, "id=")) {
        const std::optional<u64> value = wholeNumber(word.substr(3), 0xFFFFFFFFu);
        if (!value || *value == 0) {
            return Error(str::format("{} is no id: id= takes a number above zero", word));
        }
        request.newId = static_cast<u32>(*value);
    } else if (str::startsWith(word, "rotation=")) {
        request.rotation = std::string(word.substr(9));
    } else if (str::startsWith(word, "seed=")) {
        const std::optional<u64> value = wholeNumber(word.substr(5), 255);
        if (!value) {
            return Error(str::format("{} is no seed: seed= takes a number from 0 to 255", word));
        }
        request.seed = static_cast<int>(*value);
    } else {
        return Error(str::format("{} is no part of an add: template=<global id>, position=<x,y,z>, group=<name>, "
                                 "id=<id>, rotation=<x,y,z,w>, seed=<0..255>",
                                 word));
    }
    return Status::success();
}

/// "add template=<global id> position=<x,y,z> [group=<name>] [id=<id>]
/// [rotation=<x,y,z,w>] [seed=<0..255>]": words without spaces.
Result<EditRequest> addLine(EditLineReader& line)
{
    EditRequest request;
    request.kind = EditRequest::Kind::Add;
    request.locator = EditLocator::ofGroup(map::kBaseGroupName);
    for (std::string_view word = line.word(); !word.empty(); word = line.word()) {
        if (Status status = addPart(word, request); !status) {
            return status.error();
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

/// One word of a copy or a removal line into the request; `located` says
/// whether a word before it named the entity or the record.
Status copyPart(std::string_view first, std::string_view word, EditRequest& request, bool& located)
{
    const bool copy = request.kind == EditRequest::Kind::Copy;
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
    } else if (copy && str::startsWith(word, "position=")) {
        request.position = std::string(word.substr(9));
    } else if (copy && str::startsWith(word, "chunk=")) {
        request.newChunk = std::string(word.substr(6));
    } else if (copy && str::startsWith(word, "name=")) {
        request.newName = std::string(word.substr(5));
    } else if (copy && str::startsWith(word, "id=")) {
        const std::optional<u64> id = wholeNumber(word.substr(3), 0xFFFFFFFFu);
        if (!id || *id == 0) {
            return Error(str::format("{} is no id: id= takes a number above zero", word));
        }
        request.newId = static_cast<u32>(*id);
    } else if (copy && word == "keep-name") {
        request.keepName = true;
    } else {
        return Error(str::format("{} is no part of a {}: entity=<id> or record=<chunk>{}", word, first,
                                 copy ? ", position=<x,y,z>, chunk=<chunk>, name=<name>, id=<id>, keep-name" : ""));
    }
    return Status::success();
}

/// "copy entity=<id> [position=<x,y,z>] [id=<new id>] [keep-name]", "copy
/// record=<chunk> [chunk=<new chunk>] [id=<global id>]", "remove
/// entity=<id>", "remove record=<chunk>": words without spaces.
Result<EditRequest> copyOrRemoveLine(std::string_view first, EditLineReader& line)
{
    EditRequest request;
    request.kind = first == "copy" ? EditRequest::Kind::Copy : EditRequest::Kind::Remove;
    bool located = false;
    for (std::string_view word = line.word(); !word.empty(); word = line.word()) {
        if (Status status = copyPart(first, word, request, located); !status) {
            return status.error();
        }
    }
    if (!located) {
        return Error(str::format("{} names no entity or record: entity=<id> or record=<chunk>", first));
    }
    return request;
}

/// The value of a field line, the rest of the line as typed: "@<path>" the
/// bytes of that file, "@@" in front of a text that starts with "@".
Result<EditValue> valueOfLine(std::string_view rest)
{
    EditValue value;
    if (rest.size() > 1 && rest[0] == '@' && rest[1] == '@') {
        value.text = std::string(rest.substr(1));
    } else if (!rest.empty() && rest[0] == '@') {
        const std::string_view path = rest.substr(1);
        if (!str::isUtf8(path)) {
            return Error("the path of the value file is not UTF-8 text");
        }
        Result<Bytes> bytes = file::readAll(file::fromUtf8(path));
        if (!bytes) {
            return bytes.error();
        }
        value.text.assign(bytes->begin(), bytes->end());
        value.fromFile = true;
    } else {
        value.text = std::string(rest);
    }
    return value;
}

/// "script=<name> <source>": the source as typed, or "@<path>" the text of a
/// file, without a byte order mark in front, read as Windows-1252 when it is
/// not UTF-8.
Result<EditRequest> scriptLine(std::string_view first, EditLineReader& line)
{
    EditRequest request;
    request.kind = EditRequest::Kind::Script;
    request.script = std::string(first.substr(kScriptPrefix.size()));
    if (request.script.empty()) {
        return Error("script names no script: script=<name> <source> or script=<name> @<file>");
    }
    Result<EditValue> value = valueOfLine(line.rest());
    if (!value) {
        return value.error();
    }
    request.value.text =
        value->fromFile ? str::utf8FromFileBytes(str::withoutUtf8ByteOrderMark(value->text)) : std::move(value->text);
    return request;
}

/// The words of a form in front of the picture of a texture line.
Status takeFormWords(EditLineReader& line, TextureForm& form)
{
    for (;;) {
        EditLineReader peek = line;
        const std::string_view word = peek.word();
        const bool formWord = str::startsWith(word, "size=") || str::startsWith(word, "format=") ||
                              str::startsWith(word, "levels=") || str::startsWith(word, "normal=");
        if (!formWord) {
            return Status::success();
        }
        if (Status status = addFormWord(form, word); !status) {
            return status;
        }
        line = peek;
    }
}

/// One picture file read here; its path as typed.
Result<std::shared_ptr<const TexturePicture>> pictureFileOf(std::string_view path)
{
    if (path.empty() || !str::isUtf8(path)) {
        return Error("the path of the picture file is empty or not UTF-8 text");
    }
    Result<TexturePicture> picture = readPictureFile(file::fromUtf8(path), std::string(path));
    if (!picture) {
        return picture.error();
    }
    return std::make_shared<const TexturePicture>(std::move(*picture));
}

/// "faces=@<file>|@<file>|...": the six faces of a cube map, +X to -Z. The bar
/// stands between them since no path of a file holds one.
Status takeFaceFiles(std::string_view faces, EditRequest& request)
{
    for (const std::string& part : str::split(faces, '|')) {
        if (part.empty() || part.front() != '@') {
            return Error(str::format("{} is no face: faces=@<file>|@<file>|... six times", part));
        }
        Result<std::shared_ptr<const TexturePicture>> face = pictureFileOf(std::string_view(part).substr(1));
        if (!face) {
            return face.error();
        }
        request.faces.push_back(std::move(*face));
    }
    if (request.faces.size() != 6) {
        return Error(str::format("a cube map takes six faces, +X, -X, +Y, -Y, +Z, -Z; {} given", request.faces.size()));
    }
    return Status::success();
}

/// "texture=<chunk> [form words] @<file>": the picture file read here, the
/// whole rest of the line its path; "texture=<chunk> faces=@<file>|...": the
/// six faces of a cube map; "texture=<chunk> [form words] <pack>|<chunk>": a
/// texture of the game, read by loadGameTexture().
Result<EditRequest> textureLine(std::string_view first, EditLineReader& line)
{
    EditRequest request;
    request.kind = EditRequest::Kind::Texture;
    request.locator = EditLocator::record(std::string(first.substr(kTexturePrefix.size())));
    if (Status status = takeFormWords(line, request.form); !status) {
        return status.error();
    }
    const std::string_view source = line.rest();
    if (request.locator.chunk.empty() || source.empty()) {
        return Error("texture names no texture or no picture: texture=<chunk> [size=picture] [format=<format>] "
                     "[levels=whole|top] [normal=turn] @<picture file>, faces=@<file>|... or <pack>|<chunk>");
    }
    if (str::startsWith(source, "faces=")) {
        if (Status status = takeFaceFiles(source.substr(6), request); !status) {
            return status.error();
        }
        return request;
    }
    if (source.front() == '@') {
        Result<std::shared_ptr<const TexturePicture>> picture = pictureFileOf(source.substr(1));
        if (!picture) {
            return picture.error();
        }
        request.picture = std::move(*picture);
        return request;
    }
    const size_t bar = source.rfind('|');
    if (bar == std::string_view::npos || bar == 0 || bar + 1 == source.size()) {
        return Error(str::format("{} is no picture: @<picture file> or <pack>|<chunk>", source));
    }
    auto picture = std::make_shared<TexturePicture>();
    picture->origin = TexturePicture::Origin::Texture;
    picture->pack = std::string(source.substr(0, bar));
    picture->chunk = std::string(source.substr(bar + 1));
    request.picture = std::move(picture);
    return request;
}

/// "slot=<material> <field or role> <chunk>" for a texture of the pack, or
/// "... <pack>|<chunk>" for a texture of a system pack.
Result<EditRequest> slotLine(std::string_view first, EditLineReader& line)
{
    EditRequest request;
    request.kind = EditRequest::Kind::Slot;
    request.locator = EditLocator::record(std::string(first.substr(kSlotPrefix.size())));
    request.field = std::string(line.word());
    const std::string_view texture = line.rest();
    if (request.locator.chunk.empty() || request.field.empty() || texture.empty()) {
        return Error("slot names no material, slot or texture: slot=<material chunk> <field or role> <texture "
                     "chunk> or <pack>|<chunk>");
    }
    const size_t bar = texture.rfind('|');
    if (bar == std::string_view::npos) {
        request.slotTexture.chunk = std::string(texture);
        return request;
    }
    if (bar == 0 || bar + 1 == texture.size()) {
        return Error(str::format("{} is no texture: <chunk> or <pack>|<chunk>", texture));
    }
    request.slotTexture.pack = std::string(texture.substr(0, bar));
    request.slotTexture.chunk = std::string(texture.substr(bar + 1));
    return request;
}

/// "<locator> <field> <value>", or "walk=<path> <value>" with the field the
/// path names.
Result<EditRequest> fieldLine(std::string_view first, EditLineReader& line)
{
    EditRequest request;
    Result<EditLocator> locator = EditLocator::parse(first);
    if (!locator) {
        return locator.error();
    }
    request.locator = std::move(*locator);
    if (request.locator.kind != EditLocator::Kind::Walk) {
        request.field = std::string(line.word());
        if (request.field.empty()) {
            return Error("no field follows " + request.locator.text());
        }
    }
    Result<EditValue> value = valueOfLine(line.rest());
    if (!value) {
        return value.error();
    }
    request.value = std::move(*value);
    return request;
}

} // namespace

std::string_view EditLineReader::word()
{
    while (!m_rest.empty() && m_rest.front() == ' ') {
        m_rest.remove_prefix(1);
    }
    const size_t space = wordEnd(m_rest);
    const std::string_view out = m_rest.substr(0, space);
    m_rest.remove_prefix(space == std::string_view::npos ? m_rest.size() : space + 1);
    return out;
}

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

std::string lineHead(const EditRequest& request)
{
    switch (request.kind) {
    case EditRequest::Kind::Script: return std::string(kScriptPrefix) + request.script;
    case EditRequest::Kind::Text: return std::string(kTextPrefix) + request.key;
    default: return request.locator.text();
    }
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

Result<EditRequest> parseEditRequest(std::string_view text)
{
    EditLineReader line(text);
    const std::string_view first = line.word();
    if (str::startsWith(first, kTextPrefix)) {
        return textLine(first, line);
    }
    if (str::startsWith(first, kScriptPrefix)) {
        return scriptLine(first, line);
    }
    if (str::startsWith(first, kTexturePrefix)) {
        return textureLine(first, line);
    }
    if (str::startsWith(first, kSlotPrefix)) {
        return slotLine(first, line);
    }
    if (first == "add") {
        return addLine(line);
    }
    if (first == "copy" || first == "remove") {
        return copyOrRemoveLine(first, line);
    }
    return fieldLine(first, line);
}

} // namespace th::lab
