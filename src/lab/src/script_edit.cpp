#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/container/writer.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/strings.hpp>
#include <th/lab/script_edit.hpp>
#include <th/map/map.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/compile.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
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
            script.selector = script.name;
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

/// A record of item 25 is named by its number where another record carries
/// its name (in any case, as a name is looked up).
void numberSharedNames(std::vector<FileScript>& scripts)
{
    std::map<std::string, size_t> carried;
    for (const FileScript& script : scripts) {
        carried[str::toLower(script.name)] += 1;
    }
    for (FileScript& script : scripts) {
        if (script.name.empty() || carried[str::toLower(script.name)] > 1) {
            script.selector = std::to_string(script.index);
        }
    }
}

/// The items of the main list of a map that are a script block themselves,
/// in the order of the main list.
constexpr u32 kMapChunkItems[] = {33, 36, 45, 122, 123, 127};

/// The class of a script event of a cutscene, and of a line of a spawner.
constexpr std::array<u8, 4> kScriptEventClass = {97, 6, 70, 0};
constexpr std::array<u8, 4> kSpawnerLineClass = {8, 17, 70, 0};

/// The fields a walk passes: of the main list item 21 the groups (21/20), of
/// a group its entities (32), of an entity its lines (49), of a line its
/// block (20) and the condition in it (25); item 120 the bodies, of a body
/// its tracks (20), of a track its events (34/30), of a script event its block (30).
constexpr u32 kGroupsItem = 21;
constexpr u32 kGroupList = 20;
constexpr u32 kGroupEntities = 32;
constexpr u32 kEntityId = 10;
constexpr u32 kEntityLines = 49;
constexpr u32 kLineBlock = 20;
constexpr u32 kLineCondition = 25;
constexpr u32 kBodiesItem = 120;
constexpr u32 kBodyTracks = 20;
constexpr u32 kTrackEvents = 34;
constexpr u32 kTrackEventList = 30;
constexpr u32 kEventBlock = 30;

/// The records of the list of records at `entry` ({1 -> records} or the
/// records themselves), none where it holds no list of records.
std::vector<container::Record> recordsAt(ByteSpan file, const Entry* entry)
{
    std::vector<container::Record> out;
    const std::optional<List> list =
        entry != nullptr && entry->size() > 1 ? container::parseList(file, *entry) : std::nullopt;
    const std::optional<RecordList> records = list ? recordListAt(file, *list) : std::nullopt;
    for (const Entry& each : records ? records->records.entries : std::vector<Entry>{}) {
        if (std::optional<container::Record> record = container::parseRecord(file, each)) {
            out.push_back(std::move(*record));
        }
    }
    return out;
}

/// The list a field of `list` holds, none for a zero byte or no field.
std::optional<List> listIn(ByteSpan file, const List& list, u32 id)
{
    const Entry* entry = list.find(id);
    return entry != nullptr && entry->size() > 1 ? container::parseList(file, *entry) : std::nullopt;
}

/// The walk step to the record at `place` among siblings named `names`: by
/// its name where no sibling carries it and a quote can hold it, the single
/// quote unless the name holds one; else by its place.
std::string recordStep(const std::vector<std::string>& names, size_t place)
{
    const std::string& name = names[place];
    const bool single = name.find('\'') == std::string::npos;
    const bool quotable = single || name.find('"') == std::string::npos;
    if (!name.empty() && quotable && std::count(names.begin(), names.end(), name) == 1) {
        const char quote = single ? '\'' : '"';
        return std::string("#") + quote + name + quote;
    }
    return "#@" + std::to_string(place);
}

std::vector<std::string> namesOf(ByteSpan file, const std::vector<container::Record>& records)
{
    std::vector<std::string> out;
    for (const container::Record& record : records) {
        out.push_back(recordName(file, record, Scope::Map));
    }
    return out;
}

/// The items of a map that are a script block themselves, by the name the
/// schema gives the item ("scripts36"): a bare number would name a record of
/// item 25.
void addMapChunks(const EditableFile& file, std::vector<FileScript>& out)
{
    const ByteSpan bytes = file.bytes();
    for (const u32 id : kMapChunkItems) {
        const Entry* item = file.tops[1].find(id);
        const std::optional<List> block =
            item != nullptr && item->size() > 1 ? container::parseList(bytes, *item) : std::nullopt;
        const Entry* code = block ? block->find(kByteCode) : nullptr;
        if (code == nullptr || code->size() == 0) {
            continue;
        }
        FileScript script;
        script.name = "item " + std::to_string(id);
        script.selector = "scripts" + std::to_string(id);
        script.place = ScriptPlace::MapChunk;
        script.record = item->data;
        script.blockSpan = item->data;
        script.bytecode = code->data;
        script.item = id;
        if (const Entry* lines = block->find(kSourceLines)) {
            script.stored = sourceText(bytes, *lines);
        }
        out.push_back(std::move(script));
    }
}

/// The script events of one track whose block holds byte code. `along`
/// carries the name of the body in front of the label of the event and the
/// walk down to the list of the events of the track.
struct TrackWalk
{
    std::string body;
    std::string walk;
};

void addTrackEvents(ByteSpan file, const List& track, const TrackWalk& along, std::vector<FileScript>& out)
{
    const std::optional<List> events = listIn(file, track, kTrackEvents);
    const std::vector<container::Record> records = recordsAt(file, events ? events->find(kTrackEventList) : nullptr);
    const std::vector<std::string> labels = namesOf(file, records);
    for (size_t e = 0; e < records.size(); ++e) {
        const Entry* held = records[e].flag == kScriptEventClass ? records[e].list.find(kEventBlock) : nullptr;
        const std::optional<List> block =
            held != nullptr && held->size() > 1 ? container::parseList(file, *held) : std::nullopt;
        const Entry* code = block ? block->find(kByteCode) : nullptr;
        if (code == nullptr || code->size() == 0) {
            continue;
        }
        FileScript script;
        script.name = along.body + " / " + labels[e];
        script.selector = along.walk + "/" + recordStep(labels, e) + "/" + std::to_string(kEventBlock);
        script.place = ScriptPlace::CutsceneEvent;
        script.record = Span{records[e].list.bounds.offset - kRecordPrefix, records[e].list.bounds.end};
        script.block = std::to_string(kEventBlock);
        script.blockSpan = held->data;
        script.bytecode = code->data;
        if (const Entry* lines = block->find(kSourceLines)) {
            script.stored = sourceText(file, *lines);
        }
        out.push_back(std::move(script));
    }
}

/// The script events of the cutscene bodies of item 120.
void addCutsceneEvents(const EditableFile& file, std::vector<FileScript>& out)
{
    const ByteSpan bytes = file.bytes();
    const std::vector<container::Record> bodies = recordsAt(bytes, file.tops[1].find(kBodiesItem));
    const std::vector<std::string> names = namesOf(bytes, bodies);
    for (size_t b = 0; b < bodies.size(); ++b) {
        const std::vector<container::Record> tracks = recordsAt(bytes, bodies[b].list.find(kBodyTracks));
        for (size_t t = 0; t < tracks.size(); ++t) {
            const TrackWalk along{names[b], str::format("{}/{}/{}/#@{}/{}/{}", kBodiesItem, recordStep(names, b),
                                                        kBodyTracks, t, kTrackEvents, kTrackEventList)};
            addTrackEvents(bytes, tracks[t].list, along, out);
        }
    }
}

u32 entityId(ByteSpan file, const container::Record& entity)
{
    const Entry* id = entity.list.find(kEntityId);
    return id != nullptr && id->size() == 4 ? container::readU32(file, *id) : 0;
}

/// The conditions of the lines of one entity: field 25 of the block of a
/// line kept as source lines alone; `prefix` is the walk to the entity. The
/// entity is called by its script name, by its id where it has none.
void addEntityLines(ByteSpan file, const container::Record& entity, const std::string& prefix,
                    std::vector<FileScript>& out)
{
    const std::vector<container::Record> lines = recordsAt(file, entity.list.find(kEntityLines));
    std::string owner = recordName(file, entity, Scope::Map);
    if (owner.empty()) {
        owner = std::to_string(entityId(file, entity));
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::optional<List> line =
            lines[i].flag == kSpawnerLineClass ? listIn(file, lines[i].list, kLineBlock) : std::nullopt;
        const Entry* held = line ? line->find(kLineCondition) : nullptr;
        const std::optional<List> block =
            held != nullptr && held->size() > 1 ? container::parseList(file, *held) : std::nullopt;
        const Entry* text = block && !block->has(kByteCode) ? block->find(kSourceLines) : nullptr;
        if (text == nullptr) {
            continue;
        }
        FileScript script;
        script.name = owner + " / line " + std::to_string(i);
        script.selector = str::format("{}/{}/#@{}/{}/{}", prefix, kEntityLines, i, kLineBlock, kLineCondition);
        script.place = ScriptPlace::EntityCondition;
        script.record = Span{lines[i].list.bounds.offset - kRecordPrefix, lines[i].list.bounds.end};
        script.block = str::format("{}/{}", kLineBlock, kLineCondition);
        script.blockSpan = held->data;
        script.stored = sourceText(file, *text);
        script.entity = entityId(file, entity);
        out.push_back(std::move(script));
    }
}

/// The conditions of the lines of the spawners of every group of item 21.
void addEntityConditions(const EditableFile& file, std::vector<FileScript>& out)
{
    const ByteSpan bytes = file.bytes();
    const std::optional<List> item = listIn(bytes, file.tops[1], kGroupsItem);
    const std::vector<container::Record> groups = recordsAt(bytes, item ? item->find(kGroupList) : nullptr);
    const std::vector<std::string> groupNames = namesOf(bytes, groups);
    for (size_t g = 0; g < groups.size(); ++g) {
        const std::vector<container::Record> entities = recordsAt(bytes, groups[g].list.find(kGroupEntities));
        const std::vector<std::string> names = namesOf(bytes, entities);
        for (size_t n = 0; n < entities.size(); ++n) {
            if (!entities[n].list.has(kEntityLines)) {
                continue;
            }
            const std::string prefix = str::format("{}/{}/{}/{}/{}", kGroupsItem, kGroupList, recordStep(groupNames, g),
                                                   kGroupEntities, recordStep(names, n));
            addEntityLines(bytes, entities[n], prefix, out);
        }
    }
}

/// The chunks of one record of a pack, found in its bytes: the field that
/// holds the block depends on the class of the record.
void addRecordScripts(ByteSpan file, Span record, const FileScript& like, std::vector<FileScript>& out)
{
    const ByteSpan bytes = file.subspan(static_cast<size_t>(record.offset), static_cast<size_t>(record.size()));
    size_t index = 0;
    const std::vector<project::RecordChunk> chunks = project::recordChunks(bytes);
    for (const project::RecordChunk& chunk : chunks) {
        FileScript script = like;
        script.selector = like.name + (chunks.size() > 1 ? "#" + std::to_string(index) : std::string());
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

/// The steps from the list of the record down to the entry of the block; a
/// place named by a walk is found by its walk, on the bytes of the file.
Result<FieldPlace> blockPlace(const EditableFile& file, const FileScript& script)
{
    if (namedByWalk(script.place)) {
        return placeInFile(file, script.selector);
    }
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
    case ScriptPlace::MapChunk: return "map chunk";
    case ScriptPlace::CutsceneEvent: return "cutscene event";
    case ScriptPlace::EntityCondition: return "entity condition";
    }
    return "?";
}

bool namedByWalk(ScriptPlace place)
{
    return place == ScriptPlace::MapChunk || place == ScriptPlace::CutsceneEvent ||
           place == ScriptPlace::EntityCondition;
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
    if (file.kind == container::FileKind::MapFile && file.tops.size() == 2) {
        addMapScripts(file, out);
        numberSharedNames(out);
        addMapChunks(file, out);
        addCutsceneEvents(file, out);
        addEntityConditions(file, out);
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
        return Error(str::format("the block at {} has no field 22 of four bytes and 23",
                                 script.block.empty() ? script.selector : script.block));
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

Result<container::EntryReplacement> writeSourceLines(const EditableFile& file, const FileScript& script,
                                                     const std::vector<std::string>& lines)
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
    if (!fields || !fields->has(kSourceLines) || fields->has(kByteCode)) {
        return Error(str::format("the block at {} keeps no source lines alone", script.selector));
    }
    Result<Bytes> bytes = sourceLinesBytes(lines);
    if (!bytes) {
        return bytes.error();
    }
    Result<Bytes> block = blockWith(stored, kSourceLines, *bytes);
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
    // a chunk outside the records answers to the walk to its block alone
    if (namedByWalk(script.place)) {
        return false;
    }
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

/// A condition written from `text`: compiled first, the way the game reads
/// such source, and refused with the line of the compiler when it is no Lua;
/// then its lines alone into field 21 of its block, no size and no byte code.
Result<ScriptWrite> writeCondition(const EditableFile& file, FileScript script, const std::string& text)
{
    const script::Compiled compiled = script::compile(text);
    if (!compiled) {
        return Error(compiled.error->text());
    }
    const std::vector<std::string> lines = sourceLines(text);
    Result<container::EntryReplacement> written = writeSourceLines(file, script, lines);
    if (!written) {
        return written.error();
    }
    ScriptWrite out;
    out.file = std::move(written->bytes);
    out.lists = std::move(written->lists);
    out.oldLines = storedLineCount(script);
    out.newLines = lines.size();
    out.script = std::move(script);
    return out;
}

/// The script whose block the walk `name` leads to, among the places named
/// by a walk; none when the name is no walk of the file, an error when it is
/// one that ends on no block of a script.
std::optional<Result<FileScript>> scriptOnWalk(const EditableFile& file, std::string_view name)
{
    // a number names a record of item 25, never an item of the main list
    if (name.empty() || name.find_first_not_of("0123456789") == std::string_view::npos) {
        return std::nullopt;
    }
    Result<FieldPlace> place = placeInFile(file, name);
    if (!place) {
        // a name with a slash can be nothing but a walk
        return name.find('/') == std::string_view::npos
                   ? std::nullopt
                   : std::optional<Result<FileScript>>(Error(str::format("{}: {}", name, place.error().message)));
    }
    Result<std::vector<container::ChainStep>> chain = chainOf(file, *place);
    if (!chain) {
        return Result<FileScript>(chain.error());
    }
    const Span block = chain->back().list.entries[chain->back().entry].data;
    for (FileScript& script : scriptsOf(file)) {
        if (namedByWalk(script.place) && script.blockSpan.offset == block.offset && script.blockSpan.end == block.end) {
            return Result<FileScript>(std::move(script));
        }
    }
    return Result<FileScript>(Error(str::format("{} leads to no script: a walk names the block of a map chunk, of a "
                                                "script event of a cutscene or of the condition of a line",
                                                name)));
}

/// The chunks a name answers to, and the name split as it was read.
struct Answered
{
    std::vector<FileScript> found;
    ScriptName asked;
};

Result<Answered> answered(const EditableFile& file, std::string_view name)
{
    Answered out{scriptsAnswering(file, name), ScriptName{name, std::nullopt}};
    if (out.found.empty() && file.kind == container::FileKind::MapFile) {
        if (std::optional<Result<FileScript>> walked = scriptOnWalk(file, name)) {
            if (!*walked) {
                return walked->error();
            }
            out.found.push_back(std::move(**walked));
            return out;
        }
    }
    if (out.found.empty()) {
        out.asked = splitName(name);
        if (out.asked.chunk) {
            out.found = scriptsAnswering(file, out.asked.name);
        }
    }
    if (out.found.empty()) {
        return Error(file.kind == container::FileKind::MapFile
                         ? str::format("no script of the map answers to {}: a record of item 25 is named by its "
                                       "name or its number, any other chunk by the walk to its block, as "
                                       "`thcli script <file>` lists them",
                                       name)
                         : str::format("no script of the file answers to {}", name));
    }
    return out;
}

} // namespace

namespace {

/// "item 36" for the selector scripts36 of a map chunk; empty for any other.
std::string itemName(std::string_view selector)
{
    const std::string_view items = "scripts";
    const std::string_view item = selector.substr(std::min(items.size(), selector.size()));
    if (selector.rfind(items, 0) != 0 || item.empty() || item.find_first_not_of("0123456789") != std::string::npos) {
        return {};
    }
    return "item " + std::string(item);
}

} // namespace

std::string walkName(std::string_view selector)
{
    if (std::string item = itemName(selector); !item.empty()) {
        return item;
    }
    const Result<std::vector<std::string>> steps = walkSegments(selector);
    if (!steps) {
        return {};
    }
    const auto is = [&steps](size_t at, u32 field) { return (*steps)[at] == std::to_string(field); };
    // a record by its name, #'X' or #"X", is called X; by its place, #@n
    const auto called = [&steps](size_t at) {
        const std::string& step = (*steps)[at];
        const bool quoted = step.size() >= 3 && step[0] == '#' && (step[1] == '\'' || step[1] == '"');
        return quoted ? step.substr(2, step.size() - 3) : step;
    };
    if (steps->size() == 8 && is(0, kBodiesItem) && is(2, kBodyTracks) && is(4, kTrackEvents) &&
        is(5, kTrackEventList) && is(7, kEventBlock)) {
        return called(1) + " / " + called(6);
    }
    if (steps->size() == 9 && is(0, kGroupsItem) && is(5, kEntityLines) && is(7, kLineBlock) && is(8, kLineCondition) &&
        (*steps)[6].rfind("#@", 0) == 0) {
        return called(4) + " / line " + (*steps)[6].substr(2);
    }
    return {};
}

Result<std::vector<FileScript>> scriptsNamed(const EditableFile& file, std::string_view name)
{
    Result<Answered> answer = answered(file, name);
    if (!answer) {
        return answer.error();
    }
    if (!answer->asked.chunk) {
        return std::move(answer->found);
    }
    Result<FileScript> one = pickChunk(std::move(answer->found), answer->asked.name, answer->asked.chunk);
    if (!one) {
        return one.error();
    }
    return std::vector<FileScript>{std::move(*one)};
}

std::optional<std::string> listedSelector(const EditableFile& file, std::string_view name)
{
    const Result<std::vector<FileScript>> named = scriptsNamed(file, name);
    if (!named || named->size() != 1 || named->front().selector.empty()) {
        return std::nullopt;
    }
    return named->front().selector;
}

Result<FileScript> findScript(const EditableFile& file, std::string_view name)
{
    Result<Answered> answer = answered(file, name);
    if (!answer) {
        return answer.error();
    }
    return pickChunk(std::move(answer->found), answer->asked.name, answer->asked.chunk);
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
    if (script->place == ScriptPlace::EntityCondition) {
        return writeCondition(file, std::move(*script), withoutCarriageReturns(source));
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
