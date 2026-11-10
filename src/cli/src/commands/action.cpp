#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/effect/effect.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/text_exporter.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

namespace th::cli {

namespace {

/// Whether the pack is the system pack by name.
bool isSystemPack(const std::filesystem::path& path)
{
    return str::iequals(file::toUtf8(path.filename()), "System.psp");
}

/// The fields of an event of a sound action worth a line: the ones the
/// schema names, and any other that is not a zero vector or the -1 of the
/// particle type an action never spawns.
void printActionEventFields(const effect::Event& event)
{
    for (const effect::Field& field : event.fields) {
        if (field.id == effect::eventField::kId || field.id == effect::eventField::kName ||
            field.id == effect::eventField::kSoundLink || field.id == effect::eventField::kTargetEmitter) {
            continue;
        }
        if (field.kind == effect::Field::Kind::Vec3 && field.vec3.x == 0.0f && field.vec3.y == 0.0f &&
            field.vec3.z == 0.0f) {
            continue;
        }
        line("{}{} {} {}", "          ", padLeft(std::to_string(field.id), 3),
             padRight(effectFieldName(effect::recordClass::kEvent, field.id), 28),
             fieldValueText(effect::recordClass::kEvent, field));
    }
}

std::string soundColumn(const effect::Event& event, const exporter::ActionResolver& resolver)
{
    if (event.soundChunk.empty() && event.soundName.empty()) {
        return "-";
    }
    std::string text = event.soundChunk.empty() ? std::string("?") : event.soundChunk;
    if (!event.soundName.empty()) {
        text += "  " + event.soundName;
    }
    const exporter::ResolvedSound resolved = exporter::resolveSound(event.soundChunk, resolver);
    if (resolved.resolved) {
        text += "  (" + resolved.file;
        if (!resolved.name.empty() && resolved.name != event.soundName) {
            text += ", record " + resolved.name;
        }
        text += ")";
    } else {
        text += "  (unresolved)";
    }
    return text;
}

void printAction(const effect::Action& action, const exporter::ActionResolver& resolver)
{
    line("action     : {}  {}  (global id {}, flag {})", action.chunk, action.name, action.globalId,
         static_cast<int>(action.flag));
    std::string limits;
    if (action.maxSimultaneous) {
        limits += str::format("; max simultaneous {}", *action.maxSimultaneous);
    }
    if (action.nextDelay) {
        limits += str::format("; next delay {} s", *action.nextDelay);
        if (action.nextDelaySpread) {
            limits += str::format(" +- {}", *action.nextDelaySpread);
        }
    }
    line("events     : {}, next id {}{}", action.events.size(), action.nextEventId, limits);
    for (const effect::Event& event : action.events) {
        line("");
        line("  event {}  {}  sound {}", event.id < 0 ? std::string("-") : std::to_string(event.id), event.name,
             soundColumn(event, resolver));
        printActionEventFields(event);
    }
}

std::string weightText(const std::optional<i32>& weight)
{
    return weight ? std::to_string(*weight) : std::string("-");
}

/// The document --priorities --json prints: item 71 of the system pack.
Result<json::Value> targetPrioritiesDocument(const container::Pack& systemPack)
{
    Result<effect::TargetPriorities> priorities = effect::loadTargetPriorities(systemPack);
    if (!priorities) {
        return priorities.error();
    }
    json::Value out = exporter::targetPrioritiesJson(*priorities);
    out.set("file", file::toUtf8(systemPack.path()));
    return out;
}

/// The document --slots --json prints: item 78 of the system pack, each slot
/// resolved to the record it names.
Result<json::Value> actionSlotsDocument(const container::Pack& systemPack)
{
    Result<effect::ActionSlots> slots = effect::loadActionSlots(systemPack);
    if (!slots) {
        return slots.error();
    }
    const effect::ActionLoader actions(systemPack);
    const effect::EffectLoader effects(systemPack);
    json::Value out = exporter::actionSlotsJson(*slots, &actions, &effects);
    out.set("file", file::toUtf8(systemPack.path()));
    return out;
}

/// --priorities and --slots as JSON: the document of the one asked, or one
/// object that holds both.
int printActionTablesJson(const Args& args, const container::Pack& systemPack)
{
    json::Value both = json::Value::object();
    if (args.has("priorities")) {
        Result<json::Value> priorities = targetPrioritiesDocument(systemPack);
        if (!priorities) {
            return fail(priorities.error().message);
        }
        both.set("priorities", std::move(*priorities));
    }
    if (args.has("slots")) {
        Result<json::Value> slots = actionSlotsDocument(systemPack);
        if (!slots) {
            return fail(slots.error().message);
        }
        both.set("slots", std::move(*slots));
    }
    // one table asked prints its own document
    printJson(both.asObject().size() == 1 ? both.asObject().front().second : both);
    return 0;
}

int printTargetPriorities(const container::Pack& systemPack)
{
    Result<effect::TargetPriorities> priorities = effect::loadTargetPriorities(systemPack);
    if (!priorities) {
        return fail(priorities.error().message);
    }
    line("file       : {}", file::toUtf8(systemPack.path()));
    line("item 71    : {} target priority sets, next id {}; fields 40 {} 43 {} 46 {}", priorities->sets.size(),
         priorities->nextSetId, priorities->range, static_cast<int>(priorities->flag), priorities->rangeTwo);
    line("");
    line("{} {} {} {} {} {} {} {}", pad("id", 3), pad("name", 40), padLeft("brown", 6), padLeft("red", 6),
         padLeft("green", 6), padLeft("blue", 6), padLeft("others", 6), padLeft("overlord", 8));
    for (const effect::TargetPrioritySet& set : priorities->sets) {
        line("{} {} {} {} {} {} {} {}", pad(std::to_string(set.id), 3), pad(set.name, 40),
             padLeft(weightText(set.brown), 6), padLeft(weightText(set.red), 6), padLeft(weightText(set.green), 6),
             padLeft(weightText(set.blue), 6), padLeft(weightText(set.others), 6),
             padLeft(weightText(set.overlord), 8));
    }
    return 0;
}

int printActionSlots(const container::Pack& systemPack)
{
    Result<effect::ActionSlots> slots = effect::loadActionSlots(systemPack);
    if (!slots) {
        return fail(slots.error().message);
    }
    const effect::ActionLoader actions(systemPack);
    const effect::EffectLoader effects(systemPack);
    const json::Value document = exporter::actionSlotsJson(*slots, &actions, &effects);
    line("file       : {}", file::toUtf8(systemPack.path()));
    std::string numbers;
    for (const effect::Field& field : slots->parameters) {
        if (field.id != 40) {
            numbers += str::format(" {}={}", field.id, fieldValueText({}, field));
        }
    }
    line("item 78    : {} bound slots, version {}; other numbers{}", slots->entries.size(), slots->version, numbers);
    line("");
    line("{} {} {} {} {}", pad("slot", 4), padLeft("global id", 10), pad("kind", 7), pad("chunk", 12), "name");
    size_t index = 0;
    for (const json::Value& entry : document.get("slots").asArray()) {
        const effect::ActionSlot& slot = slots->entries[index++];
        const bool resolved = entry.get("resolved").asBool();
        line("{} {} {} {} {}", pad(std::to_string(slot.slot), 4), padLeft(std::to_string(slot.targetId), 10),
             pad(resolved ? entry.get("kind").asString() : std::string("?"), 7),
             pad(resolved ? entry.get("chunk").asString() : std::string("-"), 12), slot.name);
    }
    return 0;
}

/// What the parts of `thcli action` share: the pack opened, where it lies, the installation and the options.
struct ActionCommand
{
    std::filesystem::path path;
    const container::Pack* pack = nullptr;
    std::filesystem::path gameRoot;
    std::string wanted;
    bool asJson = false;
};

/// Prints item 71 (--priorities) and item 78 (--slots) of the system pack; the exit code.
int runActionTables(const Args& args, const ActionCommand& command)
{
    // both tables live in the system pack: the one opened, or the one of the installation
    std::optional<container::Pack> system;
    const container::Pack* systemPack = command.pack;
    if (!isSystemPack(command.path)) {
        if (command.gameRoot.empty()) {
            return fail("--slots and --priorities read System.psp: name it, or a game root, or pass --root");
        }
        Result<container::Pack> loaded = container::Pack::open(effectPackPath(command.gameRoot));
        if (!loaded) {
            return fail(loaded.error().message);
        }
        system = std::move(*loaded);
        systemPack = &*system;
    }
    if (command.asJson) {
        return printActionTablesJson(args, *systemPack);
    }
    if (args.has("priorities")) {
        if (const int code = printTargetPriorities(*systemPack); code != 0) {
            return code;
        }
        if (args.has("slots")) {
            line("");
        }
    }
    if (args.has("slots")) {
        return printActionSlots(*systemPack);
    }
    return 0;
}

/// The entry of one action in the JSON list of every action.
json::Value actionSummaryJson(const effect::Action& action)
{
    json::Value entry = json::Value::object();
    entry.set("chunk", action.chunk);
    entry.set("name", action.name);
    entry.set("globalId", static_cast<unsigned>(action.globalId));
    entry.set("events", static_cast<unsigned long long>(action.events.size()));
    if (action.maxSimultaneous) {
        entry.set("maxSimultaneous", *action.maxSimultaneous);
    }
    if (action.nextDelay) {
        entry.set("nextDelay", static_cast<double>(*action.nextDelay));
    }
    return entry;
}

/// Prints the line of one action in the list of every action.
void printActionSummary(const effect::Action& action)
{
    std::string delay = "-";
    if (action.nextDelay) {
        delay = str::format("{}", *action.nextDelay);
        if (action.nextDelaySpread) {
            delay += str::format(" +- {}", *action.nextDelaySpread);
        }
    }
    line("{} {} {} {} {} {}", pad(action.chunk, 16), pad(action.name, 40), padLeft(std::to_string(action.globalId), 10),
         padLeft(std::to_string(action.events.size()), 6),
         padLeft(action.maxSimultaneous ? std::to_string(*action.maxSimultaneous) : std::string("-"), 4), delay);
}

/// Prints every sound action of the pack, one line or one JSON entry each; the exit code.
int listActions(const ActionCommand& command, const effect::ActionLoader& loader)
{
    json::Value all = json::Value::array();
    size_t events = 0;
    if (!command.asJson) {
        line("{} {} {} {} {} {}", pad("chunk", 16), pad("name", 40), padLeft("global id", 10), padLeft("events", 6),
             padLeft("max", 4), "next delay");
    }
    for (const container::AssetRecord& record : loader.actions()) {
        Result<effect::Action> parsed = loader.load(record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        events += parsed->events.size();
        if (command.asJson) {
            all.push(actionSummaryJson(*parsed));
            continue;
        }
        printActionSummary(*parsed);
    }
    if (command.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(command.path));
        out.set("actions", std::move(all));
        printJson(out);
    } else {
        line("");
        line("{} sound actions, {} events in {}", loader.actions().size(), events, file::toUtf8(command.path));
    }
    return 0;
}

/// Loads the actions of the records found into `actions`; the exit code of the first that does not load, or 0.
int loadActions(const effect::ActionLoader& loader, const std::vector<const container::AssetRecord*>& found,
                std::vector<effect::Action>& actions)
{
    for (const container::AssetRecord* record : found) {
        Result<effect::Action> parsed = loader.load(*record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        actions.push_back(std::move(*parsed));
    }
    return 0;
}

/// The resolver of the sounds of the actions and the chunk index it may point into.
struct ActionSounds
{
    exporter::ActionResolver resolver;
    std::unique_ptr<project::Catalog> catalog;
    std::unique_ptr<project::ChunkIndex> index;
};

/// Whether an event of the actions plays a sound record the pack itself does not hold.
bool soundsElsewhere(const container::Pack& pack, const std::vector<effect::Action>& actions)
{
    bool elsewhere = false;
    for (const effect::Action& action : actions) {
        for (const effect::Event& event : action.events) {
            elsewhere = elsewhere || (!event.soundChunk.empty() && pack.findRecord(event.soundChunk) == nullptr);
        }
    }
    return elsewhere;
}

/// Points the resolver at the pack, and at the chunk index of the installation when a sound lies elsewhere.
void resolveSounds(ActionSounds& sounds, const ActionCommand& command, const std::vector<effect::Action>& actions)
{
    // the sounds: the pack itself first; the chunk index of the installation
    // is built only when a sound lies elsewhere and a root is known
    sounds.resolver.pack = command.pack;
    sounds.resolver.gameRoot = command.gameRoot;
    const bool elsewhere = soundsElsewhere(*command.pack, actions);
    if (elsewhere && !command.gameRoot.empty()) {
        Result<project::Catalog> built = project::Catalog::build(ContentRoot{command.gameRoot});
        if (built) {
            sounds.catalog = std::make_unique<project::Catalog>(std::move(*built));
            sounds.index = std::make_unique<project::ChunkIndex>(project::ChunkIndex::build(*sounds.catalog));
            sounds.resolver.chunks = sounds.index.get();
        }
    }
}

/// Prints the actions with their events and sounds, or their JSON document.
void printActions(const ActionCommand& command, const std::vector<effect::Action>& actions,
                  const exporter::ActionResolver& resolver)
{
    json::Value all = json::Value::array();
    bool first = true;
    for (const effect::Action& action : actions) {
        if (command.asJson) {
            all.push(exporter::actionJson(action, resolver));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        line("file       : {}", file::toUtf8(command.path));
        printAction(action, resolver);
    }
    if (command.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(command.path));
        out.set("actions", std::move(all));
        printJson(out);
    }
}

/// Prints the sound actions the second argument names; the exit code.
int showActions(const ActionCommand& command, const effect::ActionLoader& loader)
{
    const std::vector<const container::AssetRecord*> found = loader.find(command.wanted);
    if (found.empty()) {
        return fail("no sound action is named " + command.wanted);
    }
    std::vector<effect::Action> actions;
    if (const int code = loadActions(loader, found, actions); code != 0) {
        return code;
    }
    ActionSounds sounds;
    resolveSounds(sounds, command, actions);
    printActions(command, actions, sounds.resolver);
    return 0;
}

constexpr Argument kActionArguments[] = {
    {.name = "pack|game root",
     .kind = Kind::FileOrRoot,
     .meaning = "a pack, or a game root standing for its Resources/System.psp"},
    {.name = "name|chunk", .required = false, .meaning = "an action by its name or chunk"},
};
constexpr Option kActionOptions[] = {
    kJsonOption,
    {.name = "root",
     .kind = Kind::GameRoot,
     .placeholder = "<game root>",
     .meaning = "the installation the sound records are found in; found above the pack unless given"},
    {.name = "slots", .meaning = "the slots of item 78 of the system pack"},
    {.name = "priorities", .meaning = "the target priority sets of item 71 of the system pack"},
};
constexpr Form kActionForms[] = {
    {.id = "action",
     .usage = "thcli action <pack|game root> [<name|chunk>] [--json] [--root <game root>] [--slots] [--priorities]",
     .description = "the sound actions of the namespaces of a pack (a game root names System.psp): one line each, "
                    "or for one name its events with the sound record each one plays, the pack that holds it when "
                    "the installation is found above the pack or by --root, and the fields the schema names; "
                    "--slots lists item 78 of the system pack, the engine events bound to an action, --priorities "
                    "item 71, the target priority sets of the minion colours",
     .arguments = kActionArguments,
     .options = kActionOptions},
};

} // namespace

const Description kActionDescription{.summary = "the sound actions of the namespaces of a pack", .forms = kActionForms};

int runAction(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli action <pack|game root> [<name|chunk>] [--root <game root>] [--slots] "
                    "[--priorities] [--json]");
    }
    const std::filesystem::path given = file::fromUtf8(args.positional[0]);
    const std::filesystem::path path = effectPackPath(given);
    Result<container::Pack> opened = container::Pack::open(path);
    if (!opened) {
        return fail(opened.error().message);
    }
    ActionCommand command;
    command.path = path;
    command.pack = &*opened;
    command.wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    command.asJson = args.has("json");
    command.gameRoot = args.has("root") ? file::fromUtf8(args.get("root")) : installationOf(path);
    if (args.has("root") && !ContentRoot(command.gameRoot).valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + args.get("root"));
    }

    if (args.has("slots") || args.has("priorities")) {
        return runActionTables(args, command);
    }

    const effect::ActionLoader loader(*opened);
    if (command.wanted.empty()) {
        return listActions(command, loader);
    }
    return showActions(command, loader);
}

} // namespace th::cli
