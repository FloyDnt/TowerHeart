#include "quest_edit.hpp"

#include <th/core/strings.hpp>

#include <array>
#include <charconv>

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

/// Why the quest does not take that domain (none: taken out), or nothing.
std::optional<std::string> domainRefusal(const quest::Quest& quest, std::optional<i32> domain)
{
    if (domain && (*domain < 1 || *domain > 5)) {
        return std::string("a domain is 1 to 5, or none");
    }
    if (!domain && !questValue(quest, QuestProperty::Subdomain).empty()) {
        return str::format("{} names a sub map of its domain: take the sub map out first", quest.name);
    }
    return std::nullopt;
}

/// Why the quest does not take that sub map (none: taken out), or nothing.
std::optional<std::string> subMapRefusal(const quest::Quest& quest, std::optional<i32> subMap)
{
    if (subMap && *subMap < 0) {
        return std::string("a sub map is its place among the sub maps of the domain, from 0");
    }
    if (subMap && questValue(quest, QuestProperty::Domain).empty()) {
        return str::format("{} has no domain, so no sub map of one", quest.name);
    }
    return std::nullopt;
}

/// Why the value is no value of the property, or nothing when it is one.
/// `value` is empty for a key, a domain or a sub map taken out.
std::optional<std::string> valueRefusal(const quest::Quest& quest, QuestProperty property, std::string_view value)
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
        return domainRefusal(quest, number);
    }
    if (property == QuestProperty::Subdomain) {
        return subMapRefusal(quest, number);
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

Result<lab::EditRequest> questRequest(const quest::Quest& quest, QuestProperty property, std::string_view value)
{
    // "none" is how the tree spells a block the record leaves empty
    const std::string wanted = rowOf(property).block && value == "none" ? std::string() : std::string(value);
    if (const std::optional<std::string> refusal = valueRefusal(quest, property, wanted)) {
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

} // namespace th::app
