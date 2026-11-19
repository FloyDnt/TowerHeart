#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_reader.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/quest_links.hpp>
#include <th/map/map.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/compile.hpp>

#include <algorithm>
#include <array>
#include <unordered_map>

namespace th::lab {
namespace {

constexpr std::array<std::string_view, kQuestFunctionCount> kFunctionNames = {
    "SetQuestEnabled", "SetQuestCompleted", "SetQuestCompletedEvil", "SetQuestCompletedSilent", "IncreaseQuestCounter",
    "GetQuestEnabled", "GetQuestCompleted", "GetQuestCompletedEvil", "GetQuestCounter",
};

constexpr std::array<std::string_view, kChunkKindCount> kKindNames = {
    "quest",    "map script", "map chunk",     "cutscene event",   "map other",
    "template", "buyable",    "debug command", "entity condition",
};

/// The field of a quest record that holds its OnCompleted chunk.
constexpr u32 kCompletedScript = 48;

/// The first of the five story domains among the items of the campaign.
constexpr u32 kCampaignItem = 70;
constexpr u32 kFirstDomainItem = 52;
constexpr i32 kDomainCount = 5;

/// The index of the quest a name belongs to.
using QuestIndex = std::unordered_map<std::string, size_t>;

/// The site of `call` when it calls a quest function, in the chunk `chunk`.
std::optional<QuestSite> siteOf(const script::CallSite& call, size_t chunk, const QuestIndex& names)
{
    const std::optional<QuestFunction> function = questFunctionNamed(call.function);
    if (!function) {
        return std::nullopt;
    }
    QuestSite site;
    site.chunk = chunk;
    site.function = *function;
    site.line = call.line;
    site.text = script::callText(call);
    if (!call.arguments.empty() && call.arguments.front().kind == script::ArgKind::String) {
        site.constant = true;
        site.quest = call.arguments.front().text;
        if (const auto found = names.find(site.quest); found != names.end()) {
            site.record = found->second;
        }
    }
    return site;
}

/// Files the site under the tie of its function in the quest it names.
void tie(QuestTies& ties, QuestFunction function, size_t site)
{
    switch (questTie(function)) {
    case QuestTie::Enables: ties.enabledBy.push_back(site); break;
    case QuestTie::Completes: ties.completedBy.push_back(site); break;
    case QuestTie::Counts: ties.countedBy.push_back(site); break;
    case QuestTie::Reads: ties.readBy.push_back(site); break;
    }
}

/// The sites of one chunk put into `out`, and the calls of the chunk when it
/// is the OnCompleted chunk of `owner`.
void readChunk(const ScriptChunk& chunk, std::optional<size_t> owner, const QuestIndex& names, QuestLinks& out)
{
    const std::vector<script::CallSite> calls = script::callSites(chunk.code);
    const bool holds = std::any_of(calls.begin(), calls.end(), [](const script::CallSite& call) {
        return questFunctionNamed(call.function).has_value();
    });
    if (!holds && !owner) {
        return;
    }
    const size_t index = out.chunks.size();
    out.chunks.push_back(chunk.place);
    if (owner) {
        out.quests[*owner].chunk = index;
    }
    for (const script::CallSite& call : calls) {
        std::optional<QuestSite> site = siteOf(call, index, names);
        if (owner) {
            out.quests[*owner].completion.push_back(CompletionCall{
                call.line, script::callText(call), site ? std::optional<size_t>(out.sites.size()) : std::nullopt});
        }
        if (!site) {
            continue;
        }
        out.notConstant += site->constant ? 0 : 1;
        out.noRecord += site->constant && !site->record ? 1 : 0;
        if (site->record) {
            tie(out.quests[*site->record], site->function, out.sites.size());
            // a site that sets another quest from the OnCompleted chunk of one
            if (owner && *owner != *site->record && questTie(site->function) != QuestTie::Reads) {
                out.edges.push_back(QuestEdge{*owner, *site->record, out.sites.size()});
            }
        }
        out.sites.push_back(std::move(*site));
    }
}

/// A parsed chunk of `bytes` put behind `out` under `place`; bytes that are
/// no chunk are left out.
void addChunk(ByteSpan bytes, ChunkPlace place, std::vector<ScriptChunk>& out)
{
    if (Result<script::LuaChunk> chunk = script::parseChunk(bytes)) {
        out.push_back(ScriptChunk{std::move(place), std::move(*chunk)});
    }
}

/// The scripts of item 25: a record is opened by its name, or by its number
/// among the scripts when another record of the map carries the name.
void addMapScripts(const map::Map& parsed, const std::string& file, std::vector<ScriptChunk>& out)
{
    std::unordered_map<std::string, size_t> carried;
    for (const map::ScriptEntry& entry : parsed.scripts) {
        carried[str::toLower(entry.name)] += 1;
    }
    for (size_t i = 0; i < parsed.scripts.size(); ++i) {
        const map::ScriptEntry& entry = parsed.scripts[i];
        if (entry.bytecode.empty()) {
            continue;
        }
        const bool unique = !entry.name.empty() && carried[str::toLower(entry.name)] == 1;
        addChunk(entry.bytecode,
                 ChunkPlace{ChunkKind::MapScript, file, entry.name, unique ? entry.name : std::to_string(i)}, out);
    }
}

/// The scripts of the map itself and the script events of its cutscenes.
void addMapOwnChunks(const map::Map& parsed, const std::string& file, std::vector<ScriptChunk>& out)
{
    for (const map::ScriptEntry& entry : parsed.mapChunks) {
        addChunk(entry.bytecode, ChunkPlace{ChunkKind::MapChunk, file, entry.name, {}}, out);
    }
    for (const map::CutsceneBody& body : parsed.cutsceneBodies) {
        for (const map::CutsceneTrack& track : body.tracks) {
            for (const map::CutsceneEvent& event : track.events) {
                if (event.recordClass == map::cutsceneEvent::kScript && !event.script.bytecode.empty()) {
                    addChunk(event.script.bytecode,
                             ChunkPlace{ChunkKind::CutsceneEvent, file, body.name + " / " + event.name, {}}, out);
                }
            }
        }
    }
}

/// The chunks of the items of the main list the map reader names no script
/// in (45, 122, 123 on the maps of the game), found by their signature.
void addMapOtherChunks(const EditableFile& opened, const std::string& file, std::vector<ScriptChunk>& out)
{
    if (opened.tops.size() < 2) {
        return;
    }
    const ByteSpan bytes = opened.bytes();
    for (const container::Entry& item : opened.tops[1].entries) {
        const bool read = item.id == map::mapItem::kScripts || item.id == map::mapItem::kMapChunk33 ||
                          item.id == map::mapItem::kMapChunk36 || item.id == map::mapItem::kMapChunk127 ||
                          item.id == map::mapItem::kCutsceneBodies;
        if (read) {
            continue;
        }
        const ByteSpan held = bytes.subspan(static_cast<size_t>(item.offset()), static_cast<size_t>(item.size()));
        for (const Span& span : script::findChunks(held)) {
            addChunk(held.subspan(static_cast<size_t>(span.offset)),
                     ChunkPlace{ChunkKind::MapOther, file, "item " + std::to_string(item.id), {}}, out);
        }
    }
}

/// A condition compiled from its source: the chunk, or the error of the
/// compiler and no code.
ScriptChunk compiledCondition(ChunkPlace place, const std::string& source)
{
    ScriptChunk out{std::move(place), {}, {}};
    const script::Compiled code = script::compile(source + "\n");
    if (!code) {
        out.error = code.error->text();
    } else if (Result<script::LuaChunk> chunk = script::parseChunk(*code)) {
        out.code = std::move(*chunk);
    } else {
        out.error = chunk.error().message;
    }
    return out;
}

/// The conditions of the lines of the spawners: Lua the map keeps as source
/// lines alone, compiled the way the scripts of the game are. A text that is
/// no Lua goes out with the error of the compiler and no code.
void addEntityConditions(const map::Map& parsed, const std::string& file, std::vector<ScriptChunk>& out)
{
    for (const map::EntityGroup& group : parsed.groups) {
        for (const map::Entity& entity : group.entities) {
            for (size_t i = 0; i < entity.lines.size(); ++i) {
                if (entity.lines[i].condition.empty()) {
                    continue;
                }
                const std::string owner = entity.scriptName.empty() ? std::to_string(entity.id) : entity.scriptName;
                ChunkPlace place{
                    ChunkKind::EntityCondition, file, owner + " / line " + std::to_string(i), {}, entity.id};
                out.push_back(compiledCondition(std::move(place), entity.lines[i].condition));
            }
        }
    }
}

Status addMapChunks(const std::filesystem::path& path, const std::string& file, std::vector<ScriptChunk>& out)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    Result<EditableFile> opened = openEditable(std::move(*data), "omp");
    if (!opened) {
        return Error(file + ": " + opened.error().message);
    }
    Result<map::Map> parsed = map::parseMap(opened->bytes(), path);
    if (!parsed) {
        return Error(file + ": " + parsed.error().message);
    }
    addMapScripts(*parsed, file, out);
    addMapOwnChunks(*parsed, file, out);
    addMapOtherChunks(*opened, file, out);
    addEntityConditions(*parsed, file, out);
    return Status::success();
}

/// The chunks of one record of a pack: "#<n>" behind the selector when the
/// record holds several.
void addRecordChunks(ByteSpan record, const ChunkPlace& like, std::vector<ScriptChunk>& out)
{
    const std::vector<project::RecordChunk> held = project::recordChunks(record);
    for (size_t i = 0; i < held.size(); ++i) {
        ChunkPlace place = like;
        if (held.size() > 1) {
            place.selector += "#" + std::to_string(i);
        }
        addChunk(record.subspan(static_cast<size_t>(held[i].span.offset), static_cast<size_t>(held[i].span.size())),
                 std::move(place), out);
    }
}

/// The templates of a pack that carry byte code, and the buyables and debug
/// commands of the system pack; its copy of the quest file (70/99) is left out.
Status addPackChunks(const std::filesystem::path& path, const std::string& file, std::vector<ScriptChunk>& out)
{
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return Error(file + ": " + pack.error().message);
    }
    for (const container::Entry& item : pack->topList().entries) {
        for (const container::AssetRecord& record : pack->recordsOf(item.id)) {
            // an object template: the third class byte is 70
            if (record.record.flag[2] == 70) {
                addRecordChunks(pack->recordBytes(record),
                                ChunkPlace{ChunkKind::Template, file, record.name.empty() ? record.chunk : record.name,
                                           record.chunk},
                                out);
            }
        }
    }
    for (const project::PackScriptRecord& record : project::packScriptRecords(*pack)) {
        const bool buyable = str::startsWith(record.path, "70/92/");
        if (!buyable && !str::startsWith(record.path, "70/98/")) {
            continue;
        }
        const ByteSpan bytes =
            pack->bytes().subspan(static_cast<size_t>(record.span.offset), static_cast<size_t>(record.span.size()));
        addRecordChunks(bytes,
                        ChunkPlace{buyable ? ChunkKind::Buyable : ChunkKind::DebugCommand, file,
                                   record.name.empty() ? record.path : record.name, record.path},
                        out);
    }
    return Status::success();
}

Status addQuestFile(const std::filesystem::path& path, const std::string& file, std::vector<ScriptChunk>& out)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(*data);
    if (!quests) {
        return Error(file + ": " + quests.error().message);
    }
    Result<std::vector<ScriptChunk>> chunks = questFileChunks(*data, *quests, file);
    if (!chunks) {
        return chunks.error();
    }
    out.insert(out.end(), std::make_move_iterator(chunks->begin()), std::make_move_iterator(chunks->end()));
    return Status::success();
}

std::string textAt(ByteSpan file, const container::List& list, u32 id)
{
    const container::Entry* entry = list.find(id);
    return entry != nullptr && entry->size() > 4 ? container::readLengthString(file, *entry) : std::string();
}

/// The string key of a reference block, {20 key}; empty for a block left at
/// a zero byte.
std::string keyAt(ByteSpan file, const container::List& list, u32 id)
{
    const container::Entry* entry = list.find(id);
    const std::optional<container::List> block = entry ? container::parseList(file, *entry) : std::nullopt;
    return block ? textAt(file, *block, 20) : std::string();
}

/// One domain: field 2 its name, 49 the key of its name, 42 {1 -> the sub
/// maps}, each a record with its name in 2 and the key of its name in 43.
CampaignDomain domainOf(ByteSpan file, const container::List& domain, i32 id)
{
    CampaignDomain out;
    out.id = id;
    out.name = textAt(file, domain, 2);
    out.nameKey = keyAt(file, domain, 49);
    const container::Entry* subs = domain.find(42);
    const std::optional<container::List> holder = subs ? container::parseList(file, *subs) : std::nullopt;
    const container::Entry* records = holder ? holder->find(1) : nullptr;
    const std::optional<container::List> list = records ? container::parseList(file, *records) : std::nullopt;
    for (size_t i = 0; list && i < list->entries.size(); ++i) {
        if (const std::optional<container::Record> record = container::parseRecord(file, list->entries[i])) {
            out.subMaps.push_back(CampaignSubMap{textAt(file, record->list, 2), keyAt(file, record->list, 43)});
        }
    }
    return out;
}

} // namespace

std::string_view questFunctionName(QuestFunction function)
{
    return kFunctionNames[static_cast<size_t>(function)];
}

std::optional<QuestFunction> questFunctionNamed(std::string_view name)
{
    for (size_t i = 0; i < kFunctionNames.size(); ++i) {
        if (kFunctionNames[i] == name) {
            return static_cast<QuestFunction>(i);
        }
    }
    return std::nullopt;
}

QuestTie questTie(QuestFunction function)
{
    switch (function) {
    case QuestFunction::SetEnabled: return QuestTie::Enables;
    case QuestFunction::SetCompleted:
    case QuestFunction::SetCompletedEvil:
    case QuestFunction::SetCompletedSilent: return QuestTie::Completes;
    case QuestFunction::IncreaseCounter: return QuestTie::Counts;
    default: return QuestTie::Reads;
    }
}

std::string_view questTieName(QuestTie tie)
{
    switch (tie) {
    case QuestTie::Enables: return "enables";
    case QuestTie::Completes: return "completes";
    case QuestTie::Counts: return "counts";
    case QuestTie::Reads: break;
    }
    return "reads";
}

std::string_view chunkKindName(ChunkKind kind)
{
    return kKindNames[static_cast<size_t>(kind)];
}

bool chunkKindNamed(ChunkKind kind)
{
    return kind != ChunkKind::MapChunk && kind != ChunkKind::CutsceneEvent && kind != ChunkKind::MapOther &&
           kind != ChunkKind::EntityCondition;
}

std::vector<size_t> QuestLinks::sitesOf(size_t chunk) const
{
    std::vector<size_t> out;
    for (size_t i = 0; i < sites.size(); ++i) {
        if (sites[i].chunk == chunk) {
            out.push_back(i);
        }
    }
    return out;
}

size_t QuestLinks::sitesOf(QuestFunction function) const
{
    return static_cast<size_t>(std::count_if(sites.begin(), sites.end(),
                                             [function](const QuestSite& site) { return site.function == function; }));
}

size_t QuestLinks::sitesIn(ChunkKind kind) const
{
    return static_cast<size_t>(std::count_if(sites.begin(), sites.end(),
                                             [&](const QuestSite& site) { return chunks[site.chunk].kind == kind; }));
}

QuestLinks questLinks(const std::vector<quest::Quest>& quests, const std::vector<ScriptChunk>& chunks)
{
    QuestLinks out;
    out.quests.resize(quests.size());
    out.chunksRead = chunks.size();
    QuestIndex names;
    for (size_t i = 0; i < quests.size(); ++i) {
        names.emplace(quests[i].name, i);
    }
    for (const ScriptChunk& chunk : chunks) {
        if (!chunk.error.empty()) {
            out.notCompiled.push_back(NotCompiled{chunk.place, chunk.error});
            continue;
        }
        // the OnCompleted chunk of a quest is named after it
        std::optional<size_t> owner;
        if (chunk.place.kind == ChunkKind::QuestCompleted) {
            if (const auto found = names.find(chunk.place.name); found != names.end()) {
                owner = found->second;
            }
        }
        readChunk(chunk, owner, names, out);
    }
    return out;
}

Result<std::vector<ScriptChunk>> questFileChunks(ByteSpan bytes, const std::vector<quest::Quest>& quests,
                                                 std::string_view file)
{
    std::vector<ScriptChunk> out;
    for (const quest::Quest& each : quests) {
        const quest::Field* script = each.field(kCompletedScript);
        if (script == nullptr || script->kind != quest::ValueKind::Script || script->number <= 0) {
            continue;
        }
        if (script->data.end > bytes.size()) {
            return Error(str::format("the OnCompleted chunk of {} lies outside the quest file", each.name));
        }
        Result<script::LuaChunk> chunk = script::parseChunk(
            bytes.subspan(static_cast<size_t>(script->data.offset), static_cast<size_t>(script->data.size())));
        if (!chunk) {
            return Error(str::format("the OnCompleted chunk of {}: {}", each.name, chunk.error().message));
        }
        // the chunks of the file are numbered in record order
        out.push_back(
            ScriptChunk{ChunkPlace{ChunkKind::QuestCompleted, std::string(file), each.name, std::to_string(out.size())},
                        std::move(*chunk)});
    }
    return out;
}

Result<std::vector<ScriptChunk>> installationChunks(const std::filesystem::path& root, const ChunkProgress& progress,
                                                    const CancelToken* cancel)
{
    std::vector<ContentFile> files;
    for (ContentFile& content : ContentRoot(root).scan()) {
        if (content.kind == ContentKind::Quests || content.kind == ContentKind::Map ||
            content.kind == ContentKind::ResourcePack) {
            files.push_back(std::move(content));
        }
    }
    std::vector<ScriptChunk> out;
    for (size_t i = 0; i < files.size(); ++i) {
        if (cancel != nullptr && cancel->cancelled()) {
            return Error("cancelled");
        }
        const std::string file = files[i].relative.generic_string();
        if (progress) {
            progress(static_cast<float>(i) / static_cast<float>(files.size()), file);
        }
        const Status read = files[i].kind == ContentKind::Quests ? addQuestFile(files[i].path, file, out)
                            : files[i].kind == ContentKind::Map  ? addMapChunks(files[i].path, file, out)
                                                                 : addPackChunks(files[i].path, file, out);
        if (!read) {
            return read.error();
        }
    }
    return out;
}

Result<std::vector<CampaignDomain>> campaignDomains(ByteSpan systemPack)
{
    Result<container::Pack> pack = container::Pack::fromMemory(Bytes(systemPack.begin(), systemPack.end()));
    if (!pack) {
        return pack.error();
    }
    const ByteSpan bytes = pack->bytes();
    const container::Entry* item = pack->topList().find(kCampaignItem);
    const std::optional<container::List> campaign = item ? container::parseList(bytes, *item) : std::nullopt;
    if (!campaign) {
        return Error("the pack holds no item 70, the campaign of the system pack");
    }
    std::vector<CampaignDomain> out;
    try {
        for (i32 id = 1; id <= kDomainCount; ++id) {
            const container::Entry* entry = campaign->find(kFirstDomainItem + static_cast<u32>(id) - 1);
            const std::optional<container::List> domain = entry ? container::parseList(bytes, *entry) : std::nullopt;
            if (!domain) {
                return Error(str::format("item 70 holds no domain {}", id));
            }
            out.push_back(domainOf(bytes, *domain, id));
        }
    } catch (const ReadError& error) {
        return Error(std::string("the domains of item 70: ") + error.what());
    }
    return out;
}

} // namespace th::lab
