#include "commands.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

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
constexpr Form kQuestsForms[] = {
    {.id = "quests",
     .usage = "thcli quests <game root> [--lang <language>] [--json]",
     .description = "the 82 quest records with their strings resolved",
     .arguments = kQuestsArguments,
     .options = kQuestsOptions},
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

} // namespace

int runQuests(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli quests <game root> [--lang <language>] [--json]");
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
