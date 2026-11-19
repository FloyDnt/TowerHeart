#include "quest_edit.hpp"

#include <th/core/strings.hpp>

#include <array>
#include <charconv>
#include <utility>

namespace th::app {
namespace {

/// One property: its label, its field and whether the field is the one
/// field of a block, {20 value}.
struct PropertyRow
{
    std::string_view label;
    u32 field = 0;
    bool block = false;
};

constexpr std::array<PropertyRow, kQuestPropertyCount> kProperties = {{
    {"Description", 43, true},
    {"Done", 44, true},
    {"Done evil", 52, true},
    {"Domain", 45, true},
    {"Subdomain", 46, true},
    {"CounterMax", 50, false},
    {"ShowCorruption", 54, false},
    {"Redemption", 55, false},
    {"Field 51", 51, false},
}};

const PropertyRow& rowOf(QuestProperty property)
{
    return kProperties[static_cast<size_t>(property)];
}

bool isKey(QuestProperty property)
{
    return property == QuestProperty::Description || property == QuestProperty::Done ||
           property == QuestProperty::DoneEvil;
}

bool isFlag(QuestProperty property)
{
    return property == QuestProperty::ShowCorruption || property == QuestProperty::Redemption;
}

/// A label without its spaces, in lower case.
std::string folded(std::string_view label)
{
    std::string out;
    for (const char c : str::toLower(label)) {
        if (c != ' ') {
            out.push_back(c);
        }
    }
    return out;
}

std::optional<i32> numberOf(std::string_view text)
{
    i32 value = 0;
    const char* end = text.data() + text.size();
    const std::from_chars_result read = std::from_chars(text.data(), end, value);
    return read.ec == std::errc() && read.ptr == end && !text.empty() ? std::optional<i32>(value) : std::nullopt;
}

/// The domains of the campaign an edit is checked against, null when they
/// are not known.
using Domains = const std::vector<lab::CampaignDomain>*;

/// The domain with that id among the known ones; null when it is not there.
const lab::CampaignDomain* domainOf(Domains domains, std::optional<i32> id)
{
    for (size_t i = 0; domains != nullptr && id && i < domains->size(); ++i) {
        if ((*domains)[i].id == *id) {
            return &(*domains)[i];
        }
    }
    return nullptr;
}

/// "Mellow Hills has 6 sub maps, 0 to 5", "Nuberia has no sub map".
std::string subMapsText(const lab::CampaignDomain& domain)
{
    const size_t count = domain.subMaps.size();
    return count == 0 ? domain.name + " has no sub map"
                      : str::format("{} has {} sub maps, 0 to {}", domain.name, count, count - 1);
}

/// Why the quest does not take that domain (none: taken out), or nothing.
std::optional<std::string> domainRefusal(const quest::Quest& quest, std::optional<i32> domain, Domains domains)
{
    const std::optional<i32> subMap = numberOf(questValue(quest, QuestProperty::Subdomain));
    if (domain && (*domain < 1 || *domain > 5)) {
        return std::string("a domain is 1 to 5, or none");
    }
    if (!domain && subMap) {
        return str::format("{} names a sub map of its domain: take the sub map out first", quest.name);
    }
    // the sub map the quest names has to be one of the new domain
    const lab::CampaignDomain* known = domainOf(domains, domain);
    if (known != nullptr && subMap && static_cast<size_t>(*subMap) >= known->subMaps.size()) {
        return str::format("{} names sub map {}, and {}: take the sub map out first", quest.name, *subMap,
                           subMapsText(*known));
    }
    return std::nullopt;
}

/// Why the quest does not take that sub map (none: taken out), or nothing.
std::optional<std::string> subMapRefusal(const quest::Quest& quest, std::optional<i32> subMap, Domains domains)
{
    const std::optional<i32> domain = numberOf(questValue(quest, QuestProperty::Domain));
    if (subMap && *subMap < 0) {
        return std::string("a sub map is its place among the sub maps of the domain, from 0");
    }
    if (subMap && !domain) {
        return str::format("{} has no domain, so no sub map of one", quest.name);
    }
    const lab::CampaignDomain* known = domainOf(domains, domain);
    if (known != nullptr && subMap && static_cast<size_t>(*subMap) >= known->subMaps.size()) {
        return subMapsText(*known);
    }
    return std::nullopt;
}

/// Why the value is no value of the property, or nothing when it is one.
/// `value` is empty for a key, a domain or a sub map taken out.
std::optional<std::string> valueRefusal(const quest::Quest& quest, QuestProperty property, std::string_view value,
                                        Domains domains)
{
    if (isKey(property)) {
        return std::nullopt;
    }
    const bool link = property == QuestProperty::Domain || property == QuestProperty::Subdomain;
    const std::optional<i32> number = numberOf(value);
    if (!number && !(link && value.empty())) {
        return str::format("{} takes a whole number, not {}", questPropertyLabel(property), value);
    }
    if (property == QuestProperty::Domain) {
        return domainRefusal(quest, number, domains);
    }
    if (property == QuestProperty::Subdomain) {
        return subMapRefusal(quest, number, domains);
    }
    if (isFlag(property) && *number != 0 && *number != 1) {
        return str::format("{} is 0 or 1", questPropertyLabel(property));
    }
    return std::nullopt;
}

} // namespace

std::string_view questPropertyLabel(QuestProperty property)
{
    return rowOf(property).label;
}

std::optional<QuestProperty> questPropertyLabelled(std::string_view label)
{
    const std::string wanted = folded(label);
    for (size_t i = 0; i < kProperties.size(); ++i) {
        if (folded(kProperties[i].label) == wanted) {
            return static_cast<QuestProperty>(i);
        }
    }
    return std::nullopt;
}

std::string questWalk(i32 questId, QuestProperty property)
{
    const PropertyRow& row = rowOf(property);
    return str::format("1/#{}/{}{}", questId, row.field, row.block ? "/20" : "");
}

std::string questValue(const quest::Quest& quest, QuestProperty property)
{
    const quest::Field* field = quest.field(rowOf(property).field);
    if (isKey(property)) {
        return field != nullptr && field->kind == quest::ValueKind::Key ? field->text : std::string();
    }
    if (rowOf(property).block) {
        return field != nullptr && field->kind == quest::ValueKind::Count ? std::to_string(field->number)
                                                                          : std::string();
    }
    return std::to_string(field != nullptr ? field->number : 0);
}

Result<lab::EditRequest> questRequest(const quest::Quest& quest, QuestProperty property, std::string_view value,
                                      const std::vector<lab::CampaignDomain>* domains)
{
    // "none" is how the tree spells a block the record leaves empty
    const std::string wanted = rowOf(property).block && value == "none" ? std::string() : std::string(value);
    if (const std::optional<std::string> refusal = valueRefusal(quest, property, wanted, domains)) {
        return Error(*refusal);
    }
    if (wanted == questValue(quest, property)) {
        return Error(str::format("{} of {} holds {} already", questPropertyLabel(property), quest.name,
                                 wanted.empty() ? std::string("none") : wanted));
    }
    lab::EditRequest request;
    request.locator = lab::EditLocator::walk(questWalk(quest.id, property));
    request.value.text = wanted;
    return request;
}

std::string renameRefusal(const quest::Quest& quest, std::optional<size_t> sites)
{
    if (!sites) {
        return str::format("{} is not renamed: the scripts call a quest by its name, and the call sites that name "
                           "it are still being read",
                           quest.name);
    }
    return str::format("{} is not renamed: {} call sites of the scripts name it and would name no quest", quest.name,
                       *sites);
}

void QuestNote::sent(std::string text)
{
    m_text = std::move(text);
    m_awaitsStep = true;
}

void QuestNote::refused(std::string text)
{
    m_text = std::move(text);
    m_awaitsStep = false;
}

void QuestNote::stepLanded()
{
    // the step of the edit the note announces keeps it; any later one takes it
    if (!std::exchange(m_awaitsStep, false)) {
        m_text.clear();
    }
}

void QuestNote::clear()
{
    m_text.clear();
    m_awaitsStep = false;
}

} // namespace th::app
