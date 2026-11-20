#include "quest_tree.hpp"

#include <th/core/strings.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <unordered_map>

namespace th::app {
namespace {

using Kind = QuestRow::Kind;

/// What the rows of one quest are made from, beside the quest itself.
struct Context
{
    const QuestTreeSource& source;
    /// The place of a quest among the quests the links were made over.
    std::unordered_map<std::string, size_t> linked;
};

std::string textOf(const QuestTreeSource& source, const std::string& key)
{
    const text::StringRow* row = key.empty() || source.strings == nullptr ? nullptr : source.strings->find(key);
    return row != nullptr ? row->in(source.language) : std::string();
}

/// The number a quest keeps in the one field of a link block, 45 or 46.
std::optional<i32> linkOf(const quest::Quest& item, u32 fieldId)
{
    const quest::Field* field = item.field(fieldId);
    return field != nullptr && field->kind == quest::ValueKind::Count ? std::optional<i32>(field->number)
                                                                      : std::nullopt;
}

const lab::CampaignDomain* domainOf(const QuestTreeSource& source, i32 id)
{
    if (source.domains == nullptr) {
        return nullptr;
    }
    for (const lab::CampaignDomain& domain : *source.domains) {
        if (domain.id == id) {
            return &domain;
        }
    }
    return nullptr;
}

std::string domainLabel(const QuestTreeSource& source, i32 id)
{
    const lab::CampaignDomain* domain = domainOf(source, id);
    return domain != nullptr && !domain->name.empty() ? domain->name : "Domain " + std::to_string(id);
}

std::string subMapLabel(const QuestTreeSource& source, i32 domainId, i32 place)
{
    const lab::CampaignDomain* domain = domainOf(source, domainId);
    const bool known = domain != nullptr && place >= 0 && static_cast<size_t>(place) < domain->subMaps.size();
    return known ? domain->subMaps[static_cast<size_t>(place)].name : "Sub map " + std::to_string(place);
}

/// "1 site", "4 sites".
std::string counted(size_t count, std::string_view what)
{
    return std::to_string(count) + " " + std::string(what) + (count == 1 ? "" : "s");
}

bool holds(std::string_view text, std::string_view lowerNeedle)
{
    return str::toLower(text).find(lowerNeedle) != std::string::npos;
}

/// The quest answers the search: its name, a key or a string holds the needle.
bool matches(const QuestTreeSource& source, const quest::Quest& item)
{
    if (source.needle.empty()) {
        return true;
    }
    const std::string needle = str::toLower(source.needle);
    for (const std::string* key : {&item.descriptionKey, &item.doneKey, &item.doneEvilKey}) {
        if (holds(*key, needle) || holds(textOf(source, *key), needle)) {
            return true;
        }
    }
    return holds(item.name, needle);
}

/// What an edit of the property needs on its row: the label that names the
/// property, the value the editor starts from and the walk the request goes by.
void makeEditable(QuestRow& row, const quest::Quest& item, QuestProperty property)
{
    row.property = std::string(questPropertyLabel(property));
    row.stored = questValue(item, property);
    row.walk = questWalk(item.id, property);
}

QuestRow textRow(const QuestTreeSource& source, const quest::Quest& item, QuestProperty property)
{
    const std::string key = questValue(item, property);
    QuestRow row{Kind::Text, std::string(questPropertyLabel(property)), key};
    // a key that names no row of the tables says so where its text would stand
    const bool missing = !key.empty() && source.strings != nullptr && source.strings->find(key) == nullptr;
    row.detail = key.empty() ? std::string("no key")
                             : (missing ? std::string("no string of this key in the tables") : textOf(source, key));
    makeEditable(row, item, property);
    return row;
}

/// A number of the record, 0 for a field it does not carry.
QuestRow numberRow(const quest::Quest& item, QuestProperty property, u32 fieldId)
{
    QuestRow row{Kind::Property, std::string(questPropertyLabel(property)), questValue(item, property)};
    row.detail = item.field(fieldId) != nullptr ? std::string() : std::string("not in the record: the default");
    makeEditable(row, item, property);
    return row;
}

QuestRow flagRow(const quest::Quest& item, QuestProperty property, u32 fieldId)
{
    QuestRow row = numberRow(item, property, fieldId);
    row.choices = {{"0", "0"}, {"1", "1"}};
    return row;
}

/// The domain of the quest, picked among the five of the campaign or none.
QuestRow domainRow(const QuestTreeSource& source, const quest::Quest& item)
{
    const std::optional<i32> domain = linkOf(item, 45);
    QuestRow row{Kind::Property, "Domain", domain ? std::to_string(*domain) : std::string("none"),
                 domain ? domainLabel(source, *domain) : std::string()};
    makeEditable(row, item, QuestProperty::Domain);
    row.choices.emplace_back("", "none");
    for (i32 id = 1; id <= 5; ++id) {
        row.choices.emplace_back(std::to_string(id), std::to_string(id) + " " + domainLabel(source, id));
    }
    return row;
}

/// The sub map of the quest, picked among those of its domain or none; a
/// quest without a domain, or of a domain the table does not list, takes a
/// number as typed.
QuestRow subMapRow(const QuestTreeSource& source, const quest::Quest& item)
{
    const std::optional<i32> domain = linkOf(item, 45);
    const std::optional<i32> subMap = linkOf(item, 46);
    QuestRow row{Kind::Property, "Subdomain", subMap ? std::to_string(*subMap) : std::string("none"),
                 subMap && domain ? subMapLabel(source, *domain, *subMap) : std::string()};
    makeEditable(row, item, QuestProperty::Subdomain);
    const lab::CampaignDomain* table = domain ? domainOf(source, *domain) : nullptr;
    if (table != nullptr) {
        row.choices.emplace_back("", "none");
        for (size_t place = 0; place < table->subMaps.size(); ++place) {
            row.choices.emplace_back(std::to_string(place), std::to_string(place) + " " + table->subMaps[place].name);
        }
    }
    return row;
}

/// The name of the quest, which is not edited: the row says how many sites
/// call the quest by it.
QuestRow nameRow(const Context& context, const quest::Quest& item)
{
    QuestRow row{Kind::Property, "Name", item.name};
    const auto found = context.linked.find(item.name);
    if (context.source.links != nullptr && found != context.linked.end()) {
        const lab::QuestTies& ties = context.source.links->quests[found->second];
        row.detail =
            counted(ties.enabledBy.size() + ties.completedBy.size() + ties.countedBy.size() + ties.readBy.size(),
                    "call site") +
            " name it: a rename is refused";
    }
    row.property = "Name";
    row.stored = item.name;
    return row;
}

void addProperties(const Context& context, const quest::Quest& item, QuestRow& out)
{
    const QuestTreeSource& source = context.source;
    out.children.push_back(nameRow(context, item));
    out.children.push_back(textRow(source, item, QuestProperty::Description));
    out.children.push_back(textRow(source, item, QuestProperty::Done));
    out.children.push_back(textRow(source, item, QuestProperty::DoneEvil));
    out.children.push_back(domainRow(source, item));
    out.children.push_back(subMapRow(source, item));
    out.children.push_back(numberRow(item, QuestProperty::CounterMax, 50));
    out.children.push_back(flagRow(item, QuestProperty::ShowCorruption, 54));
    out.children.push_back(flagRow(item, QuestProperty::Redemption, 55));
    out.children.push_back(numberRow(item, QuestProperty::Field51, 51));
}

/// "Maps/Tower/Tower.omp, map script, line 24".
std::string whereText(const lab::ChunkPlace& chunk, int line)
{
    return chunk.file + ", " + std::string(lab::chunkKindName(chunk.kind)) + ", line " + std::to_string(line);
}

/// A site that names the quest: the function, the chunk and where it lies,
/// and under it the other quests the same chunk names.
QuestRow siteRow(const lab::QuestLinks& links, size_t index, const std::string& own)
{
    const lab::QuestSite& site = links.sites[index];
    const lab::ChunkPlace& chunk = links.chunks[site.chunk];
    QuestRow row{Kind::Site, std::string(lab::questFunctionName(site.function)), chunk.name,
                 whereText(chunk, site.line)};
    // a site in the OnCompleted chunk of another quest: the one case that says what follows what
    if (chunk.kind == lab::ChunkKind::QuestCompleted && chunk.name != own &&
        lab::questTie(site.function) != lab::QuestTie::Reads) {
        row.detail += "; follows the completion of " + chunk.name;
    }
    row.scriptFile = chunk.file;
    row.scriptSelector = chunk.selector;
    row.line = site.line;
    // a condition opens at the line like any chunk; the spawner that keeps it
    // is a row of its own under the site, which leads to the map
    if (chunk.kind == lab::ChunkKind::EntityCondition) {
        row.detail += "; the condition of a line of a spawner";
        QuestRow spawner{Kind::Other, "the spawner", chunk.name.substr(0, chunk.name.find(" / ")),
                         "entity " + std::to_string(chunk.entity) + ", selected in its map"};
        spawner.scriptFile = chunk.file;
        spawner.entity = chunk.entity;
        row.children.push_back(std::move(spawner));
    } else if (!lab::chunkKindNamed(chunk.kind) || chunk.selector.empty()) {
        row.detail += "; no script name reaches this chunk";
    }
    for (const size_t other : links.sitesOf(site.chunk)) {
        const lab::QuestSite& beside = links.sites[other];
        if (beside.quest == own) {
            continue;
        }
        QuestRow also{Kind::Other, "the same chunk: " + std::string(lab::questFunctionName(beside.function)),
                      beside.quest, "line " + std::to_string(beside.line)};
        also.quest = beside.record ? beside.quest : std::string();
        also.detail += beside.record ? "" : "; no quest record carries this name";
        row.children.push_back(std::move(also));
    }
    return row;
}

QuestRow groupRow(const lab::QuestLinks& links, std::string label, const std::vector<size_t>& sites,
                  const std::string& own)
{
    QuestRow group{Kind::Group, std::move(label),
                   sites.empty() ? std::string("no site of the files") : counted(sites.size(), "site")};
    for (const size_t site : sites) {
        group.children.push_back(siteRow(links, site, own));
    }
    return group;
}

/// The calls of the OnCompleted chunk of the quest, a row each.
QuestRow completionRow(const lab::QuestLinks& links, const lab::QuestTies& ties, const std::string& own)
{
    QuestRow group{Kind::Group, "Its completion sets",
                   ties.chunk ? counted(ties.completion.size(), "call") : std::string("no OnCompleted chunk")};
    for (const lab::CompletionCall& call : ties.completion) {
        QuestRow row{Kind::Call, "line " + std::to_string(call.line), call.text};
        if (call.site) {
            const lab::QuestSite& site = links.sites[*call.site];
            row.quest = site.record && site.quest != own ? site.quest : std::string();
            row.detail = std::string(lab::questTieName(lab::questTie(site.function))) + " " + site.quest;
        }
        if (ties.chunk) {
            row.scriptFile = links.chunks[*ties.chunk].file;
            row.scriptSelector = links.chunks[*ties.chunk].selector;
            row.line = call.line;
        }
        group.children.push_back(std::move(row));
    }
    return group;
}

void addLinks(const Context& context, const quest::Quest& item, QuestRow& out)
{
    const lab::QuestLinks* links = context.source.links;
    const auto found = context.linked.find(item.name);
    if (links == nullptr || found == context.linked.end()) {
        out.children.push_back(
            QuestRow{Kind::Note, "Links",
                     links == nullptr ? "being read off the chunks of the installation" : "none read for this quest"});
        return;
    }
    const lab::QuestTies& ties = links->quests[found->second];
    out.children.push_back(groupRow(*links, "Enabled by", ties.enabledBy, item.name));
    out.children.push_back(groupRow(*links, "Completed by", ties.completedBy, item.name));
    out.children.push_back(groupRow(*links, "Counted by", ties.countedBy, item.name));
    out.children.push_back(groupRow(*links, "Read by", ties.readBy, item.name));
    out.children.push_back(completionRow(*links, ties, item.name));
}

/// The OnCompleted chunk of the quest, opened by its number among the chunks
/// of the quest file; `number` counts the quests with a chunk in front of it.
QuestRow scriptRow(const quest::Quest& item, size_t number)
{
    const quest::Field* field = item.field(48);
    const bool present = field != nullptr && field->kind == quest::ValueKind::Script && field->number > 0;
    QuestRow row{Kind::Script, "Script OnCompleted",
                 present ? std::to_string(field->number) + " bytes of byte code" : std::string("none")};
    if (present) {
        row.scriptFile = "Resources/System_Quests.spf";
        row.scriptSelector = std::to_string(number);
    }
    return row;
}

QuestRow questRow(const Context& context, const quest::Quest& item, size_t chunkNumber)
{
    QuestRow row{Kind::Quest, item.name, "id " + std::to_string(item.id)};
    row.quest = item.name;
    row.detail = textOf(context.source, item.descriptionKey);
    if (row.detail.empty()) {
        row.detail = textOf(context.source, item.doneEvilKey);
    }
    addProperties(context, item, row);
    row.children.push_back(scriptRow(item, chunkNumber));
    addLinks(context, item, row);
    return row;
}

/// The quests of one domain as they are sorted into the tree.
struct DomainQuests
{
    std::vector<QuestRow> direct;
    std::map<i32, std::vector<QuestRow>> bySubMap;
    size_t count = 0;
};

QuestRow domainNode(const QuestTreeSource& source, i32 id, DomainQuests quests)
{
    QuestRow row{Kind::Domain, id == 0 ? std::string("No domain") : domainLabel(source, id),
                 id == 0 ? std::string() : "domain " + std::to_string(id), counted(quests.count, "quest")};
    row.children = std::move(quests.direct);
    for (auto& [place, rows] : quests.bySubMap) {
        QuestRow subMap{Kind::SubMap, subMapLabel(source, id, place), "sub map " + std::to_string(place),
                        counted(rows.size(), "quest")};
        subMap.children = std::move(rows);
        row.children.push_back(std::move(subMap));
    }
    return row;
}

} // namespace

std::vector<QuestRow> questTree(const QuestTreeSource& source)
{
    std::vector<QuestRow> out;
    if (source.quests == nullptr) {
        return out;
    }
    Context context{source, {}};
    for (size_t i = 0; source.linkedNames != nullptr && i < source.linkedNames->size(); ++i) {
        context.linked.emplace((*source.linkedNames)[i], i);
    }
    // domain 0 stands for the quests without one and goes last
    std::map<i32, DomainQuests> domains;
    size_t chunkNumber = 0;
    for (const quest::Quest& item : *source.quests) {
        const quest::Field* script = item.field(48);
        const bool chunk = script != nullptr && script->kind == quest::ValueKind::Script && script->number > 0;
        const size_t number = chunk ? chunkNumber++ : 0;
        if (!matches(source, item)) {
            continue;
        }
        const std::optional<i32> domain = linkOf(item, 45);
        const std::optional<i32> subMap = linkOf(item, 46);
        DomainQuests& into = domains[domain.value_or(0)];
        into.count += 1;
        (domain && subMap ? into.bySubMap[*subMap] : into.direct).push_back(questRow(context, item, number));
    }
    std::optional<DomainQuests> without;
    for (auto& [id, quests] : domains) {
        if (id == 0) {
            without = std::move(quests);
        } else {
            out.push_back(domainNode(source, id, std::move(quests)));
        }
    }
    if (without) {
        out.push_back(domainNode(source, 0, std::move(*without)));
    }
    return out;
}

void QuestOpenRows::note(const std::string& key, bool place, bool open)
{
    std::set<std::string>& kept = place ? m_shut : m_opened;
    // a place is kept while shut, any other row while open
    if (place != open) {
        kept.insert(key);
    } else {
        kept.erase(key);
    }
}

bool QuestOpenRows::open(const std::string& key, bool place, bool searching) const
{
    if (place) {
        return searching || m_shut.count(key) == 0;
    }
    return m_opened.count(key) != 0;
}

void QuestOpenRows::clear()
{
    m_opened.clear();
    m_shut.clear();
}

size_t questRowCount(const std::vector<QuestRow>& rows)
{
    size_t count = 0;
    for (const QuestRow& row : rows) {
        count += row.kind == Kind::Quest ? 1 : questRowCount(row.children);
    }
    return count;
}

} // namespace th::app
