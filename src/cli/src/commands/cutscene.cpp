#include "commands.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/text_exporter.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

namespace th::cli {

namespace {

/// Seconds right aligned in a column of its own.
std::string timeColumn(const map::CutsceneEvent& event, size_t width)
{
    std::string text = exporter::cutsceneEventTime(event);
    if (text.size() < width) {
        text.insert(text.begin(), static_cast<std::string::difference_type>(width - text.size()), ' ');
    }
    return text;
}

/// "slot 30 CS_Skip (id 501)", or the id alone when the map carries no such
/// script.
std::string hookText(const map::Map& m, const map::ScriptHook& hook)
{
    const map::ScriptEntry* script = m.scriptById(hook.scriptId);
    return "slot " + std::to_string(hook.slot) + " " +
           (script ? script->name + " (id " + std::to_string(hook.scriptId) + ")"
                   : std::to_string(hook.scriptId) + " - no script of the map carries that id");
}

json::Value cutsceneEventJson(const exporter::CutsceneEventView& view)
{
    const map::CutsceneEvent& event = *view.event;
    json::Value item = json::Value::object();
    item.set("class", static_cast<unsigned>(event.recordClass));
    item.set("kind", view.kind);
    if (event.hasTime) {
        item.set("time", static_cast<double>(event.time));
    }
    item.set("label", event.name);
    item.set("detail", view.detail);
    if (view.camera) {
        json::Value camera = json::Value::object();
        camera.set("id", view.camera->id);
        camera.set("name", view.camera->name);
        camera.set("position", vec3(view.camera->position));
        camera.set("forward", vec3(view.camera->forward));
        camera.set("up", vec3(view.camera->up));
        item.set("camera", std::move(camera));
    } else if (event.cameraId != 0) {
        item.set("cameraId", event.cameraId);
    }
    if (!view.actor.empty()) {
        item.set("actor", view.actor);
    }
    if (!view.textKey.empty()) {
        item.set("textKey", view.textKey);
    }
    if (!view.text.empty()) {
        item.set("text", view.text);
    }
    if (!view.voice.empty()) {
        item.set("voice", view.voice);
    }
    if (!event.subject.empty()) {
        item.set("subject", event.subject);
    }
    if (!event.chunk.empty()) {
        item.set("chunk", event.chunk);
    }
    if (event.duration != 0.0f) {
        item.set("duration", static_cast<double>(event.duration));
    }
    if (event.count != 0) {
        item.set("count", event.count);
    }
    if (event.recordClass == map::cutsceneEvent::kScript) {
        item.set("source", event.script.source);
        item.set("bytecodeBytes", event.script.bytecode.size());
    }
    if (!view.unresolved.empty()) {
        item.set("unresolved", view.unresolved);
    }
    return item;
}

/// The tables of the installation, read once and only when a timeline needs
/// them: a body without a line or a face has nothing to look up.
bool bodyNeedsText(const map::CutsceneBody& body)
{
    for (const map::CutsceneTrack& track : body.tracks) {
        for (const map::CutsceneEvent& event : track.events) {
            if (event.recordClass == map::cutsceneEvent::kDialogue || event.recordClass == map::cutsceneEvent::kFace) {
                return true;
            }
        }
    }
    return false;
}

/// Returns one body of the list of bodies as JSON.
json::Value bodyListItemJson(const map::CutsceneBody& body, const exporter::CutsceneBodyView& view)
{
    json::Value item = json::Value::object();
    item.set("id", body.id);
    item.set("name", body.name);
    item.set("tracks", view.tracks);
    item.set("events", view.events);
    item.set("length", static_cast<double>(view.length));
    item.set("hooks", view.hooks);
    item.set("centre", view.centre);
    if (view.camera) {
        item.set("camera", view.camera->name);
    }
    if (!view.unresolved.empty()) {
        item.set("unresolved", view.unresolved);
    }
    return item;
}

/// Prints the cutscene bodies of a map as JSON.
void printBodyListJson(const std::filesystem::path& path, const map::Map& m, const exporter::CutsceneContext& context)
{
    json::Value bodies = json::Value::array();
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        bodies.push(bodyListItemJson(body, exporter::viewCutsceneBody(context, body)));
    }
    json::Value out = json::Value::object();
    out.set("file", file::toUtf8(path));
    out.set("displayName", m.displayName);
    out.set("mapId", m.mapId);
    out.set("cameras", m.cameras.size());
    out.set("bodies", std::move(bodies));
    printJson(out);
}

/// Prints the cutscene bodies of a map as a table, one row per body, and their totals.
void printBodyListText(const std::filesystem::path& path, const map::Map& m, const exporter::CutsceneContext& context)
{
    size_t tracks = 0;
    size_t events = 0;
    line("map        : {}  ({})", m.displayName.empty() ? file::toUtf8(path.stem()) : m.displayName, m.mapId);
    line("  {} {} {} {} {} {}", pad("name", 24), pad("tracks", 7), pad("events", 7), pad("length", 10), pad("hooks", 6),
         "centre");
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        const exporter::CutsceneBodyView view = exporter::viewCutsceneBody(context, body);
        tracks += view.tracks;
        events += view.events;
        line("  {} {} {} {} {} {}", pad(body.name, 24), pad(std::to_string(view.tracks), 7),
             pad(std::to_string(view.events), 7), pad(str::format("{} s", exporter::cutsceneSeconds(view.length)), 10),
             pad(std::to_string(view.hooks), 6), view.centre.empty() ? "-" : view.centre);
    }
    line("cutscenes  : {} bodies, {} tracks, {} events; {} cameras of item 102", m.cutsceneBodies.size(), tracks,
         events, m.cameras.size());
}

/// The string tables a timeline looks its lines up in, or the reason it goes
/// without them while it names a line or a face.
struct TimelineTables
{
    std::unique_ptr<text::LocalizationIndex> strings;
    std::string note;
};

/// Returns the string tables for a body that names a line or a face and points `context` at them.
TimelineTables loadTimelineTables(const map::CutsceneBody& body, const std::optional<text::Language>& wanted,
                                  exporter::CutsceneContext& context)
{
    TimelineTables tables;
    if (bodyNeedsText(body)) {
        if (context.gameRoot.empty()) {
            tables.note = "no installation found above the map, the keys stay as they are (--root <game root>)";
        } else {
            Result<text::LocalizationIndex> index = text::LocalizationIndex::build(context.gameRoot, wanted);
            if (!index) {
                tables.note = index.error().message;
            } else {
                tables.strings = std::make_unique<text::LocalizationIndex>(std::move(*index));
                context.strings = tables.strings.get();
                context.language = tables.strings->language();
            }
        }
    }
    return tables;
}

/// One body picked apart: the map that holds it, the context its events are
/// viewed in, its head and its string tables.
struct Timeline
{
    const std::filesystem::path& path;
    const map::Map& m;
    const exporter::CutsceneContext& context;
    const map::CutsceneBody& body;
    const exporter::CutsceneBodyView& head;
    const TimelineTables& tables;
    bool wholeSource; // --source
};

/// Returns one track of a body as JSON: its title, its length, its hooks and its events.
json::Value trackJson(const Timeline& t, const map::CutsceneTrack& track)
{
    json::Value item = json::Value::object();
    item.set("title", track.title);
    item.set("description", track.description);
    item.set("length", static_cast<double>(exporter::cutsceneTrackLength(track)));
    json::Value hooks = json::Value::array();
    for (const map::ScriptHook& hook : track.hooks) {
        hooks.push(hookText(t.m, hook));
    }
    item.set("hooks", std::move(hooks));
    json::Value events = json::Value::array();
    for (const map::CutsceneEvent& event : track.events) {
        events.push(cutsceneEventJson(exporter::viewCutsceneEvent(t.context, event)));
    }
    item.set("events", std::move(events));
    return item;
}

/// Prints the timeline of one body as JSON.
void printTimelineJson(const Timeline& t)
{
    json::Value tracks = json::Value::array();
    for (const map::CutsceneTrack& track : t.body.tracks) {
        tracks.push(trackJson(t, track));
    }
    json::Value hooks = json::Value::array();
    for (const map::ScriptHook& hook : t.body.hooks) {
        hooks.push(hookText(t.m, hook));
    }
    json::Value out = json::Value::object();
    out.set("file", file::toUtf8(t.path));
    out.set("mapId", t.m.mapId);
    out.set("body", t.body.name);
    out.set("id", t.body.id);
    out.set("length", static_cast<double>(t.head.length));
    out.set("events", t.head.events);
    out.set("centre", t.head.centre);
    if (t.head.camera) {
        out.set("camera", t.head.camera->name);
    }
    if (!t.head.unresolved.empty()) {
        out.set("unresolved", t.head.unresolved);
    }
    out.set("language", t.tables.strings ? std::string(text::languageName(t.context.language)) : std::string());
    if (!t.tables.note.empty()) {
        out.set("textNote", t.tables.note);
    }
    out.set("hooks", std::move(hooks));
    out.set("tracks", std::move(tracks));
    printJson(out);
}

/// Prints the head of a timeline: the map, the body, its hooks, camera, centre and text language.
void printTimelineHead(const Timeline& t)
{
    line("map        : {}  ({})", t.m.displayName.empty() ? file::toUtf8(t.path.stem()) : t.m.displayName, t.m.mapId);
    line("body       : {} (id {})  {}, {} events, {} s", t.body.name, t.body.id,
         t.head.tracks == 1 ? std::string("1 track") : std::to_string(t.head.tracks) + " tracks", t.head.events,
         exporter::cutsceneSeconds(t.head.length));
    if (!t.body.hooks.empty()) {
        std::string hooks;
        for (const map::ScriptHook& hook : t.body.hooks) {
            hooks += (hooks.empty() ? "" : ", ") + hookText(t.m, hook);
        }
        line("hooks      : {}", hooks);
    }
    if (t.head.camera) {
        line("camera     : {}", t.head.camera->name);
    } else if (!t.head.unresolved.empty()) {
        line("camera     : {}", t.head.unresolved);
    }
    if (!t.head.centre.empty()) {
        line("centre     : {}", t.head.centre);
    }
    if (t.tables.strings) {
        line("text       : {}", text::languageName(t.context.language));
    } else if (!t.tables.note.empty()) {
        line("text       : {}", t.tables.note);
    }
}

/// Prints the row of one event, the key and voice of its line and, with --source, its Lua whole.
void printEventRows(const Timeline& t, const map::CutsceneEvent& event)
{
    const exporter::CutsceneEventView view = exporter::viewCutsceneEvent(t.context, event);
    const bool whole =
        t.wholeSource && event.recordClass == map::cutsceneEvent::kScript && !event.script.source.empty();
    const std::vector<std::string> source = str::split(event.script.source, '\n');
    // --source prints the chunk whole under the row, so the row says
    // how long it is instead of repeating its first line
    const std::string what =
        whole ? std::to_string(source.size()) + (source.size() == 1 ? " line of Lua" : " lines of Lua") : view.detail;
    line("  {}  {} {} {}", timeColumn(event, 8), pad(view.kind, 10), pad(event.name, 22), what);
    if (!view.textKey.empty()) {
        std::string second = "key " + view.textKey;
        second += view.voice.empty() ? ", no voice file" : ", voice " + view.voice;
        line("  {}  {} {} {}", pad("", 8), pad("", 10), pad("", 22), second);
    }
    if (whole) {
        for (const std::string& sourceLine : source) {
            line("  {}  {} {} {}", pad("", 8), pad("", 10), pad("", 22), sourceLine);
        }
    }
}

/// Prints track `i` of a body: its title, its hooks, the column heads and the rows of its events.
void printTrack(const Timeline& t, size_t i)
{
    const map::CutsceneTrack& track = t.body.tracks[i];
    line("");
    std::string title = track.title.empty() ? std::string() : " " + track.title;
    if (!track.description.empty()) {
        title += " - " + track.description;
    }
    line("track {}{}: {} events, {} s", i + 1, title, track.events.size(),
         exporter::cutsceneSeconds(exporter::cutsceneTrackLength(track)));
    for (const map::ScriptHook& hook : track.hooks) {
        line("    hook {}", hookText(t.m, hook));
    }
    line("  {}  {} {} {}", "    time", pad("class", 10), pad("label", 22), "what");
    for (const map::CutsceneEvent& event : track.events) {
        printEventRows(t, event);
    }
}

/// Prints the timeline of one body as text.
void printTimelineText(const Timeline& t)
{
    printTimelineHead(t);
    for (size_t i = 0; i < t.body.tracks.size(); ++i) {
        printTrack(t, i);
    }
}

constexpr Argument kCutsceneArguments[] = {
    {.name = "file.omp", .kind = Kind::File, .meaning = "the map file"},
    {.name = "body",
     .required = false,
     .meaning = "a cutscene body of the map by its name; the table of bodies unless given"},
};
constexpr Option kCutsceneOptions[] = {
    {.name = "root",
     .kind = Kind::GameRoot,
     .placeholder = "<gameRoot>",
     .meaning = "the installation the lines and the records are read from; found above the map unless given"},
    {.name = "lang",
     .kind = Kind::Choice,
     .placeholder = "L",
     .choices = kLanguageNames,
     .meaning = "the language column the lines are read in"},
    {.name = "source", .meaning = "a script event printed whole"},
    kJsonOption,
};
constexpr Form kCutsceneForms[] = {
    {.id = "cutscene",
     .usage = "thcli cutscene <file.omp> [<body>] [--root <gameRoot>] [--lang L] [--source] [--json]",
     .description = "cutscene bodies of a map, or the timeline of one: every event with its camera, its line as "
                    "text, the record it plays and the Lua it runs; --source prints a script event whole, --root is "
                    "found above the map",
     .arguments = kCutsceneArguments,
     .options = kCutsceneOptions},
};

} // namespace

const Description kCutsceneDescription{.summary = "cutscene bodies of a map, or the timeline of one",
                                       .forms = kCutsceneForms};

int runCutscene(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli cutscene <file.omp> [<body>] [--root <game root>] [--lang <language>]"
                    " [--source] [--json]");
    }
    bool badLanguage = false;
    const std::optional<text::Language> wanted = languageOption(args, badLanguage);
    if (badLanguage) {
        return fail("unknown language: " + args.get("lang") + " (ENGLISH, FRENCH, GERMAN, SPANISH, ITALIAN)");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<map::Map> loaded = map::loadMap(path);
    if (!loaded) {
        return fail(loaded.error().message);
    }
    const map::Map& m = *loaded;
    const bool asJson = args.has("json");

    exporter::CutsceneContext context;
    context.map = &m;
    context.gameRoot = args.has("root") ? file::fromUtf8(args.get("root")) : installationOf(path);
    if (args.has("root") && !ContentRoot(context.gameRoot).valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + args.get("root"));
    }

    const std::string wantedBody = args.positional.size() > 1 ? args.positional[1] : std::string();
    if (wantedBody.empty()) {
        // the table of bodies: what the map holds, before picking one apart
        if (asJson) {
            printBodyListJson(path, m, context);
            return 0;
        }
        printBodyListText(path, m, context);
        return 0;
    }

    const map::CutsceneBody* body = exporter::findCutsceneBody(m, wantedBody);
    if (!body) {
        return fail("no cutscene body of this map is named " + wantedBody);
    }

    // the string tables are three gigabytes of packs away, so they are read
    // only for a body that names a line or a face
    const TimelineTables tables = loadTimelineTables(*body, wanted, context);

    const exporter::CutsceneBodyView head = exporter::viewCutsceneBody(context, *body);
    const Timeline timeline{path, m, context, *body, head, tables, args.has("source")};
    if (asJson) {
        printTimelineJson(timeline);
        return 0;
    }
    printTimelineText(timeline);
    return 0;
}

} // namespace th::cli
