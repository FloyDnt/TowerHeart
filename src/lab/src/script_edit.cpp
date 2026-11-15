#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/container/writer.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/strings.hpp>
#include <th/lab/script_edit.hpp>
#include <th/map/map.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/compile.hpp>

#include <cstring>
#include <utility>

namespace th::lab {

namespace {

using container::Entry;
using container::List;

/// The fields of a block {21 source lines, 22 size, 23 byte code}.
constexpr u32 kSourceLines = 21;
constexpr u32 kCodeSize = 22;
constexpr u32 kByteCode = 23;

/// Field 30 of a script record of a map holds its block, field 20 of the block its name.
constexpr u32 kMapScriptBlock = 30;
constexpr u32 kMapScriptName = 20;

/// The four class bytes in front of the list of a record.
constexpr u64 kRecordPrefix = 4;

std::string stringOf(ByteSpan file, const List& list, u32 id)
{
    const Entry* entry = list.find(id);
    if (entry == nullptr) {
        return {};
    }
    try {
        return str::utf8FromFileBytes(container::readLengthString(file, *entry));
    } catch (const ReadError&) {
        return {};
    }
}

/// Field 21 as text, the way the readers of the maps and the packs join it.
std::string sourceText(ByteSpan file, const Entry& entry)
{
    std::string out;
    try {
        ByteReader r = container::readerFor(file, entry);
        const i32 lines = r.i32v();
        for (i32 i = 0; i < lines; ++i) {
            const i32 length = r.i32v();
            if (length < 0) {
                break;
            }
            if (i != 0) {
                out += '\n';
            }
            out += str::utf8FromFileBytes(asText(r.bytes(static_cast<u64>(length))));
        }
    } catch (const ReadError&) {
        return out;
    }
    return out;
}

/// The scripts of item 25 of a map: `25 -> [n] -> list of records`, each
/// record keeping its block in field 30; the number counts every record with
/// a block, as the map reader lists them.
void addMapScripts(const EditableFile& file, std::vector<FileScript>& out)
{
    const ByteSpan bytes = file.bytes();
    const Entry* item = file.tops.size() == 2 ? file.tops[1].find(map::mapItem::kScripts) : nullptr;
    if (item == nullptr) {
        return;
    }
    const std::optional<List> outer = container::parseList(bytes, *item);
    if (!outer) {
        return;
    }
    size_t index = 0;
    for (const Entry& wrapper : outer->entries) {
        const std::optional<List> records = container::parseList(bytes, wrapper);
        for (const Entry& entry : records ? records->entries : std::vector<Entry>{}) {
            const std::optional<container::Record> record = container::parseRecord(bytes, entry);
            const Entry* body = record ? record->list.find(kMapScriptBlock) : nullptr;
            const std::optional<List> block = body ? container::parseList(bytes, *body) : std::nullopt;
            if (!block) {
                continue;
            }
            const size_t number = index++;
            const Entry* code = block->find(kByteCode);
            if (code == nullptr || code->size() == 0) {
                continue;
            }
            FileScript script;
            script.name = stringOf(bytes, *block, kMapScriptName);
            script.index = number;
            script.place = ScriptPlace::MapRecord;
            script.record = entry.data;
            script.block = std::to_string(kMapScriptBlock);
            script.bytecode = code->data;
            if (const Entry* lines = block->find(kSourceLines)) {
                script.stored = sourceText(bytes, *lines);
            }
            out.push_back(std::move(script));
        }
    }
}

/// The chunks of one record of a pack, found in its bytes: the field that
/// holds the block depends on the class of the record.
void addRecordScripts(ByteSpan file, Span record, const FileScript& like, std::vector<FileScript>& out)
{
    const ByteSpan bytes = file.subspan(static_cast<size_t>(record.offset), static_cast<size_t>(record.size()));
    size_t index = 0;
    for (const project::RecordChunk& chunk : project::recordChunks(bytes)) {
        FileScript script = like;
        script.index = index++;
        script.record = record;
        script.block = chunk.path;
        script.bytecode = Span{record.offset + chunk.span.offset, record.offset + chunk.span.end};
        if (!chunk.storedSpan.empty()) {
            script.stored = chunk.stored;
        }
        out.push_back(std::move(script));
    }
}

ScriptPlace campaignPlace(std::string_view path)
{
    if (path.starts_with("70/92/")) {
        return ScriptPlace::Buyable;
    }
    if (path.starts_with("70/98/")) {
        return ScriptPlace::DebugCommand;
    }
    return ScriptPlace::QuestCopy;
}

void addPackScripts(const EditableFile& file, std::vector<FileScript>& out)
{
    const ByteSpan bytes = file.bytes();
    for (const Entry& item : file.tops.front().entries) {
        for (const container::AssetRecord& record : container::recordsInItem(bytes, item)) {
            FileScript like;
            like.name = record.chunk;
            like.title = record.name;
            like.place = ScriptPlace::Template;
            addRecordScripts(bytes, record.span, like, out);
        }
    }
    // the campaign records of the system pack lie outside the lists of records
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(bytes.begin(), bytes.end()));
    if (!pack) {
        return;
    }
    for (const project::PackScriptRecord& record : project::packScriptRecords(*pack)) {
        FileScript like;
        like.name = record.path;
        like.title = record.name;
        like.place = campaignPlace(record.path);
        addRecordScripts(bytes, record.span, like, out);
    }
}

/// A step of a block path, a field id in decimal.
std::optional<u32> fieldIdOf(std::string_view step)
{
    if (step.empty() || step.size() > 9 || step.find_first_not_of("0123456789") != std::string_view::npos) {
        return std::nullopt;
    }
    u32 id = 0;
    for (const char c : step) {
        id = id * 10 + static_cast<u32>(c - '0');
    }
    return id;
}

/// The steps from the list of the record down to the entry of the block.
Result<FieldPlace> blockPlace(const EditableFile& file, const FileScript& script)
{
    const Scope scope = file.kind == container::FileKind::MapFile ? Scope::Map : Scope::Pack;
    Result<RecordPlace> record = findRecord(file, script.record, scope);
    if (!record) {
        return record.error();
    }
    FieldPlace place;
    place.top = record->top;
    place.route = record->route;
    place.path = script.block;
    std::optional<List> list =
        container::parseList(file.bytes(), Span{script.record.offset + kRecordPrefix, script.record.end});
    for (const std::string& step : str::split(script.block, '/')) {
        const std::optional<u32> id = fieldIdOf(step);
        const Entry* entry = list && id ? list->find(*id) : nullptr;
        if (entry == nullptr) {
            return Error(str::format("the record holds no block at {}", script.block));
        }
        place.route.push_back(RouteStep{static_cast<size_t>(entry - list->entries.data()), 0});
        list = container::parseList(file.bytes(), *entry);
    }
    return place;
}

/// The block (a list of its own) with the entry `id` holding `bytes`.
Result<Bytes> blockWith(ByteSpan block, u32 id, ByteSpan bytes)
{
    std::optional<List> list = container::parseList(block, Span{0, block.size()});
    if (!list) {
        return Error("the block of the chunk is no list");
    }
    const Entry* entry = list->find(id);
    if (entry == nullptr) {
        return Error(str::format("the block of the chunk has no field {}", id));
    }
    const size_t index = static_cast<size_t>(entry - list->entries.data());
    const container::ChainStep step{std::move(*list), index};
    Result<container::EntryReplacement> replaced = container::editEntryInBareList(
        block, std::span(&step, 1), container::EntryEdit{container::EntryEditKind::Replace, 0, bytes});
    if (!replaced) {
        return replaced.error();
    }
    return std::move(replaced->bytes);
}

Bytes u32Bytes(u32 value)
{
    Bytes out(4);
    std::memcpy(out.data(), &value, 4);
    return out;
}

} // namespace

const char* scriptPlaceName(ScriptPlace place)
{
    switch (place) {
    case ScriptPlace::MapRecord: return "map record";
    case ScriptPlace::Template: return "template";
    case ScriptPlace::Buyable: return "buyable";
    case ScriptPlace::DebugCommand: return "debug command";
    case ScriptPlace::QuestCopy: return "quest copy";
    }
    return "?";
}

std::optional<std::string> scriptPlaceRefusal(ScriptPlace place)
{
    if (place == ScriptPlace::QuestCopy) {
        return std::string("the quest scripts live twice, in System_Quests.spf and in its copy at 70/99 of "
                           "System.psp, and which copy the game reads is not known");
    }
    return std::nullopt;
}

std::vector<FileScript> scriptsOf(const EditableFile& file)
{
    std::vector<FileScript> out;
    if (file.kind == container::FileKind::MapFile) {
        addMapScripts(file, out);
    } else if (file.kind == container::FileKind::ResourcePack) {
        addPackScripts(file, out);
    }
    return out;
}

std::vector<std::string> sourceLines(std::string_view text)
{
    std::vector<std::string> lines;
    if (text.empty()) {
        return lines;
    }
    for (std::string& line : str::split(text, '\n')) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
    }
    // the line feed that ends a text ends its last line; no source of the
    // game keeps an empty last line
    if (text.back() == '\n') {
        lines.pop_back();
    }
    return lines;
}

Result<Bytes> sourceLinesBytes(const std::vector<std::string>& lines)
{
    ByteWriter out;
    out.i32v(static_cast<i32>(lines.size()));
    for (size_t i = 0; i < lines.size(); ++i) {
        Result<std::string> raw = str::windows1252FromUtf8(lines[i]);
        if (!raw) {
            return Error(str::format("line {}: {}", i + 1, raw.error().message));
        }
        out.i32v(static_cast<i32>(raw->size()));
        out.bytes(asBytes(*raw));
    }
    return out.take();
}

Result<container::EntryReplacement> writeChunk(const EditableFile& file, const FileScript& script, ByteSpan bytecode,
                                               const std::optional<std::vector<std::string>>& source)
{
    Result<FieldPlace> place = blockPlace(file, script);
    if (!place) {
        return place.error();
    }
    Result<std::vector<container::ChainStep>> chain = chainOf(file, *place);
    if (!chain) {
        return chain.error();
    }
    const Entry& entry = chain->back().list.entries[chain->back().entry];
    const ByteSpan stored =
        file.bytes().subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
    const std::optional<List> fields = container::parseList(stored, Span{0, stored.size()});
    const Entry* size = fields ? fields->find(kCodeSize) : nullptr;
    if (size == nullptr || size->size() != 4 || !fields->has(kByteCode)) {
        return Error(str::format("the block at {} has no field 22 of four bytes and 23", script.block));
    }
    Result<Bytes> block = blockWith(stored, kByteCode, bytecode);
    if (block) {
        block = blockWith(*block, kCodeSize, u32Bytes(static_cast<u32>(bytecode.size())));
    }
    if (block && source && fields->has(kSourceLines)) {
        Result<Bytes> lines = sourceLinesBytes(*source);
        block = lines ? blockWith(*block, kSourceLines, *lines) : Result<Bytes>(lines.error());
    }
    if (!block) {
        return block.error();
    }
    return replaceAt(file, *place, *block);
}

namespace {

/// A name as a request gives it: the name of the script, and the chunk of
/// its record when "#<n>" stands behind it.
struct ScriptName
{
    std::string_view name;
    std::optional<size_t> chunk;
};

ScriptName splitName(std::string_view text)
{
    const size_t hash = text.rfind('#');
    if (hash == std::string_view::npos || hash + 1 == text.size() || hash + 4 < text.size() ||
        text.find_first_not_of("0123456789", hash + 1) != std::string_view::npos) {
        return {text, std::nullopt};
    }
    return {text.substr(0, hash), static_cast<size_t>(std::stoul(std::string(text.substr(hash + 1))))};
}

/// The script answers to `name`: on a map its record name or its number, in a
/// pack its chunk, its path or the name of its record.
bool answersTo(const FileScript& script, std::string_view name)
{
    if (str::iequals(script.name, name) || (!script.title.empty() && str::iequals(script.title, name))) {
        return true;
    }
    return script.place == ScriptPlace::MapRecord && !name.empty() &&
           name.find_first_not_of("0123456789") == std::string_view::npos && name.size() < 10 &&
           std::stoul(std::string(name)) == script.index;
}

std::vector<FileScript> scriptsAnswering(const EditableFile& file, std::string_view name)
{
    std::vector<FileScript> out;
    for (FileScript& script : scriptsOf(file)) {
        if (answersTo(script, name)) {
            out.push_back(std::move(script));
        }
    }
    return out;
}

/// The one chunk of `found` the request picks.
Result<FileScript> pickChunk(std::vector<FileScript> found, std::string_view name, std::optional<size_t> chunk)
{
    for (const FileScript& script : found) {
        if (script.record.offset != found.front().record.offset) {
            return Error(str::format("{} records answer to {}: name one by its chunk, its path or its number",
                                     found.size(), name));
        }
    }
    if (chunk) {
        if (*chunk >= found.size()) {
            return Error(str::format("{} holds {} chunks; #{} names none of them", name, found.size(), *chunk));
        }
        return std::move(found[*chunk]);
    }
    if (found.size() > 1) {
        return Error(str::format("{} holds {} chunks: name one with #0 to #{}", name, found.size(), found.size() - 1));
    }
    return std::move(found.front());
}

std::string withoutCarriageReturns(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (!(text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')) {
            out.push_back(text[i]);
        }
    }
    return out;
}

/// The line count field 21 of the block of `script` holds.
std::optional<size_t> storedLineCount(const FileScript& script)
{
    if (!script.stored) {
        return std::nullopt;
    }
    return sourceLines(*script.stored).size();
}

} // namespace

Result<FileScript> findScript(const EditableFile& file, std::string_view name)
{
    std::vector<FileScript> found = scriptsAnswering(file, name);
    ScriptName asked{name, std::nullopt};
    if (found.empty()) {
        asked = splitName(name);
        if (asked.chunk) {
            found = scriptsAnswering(file, asked.name);
        }
    }
    if (found.empty()) {
        return Error(file.kind == container::FileKind::MapFile
                         ? str::format("no script of the map answers to {}: a record of item 25 is named by its "
                                       "name or its number",
                                       name)
                         : str::format("no script of the file answers to {}", name));
    }
    return pickChunk(std::move(found), asked.name, asked.chunk);
}

Result<ScriptWrite> writeScript(const EditableFile& file, std::string_view name, std::string_view source)
{
    Result<FileScript> script = findScript(file, name);
    if (!script) {
        return script.error();
    }
    if (std::optional<std::string> refusal = scriptPlaceRefusal(script->place)) {
        return Error(str::format("{} is a script of a {}: {}", name, scriptPlaceName(script->place), *refusal));
    }
    const ByteSpan stored = file.bytes().subspan(static_cast<size_t>(script->bytecode.offset),
                                                 static_cast<size_t>(script->bytecode.size()));
    const Result<script::LuaChunk> chunk = script::parseChunk(stored);
    const std::string text = withoutCarriageReturns(source);
    script::Compiled compiled = script::compile(text, chunk ? script::numeralsOf(*chunk) : script::Numerals::Game);
    if (!compiled) {
        return Error(compiled.error->text());
    }
    ScriptWrite out;
    if (script->stored) {
        out.newLines = sourceLines(text).size();
    }
    Result<container::EntryReplacement> written =
        writeChunk(file, *script, compiled.bytecode, script->stored ? std::optional(sourceLines(text)) : std::nullopt);
    if (!written) {
        return written.error();
    }
    out.file = std::move(written->bytes);
    out.lists = std::move(written->lists);
    out.oldCode = script->bytecode.size();
    out.newCode = compiled.bytecode.size();
    out.oldLines = storedLineCount(*script);
    out.script = std::move(*script);
    return out;
}

} // namespace th::lab
