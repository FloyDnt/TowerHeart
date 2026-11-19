#include "commands.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/lab/quest_links.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <array>
#include <filesystem>
#include <optional>
#include <utility>

namespace th::cli {

namespace {

constexpr Argument kQuestsArguments[] = {
    {.name = "game root", .kind = Kind::GameRoot, .meaning = "the folder of the installation"},
};
constexpr Option kQuestsOptions[] = {
    {.name = "lang",
     .kind = Kind::Choice,
     .placeholder = "<language>",
     .choices = kLanguageNames,
     .meaning = "language column to read"},
    kJsonOption,
};
constexpr Option kQuestLinksOptions[] = {
    {.name = "links",
     .required = true,
     .meaning = "what ties the quests: the calls of the nine quest functions in every chunk of the installation"},
    kJsonOption,
};
constexpr Form kQuestsForms[] = {
    {.id = "quests",
     .usage = "thcli quests <game root> [--lang <language>] [--json]",
     .description = "the 82 quest records with their strings resolved",
     .arguments = kQuestsArguments,
     .options = kQuestsOptions},
    {.id = "quests.links",
     .usage = "thcli quests <game root> --links [--json]",
     .description = "what ties the quests, read off the byte code (the conditions a map keeps as source are "
                    "compiled first): per quest the call sites that enable, complete, count and read it (the chunk, "
                    "the function, the line) and the calls of its OnCompleted chunk; then the sites by function and "
                    "by place, the names of no record, the sources that are no Lua and the quests no site enables, "
                    "completes or reads; no script is run and no condition is claimed",
     .arguments = kQuestsArguments,
     .options = kQuestLinksOptions},
};

} // namespace

const Description kQuestsDescription{.summary = "the 82 quest records with their strings resolved",
                                     .forms = kQuestsForms};

namespace {

/// Every field of the quest record as a JSON array of objects.
json::Value questFieldsJson(const quest::Quest& item)
{
    json::Value fields = json::Value::array();
    for (const quest::Field& field : item.fields) {
        json::Value value = json::Value::object();
        value.set("id", field.id);
        value.set("name", field.name);
        if (field.kind == quest::ValueKind::Key || field.kind == quest::ValueKind::Text) {
            value.set("text", field.text);
        } else {
            value.set("number", field.number);
        }
        value.set("bytes", field.data.size());
        fields.push(std::move(value));
    }
    return fields;
}

/// One quest with its strings resolved, its keys and its fields as a JSON object.
json::Value questJson(const quest::Quest& item, const text::LocalizationIndex& index)
{
    json::Value entry = json::Value::object();
    entry.set("id", item.id);
    entry.set("name", item.name);
    entry.set("description", index.text(item.descriptionKey));
    entry.set("done", index.text(item.doneKey));
    entry.set("doneEvil", index.text(item.doneEvilKey));
    entry.set("descriptionKey", item.descriptionKey);
    entry.set("doneKey", item.doneKey);
    entry.set("doneEvilKey", item.doneEvilKey);
    entry.set("fields", questFieldsJson(item));
    return entry;
}

/// The properties of the quest record other than its id, name and strings, joined by commas.
std::string otherQuestFields(const quest::Quest& item)
{
    // the properties that carry a value; a field left at a single zero
    // byte is a property the record does not set
    std::string others;
    for (const quest::Field& field : item.fields) {
        const bool addressed = field.id == 1 || field.id == 2 || field.id == 43 || field.id == 44 || field.id == 52;
        if (addressed || (field.kind == quest::ValueKind::Byte && field.number == 0)) {
            continue;
        }
        const std::string name = field.name.empty() ? "field " + std::to_string(field.id) : field.name;
        // a Key or a Text field holds its text, as the JSON prints it
        const bool text = field.kind == quest::ValueKind::Key || field.kind == quest::ValueKind::Text;
        const std::string value = field.kind == quest::ValueKind::Script
                                      ? std::to_string(field.number) + " bytes of byte code"
                                      : (text ? field.text : std::to_string(field.number));
        others += (others.empty() ? "" : ", ") + name + " " + value;
    }
    return others;
}

/// Prints one quest with its strings resolved and the properties it sets.
void printQuest(const quest::Quest& item, const text::LocalizationIndex& index)
{
    line("{} {} {}", pad(std::to_string(item.id), 4), pad(item.name, 24), index.text(item.descriptionKey));
    if (!item.doneKey.empty()) {
        line("     done      : {}", index.text(item.doneKey));
    }
    if (!item.doneEvilKey.empty()) {
        line("     done evil : {}", index.text(item.doneEvilKey));
    }
    const std::string others = otherQuestFields(item);
    if (!others.empty()) {
        line("     {}", others);
    }
}

/// The quests, their links and the domains they name, read for --links.
struct LinkedQuests
{
    std::vector<quest::Quest> quests;
    lab::QuestLinks links;
    std::vector<lab::CampaignDomain> domains;
};

Result<LinkedQuests> readLinkedQuests(const std::filesystem::path& root)
{
    LinkedQuests out;
    Result<std::vector<quest::Quest>> quests = quest::loadQuests(root / "Resources" / "System_Quests.spf");
    if (!quests) {
        return quests.error();
    }
    out.quests = std::move(*quests);
    Result<std::vector<lab::ScriptChunk>> chunks = lab::installationChunks(root);
    if (!chunks) {
        return chunks.error();
    }
    out.links = lab::questLinks(out.quests, *chunks);
    // an installation without the system pack names no domain
    if (Result<Bytes> pack = file::readAll(root / "Resources" / "System.psp")) {
        if (Result<std::vector<lab::CampaignDomain>> domains = lab::campaignDomains(*pack)) {
            out.domains = std::move(*domains);
        }
    }
    return out;
}

/// The number a quest keeps in the one field of a link block, 45 or 46.
std::optional<i32> linkOf(const quest::Quest& item, u32 fieldId)
{
    const quest::Field* field = item.field(fieldId);
    return field != nullptr && field->kind == quest::ValueKind::Count ? std::optional<i32>(field->number)
                                                                      : std::nullopt;
}

const lab::CampaignDomain* domainOf(const LinkedQuests& all, const quest::Quest& item)
{
    const std::optional<i32> id = linkOf(item, 45);
    for (const lab::CampaignDomain& domain : all.domains) {
        if (id && domain.id == *id) {
            return &domain;
        }
    }
    return nullptr;
}

/// The name of the sub map field 46 names among those of the domain; empty
/// when the quest names none or the domain holds none at that place.
std::string subMapOf(const lab::CampaignDomain* domain, const quest::Quest& item)
{
    const std::optional<i32> place = linkOf(item, 46);
    if (domain == nullptr || !place || *place < 0 || static_cast<size_t>(*place) >= domain->subMaps.size()) {
        return {};
    }
    return domain->subMaps[static_cast<size_t>(*place)].name;
}

/// "Maps/Tower/Tower.omp  map script Quest_start  line 24".
std::string siteText(const lab::QuestLinks& links, const lab::QuestSite& site)
{
    const lab::ChunkPlace& chunk = links.chunks[site.chunk];
    return str::format("{}  {}  {} {}  line {}", pad(std::string(lab::questFunctionName(site.function)), 23),
                       chunk.file, lab::chunkKindName(chunk.kind), chunk.name, site.line);
}

void printSites(const lab::QuestLinks& links, std::string_view label, const std::vector<size_t>& sites)
{
    for (const size_t site : sites) {
        line("     {} {}", pad(std::string(label), 13), siteText(links, links.sites[site]));
    }
}

void printLinkedQuest(const LinkedQuests& all, size_t index)
{
    const quest::Quest& item = all.quests[index];
    const lab::QuestTies& ties = all.links.quests[index];
    const lab::CampaignDomain* domain = domainOf(all, item);
    const std::string subMap = subMapOf(domain, item);
    const std::string place =
        domain == nullptr ? std::string("no domain") : domain->name + (subMap.empty() ? "" : " / " + subMap);
    line("{} {} {}", pad(std::to_string(item.id), 4), pad(item.name, 24), place);
    printSites(all.links, "enabled by", ties.enabledBy);
    printSites(all.links, "completed by", ties.completedBy);
    printSites(all.links, "counted by", ties.countedBy);
    printSites(all.links, "read by", ties.readBy);
    for (const lab::CompletionCall& call : ties.completion) {
        line("     {} line {}  {}", pad("on completion", 13), call.line, call.text);
    }
}

/// "D3S1_GEYSER 7, D3S1_SERPENT 7": the names no record carries, with their sites.
std::string namesOfNoRecord(const lab::QuestLinks& links)
{
    std::vector<std::pair<std::string, size_t>> names;
    for (const lab::QuestSite& site : links.sites) {
        if (!site.constant || site.record) {
            continue;
        }
        const auto found =
            std::find_if(names.begin(), names.end(), [&](const auto& each) { return each.first == site.quest; });
        if (found == names.end()) {
            names.emplace_back(site.quest, 1);
        } else {
            found->second += 1;
        }
    }
    std::sort(names.begin(), names.end());
    std::string out;
    for (const auto& [name, count] : names) {
        out += (out.empty() ? "" : ", ") + name + " " + std::to_string(count);
    }
    return out;
}

/// The names of the quests no site of that tie names, in file order.
std::string questsWithout(const LinkedQuests& all, std::vector<size_t> lab::QuestTies::* tie)
{
    std::string out;
    for (size_t i = 0; i < all.quests.size(); ++i) {
        if ((all.links.quests[i].*tie).empty()) {
            out += (out.empty() ? "" : ", ") + all.quests[i].name;
        }
    }
    return out;
}

/// "Maps/a.omp entity condition SLAVE1 / line 0: line 1: ...": the chunks kept
/// as source that did not compile, with what the compiler said.
std::string sourcesNotCompiled(const lab::QuestLinks& links)
{
    std::string out;
    for (const lab::NotCompiled& each : links.notCompiled) {
        out += (out.empty() ? "" : "; ") + each.place.file + " " + std::string(lab::chunkKindName(each.place.kind)) +
               " " + each.place.name + ": " + each.message;
    }
    return out;
}

void printLinkTotals(const LinkedQuests& all)
{
    const lab::QuestLinks& links = all.links;
    size_t named = 0;
    std::string byKind;
    for (size_t i = 0; i < lab::kChunkKindCount; ++i) {
        const auto kind = static_cast<lab::ChunkKind>(i);
        const size_t sites = links.sitesIn(kind);
        named += lab::chunkKindNamed(kind) ? sites : 0;
        byKind += (byKind.empty() ? "" : ", ") + std::string(lab::chunkKindName(kind)) + " " + std::to_string(sites);
    }
    std::string byFunction;
    for (size_t i = 0; i < lab::kQuestFunctionCount; ++i) {
        const auto function = static_cast<lab::QuestFunction>(i);
        byFunction += (byFunction.empty() ? "" : ", ") + std::string(lab::questFunctionName(function)) + " " +
                      std::to_string(links.sitesOf(function));
    }
    line("{} quests, {} call sites of the quest functions in {} chunks, {} chunks read", all.quests.size(),
         links.sites.size(), links.chunks.size(), links.chunksRead);
    line("by function   : {}", byFunction);
    line("by place      : {}", byKind);
    line("named chunks  : {} sites lie in a chunk a script name opens, {} in one no name reaches", named,
         links.sites.size() - named);
    line("no constant   : {} sites name their quest by no string constant", links.notConstant);
    line("no record     : {} sites name no quest record{}", links.noRecord,
         links.noRecord == 0 ? std::string() : " (" + namesOfNoRecord(links) + ")");
    line("edges         : {} sites of an OnCompleted chunk set another quest", links.edges.size());
    line("not compiled  : {} chunks kept as source are no Lua{}", links.notCompiled.size(),
         links.notCompiled.empty() ? std::string() : " (" + sourcesNotCompiled(links) + ")");
    line("not enabled   : {}", questsWithout(all, &lab::QuestTies::enabledBy));
    line("not completed : {}", questsWithout(all, &lab::QuestTies::completedBy));
    line("not read      : {}", questsWithout(all, &lab::QuestTies::readBy));
}

json::Value indicesJson(const std::vector<size_t>& indices)
{
    json::Value out = json::Value::array();
    for (const size_t index : indices) {
        out.push(index);
    }
    return out;
}

json::Value linkedQuestJson(const LinkedQuests& all, size_t index)
{
    const quest::Quest& item = all.quests[index];
    const lab::QuestTies& ties = all.links.quests[index];
    const lab::CampaignDomain* domain = domainOf(all, item);
    const std::optional<i32> domainId = linkOf(item, 45);
    const std::optional<i32> subdomain = linkOf(item, 46);
    json::Value entry = json::Value::object();
    entry.set("id", item.id);
    entry.set("name", item.name);
    entry.set("domain", domainId ? json::Value(*domainId) : json::Value());
    entry.set("domainName", domain != nullptr ? domain->name : std::string());
    entry.set("subdomain", subdomain ? json::Value(*subdomain) : json::Value());
    entry.set("subMapName", subMapOf(domain, item));
    entry.set("enabledBy", indicesJson(ties.enabledBy));
    entry.set("completedBy", indicesJson(ties.completedBy));
    entry.set("countedBy", indicesJson(ties.countedBy));
    entry.set("readBy", indicesJson(ties.readBy));
    entry.set("chunk", ties.chunk ? json::Value(*ties.chunk) : json::Value());
    json::Value completion = json::Value::array();
    for (const lab::CompletionCall& call : ties.completion) {
        json::Value one = json::Value::object();
        one.set("line", call.line);
        one.set("text", call.text);
        one.set("site", call.site ? json::Value(*call.site) : json::Value());
        completion.push(std::move(one));
    }
    entry.set("completion", std::move(completion));
    return entry;
}

json::Value linkSitesJson(const LinkedQuests& all)
{
    json::Value sites = json::Value::array();
    for (const lab::QuestSite& site : all.links.sites) {
        json::Value one = json::Value::object();
        one.set("chunk", site.chunk);
        one.set("function", lab::questFunctionName(site.function));
        one.set("tie", lab::questTieName(lab::questTie(site.function)));
        one.set("quest", site.quest);
        one.set("constant", site.constant);
        one.set("record", site.record ? json::Value(all.quests[*site.record].id) : json::Value());
        one.set("line", site.line);
        one.set("text", site.text);
        sites.push(std::move(one));
    }
    return sites;
}

/// Where a chunk lies: its kind, file and name, what opens it, whether a
/// script name reaches it, and the entity of a condition (null on any other).
json::Value chunkPlaceJson(const lab::ChunkPlace& chunk)
{
    json::Value one = json::Value::object();
    one.set("kind", lab::chunkKindName(chunk.kind));
    one.set("file", chunk.file);
    one.set("name", chunk.name);
    one.set("selector", chunk.selector);
    one.set("named", lab::chunkKindNamed(chunk.kind));
    one.set("entity", chunk.kind == lab::ChunkKind::EntityCondition ? json::Value(chunk.entity) : json::Value());
    return one;
}

json::Value linkTotalsJson(const lab::QuestLinks& links)
{
    json::Value byFunction = json::Value::object();
    for (size_t i = 0; i < lab::kQuestFunctionCount; ++i) {
        const auto function = static_cast<lab::QuestFunction>(i);
        byFunction.set(std::string(lab::questFunctionName(function)), links.sitesOf(function));
    }
    json::Value byKind = json::Value::object();
    for (size_t i = 0; i < lab::kChunkKindCount; ++i) {
        const auto kind = static_cast<lab::ChunkKind>(i);
        byKind.set(std::string(lab::chunkKindName(kind)), links.sitesIn(kind));
    }
    json::Value totals = json::Value::object();
    totals.set("chunksRead", links.chunksRead);
    totals.set("chunks", links.chunks.size());
    totals.set("sites", links.sites.size());
    totals.set("notConstant", links.notConstant);
    totals.set("noRecord", links.noRecord);
    totals.set("edges", links.edges.size());
    json::Value notCompiled = json::Value::array();
    for (const lab::NotCompiled& each : links.notCompiled) {
        json::Value one = chunkPlaceJson(each.place);
        one.set("message", each.message);
        notCompiled.push(std::move(one));
    }
    totals.set("notCompiled", std::move(notCompiled));
    totals.set("byFunction", std::move(byFunction));
    totals.set("byKind", std::move(byKind));
    return totals;
}

json::Value linksJson(const LinkedQuests& all, const std::filesystem::path& root)
{
    json::Value quests = json::Value::array();
    for (size_t i = 0; i < all.quests.size(); ++i) {
        quests.push(linkedQuestJson(all, i));
    }
    json::Value chunks = json::Value::array();
    for (const lab::ChunkPlace& chunk : all.links.chunks) {
        chunks.push(chunkPlaceJson(chunk));
    }
    json::Value edges = json::Value::array();
    for (const lab::QuestEdge& edge : all.links.edges) {
        json::Value one = json::Value::object();
        one.set("from", all.quests[edge.from].name);
        one.set("to", all.quests[edge.to].name);
        one.set("site", edge.site);
        edges.push(std::move(one));
    }
    json::Value out = json::Value::object();
    out.set("root", file::toUtf8(root));
    out.set("quests", std::move(quests));
    out.set("chunks", std::move(chunks));
    out.set("sites", linkSitesJson(all));
    out.set("edges", std::move(edges));
    out.set("totals", linkTotalsJson(all.links));
    return out;
}

/// `quests --links`: what ties the quests, as text or as one document.
int runQuestLinks(const Args& args)
{
    const std::filesystem::path root = file::fromUtf8(args.positional[0]);
    Result<LinkedQuests> all = readLinkedQuests(root);
    if (!all) {
        return fail(all.error().message);
    }
    if (args.has("json")) {
        printJson(linksJson(*all, root));
        return 0;
    }
    for (size_t i = 0; i < all->quests.size(); ++i) {
        printLinkedQuest(*all, i);
    }
    printLinkTotals(*all);
    return 0;
}

} // namespace

int runQuests(const Args& args)
{
    if (args.fits("quests.links")) {
        return runQuestLinks(args);
    }
    bool badLanguage = false;
    const std::optional<text::Language> wanted = languageOption(args, badLanguage);
    if (badLanguage) {
        return fail("unknown language: " + args.get("lang") + " (ENGLISH, FRENCH, GERMAN, SPANISH, ITALIAN)");
    }
    const std::filesystem::path root = file::fromUtf8(args.positional[0]);
    Result<std::vector<quest::Quest>> quests = quest::loadQuests(root / "Resources" / "System_Quests.spf");
    if (!quests) {
        return fail(quests.error().message);
    }
    Result<text::LocalizationIndex> index = text::LocalizationIndex::build(root, wanted);
    if (!index) {
        return fail(index.error().message);
    }
    const text::Language language = index->language();
    const bool asJson = args.has("json");

    json::Value items = json::Value::array();
    for (const quest::Quest& item : *quests) {
        if (asJson) {
            items.push(questJson(item, *index));
            continue;
        }
        printQuest(item, *index);
    }
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("root", file::toUtf8(root));
        out.set("language", text::languageName(language));
        out.set("quests", std::move(items));
        printJson(out);
    } else {
        line("{} quests, strings in {}", quests->size(), text::languageName(language));
    }
    return 0;
}

} // namespace th::cli
