#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/effect/effect.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/lab/report.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <optional>
#include <utility>

namespace th::cli {

namespace {

json::Value effectFieldJson(const std::array<u8, 4>& flag, const effect::Field& field)
{
    json::Value out = json::Value::object();
    out.set("id", field.id);
    if (const lab::FieldEntry* entry = lab::fieldEntry(flag, std::to_string(field.id), lab::Scope::Pack)) {
        out.set("name", entry->name);
        out.set("confidence", lab::confidenceName(entry->confidence));
    }
    out.set("kind", effect::fieldKindName(field.kind));
    switch (field.kind) {
    case effect::Field::Kind::Number: {
        json::Value number = json::Value::object();
        number.set("int", field.asInt);
        if (std::isfinite(field.asFloat)) {
            number.set("float", static_cast<double>(field.asFloat));
        }
        out.set("value", std::move(number));
        break;
    }
    case effect::Field::Kind::Vec3: out.set("value", vec3(field.vec3)); break;
    case effect::Field::Kind::Text: out.set("value", field.text); break;
    case effect::Field::Kind::Byte: out.set("value", static_cast<int>(field.byte)); break;
    case effect::Field::Kind::List:
    case effect::Field::Kind::Raw: out.set("bytes", static_cast<unsigned long long>(field.size)); break;
    }
    return out;
}

json::Value atlasCellJson(const effect::AtlasCell& cell)
{
    return vec4(cell.left, cell.bottom, cell.right, cell.top);
}

/// The cell of the particle map an image index names, or null when the table
/// is not there or the index is outside it.
const effect::AtlasCell* atlasCellOf(const effect::ParticleMap* map, std::optional<i32> index)
{
    if (map == nullptr || !index || *index < 0 || static_cast<size_t>(*index) >= map->cells.size()) {
        return nullptr;
    }
    return &map->cells[static_cast<size_t>(*index)];
}

std::string cellText(const effect::AtlasCell& cell)
{
    return str::format("u {}..{} v {}..{}", cell.left, cell.right, cell.top, cell.bottom);
}

/// The JSON of one event of a particle type: the type it spawns, the sound it plays and its fields.
json::Value effectEventJson(const effect::Effect& parsed, const effect::Event& event)
{
    json::Value item = json::Value::object();
    item.set("id", event.id);
    item.set("name", event.name);
    if (event.targetEmitter) {
        item.set("targetEmitter", *event.targetEmitter);
        if (const effect::Emitter* target = parsed.emitter(*event.targetEmitter)) {
            item.set("targetName", target->name);
        }
    }
    if (!event.soundName.empty()) {
        item.set("soundName", event.soundName);
    }
    json::Value eventFields = json::Value::array();
    for (const effect::Field& field : event.fields) {
        eventFields.push(effectFieldJson(effect::recordClass::kEvent, field));
    }
    item.set("fields", std::move(eventFields));
    return item;
}

/// The JSON of one particle type: its images and their cells, its colours, its fields and its events.
json::Value emitterJson(const effect::Effect& parsed, const effect::Emitter& emitter, const effect::ParticleMap* map)
{
    json::Value entry = json::Value::object();
    entry.set("id", emitter.id);
    entry.set("name", emitter.name);
    if (const std::optional<i32> image = emitter.imageMin()) {
        entry.set("imageMin", *image);
        if (const effect::AtlasCell* cell = atlasCellOf(map, image)) {
            entry.set("imageMinCell", atlasCellJson(*cell));
        }
    }
    if (const std::optional<i32> image = emitter.imageMax()) {
        entry.set("imageMax", *image);
        if (const effect::AtlasCell* cell = atlasCellOf(map, image)) {
            entry.set("imageMaxCell", atlasCellJson(*cell));
        }
    }
    if (const std::optional<effect::Rgb> colour = emitter.colorMin()) {
        entry.set("colorMin", rgbText(*colour));
    }
    if (const std::optional<effect::Rgb> colour = emitter.colorMax()) {
        entry.set("colorMax", rgbText(*colour));
    }
    entry.set("nextEventId", emitter.nextEventId);
    json::Value fields = json::Value::array();
    for (const effect::Field& field : emitter.fields) {
        fields.push(effectFieldJson(effect::recordClass::kEmitter, field));
    }
    entry.set("fields", std::move(fields));
    json::Value events = json::Value::array();
    for (const effect::Event& event : emitter.events) {
        events.push(effectEventJson(parsed, event));
    }
    entry.set("events", std::move(events));
    return entry;
}

json::Value effectJson(const effect::Effect& parsed, const effect::ParticleMap* map)
{
    json::Value out = json::Value::object();
    out.set("chunk", parsed.chunk);
    out.set("name", parsed.name);
    out.set("globalId", parsed.globalId);
    out.set("flag", static_cast<int>(parsed.flag));
    out.set("nextEmitterId", parsed.nextEmitterId);
    json::Value emitters = json::Value::array();
    for (const effect::Emitter& emitter : parsed.emitters) {
        emitters.push(emitterJson(parsed, emitter, map));
    }
    out.set("emitters", std::move(emitters));
    return out;
}

void printEffectFields(const std::array<u8, 4>& flag, const std::vector<effect::Field>& fields,
                       const std::vector<u32>& skip, const char* indent)
{
    for (const effect::Field& field : fields) {
        if (std::find(skip.begin(), skip.end(), field.id) != skip.end()) {
            continue;
        }
        line("{}{} {} {}", indent, padLeft(std::to_string(field.id), 3), padRight(effectFieldName(flag, field.id), 28),
             fieldValueText(flag, field));
    }
}

void printEffect(const effect::Effect& parsed, const effect::ParticleMap* map)
{
    line("effect     : {}  {}  (global id {}, flag {})", parsed.chunk, parsed.name, parsed.globalId,
         static_cast<int>(parsed.flag));
    line("types      : {}, next id {}; events {}", parsed.emitters.size(), parsed.nextEmitterId, parsed.eventCount());
    for (const effect::Emitter& emitter : parsed.emitters) {
        std::string image = "-";
        if (const std::optional<i32> low = emitter.imageMin()) {
            image = std::to_string(*low);
            if (const std::optional<i32> high = emitter.imageMax(); high && *high != *low) {
                image += ".." + std::to_string(*high);
            }
            if (const effect::AtlasCell* cell = atlasCellOf(map, low)) {
                image += " (" + cellText(*cell) + ")";
            }
        }
        std::string colour = "-";
        if (const std::optional<effect::Rgb> low = emitter.colorMin()) {
            colour = rgbText(*low);
            if (const std::optional<effect::Rgb> high = emitter.colorMax()) {
                const std::string text = rgbText(*high);
                if (text != colour) {
                    colour += ".." + text;
                }
            }
        }
        line("");
        line("  type {}  {}  image {}  colour {}  events {}",
             emitter.id < 0 ? std::string("-") : std::to_string(emitter.id), emitter.name, image, colour,
             emitter.events.size());
        printEffectFields(effect::recordClass::kEmitter, emitter.fields,
                          {effect::emitterField::kId, effect::emitterField::kName, effect::emitterField::kEvents},
                          "      ");
        for (const effect::Event& event : emitter.events) {
            std::string target = "-";
            if (event.targetEmitter) {
                target = "type " + std::to_string(*event.targetEmitter);
                const effect::Emitter* named = parsed.emitter(*event.targetEmitter);
                target += named ? " (" + named->name + ")" : " (no such type)";
            }
            line("      event {}  {}  -> {}{}", event.id < 0 ? std::string("-") : std::to_string(event.id), event.name,
                 target, event.soundName.empty() ? std::string() : "  sound " + event.soundName);
            printEffectFields(effect::recordClass::kEvent, event.fields,
                              {effect::eventField::kId, effect::eventField::kName, effect::eventField::kTargetEmitter,
                               effect::eventField::kSoundLink},
                              "          ");
        }
    }
}

/// What the parts of `thcli effect` share: where the pack lies, the options and the cells of the particle map.
struct EffectCommand
{
    std::filesystem::path path;
    std::string wanted;
    bool asJson = false;
    const effect::ParticleMap* cells = nullptr;
};

/// The particle map of the system pack: the pack opened, or the one under --root; none when it does not load.
std::optional<effect::ParticleMap> loadEffectMap(const Args& args, const std::filesystem::path& path,
                                                 const container::Pack& opened)
{
    // the particle map lives in the system pack: the one opened, or the one
    // under the root given beside another pack
    std::optional<effect::ParticleMap> map;
    std::filesystem::path systemPack = path;
    if (!args.get("root").empty()) {
        systemPack = effectPackPath(file::fromUtf8(args.get("root")));
    }
    if (systemPack == path) {
        if (Result<effect::ParticleMap> table = effect::loadParticleMap(opened)) {
            map = std::move(*table);
        }
    } else if (Result<container::Pack> system = container::Pack::open(systemPack)) {
        if (Result<effect::ParticleMap> table = effect::loadParticleMap(*system)) {
            map = std::move(*table);
        }
    }
    return map;
}

/// The entry of one effect in the JSON list of every effect.
json::Value effectSummaryJson(const effect::Effect& parsed)
{
    json::Value entry = json::Value::object();
    entry.set("chunk", parsed.chunk);
    entry.set("name", parsed.name);
    entry.set("globalId", parsed.globalId);
    entry.set("emitters", static_cast<unsigned long long>(parsed.emitters.size()));
    entry.set("events", static_cast<unsigned long long>(parsed.eventCount()));
    return entry;
}

/// Prints every effect of the pack, one line or one JSON entry each; the exit code.
int listEffects(const EffectCommand& command, const effect::EffectLoader& loader)
{
    json::Value all = json::Value::array();
    size_t emitters = 0;
    size_t events = 0;
    for (const container::AssetRecord& record : loader.effects()) {
        Result<effect::Effect> parsed = loader.load(record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        emitters += parsed->emitters.size();
        events += parsed->eventCount();
        if (command.asJson) {
            all.push(effectSummaryJson(*parsed));
            continue;
        }
        line("{} {} {} {} types {} events", padRight(parsed->chunk, 18), padRight(parsed->name, 40),
             padLeft(std::to_string(parsed->globalId), 10), padLeft(std::to_string(parsed->emitters.size()), 3),
             padLeft(std::to_string(parsed->eventCount()), 3));
    }
    const effect::ParticleMap* cells = command.cells;
    if (command.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(command.path));
        out.set("effects", std::move(all));
        if (cells) {
            out.set("particleMapCells", static_cast<unsigned long long>(cells->cells.size()));
        }
        printJson(out);
    } else {
        line("");
        line("{} effects, {} particle types, {} events in {}{}", loader.effects().size(), emitters, events,
             file::toUtf8(command.path),
             cells ? str::format("; particle map {} of {} cells", cells->magic, cells->cells.size()) : std::string());
    }
    return 0;
}

/// Prints the effects the second argument names with their particle types; the exit code.
int showEffects(const EffectCommand& command, const effect::EffectLoader& loader)
{
    const std::vector<const container::AssetRecord*> found = loader.find(command.wanted);
    if (found.empty()) {
        return fail("no effect record is named " + command.wanted);
    }
    json::Value all = json::Value::array();
    bool first = true;
    for (const container::AssetRecord* record : found) {
        Result<effect::Effect> parsed = loader.load(*record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        if (command.asJson) {
            all.push(effectJson(*parsed, command.cells));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        line("file       : {}", file::toUtf8(command.path));
        printEffect(*parsed, command.cells);
    }
    if (command.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(command.path));
        out.set("effects", std::move(all));
        printJson(out);
    }
    return 0;
}

constexpr Argument kEffectArguments[] = {
    {.name = "pack|game root",
     .kind = Kind::FileOrRoot,
     .meaning = "a pack, or a game root standing for its Resources/System.psp"},
    {.name = "name|chunk", .required = false, .meaning = "an effect by its name or chunk"},
};
constexpr Option kEffectOptions[] = {
    kJsonOption,
    {.name = "root",
     .kind = Kind::GameRoot,
     .placeholder = "<game root>",
     .meaning = "game root whose system pack holds the particle map, for a pack other than it"},
};
constexpr Form kEffectForms[] = {
    {.id = "effect",
     .usage = "thcli effect <pack|game root> [<name|chunk>] [--json] [--root <game root>]",
     .description = "the particle effects of the namespaces of a pack (a game root names System.psp): one line "
                    "each, or for one name its particle types with their fields, the events that spawn other types "
                    "or play a sound, and the cells of the particle map the sprites are cut from; --root reaches "
                    "the map table of the system pack from another pack",
     .arguments = kEffectArguments,
     .options = kEffectOptions},
};

} // namespace

const Description kEffectDescription{.summary = "the particle effects of the namespaces of a pack",
                                     .forms = kEffectForms};

int runEffect(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli effect <pack|game root> [<name|chunk>] [--root <game root>] [--json]");
    }
    const std::filesystem::path given = file::fromUtf8(args.positional[0]);
    const std::filesystem::path path = effectPackPath(given);
    Result<container::Pack> opened = container::Pack::open(path);
    if (!opened) {
        return fail(opened.error().message);
    }
    const effect::EffectLoader loader(*opened);
    EffectCommand command;
    command.path = path;
    command.wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    command.asJson = args.has("json");

    const std::optional<effect::ParticleMap> map = loadEffectMap(args, path, *opened);
    command.cells = map ? &*map : nullptr;

    if (command.wanted.empty()) {
        return listEffects(command, loader);
    }
    return showEffects(command, loader);
}

} // namespace th::cli
