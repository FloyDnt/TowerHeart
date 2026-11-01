#include "commands.hpp"

#include <th/audio/audio.hpp>
#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/core/version.hpp>
#include <th/effect/effect.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/text_exporter.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>
#include <th/interface/layout.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/lab/report.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/script/lua50.hpp>
#include <th/shader/shader.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>
#include <th/video/video.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cxxopts.hpp>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string_view>

namespace th::cli {

namespace {

void print(const std::string& text)
{
    std::fputs(text.c_str(), stdout);
}

template <typename... A>
void line(std::string_view pattern, const A&... args)
{
    print(str::format(pattern, args...) + "\n");
}

int fail(const std::string& message)
{
    std::fprintf(stderr, "error: %s\n", message.c_str());
    return 1;
}

void printJson(const json::Value& value)
{
    print(json::stringify(value) + "\n");
}

json::Value vec3(const Vec3& v)
{
    return json::Value(json::Value::Array{v.x, v.y, v.z});
}

json::Value vec4(f32 x, f32 y, f32 z, f32 w)
{
    return json::Value(json::Value::Array{x, y, z, w});
}

const char* lightEffectName(map::LightEffect effect)
{
    switch (effect) {
    case map::LightEffect::Flicker: return "flicker";
    case map::LightEffect::Fade: return "fade";
    case map::LightEffect::None: break;
    }
    return "none";
}

/// The light block of an entity: colour bytes as stored, radius, falloff,
/// offset and the effect.
json::Value pointLightJson(const map::PointLight& light)
{
    json::Value out = json::Value::object();
    out.set("color",
            json::Value(json::Value::Array{light.color & 0xFF, (light.color >> 8) & 0xFF, (light.color >> 16) & 0xFF}));
    out.set("radius", static_cast<double>(light.radius));
    out.set("falloff", light.quadratic ? "quadratic" : "linear");
    out.set("offset", vec3(light.offset));
    out.set("effect", lightEffectName(light.effect));
    out.set("effectSpeed", static_cast<double>(light.effectSpeed));
    out.set("effectValue", static_cast<double>(light.effectValue));
    return out;
}

std::string pointLightText(const map::PointLight& light)
{
    return str::format("light rgb({}, {}, {}) radius {} {} +{} {}", light.color & 0xFF, (light.color >> 8) & 0xFF,
                       (light.color >> 16) & 0xFF, light.radius, light.quadratic ? "quadratic" : "linear",
                       light.offset.y, lightEffectName(light.effect));
}

// Boolean flags: no value on the command line, recorded as "true" like the old parser did.
constexpr const char* kBoolOptions[] = {
    "verbose",   "quiet",           "json",    "help",           "list",        "flip",         "entities",
    "unknown",   "expansion",       "source",  "embed-textures", "dry-run",     "no-overwrite", "script-listing",
    "text-only", "map-empty-nodes", "aligned", "fields",         "ignore-case", "markdown",     "disasm",
    "slots",     "priorities",      "calls",   "keep-name"};
// Options that take a value.
constexpr const char* kValueOptions[] = {
    "log",          "offset",     "end",          "depth",        "children",
    "kind",         "search",     "cache",        "all",          "root",
    "face",         "mip",        "csv",          "frame",        "table",
    "key",          "lang",       "out",          "layout",       "texture-format",
    "model-format", "animations", "audio-format", "video-format", "map-terrain-texture",
    "preset",       "class",      "field",        "path",         "walk",
    "min-share",    "width",      "f32",          "i32",          "bytes",
    "limit",        "value",      "value-file",   "entity",       "game",
    "position",     "id",         "chunk",        "template",     "group",
    "rotation",     "seed",       "batch",        "language"};

/// An option that may be given more than once, each value whole: cxxopts would
/// split the value of a vector option at its commas, and a vector value of a
/// field is written with commas.
constexpr std::string_view kRepeatedOption = "--set";

/// `export --text` is a flag while `lab find --text <string>` carries the
/// string, so the option is declared to match the command that is running.
bool isLabCommand(int argc, char** argv)
{
    return argc > 1 && std::string_view(argv[1]) == "lab";
}

/// Indexes the installation with a percent counter on stderr, the way both
/// the `catalog` and the `export` commands want it. `cacheFolder` may be
/// empty, and the catalog is then built from scratch.
Result<project::Catalog> buildCatalog(const ContentRoot& root, const std::string& cacheFolder)
{
    size_t lastPercent = 101;
    const project::Catalog::Progress progress = [&lastPercent](size_t done, size_t total, const std::string&) {
        const size_t percent = total ? done * 100 / total : 100;
        if (percent != lastPercent && percent % 10 == 0) {
            lastPercent = percent;
            std::fprintf(stderr, "\r%3zu%%", percent);
        }
    };
    Result<project::Catalog> catalog =
        cacheFolder.empty()
            ? project::Catalog::build(root, progress)
            : project::Catalog::buildCached(root, file::fromUtf8(cacheFolder) / "catalog.bin", progress);
    std::fprintf(stderr, "\r     \r");
    return catalog;
}

/// Shared narrowing of the catalog by the `catalog` and `export` switches:
/// asset kind, text in the name or the chunk, expansion only.
bool matchesFilter(const project::AssetEntry& asset, const std::string& kindName, const std::string& search,
                   bool expansionOnly)
{
    if (!kindName.empty() && kindName != assetKindName(asset.kind)) {
        return false;
    }
    if (!search.empty() && str::toLower(asset.name).find(str::toLower(search)) == std::string::npos &&
        str::toLower(asset.chunk).find(str::toLower(search)) == std::string::npos) {
        return false;
    }
    return !expansionOnly || asset.expansion;
}

/// `text` widened to `width` with spaces, for a column of a listing.
std::string pad(std::string text, size_t width)
{
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

/// One decoded level to a file, in the format the image writers agree on.
Status writeTga(const std::filesystem::path& path, u32 width, u32 height, const Bytes& rgba)
{
    const Result<Bytes> file = image::encodeTga(width, height, ByteSpan(rgba));
    if (!file) {
        return file.error();
    }
    return file::writeAll(path, ByteSpan(*file));
}

/// The material chunk that governs a model mesh slot: the slot's own override
/// when it names one, otherwise the material named by the mesh record itself.
std::string effectiveMaterial(const geometry::ModelMesh& slot)
{
    if (!slot.materialChunk.empty()) {
        return slot.materialChunk;
    }
    return slot.mesh ? slot.mesh->materialChunk : std::string();
}

/// Highest frame count among the tracks of an animation: tracks may disagree,
/// and the loader keeps every one as read rather than picking a single count.
size_t maxFrameCount(const geometry::Animation& animation)
{
    size_t frames = 0;
    for (const geometry::BoneTrack& track : animation.tracks) {
        frames = std::max(frames, track.rotations.size());
    }
    return frames;
}

} // namespace

bool Args::has(const std::string& key) const
{
    for (const auto& [k, v] : options) {
        if (k == key) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> Args::getAll(const std::string& key) const
{
    std::vector<std::string> out;
    for (const auto& [k, v] : options) {
        if (k == key) {
            out.push_back(v);
        }
    }
    return out;
}

std::string Args::get(const std::string& key, const std::string& fallback) const
{
    for (const auto& [k, v] : options) {
        if (k == key) {
            return v;
        }
    }
    return fallback;
}

long long Args::getInt(const std::string& key, long long fallback) const
{
    const std::string text = get(key);
    if (text.empty()) {
        return fallback;
    }
    try {
        return std::stoll(text, nullptr, 0);
    } catch (...) {
        return fallback;
    }
}

Args parseArgs(int argc, char** argv)
{
    cxxopts::Options opts("thcli", kProductName);
    opts.add_options()("verbose", "verbose logging")("quiet", "quiet logging")(
        "log", "log file", cxxopts::value<std::string>())("json", "machine readable output")("help", "show help")(
        "list", "scan: list files")("offset", "dump: start offset", cxxopts::value<std::string>())(
        "end", "dump: end offset", cxxopts::value<std::string>())("depth", "dump: max tree depth",
                                                                  cxxopts::value<std::string>())(
        "children", "dump: max children per node", cxxopts::value<std::string>())("entities", "map: list entities")(
        "calls", "map: the calls of the scripts of item 25 and the arrows of the spatial ones")(
        "unknown", "catalog: list unknown record classes")("expansion", "catalog: filter by expansion")(
        "kind", "catalog: filter by asset kind", cxxopts::value<std::string>())("search", "catalog: filter by text",
                                                                                cxxopts::value<std::string>())(
        "cache", "catalog: folder holding catalog.bin",
        cxxopts::value<std::string>())("all", "extract: every record of the main list", cxxopts::value<std::string>())(
        "root", "model/map: game root, resolves other packs / map template ids",
        cxxopts::value<std::string>())("face", "texture: cube map face to read", cxxopts::value<std::string>())(
        "mip", "texture/export: mip level to read", cxxopts::value<std::string>())(
        "csv", "map: write entities as CSV to this file (needs --root)",
        cxxopts::value<std::string>())("frame", "video: frame to decode and write", cxxopts::value<std::string>())(
        "table", "text: rows of the string table with this tag", cxxopts::value<std::string>())(
        "key", "text: the row named by TAG@SCENE ID@TEXT ID",
        cxxopts::value<std::string>())("lang", "text/quests: language column to read", cxxopts::value<std::string>())(
        "source", "script: print the source decompiled from the byte code instead of the listing")(
        "disasm", "shader: print the byte code instruction by instruction")(
        "slots", "action: the slots of item 78 of the system pack")(
        "priorities", "action: the target priority sets of item 71 of the system pack")("out", "export: output folder",
                                                                                        cxxopts::value<std::string>())(
        "preset", "export: named preset applied before the flags below, Blender | Unity | Godot | Archive | Custom",
        cxxopts::value<std::string>())("layout", "export: mirror the installation or flatten it, mirror | flat",
                                       cxxopts::value<std::string>())(
        "no-overwrite", "export: keep a file already at the target path instead of replacing it")(
        "dry-run", "export: print the plan and its collisions, write nothing")(
        "texture-format", "export: picture format, png | tga | dds",
        cxxopts::value<std::string>())("flip", "export: write pictures with the first row at the bottom")(
        "model-format", "export: model format, gltf | glb | obj",
        cxxopts::value<std::string>())("embed-textures", "export: pictures inside the model file")(
        "animations", "export: clips a model carries, own | all | none", cxxopts::value<std::string>())(
        "audio-format", "export: sound format, wav | stored", cxxopts::value<std::string>())(
        "video-format", "export: video format, png-sequence | mp4",
        cxxopts::value<std::string>())("script-listing", "export: write a byte code listing beside every script")(
        "map-terrain-texture", "export: side of the baked landscape picture of a map, 0 for none",
        cxxopts::value<std::string>())("map-empty-nodes",
                                       "export: a map keeps an empty node for an entity that draws nothing")(
        "text-only", "export: the text of the installation and nothing else")(
        "class", "lab stats: record class a,b,c,d, a schema class name or an asset kind name",
        cxxopts::value<std::string>())("field", "lab stats: report this field id alone", cxxopts::value<std::string>())(
        "path", "lab stats: field ids to descend into before the survey, 1.16 or 1/16", cxxopts::value<std::string>())(
        "walk", "lab unknown: path to the records inside one file, 21/20/1/*/32/1/*", cxxopts::value<std::string>())(
        "min-share", "lab unknown: smallest share of the records a field is reported at, per cent",
        cxxopts::value<std::string>())("width", "lab hex: bytes per line", cxxopts::value<std::string>())(
        "f32", "lab find: float value or range lo:hi", cxxopts::value<std::string>())(
        "i32", "lab find: signed 32 bit value", cxxopts::value<std::string>())("bytes", "lab find: hex byte pattern",
                                                                               cxxopts::value<std::string>())(
        "limit", "lab find: hits to print, 0 for every one", cxxopts::value<std::string>())(
        "aligned", "lab find: match numbers only where the offset is a multiple of four")(
        "fields", "lab find: look only inside the leaf fields of the list tree")(
        "ignore-case", "lab find: match the string without regard to case")(
        "markdown", "lab schema: print the field table the format notes carry, path/name/type/confidence only")(
        "value", "lab set: the new value of the field", cxxopts::value<std::string>())(
        "value-file", "lab set: a file whose bytes are the new value", cxxopts::value<std::string>())(
        "entity", "lab set: id or script name of the map entity to edit", cxxopts::value<std::string>())(
        "position", "lab copy: x,y,z where the copy of an entity stands", cxxopts::value<std::string>())(
        "id", "lab copy: the id of the copy (an entity id, the global id of a record)", cxxopts::value<std::string>())(
        "chunk", "lab copy: the chunk of the copy of a record",
        cxxopts::value<std::string>())("keep-name", "lab copy: the copy of an entity keeps the script name")(
        "template", "lab add: the global id or the name of the template", cxxopts::value<std::string>())(
        "group", "lab add: the group of the map the entity goes into, BASE unless named",
        cxxopts::value<std::string>())("rotation", "lab add: yaw,pitch,roll in degrees", cxxopts::value<std::string>())(
        "seed", "lab add: the seed byte of field 41, 0 to 255", cxxopts::value<std::string>())(
        "game", "mod: the game root the edits are made to", cxxopts::value<std::string>())(
        "batch", "mod recipe: every --set line as one batch of that name", cxxopts::value<std::string>())(
        "language", "lab set: the language of the string --text names", cxxopts::value<std::string>())(
        "command", "command", cxxopts::value<std::string>())("positional", "command arguments",
                                                             cxxopts::value<std::vector<std::string>>());
    if (isLabCommand(argc, argv)) {
        opts.add_options()("text", "lab find: ASCII string", cxxopts::value<std::string>());
    } else {
        opts.add_options()("text", "export: add the text of the installation - tables, quests, XML blocks");
    }
    opts.parse_positional({"command", "positional"});

    Args args;
    // the repeated option is taken out before cxxopts sees the line
    std::vector<char*> rest;
    rest.reserve(static_cast<size_t>(argc));
    const std::string repeated(kRepeatedOption.substr(2));
    const std::string joined = std::string(kRepeatedOption) + "=";
    for (int i = 0; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (i > 0 && arg == kRepeatedOption && i + 1 < argc) {
            args.options.emplace_back(repeated, argv[i + 1]);
            ++i;
        } else if (i > 0 && arg.rfind(joined, 0) == 0) {
            args.options.emplace_back(repeated, std::string(arg.substr(joined.size())));
        } else {
            rest.push_back(argv[i]);
        }
    }
    argc = static_cast<int>(rest.size());
    argv = rest.data();

    cxxopts::ParseResult result;
    try {
        result = opts.parse(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        args.exitCode = 2;
        return args;
    }

    if (result.count("command")) {
        args.command = result["command"].as<std::string>();
    }
    if (result.count("positional")) {
        args.positional = result["positional"].as<std::vector<std::string>>();
    }
    for (const char* key : kBoolOptions) {
        if (result.count(key)) {
            args.options.emplace_back(key, "true");
        }
    }
    for (const char* key : kValueOptions) {
        if (result.count(key)) {
            args.options.emplace_back(key, result[key].as<std::string>());
        }
    }
    if (result.count("text")) {
        args.options.emplace_back("text", isLabCommand(argc, argv) ? result["text"].as<std::string>() : "true");
    }
    return args;
}

/// The commands that read the files of the installation.
void helpReaders()
{
    line("{} {} - command line tool", kProductName, kVersionString);
    line("");
    line("  common options: --verbose  --quiet  --log <file>");
    line("");
    line("  thcli scan <game root>                       list the content files of an installation");
    line("  thcli info <file> [--json]                   header and record summary of a pack / map / media file");
    line("  thcli dump <file> [--offset N] [--end N]     structure tree of any list based file");
    line("                     [--depth N] [--children N]");
    line("  thcli map <file.omp> [--entities] [--json]   map summary (terrain, groups, camera, references)");
    line("               [--calls]                       the calls of its scripts and the arrows they draw");
    line("           [--root <gameRoot>] [--csv <out>]    --root resolves template names, --csv writes entities");
    line("  thcli cutscene <file.omp> [<body>]           cutscene bodies of a map, or the timeline of one:");
    line("               [--root <gameRoot>] [--lang L]    every event with its camera, its line as text, the");
    line("               [--source] [--json]               record it plays and the Lua it runs; --source prints");
    line("                                                 a script event whole, --root is found above the map");
    line("  thcli catalog <game root> [--unknown]        asset catalog of the whole installation");
    line("                            [--kind name] [--search text] [--cache dir] [--json]");
    line("  thcli extract <pack> <chunk> [<out>]         raw bytes of one main list record");
    line("  thcli extract <pack> --all <outDir> [--json] raw bytes of every main list record");
    line("  thcli export <game root> --out <dir>         export assets of the catalog and write report.json");
    line("               [--kind name] [--search text]    same filters as catalog; --layout flat drops the");
    line("               [--expansion] [--layout mirror|flat] folders of the mirrored one, --cache reuses the index");
    line("               [--no-overwrite] [--dry-run]     dry-run prints the plan and its collisions, writes nothing");
    line("               [--cache dir] [--json]");
    line("               [--preset Blender|Unity|Godot|Archive|Custom] applied before the flags below, which override");
    line("                                                its fields; report.json carries the name it ran under");
    line("               [--texture-format png|tga|dds]   pictures: format, mip level, first row at the bottom");
    line("               [--mip N] [--flip]");
    line("               [--model-format gltf|glb|obj]     models: one document beside its pictures, or one file;");
    line("                                                obj carries no skin and goes out in its rest pose");
    line("               [--embed-textures] [--animations own|all|none]");
    line("               [--audio-format wav|stored]      sounds: decoded 16 bit PCM, or the payload as stored");
    line("               [--video-format png-sequence|mp4] video: numbered pictures and a wave file, or one MP4");
    line("               [--script-listing]               scripts: a byte code listing beside every source");
    line("               [--map-terrain-texture N]        maps: side of the baked landscape picture, 0 for none");
    line("               [--map-empty-nodes]              maps: a node for every entity that draws nothing");
    line("               [--text] [--text-only]           the text of the installation (string tables as CSV and");
    line("                                                JSON, quests.json, the XML blocks) beside the assets");
    line("                                                the filters name, or on its own");
}

/// The commands of models, pictures, sounds, video, scripts, text and the system pack.
void helpMedia()
{
    line("  thcli model <pack> <chunk> [--json]          model: skeleton, mesh slots, animations");
    line("             [--root <gameRoot>]                --root resolves slots of other packs");
    line("  thcli texture <pack> <chunk> [<out.tga>]     texture: size, mips, faces, colour key");
    line("               [--face N] [--mip N] [--json]    <out.tga> writes the chosen face/mip");
    line("  thcli sound <pack> <chunk|name> [--json]     sound: record fields, codec, frames, loop");
    line("  thcli sound <file.mp3> [--json]              the same for a loose dialogue file");
    line("  thcli video <file.bik> [--json]              video: size, fps, frames, audio track");
    line("              [--frame N <out.tga>]             --frame writes one decoded frame");
    line("  thcli script <file> [<name>] [--json]        Lua 5.0 byte code listing, with the source when the");
    line("               [--source]                       file keeps one; --source prints the source decompiled");
    line("                                                from the byte code instead. <name> is a script name or");
    line("                                                its number on a map, a record chunk or name in a pack,");
    line("                                                the field path of a campaign record of the system pack");
    line("                                                (70/92/1/0), and may be left out for a one chunk file");
    line("  thcli text <game root> [--table <tag>]       string tables of the installation and their rows");
    line("             [--key <key>] [--search <text>]    --key looks TAG@SCENE ID@TEXT ID up in every language,");
    line("             [--lang <language>] [--json]       --search matches the text of the chosen language");
    line("  thcli text <pack|file.8ld> [--table <tag>]   the same over the tables of one file, an edited copy");
    line("             [--key <key>] ...                  among them (English unless --lang names another)");
    line("  thcli quests <game root> [--lang <language>] the 82 quest records with their strings resolved");
    line("               [--json]");
    line("  thcli shader <game root|System.psp>          the vertex and pixel programs of the system pack and");
    line("               [<name|chunk>] [--source]        their include texts: one line each, or for one name the");
    line("               [--disasm] [--json]              profile, the inputs, the samplers, the constant table");
    line("                                                and the console build; --source prints an include text,");
    line("                                                --disasm the byte code instruction by instruction");
    line("  thcli effect <pack|game root>                the particle effects of the namespaces of a pack (a game");
    line("               [<name|chunk>] [--json]         root names System.psp): one line each, or for one name");
    line("               [--root <game root>]            its particle types with their fields, the events that");
    line("                                                spawn other types or play a sound, and the cells of the");
    line("                                                particle map the sprites are cut from; --root reaches");
    line("                                                the map table of the system pack from another pack");
    line("  thcli action <pack|game root>                the sound actions of the namespaces of a pack (a game");
    line("               [<name|chunk>] [--json]         root names System.psp): one line each, or for one name");
    line("               [--root <game root>]            its events with the sound record each one plays, the");
    line("               [--slots] [--priorities]        pack that holds it when the installation is found above");
    line("                                                the pack or by --root, and the fields the schema names;");
    line("                                                --slots lists item 78 of the system pack, the engine");
    line("                                                events bound to an action, --priorities item 71, the");
    line("                                                target priority sets of the minion colours");
    line("  thcli layout <pack|game root> [<window>]     the window layouts of an interface pack (a game root");
    line("               [--root <game root>] [--json]    names Interface.prp): one line per window, or for one");
    line("                                                window its tree of controls with their place in the");
    line("                                                1920 x 1080 design space, their pictures, fonts and");
    line("                                                text; a key of the string tables is read when the");
    line("                                                installation is found above the pack or by --root");
}

/// The commands of the format research bench that read.
void helpBench()
{
    line("");
    line("  format research bench - a record is addressed by <file>|<chunk> under a game root:");
    line("  thcli lab tree <root> <file>|<chunk>         structure tree of one record");
    line("            [--depth N] [--children N]         (dump does the same for a whole file)");
    line("  thcli lab hex <root> <file>|<chunk>          hex dump with the field starts of the record marked;");
    line("            [--offset N] [--end N] [--width N]  with a key the offsets count from the record start,");
    line("            [--depth N] [--json]                --depth marks the fields of nested lists too");
    line("  thcli lab hex <file> [--offset N] [--end N]  the same for a range of any file");
    line("  thcli lab stats <root> --class a,b,c,d       survey of every record of a class: per field id how");
    line("            [--path a.b] [--field N]            many records carry it, its sizes, the kind of its");
    line("            [--cache dir] [--json]              bytes, i32/f32 ranges and the most frequent values;");
    line("                                                --class also takes an asset kind name (mesh,");
    line("                                                material, ...) or a schema class name and surveys");
    line("                                                each of its classes, --path descends first;");
    line("                                                a field the schema names is printed by name and an");
    line("                                                unnamed one that reaches 1% is marked ?");
    line("  thcli lab unknown <root> --class a,b,c,d     only the fields no class of the schema names: what");
    line("            [--path a.b] [--min-share N]        they hold and how many records carry them - the");
    line("            [--cache dir] [--json]              backlog of the class, read off the data");
    line("  thcli lab unknown <file> --walk <path>       the same inside one file, for the records the");
    line("            [--class a,b,c,d] [--min-share N]   catalog does not index: --walk is a field path from");
    line("            [--json]                            the start of the structure, * standing for every");
    line("                                                entry (map entities: 21/20/1/*/32/1/*)");
    line("  thcli lab diff <root> <key A> <key B>        two records field by field: only A, only B, same or");
    line("            [--json]                            different with the first byte that differs");
    line("  thcli lab find <file> | <root> <key>         offsets of a value in a file or in one record");
    line("            --f32 lo[:hi] | --i32 N |           --f32 takes a value or a range, --bytes hex digits");
    line("            --bytes 4f4e | --text <string>");
    line("            [--fields] [--aligned]              --fields walks the list tree and looks only inside");
    line("            [--ignore-case] [--limit N] [--json] its leaf fields, --aligned keeps numbers on the");
    line("                                                four byte grid, --limit 0 prints every hit");
    line("  thcli lab schema [--class <name|a,b,c,d>]     classes of the schema, or the fields of one class;");
    line("            [--json | --markdown]                needs no game root, the schema is fixed data;");
    line("                                                --markdown prints the field table a format note");
    line("                                                carries, path/name/type/confidence, one class at a time");
}

/// The commands of the bench that write a copy of a file.
void helpEdits()
{
    line("  thcli lab rewrite <file> --out <copy>        a pack, map, .env or .spf written back from what the");
    line("                                                parser holds, byte for byte; a console pack comes out");
    line("                                                as the plain pack inside it");
    line("  thcli lab set <root> <file>|<chunk>          one field of one record changed in a copy of the file:");
    line("            --field <path> --value <text>        the record found as lab tree finds it (main list and");
    line("            --out <copy>                         namespaces; <file> may be a copy given by its full path),");
    line("  thcli lab set <root> <map.omp>               the field by its schema path or name, the value read by");
    line("            --entity <id|name> --field <path>    its schema type (int32, float, a vec3 as three numbers,");
    line("            --value <text> --out <copy>          a string, bytes as hex); every list above the field is");
    line("  thcli lab set <file> --walk <path>           laid out again, string lengths and the size 28/11 of a");
    line("            --value <text> | --value-file <f>    text block are recomputed; --walk names a field from the");
    line("            --out <copy>                         top list (28/12, its value from a file), #<id> a record");
    line("                                                of a list of records by its field 1 (70/92/#7/44, the");
    line("                                                cost of the buyable with id 7; #'<name>' by its name),");
    line("                                                :<type> types a field the schema does not name");
    line("                                                (66/41:float32); --out inside the game is refused; a");
    line("                                                value starting with - goes as --value=-1");
    line("  thcli lab get <file> --walk <path> [--json]  the field a walk path names, as lab set finds it: its");
    line("                                                class, name, type, confidence and meaning, and the");
    line("                                                value as lab set takes it back");
    line("  thcli lab set <pack|file.8ld> --text <key>   one string of a string table: the cell of the key in");
    line("            --language <name> --value <text>     the column of the language rewritten in the XML, every");
    line("            --out <copy>                         other byte kept; 28/11 (82-85, 90 of System.psp) set, a");
    line("                                                .8ld enciphered again with its seed; the copy read back");
    line("  thcli lab copy <root> <map.omp>              a copy of an entity at the end of the list of its group,");
    line("            --entity <id|name>                   with the next free id of the map (one above the highest id");
    line("            [--position <x,y,z>] [--id <id>]     of its records), the position given with the navigation");
    line("            [--keep-name] --out <copy>           cell 22/23 following it, and no script name unless kept");
    line("  thcli lab copy <root> <file>|<chunk>         a copy of a record of a pack: the next chunk index of its");
    line("            [--chunk <chunk>] [--id <id>]        namespace and kind, the global id from item 19, which");
    line("            --out <copy>                         goes up by one");
    line("  thcli lab remove <root> <map.omp>            an entity, or a record of a pack, taken out of its list;");
    line("            --entity <id|name> --out <copy>      what refers to an entity by id or by name is listed and");
    line("  thcli lab remove <root> <file>|<chunk>       left as it is");
    line("            --out <copy>");
    line("  thcli lab add <root> <map.omp>               a new entity from a template at the end of the list of a");
    line("            --template <global id|name>          group (BASE unless named): the class bytes from the");
    line("            --position <x,y,z> [--group <name>]  template's, the fields every entity of its class carries");
    line("            [--rotation <yaw,pitch,roll>]        with the values most of them hold, the id, template,");
    line("            [--seed <0..255>] [--id <id>]        position, navigation cell and rotation from the request;");
    line("            --out <copy>                         a spawner, a logic entity or a point light is refused");
}

/// The commands of the mod folders.
void helpMods()
{
    line("");
    line("  mod folders - edited files in the layout of the game, outside it, each with a recipe of its edits:");
    line("  thcli mod recipe <file> --game <root>        edits of one file in one session, written under <folder>");
    line("            --set \"<locator> <field> <value>\"   as <file> and <file>.recipe.json; the locator is");
    line("            [--set ...] --out <folder>           record=<chunk>, entity=<id> or walk=<field path> (a walk");
    line("                                                is followed by the value alone), a value @<path> is the");
    line("                                                bytes of a file; a field the record lacks is put in at");
    line("                                                its place; \"copy entity=<id> position=<x,y,z>\",");
    line("                                                \"remove entity=<id>\" and \"add template=<global id>");
    line("                                                position=<x,y,z> [group=<name>]\" are lines as well;");
    line("                                                \"text=<key> <language> <text>\" sets a string (a pack");
    line("                                                or Language/<name>.8ld);");
    line("            [--batch \"<label>\"]                  every --set line as one batch: one edit of the");
    line("                                                session, written to the recipe as one; a refused line");
    line("                                                refuses them all; <folder> inside the game is refused");
    line("  thcli mod apply <recipe.json> --game <root>  the edits of a recipe replayed on the file of this");
    line("            --out <folder>                       installation, refused when its size or first and last");
    line("                                                bytes are not the ones the recipe was made for");
}

int runHelp(const Args&)
{
    helpReaders();
    helpMedia();
    helpBench();
    helpEdits();
    helpMods();
    return 0;
}

int runScan(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli scan <game root>");
    }
    ContentRoot root{file::fromUtf8(args.positional[0])};
    if (!root.valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + args.positional[0]);
    }
    std::vector<ContentFile> files = root.scan();
    std::map<ContentKind, std::pair<size_t, u64>> totals;
    for (const ContentFile& f : files) {
        auto& t = totals[f.kind];
        ++t.first;
        t.second += f.size;
    }
    line("{} content files under {}", files.size(), file::toUtf8(root.path()));
    for (const auto& [kind, t] : totals) {
        line("  {}: {} files, {} bytes", contentKindName(kind), t.first, str::groupDigits(t.second));
    }
    if (args.has("list")) {
        for (const ContentFile& f : files) {
            line("{}  {}  {}", contentKindName(f.kind), str::groupDigits(f.size), file::toUtf8(f.relative));
        }
    }
    return 0;
}

int runInfo(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli info <file>");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<Bytes> head = file::readHead(path, 512);
    if (!head) {
        return fail(head.error().message);
    }
    u64 fileSize = 0;
    {
        std::error_code ec;
        fileSize = std::filesystem::file_size(path, ec);
    }
    const container::FileKind kind = container::detectFileKind(*head, fileSize);
    const bool asJson = args.has("json");
    if (!asJson) {
        line("{}: {} ({} bytes)", file::toUtf8(path.filename()), container::fileKindName(kind),
             str::groupDigits(fileSize));
    }

    switch (kind) {
    case container::FileKind::PackedPack:
    case container::FileKind::ResourcePack: {
        Result<container::Pack> pack = container::Pack::open(path);
        if (!pack) {
            return fail(pack.error().message);
        }
        std::optional<container::PackedPackHeader> packed;
        if (kind == container::FileKind::PackedPack) {
            Result<Bytes> whole = file::readAll(path);
            if (!whole) {
                return fail(whole.error().message);
            }
            Result<container::PackedPackHeader> header = container::readPackedPackHeader(*whole);
            if (!header) {
                return fail(header.error().message);
            }
            packed = *header;
        }
        const container::PackHeader& h = pack->header();
        const std::vector<container::AssetRecord> records = pack->assetRecords();
        if (asJson) {
            json::Value topItems = json::Value::array();
            for (const container::Entry& e : pack->topList().entries) {
                topItems.push(e.id);
            }
            json::Value classes = json::Value::array();
            for (const auto& [flag, count] : pack->recordHistogram()) {
                json::Value example = json::Value::object();
                for (const container::AssetRecord& r : records) {
                    if (r.record.flagText() == flag) {
                        example.set("chunk", r.chunk);
                        example.set("name", r.name);
                        break;
                    }
                }
                json::Value entry = json::Value::object();
                entry.set("flag", flag);
                entry.set("count", count);
                entry.set("example", std::move(example));
                classes.push(std::move(entry));
            }
            json::Value namespaces = json::Value::array();
            for (const container::Entry& e : pack->topList().entries) {
                if (e.id == container::packItem::kRecords || e.id == container::packItem::kPackId) {
                    continue;
                }
                const std::vector<container::AssetRecord> ns = pack->recordsOf(e.id);
                if (ns.empty()) {
                    continue;
                }
                json::Value item = json::Value::object();
                item.set("item", e.id);
                item.set("count", ns.size());
                item.set("exampleFlag", ns.front().record.flagText());
                item.set("exampleName", ns.front().name.empty() ? ns.front().chunk : ns.front().name);
                namespaces.push(std::move(item));
            }
            json::Value out = json::Value::object();
            out.set("file", file::toUtf8(path));
            out.set("kind", container::fileKindName(kind));
            out.set("title", h.title);
            out.set("packId", h.packId);
            out.set("version", h.version);
            out.set("tag", h.tag);
            out.set("payloadSize", h.payloadSize);
            if (packed) {
                json::Value console = json::Value::object();
                console.set("unpackedSize", packed->unpackedSize);
                console.set("packedSize", packed->packedSize);
                console.set("blockSize", packed->blockSize);
                console.set("windowSize", packed->windowSize);
                out.set("packed", std::move(console));
            }
            out.set("topItems", std::move(topItems));
            out.set("recordCount", records.size());
            out.set("classes", std::move(classes));
            out.set("namespaces", std::move(namespaces));
            printJson(out);
            return 0;
        }
        if (packed) {
            line("  packed     : {} bytes of LZX in blocks of {}, {} bytes unpacked",
                 str::groupDigits(packed->packedSize), str::groupDigits(packed->blockSize),
                 str::groupDigits(packed->unpackedSize));
        }
        if (pack->topList().has(container::kConsoleMarkerItem)) {
            line("  console    : item {} - the values inside the lists are big endian", container::kConsoleMarkerItem);
        }
        line("  title      : {}", h.title);
        line("  pack id    : {}", h.packId);
        line("  version    : {}  tag {}", h.version, h.tag);
        line("  payload    : {} bytes", str::groupDigits(h.payloadSize));
        std::string items;
        for (const container::Entry& e : pack->topList().entries) {
            items += (items.empty() ? "" : ", ") + std::to_string(e.id);
        }
        line("  top items  : {}", items);
        line("  records    : {}", records.size());
        for (const auto& [flag, count] : pack->recordHistogram()) {
            std::string example;
            for (const container::AssetRecord& r : records) {
                if (r.record.flagText() == flag) {
                    example = r.chunk + "  " + r.name;
                    break;
                }
            }
            line("    {}  x{}   e.g. {}", flag, count, example);
        }
        for (const container::Entry& e : pack->topList().entries) {
            if (e.id == container::packItem::kRecords || e.id == container::packItem::kPackId) {
                continue;
            }
            const std::vector<container::AssetRecord> ns = pack->recordsOf(e.id);
            if (!ns.empty()) {
                line("  item {}: {} records, e.g. {} {}", e.id, ns.size(), ns.front().record.flagText(),
                     ns.front().name.empty() ? ns.front().chunk : ns.front().name);
            }
        }
        return 0;
    }
    case container::FileKind::MapFile: {
        Args mapArgs = args;
        return runMap(mapArgs);
    }
    case container::FileKind::BinkVideo: {
        Result<video::VideoInfo> info = video::probeBink(*head);
        if (!info) {
            return fail(info.error().message);
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("file", file::toUtf8(path));
            out.set("kind", container::fileKindName(kind));
            out.set("codec", info->codec);
            out.set("width", info->width);
            out.set("height", info->height);
            out.set("frames", info->frameCount);
            out.set("fps", info->fps);
            out.set("durationSeconds", info->durationSeconds);
            out.set("audioTracks", info->audioTracks);
            printJson(out);
            return 0;
        }
        line("  codec      : {}", info->codec);
        line("  size       : {} x {}", info->width, info->height);
        line("  frames     : {} at {} fps ({} s)", info->frameCount, info->fps, info->durationSeconds);
        line("  audio      : {} track(s)", info->audioTracks);
        return 0;
    }
    default:
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("file", file::toUtf8(path));
            out.set("kind", container::fileKindName(kind));
            out.set("size", fileSize);
            printJson(out);
            return 0;
        }
        line("  first bytes: {}", str::hex(*head, 32));
        line("  ascii      : {}", str::printable(*head, 48));
        return 0;
    }
}

int runDump(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli dump <file> [--offset N] [--end N] [--depth N] [--children N]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return fail(data.error().message);
    }
    // a pack through the console compressor is shown as the pack inside it,
    // and --offset counts in those bytes
    if (container::isPackedPack(*data)) {
        Result<Bytes> unpacked = container::unpackPack(*data);
        if (!unpacked) {
            return fail(unpacked.error().message);
        }
        data = std::move(*unpacked);
    }
    u64 offset = static_cast<u64>(args.getInt("offset", 0));
    if (!args.has("offset")) {
        const container::FileKind kind = container::detectFileKind(*data, data->size());
        if (kind == container::FileKind::ResourcePack) {
            offset = container::PackHeader::kSize;
        } else if (kind == container::FileKind::MapFile) {
            Result<u64> main = map::mainListOffset(*data);
            offset = main ? *main : 0x2B;
        }
    }
    const u64 end = args.has("end") ? static_cast<u64>(args.getInt("end", 0)) : data->size();
    container::TreeLimits limits;
    limits.maxDepth = static_cast<int>(args.getInt("depth", 6));
    limits.maxChildren = static_cast<size_t>(args.getInt("children", 48));
    const container::Node root = container::buildTree(*data, Span{offset, end}, limits);
    print(container::renderTree(root, *data, limits.maxDepth));
    return 0;
}

int runMap(const Args& args)
{
    if (args.positional.empty()) {
        return fail(
            "usage: thcli map <file.omp> [--entities] [--calls] [--json] [--root <gameRoot>] [--csv <out.csv>]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<map::Map> loaded = map::loadMap(path);
    if (!loaded) {
        return fail(loaded.error().message);
    }
    const map::Map& m = *loaded;
    // --calls reads the byte code of the scripts of item 25 for the calls
    // they make and the arrows the spatial ones draw
    std::optional<map::MapScriptCalls> calls;
    if (args.has("calls")) {
        calls = map::buildScriptCalls(m, map::MapScriptIndex::build(m));
    }
    std::map<u8, size_t> families;
    for (const map::EntityGroup& g : m.groups) {
        for (const map::Entity& e : g.entities) {
            ++families[e.flag[1]];
        }
    }

    // --root resolves the template ids of the entities against the whole
    // installation; --csv needs that resolution to name templates and models,
    // so it requires --root too. The index is cached under the system temp
    // directory (the CLI has no per-project cache directory of its own),
    // keyed by pack size and mtime the same way the application's is.
    if (args.has("csv") && !args.has("root")) {
        return fail("--csv needs --root to resolve template names");
    }
    std::unique_ptr<map::TemplateIndex> templates;
    if (args.has("root")) {
        ContentRoot root{file::fromUtf8(args.get("root"))};
        if (!root.valid()) {
            return fail("not a game installation (Resources/ and Maps/ expected): " + args.get("root"));
        }
        std::vector<ContentFile> packs;
        for (const ContentFile& cf : root.scan()) {
            if (cf.kind == ContentKind::ResourcePack) {
                packs.push_back(cf);
            }
        }
        const std::filesystem::path cacheFile = std::filesystem::temp_directory_path() / "th_cli" / "templates.bin";
        Result<map::TemplateIndex> built = map::TemplateIndex::buildCached(packs, cacheFile);
        if (!built) {
            return fail(built.error().message);
        }
        templates = std::make_unique<map::TemplateIndex>(std::move(*built));
    }

    // the environment zones with their presets: the influencer templates come
    // from the packs of the resource table and the radii of the zones that
    // store none from the presets, both of which need --root
    std::vector<map::ResolvedZone> zones;
    std::map<u32, std::string> zoneTails; // entity id -> the tail of its line
    if (templates) {
        project::PackCache packCache;
        zones = map::resolveEnvironmentZones(
            m, *templates, [&packCache](const std::filesystem::path& file) { return packCache.open(file); });
        for (const map::ResolvedZone& z : zones) {
            zoneTails.emplace(
                z.zone.entityId,
                str::format("zone {} range {}..{}{}",
                            z.presetFound ? z.presetName : "preset " + std::to_string(z.zone.environmentId),
                            z.zone.rangeStart, z.zone.rangeEnd, z.zone.ownRange ? "" : " (preset)"));
        }
    }

    if (args.has("csv")) {
        const std::filesystem::path out = file::fromUtf8(args.get("csv"));
        if (const Status status = file::writeText(out, exporter::buildEntityCsv(m, *templates)); !status) {
            return fail(status.error().message);
        }
        if (!args.has("json")) {
            line("wrote      : {} entities  ->  {}", m.entityCount(), file::toUtf8(out));
        }
    }

    if (args.has("json")) {
        const bool withEntities = args.has("entities");
        json::Value resources = json::Value::array();
        for (const map::ResourceRef& r : m.resources) {
            json::Value item = json::Value::object();
            item.set("packId", r.packId);
            item.set("name", r.name);
            item.set("file", r.file);
            resources.push(std::move(item));
        }
        json::Value scripts = json::Value::array();
        for (const map::ScriptEntry& s : m.scripts) {
            json::Value item = json::Value::object();
            item.set("name", s.name);
            item.set("sourceLength", s.source.size());
            item.set("bytecodeBytes", s.bytecode.size());
            scripts.push(std::move(item));
        }
        json::Value bodies = json::Value::array();
        for (const map::CutsceneBody& body : m.cutsceneBodies) {
            json::Value item = json::Value::object();
            item.set("id", body.id);
            item.set("name", body.name);
            item.set("hooks", body.hooks.size());
            item.set("camera", body.cameraId);
            item.set("center", body.centerEntity);
            json::Value tracks = json::Value::array();
            for (const map::CutsceneTrack& track : body.tracks) {
                json::Value trackJson = json::Value::object();
                trackJson.set("title", track.title);
                trackJson.set("description", track.description);
                trackJson.set("hooks", track.hooks.size());
                json::Value events = json::Value::array();
                for (const map::CutsceneEvent& ev : track.events) {
                    json::Value event = json::Value::object();
                    event.set("class", static_cast<unsigned>(ev.recordClass));
                    if (ev.hasTime) {
                        event.set("time", static_cast<double>(ev.time));
                    }
                    event.set("name", ev.name);
                    if (ev.cameraId != 0) {
                        event.set("camera", ev.cameraId);
                    }
                    if (!ev.actor.empty()) {
                        event.set("actor", ev.actor);
                    }
                    if (!ev.subject.empty()) {
                        event.set("subject", ev.subject);
                    }
                    if (!ev.chunk.empty()) {
                        event.set("chunk", ev.chunk);
                    }
                    if (ev.duration != 0.0f) {
                        event.set("duration", static_cast<double>(ev.duration));
                    }
                    if (ev.recordClass == map::cutsceneEvent::kScript) {
                        event.set("sourceLength", ev.script.source.size());
                        event.set("bytecodeBytes", ev.script.bytecode.size());
                    }
                    events.push(std::move(event));
                }
                trackJson.set("events", std::move(events));
                tracks.push(std::move(trackJson));
            }
            item.set("tracks", std::move(tracks));
            bodies.push(std::move(item));
        }
        json::Value groups = json::Value::array();
        for (const map::EntityGroup& g : m.groups) {
            json::Value group = json::Value::object();
            group.set("name", g.name);
            group.set("entityCount", g.entities.size());
            if (withEntities) {
                json::Value entities = json::Value::array();
                for (const map::Entity& e : g.entities) {
                    json::Value entity = json::Value::object();
                    entity.set("id", e.id);
                    entity.set("templateId", e.templateId);
                    entity.set("class", json::Value(json::Value::Array{e.flag[0], e.flag[1]}));
                    entity.set("name", e.displayName);
                    entity.set("position", vec3(e.position));
                    entity.set("rotation", vec4(e.rotation.x, e.rotation.y, e.rotation.z, e.rotation.w));
                    entity.set("seed", e.seed);
                    entity.set("target", e.targetId);
                    entity.set("link", e.linkId);
                    entity.set("script", e.scriptName);
                    if (e.hasLight) {
                        entity.set("light", pointLightJson(e.light));
                    }
                    if (e.hasZoneRange) {
                        entity.set("zoneRange", json::Value(json::Value::Array{static_cast<double>(e.zoneStart),
                                                                               static_cast<double>(e.zoneEnd)}));
                    }
                    if (templates) {
                        exporter::addResolvedEntityFields(entity, e, m, *templates);
                    }
                    entities.push(std::move(entity));
                }
                group.set("entities", std::move(entities));
            }
            groups.push(std::move(group));
        }
        json::Value familiesJson = json::Value::object();
        for (const auto& [family, count] : families) {
            familiesJson.set(std::to_string(static_cast<int>(family)), count);
        }
        json::Value warnings = json::Value::array();
        for (const std::string& w : m.warnings) {
            warnings.push(w);
        }
        json::Value counts;
        if (templates) {
            const exporter::MapTemplateCounts c = exporter::computeMapTemplateCounts(m, *templates);
            counts = json::Value::object();
            counts.set("entities", c.entities);
            counts.set("resolved", c.resolved);
            counts.set("families", c.families);
            counts.set("groups", c.groups);
            counts.set("spawnGroups", c.spawnGroups);
            counts.set("cameras", c.cameras);
            counts.set("lights", c.lights);
            counts.set("zones", c.zones);
        }
        // the zones of the map (with --root), the map states of item 35 and
        // the start state of item 31
        json::Value zonesJson = json::Value::array();
        for (const map::ResolvedZone& z : zones) {
            json::Value item = json::Value::object();
            item.set("entity", z.zone.entityId);
            item.set("group", m.groups[z.zone.group].name);
            item.set("template", z.zone.templateId);
            item.set("templateName", z.zone.templateName);
            item.set("script", z.zone.scriptName);
            item.set("preset", z.zone.environmentId);
            item.set("presetName", z.presetName);
            item.set("position", vec3(z.zone.position));
            item.set("rangeStart", static_cast<double>(z.zone.rangeStart));
            item.set("rangeEnd", static_cast<double>(z.zone.rangeEnd));
            item.set("ownRange", z.zone.ownRange);
            zonesJson.push(std::move(item));
        }
        json::Value statesJson = json::Value::array();
        for (const map::MapState& state : m.states) {
            json::Value item = json::Value::object();
            item.set("name", state.name);
            json::Value layers = json::Value::array();
            for (const map::MapStateLayer& layer : state.layers) {
                json::Value row = json::Value::object();
                row.set("group", layer.group);
                row.set("value", layer.value);
                row.set("order", layer.order);
                layers.push(std::move(row));
            }
            item.set("layers", std::move(layers));
            statesJson.push(std::move(item));
        }
        json::Value startState = json::Value::object();
        startState.set("present", m.startState.present);
        startState.set("name", m.startState.name);
        startState.set("music", m.startState.music);
        startState.set("hooks", m.startState.hooks.size());
        json::Value terrain = json::Value::object();
        terrain.set("width", m.terrain.width);
        terrain.set("height", m.terrain.height);
        terrain.set("waterLevel", m.terrain.waterLevel);
        terrain.set("indoorSet", m.terrain.indoorSet);
        terrain.set("outdoorSet", m.terrain.outdoorSet);
        json::Value camera = json::Value::object();
        camera.set("position", vec3(m.cameraPosition));
        camera.set("forward", vec3(m.cameraForward));
        camera.set("up", vec3(m.cameraUp));
        json::Value textureSet = json::Value::object();
        textureSet.set("id", m.textureSetId);
        textureSet.set("name", m.textureSetName);
        json::Value environment = json::Value::object();
        environment.set("id", m.environmentId);
        environment.set("name", m.environmentName);
        environment.set("packId", m.environmentPackId());
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("displayName", m.displayName);
        out.set("mapId", m.mapId);
        out.set("width", m.width);
        out.set("height", m.height);
        out.set("terrain", std::move(terrain));
        out.set("camera", std::move(camera));
        out.set("textureSet", std::move(textureSet));
        out.set("environment", std::move(environment));
        out.set("resources", std::move(resources));
        out.set("scripts", std::move(scripts));
        out.set("cutsceneBodies", std::move(bodies));
        out.set("groups", std::move(groups));
        out.set("families", std::move(familiesJson));
        out.set("states", std::move(statesJson));
        out.set("startState", std::move(startState));
        out.set("warnings", std::move(warnings));
        if (templates) {
            out.set("counts", std::move(counts));
            out.set("zones", std::move(zonesJson));
        }
        if (calls) {
            out.set("calls", exporter::scriptCallsJson(m, *calls));
        }
        printJson(out);
        return 0;
    }

    line("map        : {}  ({})", m.displayName.empty() ? file::toUtf8(path.stem()) : m.displayName, m.mapId);
    line("size       : {} x {}  terrain {} x {}  water level {}", m.width, m.height, m.terrain.width, m.terrain.height,
         m.terrain.waterLevel);
    line("sets       : indoor '{}'  outdoor '{}'", m.terrain.indoorSet, m.terrain.outdoorSet);
    line("camera     : pos ({}, {}, {})  forward ({}, {}, {})", m.cameraPosition.x, m.cameraPosition.y,
         m.cameraPosition.z, m.cameraForward.x, m.cameraForward.y, m.cameraForward.z);
    line("texture set: {} (id {})", m.textureSetName, m.textureSetId);
    line("environment: {} (id {}, pack {})", m.environmentName, m.environmentId, m.environmentPackId());
    line("resources  : {}", m.resources.size());
    for (const map::ResourceRef& r : m.resources) {
        line("  {}  {}  {}", r.packId, r.name, r.file);
    }
    line("scripts    : {}", m.scripts.size());
    for (const map::ScriptEntry& s : m.scripts) {
        line("  {}  source {} chars, bytecode {} bytes", s.name, s.source.size(), s.bytecode.size());
    }
    size_t tracks = 0;
    size_t events = 0;
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        tracks += body.tracks.size();
        events += body.eventCount();
    }
    line("cutscenes  : {} bodies, {} tracks, {} events; {} scenes and rails, {} cameras, {} spawn groups",
         m.cutsceneBodies.size(), tracks, events, m.cutscenes.size(), m.cameras.size(), m.spawnGroups.size());
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        line("  {}  {} tracks, {} events, {} hooks{}", body.name, body.tracks.size(), body.eventCount(),
             body.hooks.size(), body.centerEntity.empty() ? "" : ", centre " + body.centerEntity);
    }
    line("groups     : {}  entities {}", m.groups.size(), m.entityCount());
    for (const map::EntityGroup& g : m.groups) {
        line("  {}  ({})", g.name, g.entities.size());
        for (const map::Entity& e : g.entities) {
            if (args.has("entities")) {
                const auto zone = zoneTails.find(e.id);
                line("    id {} tpl {} class ({},{}) {} pos ({}, {}, {}) {}{}{}", e.id, e.templateId,
                     static_cast<unsigned>(e.flag[0]), static_cast<unsigned>(e.flag[1]), e.displayName, e.position.x,
                     e.position.y, e.position.z, e.scriptName,
                     e.hasLight ? " " + pointLightText(e.light) : std::string(),
                     zone != zoneTails.end() ? " " + zone->second : std::string());
            }
        }
    }
    {
        // the point lights of the map, every group: the block every entity
        // of class (4,33,70,0) carries
        size_t lights = 0;
        f32 radiusMin = 0.0f;
        f32 radiusMax = 0.0f;
        for (const map::EntityGroup& g : m.groups) {
            for (const map::Entity& e : g.entities) {
                if (!e.hasLight) {
                    continue;
                }
                radiusMin = lights == 0 ? e.light.radius : std::min(radiusMin, e.light.radius);
                radiusMax = lights == 0 ? e.light.radius : std::max(radiusMax, e.light.radius);
                ++lights;
            }
        }
        if (lights == 0) {
            line("lights     : none");
        } else {
            line("lights     : {} point lights, radius {}..{}", lights, radiusMin, radiusMax);
        }
    }
    {
        // the environment zones: entities of class (0,33,70,0); their presets
        // and the radii of the ones that store none need --root
        const size_t zoneEntities = m.zoneEntityCount();
        if (zoneEntities == 0) {
            line("zones      : none");
        } else if (!templates) {
            line("zones      : {} environment zones (--root names their presets and radii)", zoneEntities);
        } else {
            size_t own = 0;
            size_t found = 0;
            std::set<u32> presets;
            f32 radiusMin = 0.0f;
            f32 radiusMax = 0.0f;
            for (const map::ResolvedZone& z : zones) {
                own += z.zone.ownRange ? 1 : 0;
                found += z.presetFound ? 1 : 0;
                presets.insert(z.zone.environmentId);
                radiusMin = &z == &zones.front() ? z.zone.rangeEnd : std::min(radiusMin, z.zone.rangeEnd);
                radiusMax = &z == &zones.front() ? z.zone.rangeEnd : std::max(radiusMax, z.zone.rangeEnd);
            }
            line("zones      : {} environment zones ({} of {} entities with a template of the resource table), {} "
                 "presets ({} found); {} with radii of their own, {} take the Range Start/End of their preset; outer "
                 "radius {}..{}",
                 zones.size(), zones.size(), zoneEntities, presets.size(), found, own, zones.size() - own, radiusMin,
                 radiusMax);
            for (const map::ResolvedZone& z : zones) {
                line("  {}  {}  {}  {} -> {}  range {}..{}{}", z.zone.entityId, m.groups[z.zone.group].name,
                     z.zone.scriptName.empty() ? "-" : z.zone.scriptName, z.zone.templateName,
                     z.presetFound ? z.presetName : "preset " + std::to_string(z.zone.environmentId) + " (not found)",
                     z.zone.rangeStart, z.zone.rangeEnd, z.zone.ownRange ? "" : " (preset)");
            }
        }
    }
    {
        // the map states of item 35 and the start state of item 31
        if (m.states.empty()) {
            line("states     : none{}", m.startState.present ? ", start " + m.startState.name : std::string());
        } else {
            line("states     : {} map states, start {}{}", m.states.size(),
                 m.startState.present ? m.startState.name : std::string("(none)"),
                 m.startState.music.empty() ? std::string() : ", music " + m.startState.music);
            for (const map::MapState& state : m.states) {
                size_t on = 0;
                size_t off = 0;
                size_t other = 0;
                for (const map::MapStateLayer& layer : state.layers) {
                    on += layer.value == 1 ? 1 : 0;
                    off += layer.value == 0 ? 1 : 0;
                    other += layer.value != 1 && layer.value != 0 && layer.value != -1 ? 1 : 0;
                }
                line("  {}  {} layers: {} on, {} off, {} as they are{}", state.name, state.layers.size(), on, off,
                     state.layers.size() - on - off - other,
                     other != 0 ? str::format(", {} in a state of their own", other) : std::string());
            }
        }
    }
    if (calls) {
        const std::vector<map::CallCensusRow> census = map::callCensus(*calls);
        line("calls      : {} call sites in {} scripts, {} functions, {} through a field or a local; {} arrows "
             "({} teleport, {} move, {} spawn, {} waypoint); ends without position {}, dynamic {}, dead names {}, "
             "calls hanging on nothing placed {}, self arrows {}",
             calls->calls.size(), calls->scriptsWithCalls, census.size() - (calls->notGlobal != 0 ? 1 : 0),
             calls->notGlobal, calls->arrows.size(), calls->arrowsOf(map::CallFamily::Teleport),
             calls->arrowsOf(map::CallFamily::Move), calls->arrowsOf(map::CallFamily::Spawn),
             calls->arrowsOf(map::CallFamily::Waypoint), calls->placelessEnds, calls->dynamicEnds, calls->deadNames,
             calls->unanchored, calls->selfArrows);
        line("hooks      : {} script hooks on {} entities; {} of {} scripts hang on a placed entity",
             calls->entityHooks, calls->hookedEntities, calls->anchoredScripts, m.scripts.size());
        for (const map::CallCensusRow& row : census) {
            std::string arity;
            for (const auto& [count, n] : row.arity) {
                arity += str::format("{}{}:{}", arity.empty() ? "" : " ", count, n);
            }
            if (row.openEnded != 0) {
                arity += str::format(" open {}", row.openEnded);
            }
            std::string positions;
            for (size_t i = 0; i < row.positions.size(); ++i) {
                positions += str::format("{}{}: ", i == 0 ? "" : " | ", i + 1);
                bool first = true;
                for (const auto& [kind, n] : row.positions[i]) {
                    positions += str::format("{}{} {}", first ? "" : ", ", map::callEndKindName(kind), n);
                    first = false;
                }
            }
            line("  {} {}  args {}  {}", pad(row.function.empty() ? "<not a global>" : row.function, 28),
                 pad(std::to_string(row.calls), 5), arity, positions);
        }
        // the entity an arrow end names, the way the scripts know it
        const auto entityLabel = [&m](u32 id) {
            const map::Entity* e = exporter::findMapEntity(m, id);
            const std::string name = e == nullptr             ? std::string()
                                     : !e->scriptName.empty() ? e->scriptName
                                                              : e->displayName;
            return name.empty() ? std::to_string(id) : str::format("{} ({})", name, id);
        };
        line("arrows     : {}", calls->arrows.size());
        for (const map::ScriptArrow& arrow : calls->arrows) {
            const map::ScriptCall& call = calls->calls[arrow.call];
            line("  {} {}: {}  {}{} -> {}", pad(std::string(map::callFamilyName(arrow.family)), 8),
                 m.scripts[call.script].name, script::callText(call.site), entityLabel(arrow.fromId),
                 arrow.fromAnchor ? " (hangs here)" : "", entityLabel(arrow.toId));
        }
    }
    line("families   :");
    for (const auto& [family, count] : families) {
        line("  kind {}: {}", static_cast<int>(family), count);
    }
    if (templates) {
        const exporter::MapTemplateCounts c = exporter::computeMapTemplateCounts(m, *templates);
        line("summary    : entities: {}, resolved: {}, families: {}, groups: {}, spawn groups: {}, cameras: {}",
             c.entities, c.resolved, c.families, c.groups, c.spawnGroups, c.cameras);
    }
    for (const std::string& w : m.warnings) {
        line("warning    : {}", w);
    }
    return 0;
}

int runCatalog(const Args& args)
{
    if (args.positional.empty()) {
        return fail(
            "usage: thcli catalog <game root> [--unknown] [--kind name] [--search text] [--expansion] [--cache dir]");
    }
    ContentRoot root{file::fromUtf8(args.positional[0])};
    Result<project::Catalog> catalog = buildCatalog(root, args.get("cache"));
    if (!catalog) {
        return fail(catalog.error().message);
    }

    if (args.has("json")) {
        json::Value packs = json::Value::array();
        for (const project::PackSummary& p : catalog->packs()) {
            json::Value item = json::Value::object();
            item.set("file", file::toUtf8(p.file));
            item.set("title", p.title);
            item.set("packId", p.packId);
            item.set("version", p.version);
            item.set("records", p.recordCount);
            packs.push(std::move(item));
        }
        json::Value kinds = json::Value::object();
        for (const auto& [kind, count] : catalog->kindHistogram()) {
            kinds.set(assetKindName(kind), count);
        }
        json::Value unknownClasses = json::Value::object();
        for (const auto& [flag, count] : catalog->unknownClassHistogram()) {
            unknownClasses.set(flag, count);
        }
        json::Value out = json::Value::object();
        out.set("gameRoot", file::toUtf8(root.path()));
        out.set("packs", std::move(packs));
        out.set("kinds", std::move(kinds));
        out.set("unknownClasses", std::move(unknownClasses));
        if (args.has("kind") || args.has("search") || args.has("expansion")) {
            const std::string kindName = args.get("kind");
            const std::string search = args.get("search");
            const bool expansionOnly = args.has("expansion");
            json::Value assets = json::Value::array();
            for (const project::AssetEntry& a : catalog->assets()) {
                if (!matchesFilter(a, kindName, search, expansionOnly)) {
                    continue;
                }
                json::Value item = json::Value::object();
                item.set("kind", assetKindName(a.kind));
                item.set("name", a.name);
                item.set("chunk", a.chunk);
                item.set("file", file::toUtf8(a.file));
                item.set("packId", a.packId);
                item.set("globalId", a.globalId);
                item.set("class", json::Value(json::Value::Array{a.flag[0], a.flag[1], a.flag[2], a.flag[3]}));
                item.set("offset", a.offset);
                item.set("size", a.size);
                item.set("expansion", a.expansion);
                assets.push(std::move(item));
            }
            out.set("assets", std::move(assets));
        }
        printJson(out);
        return 0;
    }

    line("{} packs, {} assets", catalog->packs().size(), catalog->assets().size());
    for (const auto& [kind, count] : catalog->kindHistogram()) {
        line("  {}: {}", assetKindName(kind), count);
    }
    if (args.has("unknown")) {
        line("unknown record classes:");
        for (const auto& [flag, count] : catalog->unknownClassHistogram()) {
            line("  {}  x{}", flag, count);
        }
    }
    if (args.has("kind") || args.has("search") || args.has("expansion")) {
        const std::string kindName = args.get("kind");
        const std::string search = args.get("search");
        const bool expansionOnly = args.has("expansion");
        for (const project::AssetEntry& a : catalog->assets()) {
            if (!matchesFilter(a, kindName, search, expansionOnly)) {
                continue;
            }
            line("{}  {}  {}  {}", assetKindName(a.kind), a.name, a.chunk, file::toUtf8(a.file.filename()));
        }
    }
    for (const std::string& w : catalog->warnings()) {
        line("warning: {}", w);
    }
    return 0;
}

int runExport(const Args& args)
{
    if (args.positional.empty() || args.get("out").empty()) {
        return fail("usage: thcli export <game root> --out <dir> [--kind name] [--search text] [--expansion] "
                    "[--preset Blender|Unity|Godot|Archive|Custom] "
                    "[--layout mirror|flat] [--no-overwrite] [--dry-run] [--cache dir] "
                    "[--texture-format png|tga|dds] [--mip N] [--flip] "
                    "[--model-format gltf|glb|obj] [--embed-textures] [--animations own|all|none] "
                    "[--audio-format wav|stored] [--video-format png-sequence|mp4] "
                    "[--map-terrain-texture N] [--map-empty-nodes] "
                    "[--script-listing] [--text|--text-only] [--json]");
    }
    ContentRoot root{file::fromUtf8(args.positional[0])};
    Result<project::Catalog> catalog = buildCatalog(root, args.get("cache"));
    if (!catalog) {
        return fail(catalog.error().message);
    }

    const std::string kindName = args.get("kind");
    const std::string search = args.get("search");
    const bool expansionOnly = args.has("expansion");
    const bool textOnly = args.has("text-only");
    const bool withText = textOnly || args.has("text");
    exporter::ExportRequest request;
    if (!textOnly) {
        for (const project::AssetEntry& a : catalog->assets()) {
            if (matchesFilter(a, kindName, search, expansionOnly)) {
                request.assets.push_back(catalog->refOf(a));
            }
        }
        if (request.assets.empty()) {
            return fail("no asset of the catalog matches the filter");
        }
    }
    request.options.outputDir = file::fromUtf8(args.get("out"));
    // a preset runs before the flags below, so that a flag on the command
    // line overrides the one field it names and leaves the rest of the
    // preset standing
    if (args.has("preset")) {
        const Result<exporter::ExportOptions> withPreset = exporter::applyPreset(args.get("preset"), request.options);
        if (!withPreset) {
            return fail(withPreset.error().message);
        }
        request.options = *withPreset;
    }
    request.options.textureFormat = args.get("texture-format", request.options.textureFormat);
    request.options.textureMip =
        static_cast<u32>(args.getInt("mip", static_cast<long long>(request.options.textureMip)));
    if (args.has("flip")) {
        request.options.flipTextures = true;
    }
    request.options.modelFormat = args.get("model-format", request.options.modelFormat);
    if (args.has("embed-textures")) {
        request.options.embedTextures = true;
    }
    request.options.animations = args.get("animations", request.options.animations);
    request.options.audioFormat = args.get("audio-format", request.options.audioFormat);
    request.options.videoFormat = args.get("video-format", request.options.videoFormat);
    if (args.has("no-overwrite")) {
        request.options.overwrite = false;
    }
    if (args.has("script-listing")) {
        request.options.scriptListing = true;
    }
    request.options.mapTerrainTexture =
        static_cast<u32>(args.getInt("map-terrain-texture", static_cast<long long>(request.options.mapTerrainTexture)));
    if (args.has("map-empty-nodes")) {
        request.options.mapEmptyNodes = true;
    }
    request.layout = exporter::exportLayoutFromName(args.get("layout"));

    project::PackCache packs;
    exporter::ExportContext context;
    context.gameRoot = root.path();
    context.packs = &packs;
    context.catalog = &*catalog;

    // the text of an installation is no record of the catalog: the tables are
    // fields of the packs, the quests are read out of a file of their own.
    // They come in as assets under keys of their own, so the plan, the report
    // and the dry run treat them like everything else
    if (withText) {
        Result<std::vector<AssetRef>> text = exporter::textAssets(context);
        if (!text) {
            return fail(text.error().message);
        }
        request.assets.insert(request.assets.end(), std::make_move_iterator(text->begin()),
                              std::make_move_iterator(text->end()));
    }
    if (request.assets.empty()) {
        return fail("this installation carries no text to export");
    }

    const bool asJson = args.has("json");
    if (args.has("dry-run")) {
        const exporter::ExportPlan plan = exporter::planExport(request, context);
        if (asJson) {
            printJson(exporter::planToJson(plan));
        } else {
            for (const exporter::ExportPlanEntry& entry : plan.entries) {
                line("{}{}", file::toUtf8(entry.target.file("")), entry.renamed ? "  (renamed)" : "");
            }
            line("{} assets, {} collisions, layout {}", plan.entries.size(), plan.collisions,
                 exporter::exportLayoutName(plan.layout));
        }
        return 0;
    }

    const exporter::ExporterRegistry registry = exporter::defaultExporters();
    size_t lastPercent = 101;
    const ProgressCallback progress = [&lastPercent](const JobProgress& step) {
        const auto percent = static_cast<size_t>(step.fraction * 100.0f);
        if (percent != lastPercent) {
            lastPercent = percent;
            std::fprintf(stderr, "\r%3zu%%  %-48.48s", percent, step.message.c_str());
        }
    };

    // the pipeline the application runs too: one job on the pool, progress and
    // a cancel token, the report written by the job itself
    JobSystem jobs(1);
    auto cancel = std::make_shared<CancelToken>();
    std::future<Result<exporter::ExportReport>> pending =
        exporter::submitExport(jobs, std::move(request), registry, context, progress, cancel);
    Result<exporter::ExportReport> report = pending.get();
    std::fprintf(stderr, "\r%s\r", std::string(56, ' ').c_str());
    if (!report) {
        return fail(report.error().message);
    }

    if (asJson) {
        printJson(exporter::reportToJson(*report));
    } else {
        for (const exporter::ExportEntry& entry : report->entries) {
            if (entry.status == exporter::ExportStatus::Failed) {
                line("error: {}  {}", entry.asset.toString(), entry.message);
            }
        }
        std::map<std::string, size_t> skippedKinds;
        for (const exporter::ExportEntry& entry : report->entries) {
            if (entry.status == exporter::ExportStatus::Skipped) {
                ++skippedKinds[entry.message];
            }
        }
        for (const auto& [message, count] : skippedKinds) {
            line("skipped {}: {}", count, message);
        }
        line("{} assets: {} ok, {} failed, {} skipped", report->totals.assets, report->totals.ok, report->totals.failed,
             report->totals.skipped);
        line("{} files, {} bytes", report->totals.files, str::groupDigits(report->totals.bytes));
        line("report: {}", file::toUtf8(report->reportFile()));
    }
    return report->totals.failed > 0 ? 1 : 0;
}

int runExtract(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli extract <pack> <chunk> [<out>] | thcli extract <pack> --all <outDir>");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return fail(pack.error().message);
    }
    const bool asJson = args.has("json");

    if (args.has("all")) {
        const std::filesystem::path outDir = file::fromUtf8(args.get("all"));
        if (const Status status = file::ensureDirectory(outDir); !status) {
            return fail(status.error().message);
        }
        json::Value extracted = json::Value::array();
        for (const container::AssetRecord& record : pack->assetRecords()) {
            const ByteSpan bytes = pack->recordBytes(record);
            const std::filesystem::path file = outDir / file::fromUtf8(file::safeFileName(record.chunk) + ".bin");
            if (const Status status = file::writeAll(file, bytes); !status) {
                return fail(status.error().message);
            }
            if (asJson) {
                json::Value item = json::Value::object();
                item.set("chunk", record.chunk);
                item.set("name", record.name);
                item.set("file", file::toUtf8(file));
                item.set("bytes", bytes.size());
                extracted.push(std::move(item));
            } else {
                line("{}  {} bytes  ->  {}", record.chunk, bytes.size(), file::toUtf8(file));
            }
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("pack", file::toUtf8(path));
            out.set("extracted", std::move(extracted));
            printJson(out);
        }
        return 0;
    }

    if (args.positional.size() < 2) {
        return fail("usage: thcli extract <pack> <chunk> [<out>]");
    }
    const std::string& chunk = args.positional[1];
    const container::AssetRecord* record = pack->findRecord(chunk);
    if (record == nullptr) {
        return fail("no such record: " + chunk);
    }
    const std::filesystem::path out =
        args.positional.size() >= 3 ? file::fromUtf8(args.positional[2]) : file::fromUtf8(file::safeFileName(chunk));
    const ByteSpan bytes = pack->recordBytes(*record);
    if (const Status status = file::writeAll(out, bytes); !status) {
        return fail(status.error().message);
    }
    if (asJson) {
        json::Value item = json::Value::object();
        item.set("chunk", record->chunk);
        item.set("name", record->name);
        item.set("file", file::toUtf8(out));
        item.set("bytes", bytes.size());
        json::Value extracted = json::Value::array();
        extracted.push(std::move(item));
        json::Value result = json::Value::object();
        result.set("pack", file::toUtf8(path));
        result.set("extracted", std::move(extracted));
        printJson(result);
    } else {
        line("{}  {} bytes  ->  {}", record->chunk, bytes.size(), file::toUtf8(out));
    }
    return 0;
}

int runModel(const Args& args)
{
    if (args.positional.size() < 2) {
        return fail("usage: thcli model <pack> <chunk> [--root <gameRoot>] [--json]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const std::string& chunk = args.positional[1];
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return fail(pack.error().message);
    }

    // With --root the loader also reaches into every other pack the chunk
    // index knows about; without it a slot naming another pack's record just
    // stays unresolved, the way a chunk-only lookup always has.
    std::unique_ptr<project::Catalog> catalog;
    std::unique_ptr<project::ChunkIndex> index;
    std::unique_ptr<project::PackCache> cache;
    std::unique_ptr<project::InstallationPacks> source;
    if (args.has("root")) {
        ContentRoot root{file::fromUtf8(args.get("root"))};
        if (!root.valid()) {
            return fail("not a game installation (Resources/ and Maps/ expected): " + args.get("root"));
        }
        Result<project::Catalog> built = project::Catalog::build(root);
        if (!built) {
            return fail(built.error().message);
        }
        catalog = std::make_unique<project::Catalog>(std::move(*built));
        index = std::make_unique<project::ChunkIndex>(project::ChunkIndex::build(*catalog));
        cache = std::make_unique<project::PackCache>();
        source = std::make_unique<project::InstallationPacks>(*index, *cache);
    }

    const geometry::GeometryLoader loader(*pack, source.get());
    Result<geometry::Model> model = loader.loadModel(chunk);
    if (!model) {
        return fail(model.error().message);
    }

    std::vector<std::string> roots;
    if (model->hasSkeleton()) {
        for (const geometry::Bone& bone : model->skeleton->bones) {
            if (bone.parent < 0) {
                roots.push_back(bone.name);
            }
        }
    }

    if (args.has("json")) {
        json::Value meshes = json::Value::array();
        for (const geometry::ModelMesh& slot : model->meshes) {
            const std::string material = effectiveMaterial(slot);
            json::Value item = json::Value::object();
            item.set("chunk", slot.chunk);
            item.set("name", slot.name);
            item.set("resolved", slot.mesh != nullptr);
            item.set("vertices", slot.mesh ? slot.mesh->vertices.size() : 0);
            item.set("triangles", slot.mesh ? slot.mesh->indices.size() / 3 : 0);
            item.set("skinned", slot.mesh ? slot.mesh->skinned : false);
            if (slot.mesh) {
                item.set("space", geometry::spaceName(slot.mesh->space));
                item.set("vertexColors", slot.mesh->hasVertexColors());
            }
            item.set("materialChunk", material);
            item.set("materialResolved", !material.empty() && bool(loader.material(material)));
            meshes.push(std::move(item));
        }
        json::Value animations = json::Value::array();
        for (const std::string& clip : model->animations) {
            Result<geometry::Animation> anim = loader.loadAnimation(clip);
            json::Value item = json::Value::object();
            item.set("chunk", clip);
            item.set("resolved", bool(anim));
            if (anim) {
                item.set("name", anim->name);
                item.set("durationUs", anim->durationUs);
                if (anim->fps) {
                    item.set("fps", *anim->fps);
                }
                item.set("frames", maxFrameCount(*anim));
                item.set("tracks", anim->tracks.size());
            }
            animations.push(std::move(item));
        }
        json::Value skeleton;
        if (model->hasSkeleton()) {
            skeleton = json::Value::object();
            skeleton.set("boneCount", model->skeleton->bones.size());
            json::Value rootNames = json::Value::array();
            for (const std::string& name : roots) {
                rootNames.push(name);
            }
            skeleton.set("roots", std::move(rootNames));
        }
        json::Value out = json::Value::object();
        out.set("pack", file::toUtf8(path));
        out.set("chunk", model->chunk);
        out.set("name", model->name);
        out.set("skinned", model->skinned);
        out.set("hasSkeleton", model->hasSkeleton());
        if (!model->volumeSphere.empty()) {
            json::Value sphere = json::Value::object();
            sphere.set("x", model->volumeSphere.center.x);
            sphere.set("y", model->volumeSphere.center.y);
            sphere.set("z", model->volumeSphere.center.z);
            sphere.set("radius", model->volumeSphere.radius);
            out.set("volumeSphere", std::move(sphere));
        }
        out.set("skeleton", std::move(skeleton));
        out.set("meshes", std::move(meshes));
        out.set("animations", std::move(animations));
        printJson(out);
        return 0;
    }

    line("model      : {}  ({})", model->name, model->chunk);
    if (model->hasSkeleton()) {
        std::string rootList;
        for (const std::string& name : roots) {
            rootList += (rootList.empty() ? "" : ", ") + name;
        }
        line("skeleton   : {} bones, roots {}, {}", model->skeleton->bones.size(), rootList,
             model->skinned ? "skinned" : "not skinned");
    } else {
        line("skeleton   : none");
    }

    if (!model->volumeSphere.empty()) {
        line("volumes    : sphere of radius {} at ({}, {}, {}), the one of the mesh that carries them",
             model->volumeSphere.radius, model->volumeSphere.center.x, model->volumeSphere.center.y,
             model->volumeSphere.center.z);
    }
    line("meshes     : {}", model->meshes.size());
    for (const geometry::ModelMesh& slot : model->meshes) {
        if (!slot.mesh) {
            line("  {}  {}  unresolved", slot.chunk, slot.name);
            continue;
        }
        const std::string material = effectiveMaterial(slot);
        const bool materialResolved = !material.empty() && bool(loader.material(material));
        std::string beside;
        if (!slot.mesh->bvh.empty()) {
            beside += "  bvh " + std::to_string(slot.mesh->bvh.nodes.size()) + " nodes, depth " +
                      std::to_string(slot.mesh->bvh.depth());
        }
        if (!slot.mesh->boxes.empty()) {
            beside += "  volumes " + std::to_string(slot.mesh->boxes.size());
        }
        if (!slot.mesh->localNodes.empty()) {
            beside += "  local nodes " + std::to_string(slot.mesh->localNodes.size());
        }
        if (slot.mesh->isSpriteSheet()) {
            beside += "  sprite sheet " + std::to_string(slot.mesh->indices.size() / 6) + " quads";
        }
        if (slot.mesh->hasVertexColors()) {
            beside += "  vertex colours";
        }
        line("  {}  {}  {} vertices, {} triangles, {} in {} space  material {} ({}){}", slot.chunk, slot.name,
             slot.mesh->vertices.size(), slot.mesh->indices.size() / 3, slot.mesh->skinned ? "skinned" : "rigid",
             geometry::spaceName(slot.mesh->space), material.empty() ? "none" : material,
             materialResolved ? "resolved" : "unresolved", beside);
    }

    line("animations : {}", model->animations.size());
    for (const std::string& clip : model->animations) {
        Result<geometry::Animation> anim = loader.loadAnimation(clip);
        if (!anim) {
            line("  {}  unresolved", clip);
            continue;
        }
        line("  {}  {}  {} frames, {} tracks{}", clip, anim->name, maxFrameCount(*anim), anim->tracks.size(),
             anim->fps ? (" at " + std::to_string(*anim->fps) + " fps") : std::string());
    }
    return 0;
}

int runTexture(const Args& args)
{
    if (args.positional.size() < 2) {
        return fail("usage: thcli texture <pack> <chunk> [<out.tga>] [--face N] [--mip N] [--json]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const std::string& chunk = args.positional[1];
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return fail(pack.error().message);
    }

    const image::TextureLoader loader(*pack);
    Result<image::Image> texture = loader.load(chunk);
    if (!texture) {
        return fail(texture.error().message);
    }

    const container::AssetRecord* record = pack->findRecord(chunk);
    const bool hasColourKey = record && record->record.flag == image::recordClass::kInterfaceImageKeyed;
    const u32 face = static_cast<u32>(args.getInt("face", 0));
    const u32 mip = static_cast<u32>(args.getInt("mip", 0));

    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("pack", file::toUtf8(path));
        out.set("chunk", chunk);
        out.set("name", texture->name);
        out.set("width", texture->width);
        out.set("height", texture->height);
        out.set("format", image::pixelFormatName(texture->format));
        out.set("source", image::sourceFormatName(texture->source));
        out.set("faces", texture->faces());
        out.set("mips", texture->mipCount());
        out.set("cubeMap", texture->cubeMap);
        out.set("colourKeyed", hasColourKey);
        printJson(out);
    } else {
        line("texture    : {}  ({})", texture->name, chunk);
        line("size       : {} x {}", texture->width, texture->height);
        line("stored as  : {}  (source {})", image::pixelFormatName(texture->format),
             image::sourceFormatName(texture->source));
        line("mips       : {}", texture->mipCount());
        line("faces      : {}{}", texture->faces(), texture->cubeMap ? "  (cube map)" : "");
        line("colour key : {}", hasColourKey ? "yes" : "no");
    }

    if (args.positional.size() < 3) {
        return 0;
    }
    const image::MipLevel* level = texture->level(face, mip);
    if (level == nullptr) {
        return fail("no such face/mip: face " + std::to_string(face) + " mip " + std::to_string(mip));
    }
    Result<Bytes> rgba = image::toRgba8(*texture, face, mip);
    if (!rgba) {
        return fail(rgba.error().message);
    }
    const std::filesystem::path out = file::fromUtf8(args.positional[2]);
    if (const Status status = writeTga(out, level->width, level->height, *rgba); !status) {
        return fail(status.error().message);
    }
    if (!args.has("json")) {
        line("wrote      : {} x {}  ->  {}", level->width, level->height, file::toUtf8(out));
    }
    return 0;
}

namespace {

/// Field ids of a record in the order it stores them.
std::string fieldList(const container::List& list)
{
    std::string out;
    for (const container::Entry& entry : list.entries) {
        if (!out.empty()) {
            out += ", ";
        }
        out += std::to_string(entry.id);
    }
    return out;
}

/// One report for both sources of a clip: a sound record of a pack (then
/// `record` and `sound` are set) and a loose dialogue file.
void reportSound(bool asJson, const std::filesystem::path& path, const container::AssetRecord* record,
                 const audio::SoundEffect* sound, const audio::AudioInfo& info, const audio::AudioClip& clip)
{
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        if (sound != nullptr && record != nullptr) {
            out.set("chunk", sound->chunk);
            out.set("name", sound->name);
            out.set("sourceName", sound->sourceName);
            json::Value ids = json::Value::array();
            for (const container::Entry& entry : record->record.list.entries) {
                ids.push(entry.id);
            }
            out.set("fields", std::move(ids));
            if (sound->format) {
                out.set("format", *sound->format);
            }
            if (sound->extra) {
                out.set("extra", *sound->extra);
            }
        } else {
            out.set("name", clip.name);
        }
        out.set("container", audio::containerName(info.container));
        out.set("codec", audio::codecName(clip.codec));
        out.set("sampleRate", clip.sampleRate);
        out.set("channels", clip.channels);
        out.set("frames", clip.frameCount());
        out.set("duration", clip.durationSeconds());
        out.set("bytes", info.byteSize);
        if (clip.loop) {
            json::Value loop = json::Value::object();
            loop.set("start", clip.loop->start);
            loop.set("end", clip.loop->end);
            out.set("loop", std::move(loop));
        } else {
            out.set("loop", json::Value());
        }
        printJson(out);
        return;
    }

    if (sound != nullptr && record != nullptr) {
        line("sound      : {}  ({})", sound->name, sound->chunk);
        line("pack       : {}", file::toUtf8(path));
        line("source     : {}", sound->sourceName);
        line("fields     : {}", fieldList(record->record.list));
        if (sound->format) {
            line("field 101  : {}", *sound->format);
        }
        if (sound->extra) {
            line("field 104  : {}", *sound->extra);
        }
    } else {
        line("sound      : {}", clip.name);
        line("file       : {}", file::toUtf8(path));
    }
    line("container  : {}", audio::containerName(info.container));
    line("codec      : {}", audio::codecName(clip.codec));
    line("rate       : {} Hz", clip.sampleRate);
    line("channels   : {}{}", clip.channels, clip.channels == 1 ? "  (mono)" : clip.channels == 2 ? "  (stereo)" : "");
    line("frames     : {}", str::groupDigits(clip.frameCount()));
    line("duration   : {} s", clip.durationSeconds());
    line("loop       : {}", clip.loop ? str::format("{} .. {}", clip.loop->start, clip.loop->end) : "none");
    line("bytes      : {}", str::groupDigits(info.byteSize));
}

} // namespace

int runSound(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli sound <pack> <chunk|name> [--json] | thcli sound <file.mp3> [--json]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const bool asJson = args.has("json");

    // one positional: a loose dialogue file, with no record around it
    if (args.positional.size() < 2) {
        Result<Bytes> bytes = file::readAll(path);
        if (!bytes) {
            return fail(bytes.error().message);
        }
        const std::string name = file::toUtf8(path.stem());
        Result<audio::AudioInfo> info = audio::probe(*bytes, name);
        Result<audio::AudioClip> clip = audio::decode(*bytes, name);
        if (!clip) {
            return fail(clip.error().message);
        }
        reportSound(asJson, path, nullptr, nullptr, *info, *clip);
        return 0;
    }

    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return fail(pack.error().message);
    }
    const std::string& wanted = args.positional[1];
    const container::AssetRecord* record = pack->findRecord(wanted);
    if (record == nullptr) {
        for (const container::AssetRecord& candidate : pack->assetRecords()) {
            if (candidate.record.flag == audio::recordClass::kSoundEffect && str::iequals(candidate.name, wanted)) {
                record = pack->findRecord(candidate.chunk);
                break;
            }
        }
    }
    if (record == nullptr) {
        return fail("no such record: " + wanted);
    }

    Result<audio::SoundEffect> sound = audio::soundEffectData(*pack, *record);
    if (!sound) {
        return fail(sound.error().message);
    }
    Result<audio::AudioInfo> info = audio::probe(sound->data, sound->name);
    Result<audio::AudioClip> clip = audio::decode(sound->data, sound->name);
    if (!clip) {
        return fail(clip.error().message);
    }
    reportSound(asJson, path, record, &*sound, *info, *clip);
    return 0;
}

namespace {

/// One byte code chunk to list, with what the file keeps beside it.
struct ScriptTarget
{
    std::string name;   // script name, record chunk, or the file name
    std::string title;  // display name of the record, when it carries one
    std::string source; // Lua source, kept by the maps only
    ByteSpan bytecode;
};

/// A purely numeric argument addresses a script by its number.
std::optional<u64> asIndex(const std::string& text)
{
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) {
        return std::nullopt;
    }
    try {
        return std::stoull(text);
    } catch (...) {
        return std::nullopt;
    }
}

bool matches(const std::string& candidate, const std::string& wanted)
{
    return !candidate.empty() && str::iequals(candidate, wanted);
}

/// Every chunk of `record`, which is where a pack keeps its byte code: the
/// chunk is a field of an entity template, and the field id depends on the
/// class of the record.
void addRecordChunks(ByteSpan bytes, const std::string& name, const std::string& title, std::vector<ScriptTarget>& out)
{
    for (const Span& span : script::findChunks(bytes)) {
        ScriptTarget target;
        target.name = name;
        target.title = title;
        target.bytecode = bytes.subspan(static_cast<size_t>(span.offset), static_cast<size_t>(span.size()));
        out.push_back(target);
    }
}

u64 instructionCount(const script::LuaFunction& function)
{
    u64 total = function.code.size();
    for (const script::LuaFunction& child : function.children) {
        total += instructionCount(child);
    }
    return total;
}

u64 constantCount(const script::LuaFunction& function)
{
    u64 total = function.constants.size();
    for (const script::LuaFunction& child : function.children) {
        total += constantCount(child);
    }
    return total;
}

} // namespace

int runScript(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli script <file> [<name|chunk|index>] [--source] [--json]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return fail(data.error().message);
    }
    const std::string wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    const std::optional<u64> index = asIndex(wanted);
    const container::FileKind kind = container::detectFileKind(*data, data->size());

    // The chunks are spans into the map or the pack, so both outlive the loop.
    std::vector<ScriptTarget> targets;
    std::optional<map::Map> loadedMap;
    std::unique_ptr<container::Pack> pack;

    if (kind == container::FileKind::MapFile) {
        Result<map::Map> parsed = map::parseMap(*data, path);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        loadedMap = std::move(*parsed);
        if (wanted.empty()) {
            return fail("this map holds " + std::to_string(loadedMap->scripts.size()) +
                        " scripts; name one, or give its number");
        }
        for (u64 i = 0; i < loadedMap->scripts.size(); ++i) {
            const map::ScriptEntry& entry = loadedMap->scripts[static_cast<size_t>(i)];
            if (entry.bytecode.empty() || !(matches(entry.name, wanted) || (index && *index == i))) {
                continue;
            }
            ScriptTarget target;
            target.name = entry.name;
            target.source = entry.source;
            target.bytecode = ByteSpan(entry.bytecode.data(), entry.bytecode.size());
            targets.push_back(target);
        }
    } else if (kind == container::FileKind::ResourcePack) {
        Result<container::Pack> opened = container::Pack::open(path);
        if (!opened) {
            return fail(opened.error().message);
        }
        pack = std::make_unique<container::Pack>(std::move(*opened));
        for (const container::Entry& item : pack->topList().entries) {
            for (const container::AssetRecord& record : pack->recordsOf(item.id)) {
                if (matches(record.chunk, wanted) || matches(record.name, wanted)) {
                    addRecordChunks(pack->recordBytes(record), record.chunk, record.name, targets);
                }
            }
        }
        // a campaign record of the system pack carries no chunk of its own: it
        // is named by the field path that reaches it, or by its own name
        if (const std::optional<project::PackScriptRecord> at = project::findPackScriptRecord(*pack, wanted)) {
            const ByteSpan record =
                pack->bytes().subspan(static_cast<size_t>(at->span.offset), static_cast<size_t>(at->span.size()));
            for (const project::RecordChunk& held : project::recordChunks(record)) {
                ScriptTarget target;
                target.name = at->name.empty() ? at->path : at->name;
                target.source = held.stored;
                target.bytecode =
                    record.subspan(static_cast<size_t>(held.span.offset), static_cast<size_t>(held.span.size()));
                targets.push_back(target);
            }
        }
    } else {
        // A loose byte code file, or any other file: every chunk it holds.
        addRecordChunks(*data, file::toUtf8(path.filename()), {}, targets);
    }

    if (targets.empty() && index) {
        // Nothing carried that name: fall back to the chunks of the raw file.
        std::vector<ScriptTarget> all;
        addRecordChunks(*data, file::toUtf8(path.filename()), {}, all);
        if (*index < all.size()) {
            targets.push_back(all[static_cast<size_t>(*index)]);
        }
    }
    if (targets.empty()) {
        return fail(wanted.empty() ? "no Lua byte code in " + file::toUtf8(path) : "no such script: " + wanted);
    }

    // Numbered lines of a source text, under a title.
    auto printSource = [&](const std::string& title, std::string text) {
        while (!text.empty() && text.back() == '\n') {
            text.pop_back();
        }
        const std::vector<std::string> lines = str::split(text, '\n');
        line("");
        line("{} ({} lines):", title, lines.size());
        for (size_t i = 0; i < lines.size(); ++i) {
            std::string number = std::to_string(i + 1);
            number.insert(0, number.size() < 5 ? 5 - number.size() : 0, ' ');
            line("{}  {}", number, lines[i]);
        }
    };

    const bool wantSource = args.has("source");
    json::Value scripts = json::Value::array();
    bool first = true;
    for (const ScriptTarget& target : targets) {
        Result<script::LuaChunk> chunk = script::parseChunk(target.bytecode);
        if (!chunk) {
            return fail(target.name + ": " + chunk.error().message);
        }
        const std::string listing = script::disassemble(*chunk);
        // The source rebuilt from the byte code: on a map it stands beside
        // the stored one, in a pack or the quest file it is the only one.
        Result<std::string> decompiled = script::decompile(*chunk);
        if (args.has("json")) {
            json::Value item = json::Value::object();
            item.set("name", target.name);
            item.set("title", target.title);
            item.set("bytecodeBytes", chunk->size);
            item.set("functions", chunk->main.functionCount());
            item.set("instructions", instructionCount(chunk->main));
            item.set("constants", constantCount(chunk->main));
            item.set("listing", listing);
            item.set("source", target.source);
            item.set("decompiled", decompiled ? *decompiled : std::string());
            if (!decompiled) {
                item.set("decompileError", decompiled.error().message);
            }
            scripts.push(std::move(item));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        line("file       : {}", file::toUtf8(path));
        line("script     : {}{}", target.name, target.title.empty() ? "" : "  (" + target.title + ")");
        line("byte code  : {} bytes, functions {}, instructions {}, constants {}", chunk->size,
             chunk->main.functionCount(), instructionCount(chunk->main), constantCount(chunk->main));
        if (wantSource) {
            if (decompiled) {
                printSource("decompiled source", *decompiled);
            } else {
                line("");
                line("decompiled : {}", decompiled.error().message);
            }
            if (!target.source.empty()) {
                printSource("stored source", target.source);
            }
            continue;
        }
        line("");
        print(listing);
        if (!target.source.empty()) {
            printSource("source", target.source);
        }
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("scripts", std::move(scripts));
        printJson(out);
    }
    return 0;
}

namespace {

void reportVideo(bool asJson, const std::filesystem::path& path, const video::VideoInfo& info)
{
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("codec", info.codec);
        out.set("width", info.width);
        out.set("height", info.height);
        out.set("fps", info.fps);
        out.set("frames", info.frameCount);
        out.set("duration", info.durationSeconds);
        out.set("audioTracks", info.audioTracks);
        if (info.audioTracks != 0) {
            out.set("audioCodec", info.audioCodec);
            out.set("sampleRate", info.audioSampleRate);
            out.set("channels", info.audioChannels);
        }
        printJson(out);
        return;
    }
    line("video      : {}", file::toUtf8(path));
    line("codec      : {}", info.codec);
    line("size       : {} x {}", info.width, info.height);
    line("fps        : {}", info.fps);
    line("frames     : {}", str::groupDigits(info.frameCount));
    line("duration   : {} s", info.durationSeconds);
    if (info.audioTracks == 0) {
        line("audio      : none");
        return;
    }
    line("audio      : {} track(s), {}", info.audioTracks, info.audioCodec);
    line("rate       : {} Hz", info.audioSampleRate);
    line("channels   : {}{}", info.audioChannels,
         info.audioChannels == 1   ? "  (mono)"
         : info.audioChannels == 2 ? "  (stereo)"
                                   : "");
}

/// Row of a table as one JSON object: where it stands and every language.
json::Value stringRowJson(const text::StringTable& table, const text::StringRow& row)
{
    json::Value item = json::Value::object();
    item.set("key", table.tag + "@" + row.scene + "@" + row.id);
    item.set("table", table.tag);
    item.set("source", table.source);
    item.set("scene", row.scene);
    item.set("textId", row.id);
    item.set("actor", row.actor);
    for (size_t i = 0; i < text::kLanguageCount; ++i) {
        const auto language = static_cast<text::Language>(i);
        item.set(std::string(text::languageName(language)), row.in(language));
    }
    return item;
}

/// The language of --lang, or nothing when the switch is absent; `bad` is set
/// when it names no language of the tables.
std::optional<text::Language> languageOption(const Args& args, bool& bad)
{
    if (!args.has("lang")) {
        return std::nullopt;
    }
    const std::optional<text::Language> language = text::languageFromName(args.get("lang"));
    bad = !language.has_value();
    return language;
}

bool matchesSearch(const std::string& needle, std::string_view text)
{
    return needle.empty() || str::toLower(text).find(needle) != std::string::npos;
}

/// The table a row was handed out of, for the source line of --key.
const text::StringTable* tableOf(const text::LocalizationIndex& index, const text::StringRow* row)
{
    for (const text::StringTable& table : index.tables()) {
        if (!table.lines.empty() && row >= table.lines.data() && row < table.lines.data() + table.lines.size()) {
            return &table;
        }
    }
    return nullptr;
}

} // namespace

int runVideo(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli video <file.bik> [--json] | thcli video <file.bik> --frame N <out.tga>");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const bool asJson = args.has("json");

    Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(path);
    if (!decoder) {
        return fail(decoder.error().message);
    }
    const video::VideoInfo& info = (*decoder)->info();
    reportVideo(asJson, path, info);

    if (!args.has("frame")) {
        return 0;
    }
    if (args.positional.size() < 2) {
        return fail("usage: thcli video <file.bik> --frame N <out.tga>");
    }
    const long long wanted = args.getInt("frame", 0);
    if (wanted < 0) {
        return fail("frame numbers start at zero");
    }

    // Bink has no keyframe index worth seeking with, so the wanted frame is
    // reached the way the player will reach it: by decoding up to it.
    video::VideoFrame frame;
    u64 decoded = 0;
    for (;;) {
        Result<bool> more = (*decoder)->next(frame);
        if (!more) {
            return fail(more.error().message);
        }
        if (!*more) {
            return fail("the file ends after " + std::to_string(decoded) + " frames, no frame " +
                        std::to_string(wanted));
        }
        ++decoded;
        if (frame.index == static_cast<u32>(wanted)) {
            break;
        }
    }

    const std::filesystem::path out = file::fromUtf8(args.positional[1]);
    if (const Status status = writeTga(out, info.width, info.height, frame.rgba); !status) {
        return fail(status.error().message);
    }
    if (!asJson) {
        line("wrote      : frame {} at {} s  ->  {}", frame.index, frame.timeSeconds, file::toUtf8(out));
    }
    return 0;
}

int runText(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli text <game root|pack|file.8ld> [--table <tag>] [--key <key>] [--search <text>]"
                    " [--lang <language>] [--json]");
    }
    bool badLanguage = false;
    const std::optional<text::Language> wanted = languageOption(args, badLanguage);
    if (badLanguage) {
        return fail("unknown language: " + args.get("lang") + " (ENGLISH, FRENCH, GERMAN, SPANISH, ITALIAN)");
    }
    const std::filesystem::path root = file::fromUtf8(args.positional[0]);
    std::error_code error;
    Result<text::LocalizationIndex> index = Error("no tables");
    if (std::filesystem::is_regular_file(root, error)) {
        // the tables of one file, a pack or a .8ld, an edited copy among them;
        // its name tells System.psp and the cipher of a .8ld
        Result<Bytes> data = file::readAll(root);
        if (!data) {
            return fail(data.error().message);
        }
        Result<std::vector<text::StringTable>> tables = text::readStringTables(*data, root.filename(), root);
        if (!tables) {
            return fail(tables.error().message);
        }
        index = text::LocalizationIndex::fromTables(std::move(*tables), wanted.value_or(text::Language::English));
    } else {
        index = text::LocalizationIndex::build(root, wanted);
    }
    if (!index) {
        return fail(index.error().message);
    }
    const text::Language language = index->language();
    const std::string search = str::toLower(args.get("search"));
    const bool asJson = args.has("json");

    if (args.has("key")) {
        const std::string key = args.get("key");
        const text::StringRow* row = index->find(key);
        const text::StringTable* owner = row ? tableOf(*index, row) : nullptr;
        if (!row || !owner) {
            return fail("no table carries the key " + key);
        }
        if (asJson) {
            printJson(stringRowJson(*owner, *row));
            return 0;
        }
        line("key        : {}", key);
        line("table      : {}  ({})", owner->tag, owner->source);
        line("row        : scene {}, text id {}{}", row->scene, row->id,
             row->actor.empty() ? std::string() : ", actor " + row->actor);
        for (size_t i = 0; i < text::kLanguageCount; ++i) {
            const auto other = static_cast<text::Language>(i);
            line("{}: {}", pad(std::string(text::languageName(other)), 11), row->in(other));
        }
        return 0;
    }

    if (args.has("table")) {
        const std::vector<const text::StringTable*> tables = index->tablesOf(args.get("table"));
        if (tables.empty()) {
            return fail("no table carries the tag " + args.get("table"));
        }
        json::Value rows = json::Value::array();
        for (const text::StringTable* table : tables) {
            if (!asJson) {
                line("{} - {}, {} rows on the sheet, {} with a key", table->tag, table->source,
                     table->sheet.rows.size(), table->lines.size());
            }
            for (const text::StringRow& row : table->lines) {
                if (!matchesSearch(search, row.in(language))) {
                    continue;
                }
                if (asJson) {
                    rows.push(stringRowJson(*table, row));
                } else {
                    line("  {} {} {}", pad(row.scene, 24), pad(row.id, 14), row.in(language));
                }
            }
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("language", text::languageName(language));
            out.set("rows", std::move(rows));
            printJson(out);
        }
        return 0;
    }

    if (!search.empty()) {
        json::Value rows = json::Value::array();
        size_t found = 0;
        for (const text::StringTable& table : index->tables()) {
            for (const text::StringRow& row : table.lines) {
                if (!matchesSearch(search, row.in(language))) {
                    continue;
                }
                ++found;
                if (asJson) {
                    rows.push(stringRowJson(table, row));
                } else {
                    line("{} {}", pad(table.tag + "@" + row.scene + "@" + row.id, 44), row.in(language));
                }
            }
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("language", text::languageName(language));
            out.set("rows", std::move(rows));
            printJson(out);
        } else {
            line("{} rows carry \"{}\" in {}", found, args.get("search"), text::languageName(language));
        }
        return 0;
    }

    size_t packTables = 0;
    size_t lines = 0;
    size_t empty = 0;
    json::Value tables = json::Value::array();
    for (const text::StringTable& table : index->tables()) {
        packTables += table.item != 0 ? 1 : 0;
        lines += table.lines.size();
        empty += table.lines.empty() ? 1 : 0;
        if (asJson) {
            json::Value item = json::Value::object();
            item.set("tag", table.tag);
            item.set("source", table.source);
            item.set("sheet", table.sheet.name);
            item.set("rows", table.sheet.rows.size());
            item.set("lines", table.lines.size());
            tables.push(std::move(item));
        }
    }
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("root", file::toUtf8(root));
        out.set("language", text::languageName(language));
        out.set("tables", std::move(tables));
        out.set("lines", lines);
        printJson(out);
        return 0;
    }
    line("installation : {}", file::toUtf8(root));
    line("language     : {}", text::languageName(language));
    line("tables       : {} ({} in the packs, {} encrypted), {} rows with a key", index->tables().size(), packTables,
         index->tables().size() - packTables, str::groupDigits(lines));
    for (const text::StringTable& table : index->tables()) {
        if (table.lines.empty()) {
            continue;
        }
        line("  {} {} {}", pad(table.tag, 26), pad(std::to_string(table.lines.size()), 6), table.source);
    }
    line("  and {} tables without a key (the empty templates of the packs and the credits)", empty);
    return 0;
}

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
            json::Value entry = json::Value::object();
            entry.set("id", item.id);
            entry.set("name", item.name);
            entry.set("description", index->text(item.descriptionKey));
            entry.set("done", index->text(item.doneKey));
            entry.set("doneEvil", index->text(item.doneEvilKey));
            entry.set("descriptionKey", item.descriptionKey);
            entry.set("doneKey", item.doneKey);
            entry.set("doneEvilKey", item.doneEvilKey);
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
            entry.set("fields", std::move(fields));
            items.push(std::move(entry));
            continue;
        }
        line("{} {} {}", pad(std::to_string(item.id), 4), pad(item.name, 24), index->text(item.descriptionKey));
        if (!item.doneKey.empty()) {
            line("     done      : {}", index->text(item.doneKey));
        }
        if (!item.doneEvilKey.empty()) {
            line("     done evil : {}", index->text(item.doneEvilKey));
        }
        // the properties that carry a value; a field left at a single zero
        // byte is a property the record does not set
        std::string others;
        for (const quest::Field& field : item.fields) {
            const bool addressed = field.id == 1 || field.id == 2 || field.id == 43 || field.id == 44 || field.id == 52;
            if (addressed || (field.kind == quest::ValueKind::Byte && field.number == 0)) {
                continue;
            }
            const std::string name = field.name.empty() ? "field " + std::to_string(field.id) : field.name;
            const std::string value = field.kind == quest::ValueKind::Script
                                          ? std::to_string(field.number) + " bytes of byte code"
                                          : std::to_string(field.number);
            others += (others.empty() ? "" : ", ") + name + " " + value;
        }
        if (!others.empty()) {
            line("     {}", others);
        }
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

namespace {

/// The installation a map file sits in: the first folder above it that holds
/// Resources/ and Maps/. Empty when there is none, and the lines of the
/// timeline then stay keys.
std::filesystem::path installationOf(const std::filesystem::path& mapFile)
{
    for (std::filesystem::path dir = mapFile.parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (ContentRoot(dir).valid()) {
            return dir;
        }
        if (!dir.has_relative_path()) {
            break;
        }
    }
    return {};
}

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

} // namespace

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
        json::Value bodies = json::Value::array();
        size_t tracks = 0;
        size_t events = 0;
        if (!asJson) {
            line("map        : {}  ({})", m.displayName.empty() ? file::toUtf8(path.stem()) : m.displayName, m.mapId);
            line("  {} {} {} {} {} {}", pad("name", 24), pad("tracks", 7), pad("events", 7), pad("length", 10),
                 pad("hooks", 6), "centre");
        }
        for (const map::CutsceneBody& body : m.cutsceneBodies) {
            const exporter::CutsceneBodyView view = exporter::viewCutsceneBody(context, body);
            tracks += view.tracks;
            events += view.events;
            if (asJson) {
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
                bodies.push(std::move(item));
                continue;
            }
            line("  {} {} {} {} {} {}", pad(body.name, 24), pad(std::to_string(view.tracks), 7),
                 pad(std::to_string(view.events), 7),
                 pad(str::format("{} s", exporter::cutsceneSeconds(view.length)), 10),
                 pad(std::to_string(view.hooks), 6), view.centre.empty() ? "-" : view.centre);
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("file", file::toUtf8(path));
            out.set("displayName", m.displayName);
            out.set("mapId", m.mapId);
            out.set("cameras", m.cameras.size());
            out.set("bodies", std::move(bodies));
            printJson(out);
            return 0;
        }
        line("cutscenes  : {} bodies, {} tracks, {} events; {} cameras of item 102", m.cutsceneBodies.size(), tracks,
             events, m.cameras.size());
        return 0;
    }

    const map::CutsceneBody* body = exporter::findCutsceneBody(m, wantedBody);
    if (!body) {
        return fail("no cutscene body of this map is named " + wantedBody);
    }

    // the string tables are three gigabytes of packs away, so they are read
    // only for a body that names a line or a face
    std::unique_ptr<text::LocalizationIndex> strings;
    std::string textNote;
    if (bodyNeedsText(*body)) {
        if (context.gameRoot.empty()) {
            textNote = "no installation found above the map, the keys stay as they are (--root <game root>)";
        } else {
            Result<text::LocalizationIndex> index = text::LocalizationIndex::build(context.gameRoot, wanted);
            if (!index) {
                textNote = index.error().message;
            } else {
                strings = std::make_unique<text::LocalizationIndex>(std::move(*index));
                context.strings = strings.get();
                context.language = strings->language();
            }
        }
    }

    const exporter::CutsceneBodyView head = exporter::viewCutsceneBody(context, *body);
    if (asJson) {
        json::Value tracks = json::Value::array();
        for (const map::CutsceneTrack& track : body->tracks) {
            json::Value item = json::Value::object();
            item.set("title", track.title);
            item.set("description", track.description);
            item.set("length", static_cast<double>(exporter::cutsceneTrackLength(track)));
            json::Value hooks = json::Value::array();
            for (const map::ScriptHook& hook : track.hooks) {
                hooks.push(hookText(m, hook));
            }
            item.set("hooks", std::move(hooks));
            json::Value events = json::Value::array();
            for (const map::CutsceneEvent& event : track.events) {
                events.push(cutsceneEventJson(exporter::viewCutsceneEvent(context, event)));
            }
            item.set("events", std::move(events));
            tracks.push(std::move(item));
        }
        json::Value hooks = json::Value::array();
        for (const map::ScriptHook& hook : body->hooks) {
            hooks.push(hookText(m, hook));
        }
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("mapId", m.mapId);
        out.set("body", body->name);
        out.set("id", body->id);
        out.set("length", static_cast<double>(head.length));
        out.set("events", head.events);
        out.set("centre", head.centre);
        if (head.camera) {
            out.set("camera", head.camera->name);
        }
        if (!head.unresolved.empty()) {
            out.set("unresolved", head.unresolved);
        }
        out.set("language", strings ? std::string(text::languageName(context.language)) : std::string());
        if (!textNote.empty()) {
            out.set("textNote", textNote);
        }
        out.set("hooks", std::move(hooks));
        out.set("tracks", std::move(tracks));
        printJson(out);
        return 0;
    }

    line("map        : {}  ({})", m.displayName.empty() ? file::toUtf8(path.stem()) : m.displayName, m.mapId);
    line("body       : {} (id {})  {}, {} events, {} s", body->name, body->id,
         head.tracks == 1 ? std::string("1 track") : std::to_string(head.tracks) + " tracks", head.events,
         exporter::cutsceneSeconds(head.length));
    if (!body->hooks.empty()) {
        std::string hooks;
        for (const map::ScriptHook& hook : body->hooks) {
            hooks += (hooks.empty() ? "" : ", ") + hookText(m, hook);
        }
        line("hooks      : {}", hooks);
    }
    if (head.camera) {
        line("camera     : {}", head.camera->name);
    } else if (!head.unresolved.empty()) {
        line("camera     : {}", head.unresolved);
    }
    if (!head.centre.empty()) {
        line("centre     : {}", head.centre);
    }
    if (strings) {
        line("text       : {}", text::languageName(context.language));
    } else if (!textNote.empty()) {
        line("text       : {}", textNote);
    }

    for (size_t i = 0; i < body->tracks.size(); ++i) {
        const map::CutsceneTrack& track = body->tracks[i];
        line("");
        std::string title = track.title.empty() ? std::string() : " " + track.title;
        if (!track.description.empty()) {
            title += " - " + track.description;
        }
        line("track {}{}: {} events, {} s", i + 1, title, track.events.size(),
             exporter::cutsceneSeconds(exporter::cutsceneTrackLength(track)));
        for (const map::ScriptHook& hook : track.hooks) {
            line("    hook {}", hookText(m, hook));
        }
        line("  {}  {} {} {}", "    time", pad("class", 10), pad("label", 22), "what");
        for (const map::CutsceneEvent& event : track.events) {
            const exporter::CutsceneEventView view = exporter::viewCutsceneEvent(context, event);
            const bool whole =
                args.has("source") && event.recordClass == map::cutsceneEvent::kScript && !event.script.source.empty();
            const std::vector<std::string> source = str::split(event.script.source, '\n');
            // --source prints the chunk whole under the row, so the row says
            // how long it is instead of repeating its first line
            const std::string what =
                whole ? std::to_string(source.size()) + (source.size() == 1 ? " line of Lua" : " lines of Lua")
                      : view.detail;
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
    }
    return 0;
}

namespace {

/// The asset kind a name spells, for `--class mesh`.
std::optional<AssetKind> kindByName(const std::string& name)
{
    for (int i = 0; i <= static_cast<int>(AssetKind::Unknown); ++i) {
        const AssetKind kind = static_cast<AssetKind>(i);
        if (str::iequals(name, assetKindName(kind))) {
            return kind;
        }
    }
    return std::nullopt;
}

/// A whole file starts where its structure starts: a pack after its header, a
/// map at its main list. Same rule as `dump`, so both commands agree.
void startAtStructure(lab::Target& target)
{
    if (target.record || target.span.offset != 0) {
        return;
    }
    const container::FileKind kind = container::detectFileKind(target.data, target.data.size());
    if (kind == container::FileKind::ResourcePack) {
        target.span.offset = container::PackHeader::kSize;
    } else if (kind == container::FileKind::MapFile) {
        Result<u64> main = map::mainListOffset(target.data);
        if (main) {
            target.span.offset = *main;
        }
    }
    target.address.span = target.span;
}

/// `lab` addresses bytes either by a key under a game root (two arguments) or
/// by a plain file (one argument).
/// Column helpers for the shader listing; the format helper knows no widths.
std::string padRight(std::string text, size_t width)
{
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

std::string padLeft(std::string text, size_t width)
{
    if (text.size() < width) {
        text.insert(0, width - text.size(), ' ');
    }
    return text;
}

std::string hexWord(u32 value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%08x", value);
    return buffer;
}

/// The pack `thcli shader` reads: a pack file as given, or the system pack
/// under a game root, which is the one pack of the installation that holds
/// shader records.
std::filesystem::path shaderPackPath(const std::filesystem::path& given)
{
    std::error_code ec;
    if (std::filesystem::is_directory(given, ec)) {
        return given / "Resources" / "System.psp";
    }
    return given;
}

json::Value constantTypeJson(const shader::ConstantType& type)
{
    json::Value out = json::Value::object();
    out.set("class", shader::parameterClassName(type.parameterClass));
    out.set("type", shader::parameterTypeName(type.type));
    out.set("rows", static_cast<int>(type.rows));
    out.set("columns", static_cast<int>(type.columns));
    out.set("elements", static_cast<int>(type.elements));
    out.set("text", type.text());
    if (!type.members.empty()) {
        json::Value members = json::Value::array();
        for (const shader::StructMember& member : type.members) {
            json::Value entry = json::Value::object();
            entry.set("name", member.name);
            entry.set("type", constantTypeJson(member.type));
            members.push(std::move(entry));
        }
        out.set("members", std::move(members));
    }
    return out;
}

json::Value programJson(const shader::Program& program)
{
    json::Value out = json::Value::object();
    out.set("chunk", program.chunk);
    out.set("name", program.name);
    out.set("stage", shader::stageName(program.stage));
    out.set("profile", program.code.profile());
    out.set("sourcePath", program.sourcePath);
    out.set("secondSourcePath", program.secondSourcePath);
    out.set("byteCodeBytes", static_cast<unsigned long long>(program.byteCode.size()));
    out.set("instructionCount", program.code.instructions);
    out.set("textureLoads", program.code.textureLoads);
    json::Value inputs = json::Value::array();
    for (const shader::InputDeclaration& input : program.code.inputs) {
        json::Value entry = json::Value::object();
        entry.set("register", "v" + std::to_string(input.registerIndex));
        entry.set("usage", shader::inputUsageName(input.usage));
        entry.set("usageIndex", static_cast<int>(input.usageIndex));
        inputs.push(std::move(entry));
    }
    out.set("inputs", std::move(inputs));
    json::Value samplers = json::Value::array();
    for (const shader::SamplerDeclaration& sampler : program.code.samplers) {
        json::Value entry = json::Value::object();
        entry.set("register", "s" + std::to_string(sampler.registerIndex));
        entry.set("kind", shader::samplerKindName(sampler.kind));
        samplers.push(std::move(entry));
    }
    out.set("samplers", std::move(samplers));
    if (program.code.constantTable) {
        const shader::ConstantTable& table = *program.code.constantTable;
        json::Value ctab = json::Value::object();
        ctab.set("target", table.target);
        ctab.set("creator", table.creator);
        ctab.set("flags", table.flags);
        json::Value constants = json::Value::array();
        for (const shader::Constant& constant : table.constants) {
            json::Value entry = json::Value::object();
            entry.set("name", constant.name);
            entry.set("registerSet", shader::registerSetName(constant.registerSet));
            entry.set("register", constant.registerName());
            entry.set("registerCount", static_cast<int>(constant.registerCount));
            entry.set("type", constantTypeJson(constant.type));
            if (!constant.defaultValue.empty()) {
                json::Value defaults = json::Value::array();
                for (const f32 value : constant.defaultValue) {
                    defaults.push(static_cast<double>(value));
                }
                entry.set("defaultValue", std::move(defaults));
            }
            constants.push(std::move(entry));
        }
        ctab.set("constants", std::move(constants));
        out.set("constantTable", std::move(ctab));
    }
    json::Value console = json::Value::object();
    console.set("bytes", static_cast<unsigned long long>(program.consoleBuild.size()));
    console.set("magic", hexWord(program.console.magic));
    console.set("firstPart", program.console.firstPart);
    console.set("secondPart", program.console.secondPart);
    console.set("consistent", program.console.consistent(program.stage, program.consoleBuild.size()));
    out.set("consoleBuild", std::move(console));
    return out;
}

/// One operand of a disassembled instruction: the text it is written as and
/// the register it names.
json::Value operandJson(const shader::Operand& operand)
{
    json::Value out = json::Value::object();
    out.set("text", operand.text());
    out.set("file", shader::registerTypeName(operand.type));
    out.set("index", static_cast<int>(operand.index));
    if (operand.destination) {
        std::string mask;
        for (int i = 0; i < 4; ++i) {
            if ((operand.writeMask & (1u << i)) != 0) {
                mask += "xyzw"[i];
            }
        }
        out.set("writeMask", mask);
    } else {
        std::string swizzle;
        for (const u8 component : operand.swizzle) {
            swizzle += "xyzw"[component & 3u];
        }
        out.set("swizzle", swizzle);
        if (operand.modifier != shader::SourceModifier::None) {
            out.set("modifier", shader::sourceModifierName(operand.modifier));
        }
    }
    if (operand.relative) {
        out.set("relative", true);
    }
    return out;
}

json::Value instructionJson(const shader::Instruction& instruction)
{
    json::Value out = json::Value::object();
    out.set("name", instruction.name);
    out.set("opcode", shader::opcodeName(instruction.opcode));
    out.set("text", instruction.text());
    json::Value operands = json::Value::array();
    for (const shader::Operand& operand : instruction.operands) {
        operands.push(operandJson(operand));
    }
    out.set("operands", std::move(operands));
    if (!instruction.constants.empty()) {
        json::Value values = json::Value::array();
        for (const f32 value : instruction.constants) {
            values.push(static_cast<double>(value));
        }
        out.set("constants", std::move(values));
    }
    if (instruction.input) {
        out.set("usage", shader::inputUsageName(instruction.input->usage));
        out.set("usageIndex", static_cast<int>(instruction.input->usageIndex));
    }
    if (instruction.sampler) {
        out.set("sampler", shader::samplerKindName(*instruction.sampler));
    }
    return out;
}

json::Value includeJson(const shader::Include& include)
{
    json::Value out = json::Value::object();
    out.set("chunk", include.chunk);
    out.set("name", include.name);
    out.set("text", include.text);
    json::Value declarations = json::Value::array();
    for (const shader::Declaration& declaration : shader::parseIncludeText(include.text)) {
        json::Value entry = json::Value::object();
        entry.set("kind", shader::declarationKindName(declaration.kind));
        entry.set("name", declaration.name);
        if (!declaration.type.empty()) {
            entry.set("type", declaration.type);
        }
        if (!declaration.value.empty()) {
            entry.set("value", declaration.value);
        }
        if (!declaration.members.empty()) {
            json::Value members = json::Value::array();
            for (const auto& [type, name] : declaration.members) {
                json::Value member = json::Value::object();
                member.set("type", type);
                member.set("name", name);
                members.push(std::move(member));
            }
            entry.set("members", std::move(members));
        }
        declarations.push(std::move(entry));
    }
    out.set("declarations", std::move(declarations));
    return out;
}

/// The listing of a program, or the reason there is none.
void printDisassembly(const shader::Program& program)
{
    const Result<shader::Disassembly> listing = shader::disassemble(ByteSpan(program.byteCode));
    if (!listing) {
        line("disassembly: {}", listing.error().message);
        return;
    }
    line("");
    for (const shader::Instruction& instruction : listing->instructions) {
        line("  {}", instruction.text());
    }
}

void printProgram(const shader::Program& program)
{
    line("shader     : {}  {}  ({} program, {})", program.chunk, program.name, shader::stageName(program.stage),
         program.code.profile());
    line("source     : {}{}", program.sourcePath,
         program.secondSourcePath == program.sourcePath ? "" : "  (field 67: " + program.secondSourcePath + ")");
    line("byte code  : {} bytes, {} instructions, {} texture loads", program.byteCode.size(), program.code.instructions,
         program.code.textureLoads);
    line("console    : {} bytes, magic {}, parts {} + {}{}", program.consoleBuild.size(),
         hexWord(program.console.magic), program.console.firstPart, program.console.secondPart,
         program.console.consistent(program.stage, program.consoleBuild.size()) ? "" : "  (header does not add up)");
    if (!program.code.inputs.empty()) {
        std::string inputs;
        for (const shader::InputDeclaration& input : program.code.inputs) {
            if (!inputs.empty()) {
                inputs += ", ";
            }
            inputs += "v" + std::to_string(input.registerIndex) + " " + shader::inputUsageName(input.usage);
            if (input.usageIndex != 0) {
                inputs += std::to_string(input.usageIndex);
            }
        }
        line("inputs     : {}", inputs);
    }
    if (!program.code.samplers.empty()) {
        std::string samplers;
        for (const shader::SamplerDeclaration& sampler : program.code.samplers) {
            if (!samplers.empty()) {
                samplers += ", ";
            }
            samplers += "s" + std::to_string(sampler.registerIndex) + " " + shader::samplerKindName(sampler.kind);
        }
        line("samplers   : {}", samplers);
    }
    if (!program.code.constantTable) {
        line("constants  : no constant table");
        return;
    }
    const shader::ConstantTable& table = *program.code.constantTable;
    line("constants  : {} ({}, flags {}, {})", table.constants.size(), table.target, hexWord(table.flags),
         table.creator);
    for (const shader::Constant& constant : table.constants) {
        std::string defaults;
        if (!constant.defaultValue.empty()) {
            defaults = "  default";
            for (const f32 value : constant.defaultValue) {
                defaults += " " + str::format("{}", value);
            }
        }
        line("  {} {} {} x{} {}{}", padRight(constant.name, 28),
             padRight(shader::registerSetName(constant.registerSet), 8), padRight(constant.registerName(), 5),
             padRight(std::to_string(constant.registerCount), 3), constant.type.text(), defaults);
    }
}

void printInclude(const shader::Include& include, bool withText)
{
    line("include    : {}  {}  ({} characters)", include.chunk, include.name, include.text.size());
    for (const shader::Declaration& declaration : shader::parseIncludeText(include.text)) {
        std::string members;
        for (const auto& [type, name] : declaration.members) {
            if (!members.empty()) {
                members += ", ";
            }
            members += type.empty() ? name : type + " " + name;
        }
        switch (declaration.kind) {
        case shader::Declaration::Kind::Struct: line("  struct   {} { {} }", declaration.name, members); break;
        case shader::Declaration::Kind::Function:
            line("  function {} {}({})", declaration.type, declaration.name, members);
            break;
        case shader::Declaration::Kind::Define: line("  define   {} = {}", declaration.name, declaration.value); break;
        }
    }
    if (withText) {
        line("");
        print(include.text);
        if (include.text.empty() || include.text.back() != '\n') {
            line("");
        }
    }
}

} // namespace

int runShader(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli shader <game root|System.psp> [<name|chunk>] [--source] [--disasm] [--json]");
    }
    const std::filesystem::path path = shaderPackPath(file::fromUtf8(args.positional[0]));
    Result<container::Pack> opened = container::Pack::open(path);
    if (!opened) {
        return fail(opened.error().message);
    }
    const shader::ShaderLoader loader(*opened);
    const std::string wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    const bool asJson = args.has("json");
    const bool withListing = args.has("disasm");

    if (wanted.empty()) {
        // the whole list: one line per record
        json::Value programs = json::Value::array();
        json::Value includes = json::Value::array();
        size_t vertex = 0;
        size_t pixel = 0;
        for (const container::AssetRecord* record : loader.programs()) {
            Result<shader::Program> program = loader.loadProgram(*record);
            if (!program) {
                return fail(program.error().message);
            }
            (program->stage == shader::Stage::Vertex ? vertex : pixel) += 1;
            if (asJson) {
                programs.push(programJson(*program));
                continue;
            }
            line(
                "{} {} {} {} bytes  {} instructions  {} constants  {} samplers  {}", padRight(program->chunk, 26),
                padRight(program->name, 24), padRight(program->code.profile(), 6),
                padLeft(std::to_string(program->byteCode.size()), 5),
                padLeft(std::to_string(program->code.instructions), 3),
                padLeft(std::to_string(program->code.constantTable ? program->code.constantTable->constants.size() : 0),
                        2),
                padLeft(std::to_string(program->code.samplers.size()), 2), program->sourcePath);
        }
        for (const container::AssetRecord* record : loader.includes()) {
            Result<shader::Include> include = loader.loadInclude(*record);
            if (!include) {
                return fail(include.error().message);
            }
            if (asJson) {
                includes.push(includeJson(*include));
                continue;
            }
            line("{} {} include {} characters  {} declarations", padRight(include->chunk, 26),
                 padRight(include->name, 24), padLeft(std::to_string(include->text.size()), 5),
                 shader::parseIncludeText(include->text).size());
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("file", file::toUtf8(path));
            out.set("programs", std::move(programs));
            out.set("includes", std::move(includes));
            printJson(out);
        } else {
            line("");
            line("{} vertex programs, {} pixel programs, {} include texts in {}", vertex, pixel,
                 loader.includes().size(), file::toUtf8(path));
        }
        return 0;
    }

    const std::vector<const container::AssetRecord*> found = loader.find(wanted);
    if (found.empty()) {
        return fail("no shader record is named " + wanted);
    }
    json::Value all = json::Value::array();
    bool first = true;
    for (const container::AssetRecord* record : found) {
        if (shader::recordClass::isInclude(record->record.flag)) {
            Result<shader::Include> include = loader.loadInclude(*record);
            if (!include) {
                return fail(include.error().message);
            }
            if (asJson) {
                all.push(includeJson(*include));
                continue;
            }
            if (!first) {
                line("");
            }
            first = false;
            line("file       : {}", file::toUtf8(path));
            printInclude(*include, args.has("source"));
            continue;
        }
        Result<shader::Program> program = loader.loadProgram(*record);
        if (!program) {
            return fail(program.error().message);
        }
        if (asJson) {
            json::Value entry = programJson(*program);
            if (withListing) {
                const Result<shader::Disassembly> listing = shader::disassemble(ByteSpan(program->byteCode));
                if (!listing) {
                    return fail(listing.error().message);
                }
                json::Value instructions = json::Value::array();
                for (const shader::Instruction& instruction : listing->instructions) {
                    instructions.push(instructionJson(instruction));
                }
                entry.set("instructions", std::move(instructions));
            }
            all.push(std::move(entry));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        line("file       : {}", file::toUtf8(path));
        printProgram(*program);
        if (withListing) {
            printDisassembly(*program);
        }
    }
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("shaders", std::move(all));
        printJson(out);
    }
    return 0;
}

namespace {

Result<lab::Target> labTarget(const Args& args, size_t first, bool windowed)
{
    if (args.positional.size() <= first) {
        return Error("a file, or a game root and a key, is expected");
    }
    Result<lab::Target> target = Error("unreachable");
    if (args.positional.size() > first + 1) {
        target = lab::openKey(file::fromUtf8(args.positional[first]), args.positional[first + 1]);
    } else {
        const std::optional<u64> offset = windowed && args.has("offset")
                                              ? std::optional<u64>(static_cast<u64>(args.getInt("offset", 0)))
                                              : std::nullopt;
        const std::optional<u64> end =
            windowed && args.has("end") ? std::optional<u64>(static_cast<u64>(args.getInt("end", 0))) : std::nullopt;
        target = lab::openFile(file::fromUtf8(args.positional[first]), offset, end);
    }
    if (target && !args.has("offset")) {
        startAtStructure(*target);
    }
    return target;
}

/// A record of a map file means something else than a record of a pack with
/// the same class bytes, so the schema is asked with the scope of the file.
lab::Scope scopeOf(const lab::Target& target)
{
    return container::detectFileKind(target.data, target.data.size()) == container::FileKind::MapFile
               ? lab::Scope::Map
               : lab::Scope::Pack;
}

const lab::ClassSchema* schemaOf(const lab::Target& target)
{
    if (target.record) {
        return lab::classSchema(target.record->flag, scopeOf(target));
    }
    // a whole file: the lists of a map or a pack, or the bare preset of a .env
    return lab::fileSchema(container::detectFileKind(target.data, target.data.size()),
                           file::extension(target.address.file));
}

/// `--class` takes the four bytes, the name of a class of the schema, or the
/// name of an asset kind; the last two stand for every class of the catalog
/// they cover.
Result<std::vector<std::array<u8, 4>>> classesOf(const project::Catalog& catalog, const std::string& text)
{
    if (const std::optional<std::array<u8, 4>> flag = lab::parseClassFlag(text)) {
        return std::vector<std::array<u8, 4>>{*flag};
    }
    if (const lab::ClassSchema* schema = lab::classSchema(text)) {
        std::vector<std::array<u8, 4>> classes;
        // a family stands for every class its bytes cover, the ones with a
        // table of their own included; an exact class stands for itself
        const bool family = schema->flag.fixedBytes() < 4;
        for (const project::AssetEntry& asset : catalog.assets()) {
            if (asset.chunk.empty() || !schema->flagged || !schema->flag.matches(asset.flag)) {
                continue;
            }
            if (!family && lab::classSchema(asset.flag, schema->scope) != schema) {
                continue;
            }
            if (std::find(classes.begin(), classes.end(), asset.flag) == classes.end()) {
                classes.push_back(asset.flag);
            }
        }
        if (classes.empty()) {
            return Error("no record of the catalog carries the class " + text);
        }
        std::sort(classes.begin(), classes.end());
        return classes;
    }
    if (const std::optional<AssetKind> kind = kindByName(text)) {
        std::vector<std::array<u8, 4>> classes = lab::classesOfKind(catalog, *kind);
        if (classes.empty()) {
            return Error("the catalog holds no record of the kind " + text);
        }
        return classes;
    }
    return Error("--class expects four bytes (53,0,65,0), a class of the schema (mesh, entity) or an asset kind");
}

/// Prints the percentage the sweeps take, on stderr so a pipe stays clean.
lab::Progress sweepProgress(size_t& lastPercent)
{
    return [&lastPercent](size_t done, size_t total, const std::string&) {
        const size_t percent = total ? done * 100 / total : 100;
        if (percent != lastPercent && percent % 10 == 0) {
            lastPercent = percent;
            std::fprintf(stderr, "\r%3zu%%", percent);
        }
    };
}

int labTree(const Args& args)
{
    Result<lab::Target> target = labTarget(args, 1, false);
    if (!target) {
        return fail(target.error().message);
    }
    container::TreeLimits limits;
    limits.maxDepth = static_cast<int>(args.getInt("depth", 6));
    limits.maxChildren = static_cast<size_t>(args.getInt("children", 48));
    line("{}", lab::describe(*target));
    const container::Node root = container::buildTree(target->bytes(), target->span, limits);
    print(lab::renderTree(root, schemaOf(*target), limits.maxDepth));
    return 0;
}

int labHex(const Args& args)
{
    const bool byKey = args.positional.size() > 2;
    Result<lab::Target> target = labTarget(args, 1, true);
    if (!target) {
        return fail(target.error().message);
    }
    lab::HexOptions options;
    options.width = static_cast<size_t>(args.getInt("width", 16));
    options.schema = schemaOf(*target);
    // a key addresses a record, so its window counts from the first byte of
    // the record; a plain file is already cut to the range that was asked for
    if (byKey && args.has("offset")) {
        options.from = static_cast<u64>(args.getInt("offset", 0));
    }
    if (byKey && args.has("end")) {
        const u64 end = static_cast<u64>(args.getInt("end", 0));
        options.count = end > options.from ? end - options.from : 0;
    }
    std::vector<lab::FieldBound> bounds;
    if (target->record) {
        bounds = lab::fieldBounds(target->bytes(), target->record->list, static_cast<int>(args.getInt("depth", 1)));
    }
    const lab::HexDump dump = lab::hexDump(target->bytes(), target->span, bounds, options);
    if (args.has("json")) {
        json::Value out = lab::targetJson(*target);
        out.set("hex", lab::hexJson(dump));
        printJson(out);
        return 0;
    }
    line("{}", lab::describe(*target));
    print(lab::renderHex(dump));
    return 0;
}

int labStats(const Args& args)
{
    if (args.positional.size() < 2 || args.get("class").empty()) {
        return fail("usage: thcli lab stats <game root> --class a,b,c,d|<kind> [--path a.b] [--field N] "
                    "[--cache dir] [--json]");
    }
    ContentRoot root{file::fromUtf8(args.positional[1])};
    Result<project::Catalog> catalog = buildCatalog(root, args.get("cache"));
    if (!catalog) {
        return fail(catalog.error().message);
    }

    Result<std::vector<std::array<u8, 4>>> classes = classesOf(*catalog, args.get("class"));
    if (!classes) {
        return fail(classes.error().message);
    }

    const std::optional<std::vector<u32>> path = lab::parseFieldPath(args.get("path"));
    if (!path) {
        return fail("--path expects field ids separated by dots or slashes, for instance 1/16");
    }
    const std::optional<u32> field =
        args.has("field") ? std::optional<u32>(static_cast<u32>(args.getInt("field", 0))) : std::nullopt;

    size_t lastPercent = 101;
    const lab::Progress progress = sweepProgress(lastPercent);

    json::Value all = json::Value::array();
    for (const std::array<u8, 4>& flag : *classes) {
        lab::StatsRequest request;
        request.flag = flag;
        request.path = *path;
        lastPercent = 101;
        Result<lab::ClassStats> stats = lab::fieldStats(*catalog, request, progress);
        std::fprintf(stderr, "\r     \r");
        if (!stats) {
            return fail(stats.error().message);
        }
        const lab::ClassSchema* schema = lab::classSchema(flag, lab::Scope::Pack);
        if (args.has("json")) {
            all.push(lab::statsJson(*stats, field, schema));
        } else {
            print(lab::renderStats(*stats, field, schema));
        }
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("gameRoot", file::toUtf8(root.path()));
        out.set("classes", std::move(all));
        printJson(out);
    }
    return 0;
}

/// The share a field has to reach before `unknown` reports it, in per cent.
double minShareOf(const Args& args)
{
    return args.has("min-share") ? static_cast<double>(args.getInt("min-share", 1)) / 100.0 : lab::kUnknownShare;
}

/// One file rather than the catalog: the records of a map are nested too deep
/// for an entry of the catalog to name them.
int labUnknownInFile(const Args& args)
{
    Result<lab::Target> target = labTarget(args, 1, false);
    if (!target) {
        return fail(target.error().message);
    }
    lab::FileStatsRequest request;
    request.start = target->span.offset;
    request.path = args.get("walk");
    const lab::ClassSchema* schema = nullptr;
    const std::string classText = args.get("class");
    if (!classText.empty()) {
        if (const std::optional<std::array<u8, 4>> flag = lab::parseClassFlag(classText)) {
            request.accept = lab::ClassFlag(*flag);
            schema = lab::classSchema(*flag, scopeOf(*target));
        } else if (const lab::ClassSchema* named = lab::classSchema(classText); named && named->flagged) {
            request.accept = named->flag;
            schema = named;
        } else {
            return fail("--class expects four bytes (53,0,65,0) or a class of the schema (entity, mapState)");
        }
    }
    Result<lab::ClassStats> stats = lab::fileStats(target->address.file, request);
    if (!stats) {
        return fail(stats.error().message);
    }
    if (args.has("json")) {
        printJson(lab::unknownJson(*stats, schema, minShareOf(args)));
    } else {
        line("{}", lab::describe(*target));
        print(lab::renderUnknown(*stats, schema, minShareOf(args)));
    }
    return 0;
}

int labUnknown(const Args& args)
{
    if (args.positional.size() < 2) {
        return fail("usage: thcli lab unknown <game root> --class a,b,c,d|<class>|<kind> [--path a.b] "
                    "[--min-share N] [--cache dir] [--json], or thcli lab unknown <file> --walk <path>");
    }
    if (args.has("walk")) {
        return labUnknownInFile(args);
    }
    if (args.get("class").empty()) {
        return fail("thcli lab unknown needs --class, or --walk to look inside one file");
    }
    ContentRoot root{file::fromUtf8(args.positional[1])};
    Result<project::Catalog> catalog = buildCatalog(root, args.get("cache"));
    if (!catalog) {
        return fail(catalog.error().message);
    }
    Result<std::vector<std::array<u8, 4>>> classes = classesOf(*catalog, args.get("class"));
    if (!classes) {
        return fail(classes.error().message);
    }
    const std::optional<std::vector<u32>> path = lab::parseFieldPath(args.get("path"));
    if (!path) {
        return fail("--path expects field ids separated by dots or slashes, for instance 1/16");
    }
    const double minShare = minShareOf(args);

    size_t lastPercent = 101;
    const lab::Progress progress = sweepProgress(lastPercent);
    json::Value all = json::Value::array();
    for (const std::array<u8, 4>& flag : *classes) {
        lab::StatsRequest request;
        request.flag = flag;
        request.path = *path;
        lastPercent = 101;
        Result<lab::ClassStats> stats = lab::fieldStats(*catalog, request, progress);
        std::fprintf(stderr, "\r     \r");
        if (!stats) {
            return fail(stats.error().message);
        }
        const lab::ClassSchema* schema = lab::classSchema(flag, lab::Scope::Pack);
        if (args.has("json")) {
            all.push(lab::unknownJson(*stats, schema, minShare));
        } else {
            print(lab::renderUnknown(*stats, schema, minShare));
        }
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("gameRoot", file::toUtf8(root.path()));
        out.set("classes", std::move(all));
        printJson(out);
    }
    return 0;
}

int labDiff(const Args& args)
{
    if (args.positional.size() < 4) {
        return fail("usage: thcli lab diff <game root> <key A> <key B> [--json]");
    }
    const std::filesystem::path root = file::fromUtf8(args.positional[1]);
    Result<lab::Target> a = lab::openKey(root, args.positional[2]);
    if (!a) {
        return fail(a.error().message);
    }
    Result<lab::Target> b = lab::openKey(root, args.positional[3]);
    if (!b) {
        return fail(b.error().message);
    }
    Result<lab::RecordDiff> diff = lab::recordDiff(lab::RecordView{a->bytes(), a->span, a->label()},
                                                   lab::RecordView{b->bytes(), b->span, b->label()});
    if (!diff) {
        return fail(diff.error().message);
    }
    if (args.has("json")) {
        printJson(lab::diffJson(*diff));
    } else {
        print(lab::renderDiff(*diff, schemaOf(*a)));
    }
    return 0;
}

int labFind(const Args& args)
{
    Result<lab::Target> target = labTarget(args, 1, true);
    if (!target) {
        return fail(target.error().message);
    }
    lab::FindQuery query;
    query.alignedOnly = args.has("aligned");
    query.fieldsOnly = args.has("fields");
    query.caseSensitive = !args.has("ignore-case");
    query.maxHits = static_cast<size_t>(args.getInt("limit", 200));
    if (args.has("f32")) {
        query.mode = lab::FindQuery::Mode::F32Range;
        if (!lab::parseFloatRange(args.get("f32"), query.low, query.high)) {
            return fail("--f32 expects a value or a range, for instance 16 or 0.0001:1000");
        }
    } else if (args.has("i32")) {
        query.mode = lab::FindQuery::Mode::I32Equal;
        query.value = static_cast<i32>(args.getInt("i32", 0));
    } else if (args.has("bytes")) {
        query.mode = lab::FindQuery::Mode::ByteString;
        if (!lab::parseHexBytes(args.get("bytes"), query.pattern)) {
            return fail("--bytes expects an even number of hex digits, for instance 4f4e");
        }
    } else if (args.has("text")) {
        query.mode = lab::FindQuery::Mode::Text;
        query.text = args.get("text");
    } else {
        return fail("one of --f32 lo[:hi], --i32 N, --bytes 4f4e or --text <string> is expected");
    }

    Result<lab::FindResult> found = lab::findValues(target->bytes(), target->span, query);
    if (!found) {
        return fail(found.error().message);
    }
    if (args.has("json")) {
        json::Value out = lab::targetJson(*target);
        out.set("find", lab::findJson(*found, query));
        printJson(out);
        return 0;
    }
    line("{}", lab::describe(*target));
    print(lab::renderFind(*found, query));
    return 0;
}

/// Looks a schema class up by its name or by four flag bytes; the game root
/// and a catalog are not needed, the schema is fixed data.
const lab::ClassSchema* schemaClassOf(const std::string& text)
{
    if (const lab::ClassSchema* named = lab::classSchema(text)) {
        return named;
    }
    if (const std::optional<std::array<u8, 4>> flag = lab::parseClassFlag(text)) {
        return lab::classSchema(*flag);
    }
    return nullptr;
}

int labSchema(const Args& args)
{
    const std::string classText = args.get("class");
    if (classText.empty()) {
        if (args.has("markdown")) {
            return fail("--markdown needs --class: the markdown table is one class at a time");
        }
        if (args.has("json")) {
            printJson(lab::schemaListJson());
        } else {
            print(lab::renderSchemaList());
        }
        return 0;
    }
    const lab::ClassSchema* schema = schemaClassOf(classText);
    if (!schema) {
        return fail("--class expects a class of the schema (mesh, entity) or four bytes (53,0,65,0)");
    }
    if (args.has("markdown")) {
        print(lab::renderSchemaMarkdown(*schema));
    } else if (args.has("json")) {
        printJson(lab::schemaClassJson(*schema));
    } else {
        print(lab::renderSchemaClass(*schema));
    }
    return 0;
}

} // namespace

/// The pack `thcli effect` reads: a pack file as given, or the system pack
/// under a game root, which holds the 596 effects of the game itself.
std::filesystem::path effectPackPath(const std::filesystem::path& given)
{
    std::error_code ec;
    if (std::filesystem::is_directory(given, ec)) {
        return given / "Resources" / "System.psp";
    }
    return given;
}

std::string rgbText(const effect::Rgb& colour)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", colour.r, colour.g, colour.b);
    return buffer;
}

/// A four byte field printed the way it reads best: a float when its bits are
/// no small integer, the integer otherwise, both when either could be meant.
std::string numberText(const effect::Field& field)
{
    const bool smallInt = field.asInt > -100000 && field.asInt < 100000;
    const bool plausibleFloat = std::isfinite(field.asFloat) && std::fabs(field.asFloat) < 1e6f &&
                                (field.asFloat == 0.0f || std::fabs(field.asFloat) > 1e-5f);
    if (smallInt && field.asInt != 0 && !plausibleFloat) {
        return std::to_string(field.asInt);
    }
    if (!smallInt && plausibleFloat) {
        return str::format("{}", field.asFloat);
    }
    if (field.asInt == 0) {
        return "0";
    }
    return str::format("{} (i32 {})", field.asFloat, field.asInt);
}

/// A field printed by what the schema says it is where the schema says
/// something, by its size otherwise.
std::string fieldValueText(const std::array<u8, 4>& flag, const effect::Field& field)
{
    const lab::FieldEntry* entry = lab::fieldEntry(flag, std::to_string(field.id), lab::Scope::Pack);
    if (entry != nullptr && field.kind == effect::Field::Kind::Number) {
        switch (entry->type) {
        case lab::FieldType::Color: return rgbText(effect::unpackRgb(field.asInt));
        case lab::FieldType::Int32:
        case lab::FieldType::Id: return std::to_string(field.asInt);
        case lab::FieldType::Float32: return str::format("{}", field.asFloat);
        default: break;
        }
    }
    switch (field.kind) {
    case effect::Field::Kind::Number: return numberText(field);
    case effect::Field::Kind::Vec3: return str::format("({} {} {})", field.vec3.x, field.vec3.y, field.vec3.z);
    case effect::Field::Kind::Text: return "\"" + field.text + "\"";
    case effect::Field::Kind::Byte: return std::to_string(field.byte);
    case effect::Field::Kind::List: return str::format("list, {} bytes", field.size);
    case effect::Field::Kind::Raw: return str::format("{} bytes", field.size);
    }
    return {};
}

/// The schema name of a field of an emitter or an event, a question mark on
/// a hypothesis, empty for a field no note has named.
std::string effectFieldName(const std::array<u8, 4>& flag, u32 id)
{
    const lab::FieldEntry* entry = lab::fieldEntry(flag, std::to_string(id), lab::Scope::Pack);
    if (entry == nullptr) {
        return {};
    }
    std::string name(entry->name);
    if (entry->confidence == lab::Confidence::Hypothesis) {
        name += '?';
    }
    return name;
}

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
            events.push(std::move(item));
        }
        entry.set("events", std::move(events));
        emitters.push(std::move(entry));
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
    const std::string wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    const bool asJson = args.has("json");

    // the particle map lives in the system pack: the one opened, or the one
    // under the root given beside another pack
    std::optional<effect::ParticleMap> map;
    std::filesystem::path systemPack = path;
    if (!args.get("root").empty()) {
        systemPack = effectPackPath(file::fromUtf8(args.get("root")));
    }
    if (systemPack == path) {
        if (Result<effect::ParticleMap> table = effect::loadParticleMap(*opened)) {
            map = std::move(*table);
        }
    } else if (Result<container::Pack> system = container::Pack::open(systemPack)) {
        if (Result<effect::ParticleMap> table = effect::loadParticleMap(*system)) {
            map = std::move(*table);
        }
    }
    const effect::ParticleMap* cells = map ? &*map : nullptr;

    if (wanted.empty()) {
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
            if (asJson) {
                json::Value entry = json::Value::object();
                entry.set("chunk", parsed->chunk);
                entry.set("name", parsed->name);
                entry.set("globalId", parsed->globalId);
                entry.set("emitters", static_cast<unsigned long long>(parsed->emitters.size()));
                entry.set("events", static_cast<unsigned long long>(parsed->eventCount()));
                all.push(std::move(entry));
                continue;
            }
            line("{} {} {} {} types {} events", padRight(parsed->chunk, 18), padRight(parsed->name, 40),
                 padLeft(std::to_string(parsed->globalId), 10), padLeft(std::to_string(parsed->emitters.size()), 3),
                 padLeft(std::to_string(parsed->eventCount()), 3));
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("file", file::toUtf8(path));
            out.set("effects", std::move(all));
            if (cells) {
                out.set("particleMapCells", static_cast<unsigned long long>(cells->cells.size()));
            }
            printJson(out);
        } else {
            line("");
            line("{} effects, {} particle types, {} events in {}{}", loader.effects().size(), emitters, events,
                 file::toUtf8(path),
                 cells ? str::format("; particle map {} of {} cells", cells->magic, cells->cells.size())
                       : std::string());
        }
        return 0;
    }

    const std::vector<const container::AssetRecord*> found = loader.find(wanted);
    if (found.empty()) {
        return fail("no effect record is named " + wanted);
    }
    json::Value all = json::Value::array();
    bool first = true;
    for (const container::AssetRecord* record : found) {
        Result<effect::Effect> parsed = loader.load(*record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        if (asJson) {
            all.push(effectJson(*parsed, cells));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        line("file       : {}", file::toUtf8(path));
        printEffect(*parsed, cells);
    }
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("effects", std::move(all));
        printJson(out);
    }
    return 0;
}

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

int printTargetPriorities(const container::Pack& systemPack, bool asJson)
{
    Result<effect::TargetPriorities> priorities = effect::loadTargetPriorities(systemPack);
    if (!priorities) {
        return fail(priorities.error().message);
    }
    if (asJson) {
        json::Value out = exporter::targetPrioritiesJson(*priorities);
        out.set("file", file::toUtf8(systemPack.path()));
        printJson(out);
        return 0;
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

int printActionSlots(const container::Pack& systemPack, bool asJson)
{
    Result<effect::ActionSlots> slots = effect::loadActionSlots(systemPack);
    if (!slots) {
        return fail(slots.error().message);
    }
    const effect::ActionLoader actions(systemPack);
    const effect::EffectLoader effects(systemPack);
    const json::Value document = exporter::actionSlotsJson(*slots, &actions, &effects);
    if (asJson) {
        json::Value out = document;
        out.set("file", file::toUtf8(systemPack.path()));
        printJson(out);
        return 0;
    }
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
    const std::string wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    const bool asJson = args.has("json");
    const std::filesystem::path gameRoot = args.has("root") ? file::fromUtf8(args.get("root")) : installationOf(path);
    if (args.has("root") && !ContentRoot(gameRoot).valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + args.get("root"));
    }

    if (args.has("slots") || args.has("priorities")) {
        // both tables live in the system pack: the one opened, or the one of the installation
        std::optional<container::Pack> system;
        const container::Pack* systemPack = &*opened;
        if (!isSystemPack(path)) {
            if (gameRoot.empty()) {
                return fail("--slots and --priorities read System.psp: name it, or a game root, or pass --root");
            }
            Result<container::Pack> loaded = container::Pack::open(effectPackPath(gameRoot));
            if (!loaded) {
                return fail(loaded.error().message);
            }
            system = std::move(*loaded);
            systemPack = &*system;
        }
        if (args.has("priorities")) {
            if (const int code = printTargetPriorities(*systemPack, asJson); code != 0) {
                return code;
            }
            if (args.has("slots") && !asJson) {
                line("");
            }
        }
        if (args.has("slots")) {
            return printActionSlots(*systemPack, asJson);
        }
        return 0;
    }

    const effect::ActionLoader loader(*opened);
    if (wanted.empty()) {
        json::Value all = json::Value::array();
        size_t events = 0;
        if (!asJson) {
            line("{} {} {} {} {} {}", pad("chunk", 16), pad("name", 40), padLeft("global id", 10), padLeft("events", 6),
                 padLeft("max", 4), "next delay");
        }
        for (const container::AssetRecord& record : loader.actions()) {
            Result<effect::Action> parsed = loader.load(record);
            if (!parsed) {
                return fail(parsed.error().message);
            }
            events += parsed->events.size();
            if (asJson) {
                json::Value entry = json::Value::object();
                entry.set("chunk", parsed->chunk);
                entry.set("name", parsed->name);
                entry.set("globalId", static_cast<unsigned>(parsed->globalId));
                entry.set("events", static_cast<unsigned long long>(parsed->events.size()));
                if (parsed->maxSimultaneous) {
                    entry.set("maxSimultaneous", *parsed->maxSimultaneous);
                }
                if (parsed->nextDelay) {
                    entry.set("nextDelay", static_cast<double>(*parsed->nextDelay));
                }
                all.push(std::move(entry));
                continue;
            }
            std::string delay = "-";
            if (parsed->nextDelay) {
                delay = str::format("{}", *parsed->nextDelay);
                if (parsed->nextDelaySpread) {
                    delay += str::format(" +- {}", *parsed->nextDelaySpread);
                }
            }
            line("{} {} {} {} {} {}", pad(parsed->chunk, 16), pad(parsed->name, 40),
                 padLeft(std::to_string(parsed->globalId), 10), padLeft(std::to_string(parsed->events.size()), 6),
                 padLeft(parsed->maxSimultaneous ? std::to_string(*parsed->maxSimultaneous) : std::string("-"), 4),
                 delay);
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("file", file::toUtf8(path));
            out.set("actions", std::move(all));
            printJson(out);
        } else {
            line("");
            line("{} sound actions, {} events in {}", loader.actions().size(), events, file::toUtf8(path));
        }
        return 0;
    }

    const std::vector<const container::AssetRecord*> found = loader.find(wanted);
    if (found.empty()) {
        return fail("no sound action is named " + wanted);
    }
    std::vector<effect::Action> actions;
    for (const container::AssetRecord* record : found) {
        Result<effect::Action> parsed = loader.load(*record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        actions.push_back(std::move(*parsed));
    }

    // the sounds: the pack itself first; the chunk index of the installation
    // is built only when a sound lies elsewhere and a root is known
    exporter::ActionResolver resolver;
    resolver.pack = &*opened;
    resolver.gameRoot = gameRoot;
    bool elsewhere = false;
    for (const effect::Action& action : actions) {
        for (const effect::Event& event : action.events) {
            elsewhere = elsewhere || (!event.soundChunk.empty() && opened->findRecord(event.soundChunk) == nullptr);
        }
    }
    std::unique_ptr<project::Catalog> catalog;
    std::unique_ptr<project::ChunkIndex> index;
    if (elsewhere && !gameRoot.empty()) {
        Result<project::Catalog> built = project::Catalog::build(ContentRoot{gameRoot});
        if (built) {
            catalog = std::make_unique<project::Catalog>(std::move(*built));
            index = std::make_unique<project::ChunkIndex>(project::ChunkIndex::build(*catalog));
            resolver.chunks = index.get();
        }
    }

    json::Value all = json::Value::array();
    bool first = true;
    for (const effect::Action& action : actions) {
        if (asJson) {
            all.push(exporter::actionJson(action, resolver));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        line("file       : {}", file::toUtf8(path));
        printAction(action, resolver);
    }
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("actions", std::move(all));
        printJson(out);
    }
    return 0;
}

/// The pack `thcli layout` reads: a pack file as given, or the base interface
/// pack under a game root.
std::filesystem::path layoutPackPath(const std::filesystem::path& given)
{
    if (std::filesystem::is_directory(given)) {
        return given / "Resources" / "Interface.prp";
    }
    return given;
}

/// The references of a control in one column: what each one is and where it
/// leads, the text of a key when the string tables are at hand.
std::string referenceColumn(const ui::Control& control, const exporter::LayoutResolver& resolver)
{
    std::vector<std::string> parts;
    std::vector<std::string> seen;
    for (const ui::Field& field : control.fields) {
        if (field.kind != ui::Field::Kind::Reference) {
            continue;
        }
        const exporter::ResolvedReference resolved =
            exporter::resolveReference(control, field.id, field.reference, resolver);
        const ui::Reference& ref = field.reference;
        if (resolved.kind == ui::ReferenceKind::Text) {
            if (!resolved.isKey) {
                parts.push_back(str::format("text \"{}\"", ref.chunk));
            } else if (resolved.resolved) {
                parts.push_back(str::format("text \"{}\" ({})", resolved.text, ref.chunk));
            } else {
                parts.push_back(str::format("key {}", ref.chunk));
            }
            continue;
        }
        const std::string& shown = ref.hasName ? ref.name : ref.chunk;
        const std::string label = std::string(ui::referenceKindName(resolved.kind)) + " " + shown;
        if (std::find(seen.begin(), seen.end(), label) != seen.end()) {
            continue; // the same picture named once by name and once by chunk
        }
        seen.push_back(label);
        parts.push_back(resolved.resolved ? label : label + " (unresolved)");
    }
    std::string out;
    for (const std::string& part : parts) {
        if (!out.empty()) {
            out += "  ";
        }
        out += part;
    }
    return out;
}

void printControl(const ui::Control& control, size_t depth, const exporter::LayoutResolver& resolver)
{
    std::string place = str::format("{},{} {}x{}", control.left, control.top, control.width, control.height);
    std::string name = control.name;
    if (control.parentField == ui::controlField::kTabPages) {
        name += " (page)";
    } else if (control.parentField == ui::controlField::kScrollBar) {
        name += " (scroll bar)";
    }
    line("{}{} {} {}{}{}", std::string(depth * 2, ' '), pad(ui::controlKindName(control.kind), 11),
         pad(name, std::max<size_t>(1, 30 - std::min<size_t>(28, depth * 2))), pad(place, 20),
         control.visible ? "" : "hidden  ", referenceColumn(control, resolver));
    for (const ui::Control& child : control.children) {
        printControl(child, depth + 1, resolver);
    }
}

int runLayout(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli layout <pack|game root> [<window>] [--root <game root>] [--json]");
    }
    const std::filesystem::path given = file::fromUtf8(args.positional[0]);
    const std::filesystem::path path = layoutPackPath(given);
    Result<container::Pack> opened = container::Pack::open(path);
    if (!opened) {
        return fail(opened.error().message);
    }
    const ui::LayoutLoader loader(*opened);
    const std::string wanted = args.positional.size() >= 2 ? args.positional[1] : std::string();
    const bool asJson = args.has("json");
    const std::filesystem::path gameRoot = args.has("root") ? file::fromUtf8(args.get("root")) : installationOf(path);
    if (args.has("root") && !ContentRoot(gameRoot).valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + args.get("root"));
    }

    if (wanted.empty()) {
        json::Value all = json::Value::array();
        size_t controls = 0;
        if (!asJson) {
            line("{} {} {} {} {} {}", pad("chunk", 14), pad("window", 28), pad("global id", 10), pad("controls", 8),
                 pad("depth", 5), "roots");
        }
        for (const container::AssetRecord& record : loader.layouts()) {
            Result<ui::Layout> parsed = loader.load(record);
            if (!parsed) {
                return fail(parsed.error().message);
            }
            controls += parsed->controlCount();
            if (asJson) {
                json::Value entry = json::Value::object();
                entry.set("chunk", parsed->chunk);
                entry.set("name", parsed->name);
                entry.set("globalId", static_cast<unsigned>(parsed->globalId));
                entry.set("controls", static_cast<unsigned long long>(parsed->controlCount()));
                entry.set("depth", static_cast<unsigned long long>(parsed->depth()));
                entry.set("roots", static_cast<unsigned long long>(parsed->roots.size()));
                all.push(std::move(entry));
                continue;
            }
            line("{} {} {} {} {} {}", pad(parsed->chunk, 14), pad(parsed->name, 28),
                 pad(std::to_string(parsed->globalId), 10), pad(std::to_string(parsed->controlCount()), 8),
                 pad(std::to_string(parsed->depth()), 5), parsed->roots.size());
        }
        if (asJson) {
            json::Value out = json::Value::object();
            out.set("file", file::toUtf8(path));
            out.set("layouts", std::move(all));
            printJson(out);
        } else {
            line("");
            line("{} windows, {} controls in {}; design space {} x {}", loader.layouts().size(), controls,
                 file::toUtf8(path), ui::kDesignWidth, ui::kDesignHeight);
        }
        return 0;
    }

    const std::vector<const container::AssetRecord*> found = loader.find(wanted);
    if (found.empty()) {
        return fail("no window of " + file::toUtf8(path.filename()) + " is named " + wanted);
    }

    // the pictures of the pack, and of the base pack when this is the patch,
    // whose controls name records of the base by chunk
    ui::PictureIndex pictures(*opened);
    std::optional<container::Pack> base;
    if (str::iequals(file::toUtf8(path.filename()), "Interface Patch.prp")) {
        if (Result<container::Pack> basePack = container::Pack::open(path.parent_path() / "Interface.prp")) {
            base = std::move(*basePack);
            pictures.add(*base);
        }
    }
    exporter::LayoutResolver resolver;
    resolver.pictures = &pictures;
    resolver.gameRoot = gameRoot;

    std::vector<ui::Layout> layouts;
    bool needsText = false;
    for (const container::AssetRecord* record : found) {
        Result<ui::Layout> parsed = loader.load(*record);
        if (!parsed) {
            return fail(parsed.error().message);
        }
        ui::forEachControl(*parsed, [&needsText](const ui::Control& control, size_t) {
            const ui::Reference* text = control.text();
            if (text != nullptr && text->hasChunk && ui::isTextKey(text->chunk)) {
                needsText = true;
            }
        });
        layouts.push_back(std::move(*parsed));
    }

    // the string tables are read only for a window that keys into them
    std::unique_ptr<text::LocalizationIndex> strings;
    std::string textNote;
    if (needsText) {
        if (gameRoot.empty()) {
            textNote = "no installation found above the pack, the keys stay as they are (--root <game root>)";
        } else if (Result<text::LocalizationIndex> index = text::LocalizationIndex::build(gameRoot)) {
            strings = std::make_unique<text::LocalizationIndex>(std::move(*index));
            resolver.strings = strings.get();
        } else {
            textNote = index.error().message;
        }
    }

    json::Value all = json::Value::array();
    bool first = true;
    for (const ui::Layout& layout : layouts) {
        if (asJson) {
            all.push(exporter::layoutJson(layout, resolver));
            continue;
        }
        if (!first) {
            line("");
        }
        first = false;
        line("file       : {}", file::toUtf8(path));
        line("window     : {}  ({}, global id {})", layout.name, layout.chunk, layout.globalId);
        line("controls   : {} in {} levels, {} at the root; design space {} x {}", layout.controlCount(),
             layout.depth(), layout.roots.size(), ui::kDesignWidth, ui::kDesignHeight);
        if (!textNote.empty()) {
            line("text       : {}", textNote);
        }
        line("");
        for (const ui::Control& root : layout.roots) {
            printControl(root, 0, resolver);
        }
    }
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        if (!textNote.empty()) {
            out.set("textNote", textNote);
        }
        out.set("layouts", std::move(all));
        printJson(out);
    }
    return 0;
}

/// lab rewrite <file> --out <copy>: the file written back from what the
/// parser holds, so a copy can be compared with the original byte for byte.
int labRewrite(const Args& args)
{
    if (args.positional.size() < 2 || !args.has("out")) {
        return fail("usage: thcli lab rewrite <file> --out <copy>");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[1]);
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return fail(data.error().message);
    }
    const ByteSpan bytes(*data);
    const container::FileKind kind =
        container::detectFileKind(bytes.first(std::min<size_t>(bytes.size(), 512)), bytes.size());
    Result<Bytes> written = Error("no writer for this kind of file");
    Bytes original;
    switch (kind) {
    case container::FileKind::ResourcePack:
    case container::FileKind::PackedPack: {
        // a console pack opens as the pack inside it, and that image is what
        // is written and compared: there is no compressor
        Result<container::Pack> pack = container::Pack::fromMemory(*data, path);
        if (!pack) {
            return fail(pack.error().message);
        }
        original.assign(pack->bytes().begin(), pack->bytes().end());
        written = container::writePack(*pack);
        break;
    }
    case container::FileKind::MapFile: {
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        if (!layout) {
            return fail(layout.error().message);
        }
        original = *data;
        written = map::writeMapFile(*layout, bytes);
        break;
    }
    case container::FileKind::BareList: {
        std::optional<container::List> list = container::parseList(bytes, Span{0, bytes.size()});
        if (!list) {
            return fail("the file does not parse as a list");
        }
        original = *data;
        written = container::writeBareList(*list, bytes);
        break;
    }
    default: break;
    }
    if (!written) {
        return fail(written.error().message);
    }
    if (Status status = file::writeAll(out, *written); !status) {
        return fail(status.error().message);
    }
    const auto mismatch = std::mismatch(written->begin(), written->end(), original.begin(), original.end());
    line("{}: {} bytes read, {} bytes written to {}", container::fileKindName(kind), data->size(), written->size(),
         file::toUtf8(out));
    if (mismatch.first == written->end() && mismatch.second == original.end()) {
        line("identical to the {}", kind == container::FileKind::PackedPack ? "unpacked image" : "original");
        return 0;
    }
    line("differs from the {} at byte {}", kind == container::FileKind::PackedPack ? "unpacked image" : "original",
         static_cast<u64>(mismatch.first - written->begin()));
    return 1;
}

/// A value as the report prints it: one line, a long text cut at a character
/// boundary with its length beside it.
std::string valueLine(const std::string& value)
{
    constexpr size_t kShown = 96;
    std::string out;
    size_t cut = value.size();
    if (value.size() > kShown) {
        cut = kShown;
        while (cut > 0 && (static_cast<u8>(value[cut]) & 0xC0) == 0x80) {
            --cut;
        }
    }
    for (size_t i = 0; i < cut; ++i) {
        const char c = value[i];
        out.push_back(c == '\r' || c == '\n' || c == '\t' ? ' ' : c);
    }
    if (cut < value.size()) {
        out += str::format(" ... ({} bytes of text)", value.size());
    }
    return out;
}

/// What an edit of one field did: the two values, the size of the file, the
/// lists laid out again, the derived fields set and the ones left as stored.
void printFieldEdit(const lab::FieldEdit& edit)
{
    if (edit.inserted) {
        line("put in     : the record lacked the field; it went in at place {}{}", edit.insertIndex + 1,
             edit.insertAfter == 0 ? std::string(", first") : str::format(", behind field {}", edit.insertAfter));
    }
    if (edit.writtenAs != 0) {
        line("written as : field {}: a structure piece turns by its quarter turns about y, and this one carries no "
             "field 21",
             edit.writtenAs);
    }
    line("old value  : {}", valueLine(edit.oldValue));
    line("new value  : {}", valueLine(edit.newValue));
    line("file size  : {} -> {} bytes", str::groupDigits(edit.oldSize), str::groupDigits(edit.newSize));
    const size_t relaid = static_cast<size_t>(
        std::count_if(edit.lists.begin(), edit.lists.end(), [](const container::ListChange& c) { return c.relaid; }));
    const size_t reformed = static_cast<size_t>(std::count_if(
        edit.lists.begin(), edit.lists.end(), [](const container::ListChange& c) { return c.formChanged; }));
    line("lists      : {} from the top to the field, {} with offsets moved, {} with a new form", edit.lists.size(),
         relaid, reformed);
    for (const container::ListChange& change : edit.lists) {
        if (change.formChanged) {
            line("form       : list at byte {}: type {} -> {}, i32 pairs {} -> {}", change.headerOffset,
                 static_cast<int>(change.oldType), static_cast<int>(change.newType), change.oldWide, change.newWide);
        }
    }
    for (const std::string& recomputed : edit.recomputed) {
        line("recomputed : {}", recomputed);
    }
    for (const std::string& warning : edit.warnings) {
        line("warning    : {}", warning);
    }
}

/// What a text request did: the key and the language, the cell, the two
/// strings, the size of the file and the derived fields.
void printTextEdit(const lab::SessionEdit& edit)
{
    line("key        : {}", edit.subject.empty() ? edit.request.key : edit.subject);
    line("language   : {}", edit.request.language);
    for (const std::string& cell : edit.fields) {
        line("cell       : {}", cell);
    }
    line("old text   : {}", valueLine(edit.result.oldValue));
    line("new text   : {}", valueLine(edit.result.newValue));
    line("file size  : {} -> {} bytes", str::groupDigits(edit.result.oldSize), str::groupDigits(edit.result.newSize));
    for (const std::string& recomputed : edit.result.recomputed) {
        line("recomputed : {}", recomputed);
    }
    for (const std::string& warning : edit.result.warnings) {
        line("warning    : {}", warning);
    }
}

/// lab set <file> --text <key> --language <name> --value <text> --out
/// <copy>: one string of the table a pack or a Language/*.8ld file carries,
/// set through a session of one request; the copy is read back.
int labSetText(const Args& args)
{
    if (args.positional.size() < 2 || !args.has("out") || !args.has("language") || !args.has("value")) {
        return fail("usage: thcli lab set <pack|file.8ld> --text <TAG@SCENE ID@TEXT ID> --language "
                    "<english|french|german|spanish|italian> --value <text> --out <copy>");
    }
    const std::filesystem::path path = std::filesystem::absolute(file::fromUtf8(args.positional[1]));
    const std::filesystem::path gameRoot = installationOf(path);
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (!gameRoot.empty() && file::liesUnder(out, gameRoot)) {
        return fail("--out lies inside the game folder " + file::toUtf8(gameRoot) +
                    "; the tool never writes into the game, so the copy goes elsewhere and is carried in by hand");
    }
    if (file::samePath(out, path)) {
        return fail("--out names the file being edited; the edit writes a copy");
    }
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return fail(data.error().message);
    }
    // the path below the root names the file in the session; a copy elsewhere
    // goes by its file name, which still tells System.psp and a .8ld file
    const std::filesystem::path relative =
        !gameRoot.empty() && file::liesUnder(path, gameRoot) ? path.lexically_relative(gameRoot) : path.filename();
    Result<lab::EditSession> session = lab::EditSession::open(std::move(*data), relative);
    if (!session) {
        return fail(session.error().message);
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Text;
    request.key = args.get("text");
    request.language = args.get("language");
    request.value.text = args.get("value");
    Result<lab::SessionEdit> edit = session->apply(request);
    if (!edit) {
        return fail(edit.error().message);
    }
    if (Status status = file::writeAll(out, session->bytes()); !status) {
        return fail(status.error().message);
    }
    line("file       : {}", file::toUtf8(path));
    printTextEdit(*edit);
    line("written    : {}", file::toUtf8(out));
    // the copy read as the index reads a file, and the key looked up in it
    Result<Bytes> written = file::readAll(out);
    if (!written) {
        return fail(written.error().message);
    }
    Result<std::vector<text::StringTable>> tables = text::readStringTables(*written, relative, out);
    if (!tables) {
        return fail("the copy does not read back: " + tables.error().message);
    }
    const text::LocalizationIndex index = text::LocalizationIndex::fromTables(
        std::move(*tables), text::languageFromName(edit->request.language).value_or(text::Language::English));
    const text::StringRow* row = index.find(edit->subject);
    if (row == nullptr) {
        return fail("the copy does not read back: no table of it carries " + edit->subject);
    }
    line("read back  : {}", valueLine(row->in(index.language())));
    return 0;
}

/// lab set: one field of one record changed in a copy of the file, found
/// through the catalog, through the entities of a map, or by a field path
/// from the top list of the file; with --text one string of a string table.
int labSet(const Args& args)
{
    if (args.has("text")) {
        return labSetText(args);
    }
    const bool byWalk = args.has("walk");
    const bool byEntity = args.has("entity");
    if (args.positional.size() < (byWalk ? 2u : 3u) || !args.has("out") ||
        (!args.has("value") && !args.has("value-file")) || (!byWalk && !args.has("field"))) {
        return fail("usage: thcli lab set <root> <file>|<chunk> --field <path> --value <text> --out <copy>, "
                    "thcli lab set <root> <map.omp> --entity <id|name> --field <path> --value <text> --out <copy>, "
                    "or thcli lab set <file> --walk <path> --value <text> | --value-file <file> --out <copy>");
    }
    if (args.has("value") && args.has("value-file")) {
        return fail("--value and --value-file both name the value; give one of them");
    }
    lab::EditValue value;
    if (args.has("value-file")) {
        Result<Bytes> bytes = file::readAll(file::fromUtf8(args.get("value-file")));
        if (!bytes) {
            return fail(bytes.error().message);
        }
        value.text.assign(bytes->begin(), bytes->end());
        value.fromFile = true;
    } else {
        value.text = args.get("value");
    }

    std::filesystem::path path;
    std::filesystem::path gameRoot;
    Span record;
    lab::Scope scope = lab::Scope::Pack;
    std::string recordText;
    Bytes data;
    if (byWalk) {
        path = std::filesystem::absolute(file::fromUtf8(args.positional[1]));
        gameRoot = installationOf(path);
    } else {
        gameRoot = file::fromUtf8(args.positional[1]);
        const ContentRoot root{gameRoot};
        if (!root.valid()) {
            return fail("not a game installation (Resources/ and Maps/ expected): " + args.positional[1]);
        }
        if (byEntity) {
            const std::filesystem::path relative = file::fromUtf8(args.positional[2]);
            path = relative.is_absolute() ? relative : gameRoot / relative;
            Result<Bytes> bytes = file::readAll(path);
            if (!bytes) {
                return fail(bytes.error().message);
            }
            Result<map::Map> parsed = map::parseMap(*bytes, path);
            if (!parsed) {
                return fail(parsed.error().message);
            }
            const std::string wanted = args.get("entity");
            u32 wantedId = 0;
            const char* end = wanted.data() + wanted.size();
            const bool byId = !wanted.empty() && std::from_chars(wanted.data(), end, wantedId).ptr == end;
            std::vector<std::pair<const map::Entity*, const map::EntityGroup*>> matches;
            for (const map::EntityGroup& group : parsed->groups) {
                for (const map::Entity& entity : group.entities) {
                    if (byId ? entity.id == wantedId : str::iequals(entity.scriptName, wanted)) {
                        matches.emplace_back(&entity, &group);
                    }
                }
            }
            if (matches.empty()) {
                return fail("no entity of the map carries the id or the script name " + wanted);
            }
            if (matches.size() > 1) {
                std::string ids;
                for (const auto& match : matches) {
                    ids += " " + std::to_string(match.first->id);
                }
                return fail(str::format("{} entities carry the script name {}; name one by its id:{}", matches.size(),
                                        wanted, ids));
            }
            const map::Entity& entity = *matches.front().first;
            record = entity.span;
            scope = lab::Scope::Map;
            recordText = str::format("entity {} {} of group {}, template {}", entity.id,
                                     entity.scriptName.empty() ? std::string("(no script name)") : entity.scriptName,
                                     matches.front().second->name, entity.templateId);
            data = std::move(*bytes);
        } else {
            // the record is found the way `lab tree` finds one: the file under
            // the root, or a copy anywhere, then the chunk in the main list and
            // in the namespaces of the pack
            const std::string key = args.positional[2];
            if (key.find('|') == std::string::npos) {
                return fail("a record is addressed as <file>|<chunk>, the file relative to the game root or a copy "
                            "given by its full path");
            }
            Result<lab::Target> target = lab::openKey(gameRoot, key);
            if (!target) {
                return fail(target.error().message);
            }
            if (!target->record) {
                return fail("the bytes of " + target->label() + " are not a record");
            }
            path = target->address.file;
            record = target->span;
            recordText = str::format("{}  {}", target->address.chunk, target->address.name);
            // a console pack is opened as the pack inside it; the edit refuses
            // the file itself, which has no compressor to go back through
            Result<Bytes> head = file::readHead(path, 64);
            if (head && container::isPackedPack(*head)) {
                return fail("a console pack cannot be written back: there is no compressor for its packed form");
            }
            data = std::move(target->data);
        }
    }

    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (!gameRoot.empty() && file::liesUnder(out, gameRoot)) {
        return fail("--out lies inside the game folder " + file::toUtf8(gameRoot) +
                    "; the tool never writes into the game, so the copy goes elsewhere and is carried in by hand");
    }
    if (file::samePath(out, path)) {
        return fail("--out names the file being edited; the edit writes a copy");
    }
    if (data.empty()) {
        Result<Bytes> bytes = file::readAll(path);
        if (!bytes) {
            return fail(bytes.error().message);
        }
        data = std::move(*bytes);
    }
    Result<lab::EditableFile> editable = lab::openEditable(std::move(data), file::extension(path));
    if (!editable) {
        return fail(editable.error().message);
    }
    // the field of the schema, set where the record carries it and put in at
    // its place where it does not
    const lab::ClassSchema* schema = nullptr;
    const lab::FieldEntry* field = nullptr;
    std::string fieldPath;
    std::array<u8, 4> flag{};
    Result<lab::FieldEdit> edit = Error("no field");
    if (byWalk) {
        Result<lab::WalkField> walked = lab::placeOnWalk(*editable, args.get("walk"));
        if (!walked) {
            return fail(walked.error().message);
        }
        schema = walked->place.schema;
        field = walked->place.field;
        fieldPath = walked->path;
        edit = lab::setField(*editable, walked->place, value);
    } else {
        Result<lab::RecordPlace> found = lab::findRecord(*editable, record, scope);
        if (!found) {
            return fail(found.error().message);
        }
        Result<lab::FieldLookup> lookup = lab::lookupField(*editable, *found, args.get("field"));
        if (!lookup) {
            return fail(lookup.error().message);
        }
        schema = lookup->schema;
        field = lookup->field;
        fieldPath = lookup->path;
        flag = found->flag;
        edit = lookup->place ? lab::setField(*editable, *lookup->place, value)
                             : lab::insertField(*editable, *found, *lookup, value);
    }
    if (!edit) {
        return fail(edit.error().message);
    }
    if (Status status = file::writeAll(out, edit->file); !status) {
        return fail(status.error().message);
    }

    line("file       : {}", file::toUtf8(path));
    if (!recordText.empty()) {
        line("record     : {}  {} ({},{},{},{})", recordText, schema->name, static_cast<int>(flag[0]),
             static_cast<int>(flag[1]), static_cast<int>(flag[2]), static_cast<int>(flag[3]));
    }
    line("field      : {} {} ({})", fieldPath, field->name, lab::typeName(field->type));
    printFieldEdit(*edit);
    line("written    : {}", file::toUtf8(out));
    line("read back  : the copy opens again and the field reads the new value");
    return 0;
}

/// thcli lab get <file> --walk <path>: the field a walk path names and the
/// value it holds, found the way lab set finds it.
int labGet(const Args& args)
{
    if (args.positional.size() < 2 || !args.has("walk")) {
        return fail("usage: thcli lab get <file> --walk <path> [--json]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[1]);
    Result<Bytes> bytes = file::readAll(path);
    if (!bytes) {
        return fail(bytes.error().message);
    }
    Result<lab::EditableFile> editable = lab::openEditable(std::move(*bytes), file::extension(path));
    if (!editable) {
        return fail(editable.error().message);
    }
    Result<lab::WalkField> walked = lab::placeOnWalk(*editable, args.get("walk"));
    if (!walked) {
        return fail(walked.error().message);
    }
    const lab::FieldPlace& place = walked->place;
    Result<Bytes> stored = lab::fieldBytes(*editable, place);
    Result<std::string> value = stored ? lab::valueText(lab::codecOf(*place.schema, *place.field), *stored)
                                       : Result<std::string>(stored.error());
    if (!value) {
        return fail(value.error().message);
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("walk", walked->path);
        out.set("names", walked->names);
        out.set("subject", walked->subject);
        out.set("class", std::string(place.schema->name));
        out.set("field", walked->fieldName);
        out.set("type", std::string(lab::typeName(place.field->type)));
        out.set("confidence", std::string(lab::confidenceName(place.field->confidence)));
        out.set("value", *value);
        printJson(out);
        return 0;
    }
    line("file       : {}", file::toUtf8(path));
    line("walk       : {}  {}", walked->path, walked->names);
    line("subject    : {}", walked->subject.empty() ? file::toUtf8(path.filename()) : walked->subject);
    line("field      : {} of {} ({}, {})", walked->fieldName, place.schema->name, lab::typeName(place.field->type),
         lab::confidenceName(place.field->confidence));
    line("meaning    : {}", place.field->meaning);
    line("value      : {}", valueLine(*value));
    return 0;
}

/// What a copy or a removal did: the record that came or went, the id and
/// the chunk of a copy, the references a removal leaves, then the sizes and
/// the lists as for a field.
void printRecordEdit(const lab::SessionEdit& edit)
{
    const lab::EditRequest& request = edit.request;
    if (request.kind == lab::EditRequest::Kind::Add) {
        line("added      : {} (template {}) as entity {} in group {}", edit.subject, request.templateId, request.newId,
             request.locator.group);
        line("rule       : the fields of the {}", edit.className);
        for (const std::string& field : edit.fields) {
            line("field      : {}", field);
        }
    } else if (request.kind == lab::EditRequest::Kind::Copy) {
        line("copy of    : {}  {} of {}", request.locator.text(), edit.subject, edit.className);
        if (request.locator.kind == lab::EditLocator::Kind::Entity) {
            line("new id     : {}", request.newId);
            line("position   : {}", request.position.empty() ? "the one of the original" : request.position);
            line("script name: {}", request.keepName ? "kept" : "left out");
        } else {
            line("new chunk  : {}", request.newChunk);
            if (request.newId != 0) {
                line("global id  : {}", request.newId);
            }
        }
    } else {
        line("removed    : {}  {} of {}", request.locator.text(), edit.subject, edit.className);
        line("references : {}", edit.references.empty() ? "none in the file" : std::to_string(edit.references.size()));
        for (const std::string& reference : edit.references) {
            line("             {}", reference);
        }
    }
    line("file size  : {} -> {} bytes", str::groupDigits(edit.result.oldSize), str::groupDigits(edit.result.newSize));
    const size_t relaid = static_cast<size_t>(std::count_if(edit.result.lists.begin(), edit.result.lists.end(),
                                                            [](const container::ListChange& c) { return c.relaid; }));
    line("lists      : {} from the top to the record, {} laid out again", edit.result.lists.size(), relaid);
    for (const container::ListChange& change : edit.result.lists) {
        if (change.oldCount != change.newCount) {
            line("entries    : list at byte {}: {} -> {}{}", change.headerOffset, change.oldCount, change.newCount,
                 change.renumbered ? ", numbered again from the first" : "");
        }
    }
    for (const std::string& recomputed : edit.result.recomputed) {
        line("recomputed : {}", recomputed);
    }
    for (const std::string& warning : edit.result.warnings) {
        line("warning    : {}", warning);
    }
}

/// An edit of a session the way lab set reports one.
void printSessionEdit(size_t number, const lab::SessionEdit& edit)
{
    if (edit.isBatch()) {
        // one edit of the session, undone as one, its parts as each was applied
        line("{}: batch \"{}\" of {} requests, one edit", pad("edit " + std::to_string(number), 11), edit.batch,
             edit.parts.size());
        line("file size  : {} -> {} bytes", str::groupDigits(edit.result.oldSize),
             str::groupDigits(edit.result.newSize));
        for (size_t i = 0; i < edit.parts.size(); ++i) {
            // a string names its key in the label and has no place of its own
            const bool text = edit.parts[i].request.kind == lab::EditRequest::Kind::Text;
            line("{}: {}{}", pad(str::format("part {}.{}", number, i + 1), 11),
                 text ? std::string() : edit.parts[i].request.locator.text() + "  ", edit.parts[i].label());
            if (!edit.parts[i].result.oldValue.empty() || !edit.parts[i].result.newValue.empty()) {
                line("value      : {} -> {}", valueLine(edit.parts[i].result.oldValue),
                     valueLine(edit.parts[i].result.newValue));
            }
            for (const std::string& recomputed : edit.parts[i].result.recomputed) {
                line("recomputed : {}", recomputed);
            }
            for (const std::string& warning : edit.parts[i].result.warnings) {
                line("warning    : {}", warning);
            }
        }
        return;
    }
    if (edit.request.kind == lab::EditRequest::Kind::Text) {
        line("{}: {}", pad("edit " + std::to_string(number), 11), edit.label());
        printTextEdit(edit);
        return;
    }
    line("{}: {}  {}", pad("edit " + std::to_string(number), 11), edit.request.locator.text(), edit.subject);
    if (edit.request.kind != lab::EditRequest::Kind::Set) {
        printRecordEdit(edit);
        return;
    }
    if (edit.request.locator.kind != lab::EditLocator::Kind::Walk) {
        line("field      : {} {} of {}", edit.request.field, edit.fieldName, edit.className);
    } else {
        line("field      : {} {} of {}", edit.request.locator.path, edit.fieldName, edit.className);
    }
    printFieldEdit(edit.result);
}

/// Where lab copy and lab remove work: the file under the game root, the
/// entity (by id or script name) or the record (by chunk) in it.
struct LabPlace
{
    std::filesystem::path gameRoot;
    std::filesystem::path path;
    std::filesystem::path relative; // below the game root, or the file name of a copy elsewhere
    lab::EditLocator locator;
    std::string description;
};

/// `<root> <map.omp> --entity <id|name>` or `<root> <file>|<chunk>`, the way
/// lab set reads them; --out must not lie in the game or be the file itself.
Result<LabPlace> resolveLabPlace(const Args& args, std::string_view usage)
{
    if (args.positional.size() < 3 || !args.has("out")) {
        return Error(std::string(usage));
    }
    LabPlace place;
    place.gameRoot = std::filesystem::absolute(file::fromUtf8(args.positional[1]));
    if (!ContentRoot{place.gameRoot}.valid()) {
        return Error("not a game installation (Resources/ and Maps/ expected): " + args.positional[1]);
    }
    if (args.has("entity")) {
        const std::filesystem::path given = file::fromUtf8(args.positional[2]);
        place.path = given.is_absolute() ? given : place.gameRoot / given;
        Result<map::Map> parsed = map::loadMap(place.path);
        if (!parsed) {
            return parsed.error();
        }
        const std::string wanted = args.get("entity");
        u32 wantedId = 0;
        const char* end = wanted.data() + wanted.size();
        const bool byId = !wanted.empty() && std::from_chars(wanted.data(), end, wantedId).ptr == end;
        std::vector<const map::Entity*> matches;
        std::string groupName;
        for (const map::EntityGroup& group : parsed->groups) {
            for (const map::Entity& entity : group.entities) {
                if (byId ? entity.id == wantedId : str::iequals(entity.scriptName, wanted)) {
                    matches.push_back(&entity);
                    groupName = group.name;
                }
            }
        }
        if (matches.empty()) {
            return Error("no entity of the map carries the id or the script name " + wanted);
        }
        if (matches.size() > 1) {
            std::string ids;
            for (const map::Entity* match : matches) {
                ids += " " + std::to_string(match->id);
            }
            return Error(str::format("{} entities carry the script name {}; name one by its id:{}", matches.size(),
                                     wanted, ids));
        }
        const map::Entity& entity = *matches.front();
        place.locator = lab::EditLocator::ofEntity(entity.id);
        place.description = str::format("entity {} {} of group {}, template {}", entity.id,
                                        entity.scriptName.empty() ? std::string("(no script name)") : entity.scriptName,
                                        groupName, entity.templateId);
    } else {
        const std::string key = args.positional[2];
        if (key.find('|') == std::string::npos) {
            return Error("a record is addressed as <file>|<chunk>, the file relative to the game root or a copy "
                         "given by its full path; an entity by --entity <id|name>");
        }
        Result<lab::Target> target = lab::openKey(place.gameRoot, key);
        if (!target) {
            return target.error();
        }
        if (!target->record) {
            return Error("the bytes of " + target->label() + " are not a record");
        }
        place.path = target->address.file;
        place.locator = lab::EditLocator::record(target->address.chunk);
        place.description = str::format("{}  {}", target->address.chunk, target->address.name);
        Result<Bytes> head = file::readHead(place.path, 64);
        if (head && container::isPackedPack(*head)) {
            return Error("a console pack cannot be written back: there is no compressor for its packed form");
        }
    }
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (file::liesUnder(out, place.gameRoot)) {
        return Error("--out lies inside the game folder " + file::toUtf8(place.gameRoot) +
                     "; the tool never writes into the game, so the copy goes elsewhere and is carried in by hand");
    }
    if (file::samePath(out, place.path)) {
        return Error("--out names the file being edited; the edit writes a copy");
    }
    // the path below the root names the file in the session; a copy elsewhere
    // goes by its file name
    place.relative = file::liesUnder(place.path, place.gameRoot) ? place.path.lexically_relative(place.gameRoot)
                                                                 : place.path.filename();
    return place;
}

/// The template index of the installation, built (or read from the cache
/// under the temp folder, as thcli map keeps it) the first time it is asked.
std::shared_ptr<map::TemplateIndex> templateIndexOf(const std::filesystem::path& gameRoot, std::string& failure)
{
    static std::map<std::string, std::shared_ptr<map::TemplateIndex>> built;
    const std::string key = file::toUtf8(gameRoot);
    if (const auto found = built.find(key); found != built.end()) {
        return found->second;
    }
    std::vector<ContentFile> packs;
    for (const ContentFile& cf : ContentRoot{gameRoot}.scan()) {
        if (cf.kind == ContentKind::ResourcePack) {
            packs.push_back(cf);
        }
    }
    const std::filesystem::path cacheFile = std::filesystem::temp_directory_path() / "th_cli" / "templates.bin";
    Result<map::TemplateIndex> index = map::TemplateIndex::buildCached(packs, cacheFile);
    if (!index) {
        failure = index.error().message;
        return nullptr;
    }
    auto shared = std::make_shared<map::TemplateIndex>(std::move(*index));
    built[key] = shared;
    return shared;
}

/// How a session of this installation finds a template by its global id.
lab::TemplateLookup templateLookupOf(const std::filesystem::path& gameRoot)
{
    return [gameRoot](u32 id) -> std::optional<lab::TemplateFacts> {
        std::string failure;
        const std::shared_ptr<map::TemplateIndex> index = templateIndexOf(gameRoot, failure);
        if (!index) {
            return std::nullopt;
        }
        const map::ObjectTemplate* found = index->find(id);
        if (found == nullptr) {
            return std::nullopt;
        }
        lab::TemplateFacts facts;
        facts.id = found->id;
        facts.flag = found->flag;
        facts.name = found->name;
        return facts;
    };
}

/// The request applied in a session over the file and the result written to
/// --out, with the report of the edit.
int runRecordRequest(const LabPlace& place, const lab::EditRequest& request, const Args& args)
{
    Result<Bytes> data = file::readAll(place.path);
    if (!data) {
        return fail(data.error().message);
    }
    Result<lab::EditSession> session = lab::EditSession::open(std::move(*data), place.relative);
    if (!session) {
        return fail(session.error().message);
    }
    session->setTemplateLookup(templateLookupOf(place.gameRoot));
    Result<lab::SessionEdit> edit = session->apply(request);
    if (!edit) {
        return fail(edit.error().message);
    }
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (Status status = file::writeAll(out, session->bytes()); !status) {
        return fail(status.error().message);
    }
    line("file       : {}", file::toUtf8(place.path));
    line("record     : {}", place.description);
    printRecordEdit(*edit);
    line("written    : {}", file::toUtf8(out));
    line("read back  : the copy opens again and holds the records of the list");
    return 0;
}

/// lab copy: a copy of an entity of a map or of a record of a pack, written
/// into a copy of the file.
int labCopy(const Args& args)
{
    constexpr std::string_view kUsage =
        "usage: thcli lab copy <root> <map.omp> --entity <id|name> [--position <x,y,z>] [--id <id>] [--keep-name] "
        "--out <copy>, or thcli lab copy <root> <file>|<chunk> [--chunk <chunk>] [--id <global id>] --out <copy>";
    Result<LabPlace> place = resolveLabPlace(args, kUsage);
    if (!place) {
        return fail(place.error().message);
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Copy;
    request.locator = place->locator;
    request.position = args.get("position");
    request.newChunk = args.get("chunk");
    request.keepName = args.has("keep-name");
    if (args.has("id")) {
        const std::string text = args.get("id");
        u32 id = 0;
        const char* end = text.data() + text.size();
        const std::from_chars_result parsed = std::from_chars(text.data(), end, id);
        if (text.empty() || parsed.ec != std::errc() || parsed.ptr != end || id == 0) {
            return fail("--id takes a number above zero");
        }
        request.newId = id;
    }
    return runRecordRequest(*place, request, args);
}

/// lab add: a new entity from a template put into a group of a map, written
/// into a copy of the file.
int labAdd(const Args& args)
{
    constexpr std::string_view kUsage =
        "usage: thcli lab add <root> <map.omp> --template <global id|name> --position <x,y,z> [--group <name>] "
        "[--rotation <yaw,pitch,roll>] [--seed <0..255>] [--id <id>] --out <copy>";
    if (args.positional.size() < 3 || !args.has("out") || !args.has("template") || !args.has("position")) {
        return fail(std::string(kUsage));
    }
    LabPlace place;
    place.gameRoot = std::filesystem::absolute(file::fromUtf8(args.positional[1]));
    if (!ContentRoot{place.gameRoot}.valid()) {
        return fail("not a game installation (Resources/ and Maps/ expected): " + args.positional[1]);
    }
    const std::filesystem::path given = file::fromUtf8(args.positional[2]);
    place.path = given.is_absolute() ? given : place.gameRoot / given;
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (file::liesUnder(out, place.gameRoot)) {
        return fail("--out lies inside the game folder " + file::toUtf8(place.gameRoot) +
                    "; the tool never writes into the game, so the copy goes elsewhere and is carried in by hand");
    }
    if (file::samePath(out, place.path)) {
        return fail("--out names the file being edited; the edit writes a copy");
    }
    place.relative = file::liesUnder(place.path, place.gameRoot) ? place.path.lexically_relative(place.gameRoot)
                                                                 : place.path.filename();
    // the template by its global id, or by its name through the index
    std::string failure;
    const std::shared_ptr<map::TemplateIndex> index = templateIndexOf(place.gameRoot, failure);
    if (!index) {
        return fail(failure);
    }
    const std::string wanted = args.get("template");
    u32 templateId = 0;
    const char* end = wanted.data() + wanted.size();
    if (!wanted.empty() && std::from_chars(wanted.data(), end, templateId).ptr == end) {
        if (index->find(templateId) == nullptr) {
            return fail(str::format("no pack of the installation holds a template with the global id {}", templateId));
        }
    } else {
        std::vector<const map::ObjectTemplate*> matches;
        for (const auto& [id, tpl] : index->templates()) {
            if (str::iequals(tpl.name, wanted)) {
                matches.push_back(&tpl);
            }
        }
        if (matches.empty()) {
            return fail("no template of the installation is named " + wanted);
        }
        if (matches.size() > 1) {
            std::string ids;
            for (const map::ObjectTemplate* match : matches) {
                ids += str::format(" {} ({})", match->id, file::toUtf8(match->sourceFile.filename()));
            }
            return fail(
                str::format("{} templates are named {}; name one by its global id:{}", matches.size(), wanted, ids));
        }
        templateId = matches.front()->id;
    }
    const map::ObjectTemplate& tpl = *index->find(templateId);
    place.description =
        str::format("template {} {} ({},{},{},{}) of {}", tpl.id, tpl.name, static_cast<int>(tpl.flag[0]),
                    static_cast<int>(tpl.flag[1]), static_cast<int>(tpl.flag[2]), static_cast<int>(tpl.flag[3]),
                    file::toUtf8(tpl.sourceFile.filename()));
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Add;
    request.locator =
        lab::EditLocator::ofGroup(args.has("group") ? args.get("group") : std::string(map::kBaseGroupName));
    request.templateId = templateId;
    request.position = args.get("position");
    if (args.has("rotation")) {
        // yaw, pitch and roll in degrees, as the inspector shows them
        const std::vector<std::string> parts = str::split(args.get("rotation"), ',');
        std::array<f32, 3> angles{};
        bool valid = parts.size() == 3;
        for (size_t i = 0; valid && i < 3; ++i) {
            const std::string number = str::trim(parts[i]);
            const char* numberEnd = number.data() + number.size();
            valid = !number.empty() && std::from_chars(number.data(), numberEnd, angles[i]).ptr == numberEnd;
        }
        if (!valid) {
            return fail("--rotation takes yaw,pitch,roll in degrees");
        }
        request.rotation = lab::rotationText(lab::rotationFromAngles(angles[0], angles[1], angles[2]));
    }
    if (args.has("seed")) {
        const std::string text = args.get("seed");
        unsigned seed = 0;
        const char* seedEnd = text.data() + text.size();
        if (text.empty() || std::from_chars(text.data(), seedEnd, seed).ptr != seedEnd || seed > 255) {
            return fail("--seed takes a number from 0 to 255");
        }
        request.seed = static_cast<int>(seed);
    }
    if (args.has("id")) {
        const std::string text = args.get("id");
        u32 id = 0;
        const char* idEnd = text.data() + text.size();
        const std::from_chars_result parsed = std::from_chars(text.data(), idEnd, id);
        if (text.empty() || parsed.ec != std::errc() || parsed.ptr != idEnd || id == 0) {
            return fail("--id takes a number above zero");
        }
        request.newId = id;
    }
    return runRecordRequest(place, request, args);
}

/// lab remove: an entity of a map or a record of a pack taken out, written
/// into a copy of the file.
int labRemove(const Args& args)
{
    constexpr std::string_view kUsage = "usage: thcli lab remove <root> <map.omp> --entity <id|name> --out <copy>, or "
                                        "thcli lab remove <root> <file>|<chunk> --out <copy>";
    Result<LabPlace> place = resolveLabPlace(args, kUsage);
    if (!place) {
        return fail(place.error().message);
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Remove;
    request.locator = place->locator;
    return runRecordRequest(*place, request, args);
}

/// The game root of the mod commands: --game, which has to be an installation
/// that --out does not lie in.
Result<std::filesystem::path> modGameRoot(const Args& args)
{
    if (!args.has("game")) {
        return Error("--game <root> names the installation the edits are made to");
    }
    const std::filesystem::path root = std::filesystem::absolute(file::fromUtf8(args.get("game")));
    if (!ContentRoot{root}.valid()) {
        return Error("not a game installation (Resources/ and Maps/ expected): " + args.get("game"));
    }
    if (file::liesUnder(file::fromUtf8(args.get("out")), root)) {
        return Error("--out lies inside the game folder " + file::toUtf8(root) +
                     "; the tool never writes into the game, so the mod goes elsewhere and is carried in by hand");
    }
    return root;
}

int printSavedMod(const lab::EditSession& session, const lab::SavedMod& saved)
{
    line("file       : {}", file::toUtf8(session.relativePath()));
    line("file size  : {} -> {} bytes", str::groupDigits(session.original().size()),
         str::groupDigits(session.bytes().size()));
    line("written    : {}", file::toUtf8(saved.file));
    line("recipe     : {}", file::toUtf8(saved.recipe));
    return 0;
}

/// mod recipe <file> --game <root> --set "<locator> <field> <value>" ...
/// [--batch "<label>"] --out <folder>: the edits applied in one session (with
/// --batch all of them as one batch of that name), the file and its recipe
/// written into the mod folder in the layout of the game.
int modRecipe(const Args& args)
{
    const std::vector<std::string> sets = args.getAll("set");
    if (args.positional.size() < 2 || sets.empty() || !args.has("out")) {
        return fail("usage: thcli mod recipe <file> --game <root> --set \"<locator> <field> <value>\" ... "
                    "[--batch \"<label>\"] --out <folder>");
    }
    Result<std::filesystem::path> root = modGameRoot(args);
    if (!root) {
        return fail(root.error().message);
    }
    std::filesystem::path path = file::fromUtf8(args.positional[1]);
    path = path.is_absolute() ? path : *root / path;
    if (!file::liesUnder(path, *root)) {
        return fail(args.positional[1] + " lies outside the game folder; a recipe names a file of the installation");
    }
    // both resolved, so the spelling the file system keeps decides the case
    std::error_code error;
    const std::filesystem::path relative = std::filesystem::weakly_canonical(path, error)
                                               .lexically_relative(std::filesystem::weakly_canonical(*root, error));
    if (Result<std::filesystem::path> checked = lab::gameRelativePath(file::toUtf8(relative)); !checked || error) {
        return fail(args.positional[1] + " has no path relative to the game folder");
    }
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return fail(data.error().message);
    }
    Result<lab::EditSession> session = lab::EditSession::open(std::move(*data), relative);
    if (!session) {
        return fail(session.error().message);
    }
    session->setTemplateLookup(templateLookupOf(*root));
    if (args.has("batch")) {
        std::vector<lab::EditRequest> requests;
        for (size_t i = 0; i < sets.size(); ++i) {
            Result<lab::EditRequest> request = lab::parseEditRequest(sets[i]);
            if (!request) {
                return fail(str::format("--set {}: {}", i + 1, request.error().message));
            }
            requests.push_back(std::move(*request));
        }
        Result<lab::SessionEdit> edit = session->applyBatch(args.get("batch"), requests);
        if (!edit) {
            return fail(str::format("--batch \"{}\": {}", args.get("batch"), edit.error().message));
        }
        printSessionEdit(1, *edit);
    }
    for (size_t i = 0; i < sets.size() && !args.has("batch"); ++i) {
        Result<lab::EditRequest> request = lab::parseEditRequest(sets[i]);
        if (!request) {
            return fail(str::format("--set {}: {}", i + 1, request.error().message));
        }
        Result<lab::SessionEdit> edit = session->apply(*request);
        if (!edit) {
            return fail(str::format("--set {} ({}): {}", i + 1, request->locator.text(), edit.error().message));
        }
        printSessionEdit(i + 1, *edit);
    }
    Result<lab::SavedMod> saved = lab::saveAsMod(*session, file::fromUtf8(args.get("out")), *root);
    if (!saved) {
        return fail(saved.error().message);
    }
    return printSavedMod(*session, *saved);
}

/// mod apply <recipe.json> --game <root> --out <folder>: the edits of a
/// recipe replayed on the file of this installation and written into the mod
/// folder with the recipe beside it.
int modApply(const Args& args)
{
    if (args.positional.size() < 2 || !args.has("out")) {
        return fail("usage: thcli mod apply <recipe.json> --game <root> --out <folder>");
    }
    Result<std::filesystem::path> root = modGameRoot(args);
    if (!root) {
        return fail(root.error().message);
    }
    Result<lab::EditSession> session =
        lab::applyRecipeFile(file::fromUtf8(args.positional[1]), *root, templateLookupOf(*root));
    if (!session) {
        return fail(session.error().message);
    }
    for (size_t i = 0; i < session->edits().size(); ++i) {
        printSessionEdit(i + 1, session->edits()[i]);
    }
    Result<lab::SavedMod> saved = lab::saveAsMod(*session, file::fromUtf8(args.get("out")), *root);
    if (!saved) {
        return fail(saved.error().message);
    }
    return printSavedMod(*session, *saved);
}

int runLab(const Args& args)
{
    const std::string sub = args.positional.empty() ? std::string() : args.positional[0];
    if (sub == "tree") {
        return labTree(args);
    }
    if (sub == "rewrite") {
        return labRewrite(args);
    }
    if (sub == "set") {
        return labSet(args);
    }
    if (sub == "get") {
        return labGet(args);
    }
    if (sub == "copy") {
        return labCopy(args);
    }
    if (sub == "remove") {
        return labRemove(args);
    }
    if (sub == "add") {
        return labAdd(args);
    }
    if (sub == "hex") {
        return labHex(args);
    }
    if (sub == "stats") {
        return labStats(args);
    }
    if (sub == "unknown") {
        return labUnknown(args);
    }
    if (sub == "diff") {
        return labDiff(args);
    }
    if (sub == "find") {
        return labFind(args);
    }
    if (sub == "schema") {
        return labSchema(args);
    }
    return fail("usage: thcli lab tree|hex|stats|unknown|diff|find|schema|rewrite|set|get|copy|remove|add ...  "
                "(thcli help lists the arguments)");
}

int runMod(const Args& args)
{
    const std::string sub = args.positional.empty() ? std::string() : args.positional[0];
    if (sub == "apply") {
        return modApply(args);
    }
    if (sub == "recipe") {
        return modRecipe(args);
    }
    return fail("usage: thcli mod apply|recipe ...  (thcli help lists the arguments)");
}

} // namespace th::cli
