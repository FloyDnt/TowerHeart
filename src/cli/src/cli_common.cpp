#include "cli_common.hpp"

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
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>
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
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cxxopts.hpp>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace th::cli {

namespace {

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

} // namespace

void print(const std::string& text)
{
    std::fputs(text.c_str(), stdout);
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

namespace {

/// Every option of the command line but `--text`, in the order cxxopts is given them: a
/// value option takes the argument behind it, a flag none.
struct OptionRow
{
    const char* name;
    const char* help;
    bool value;
};
constexpr OptionRow kOptionRows[] = {
    {"verbose", "verbose logging", false},
    {"quiet", "quiet logging", false},
    {"log", "log file", true},
    {"json", "machine readable output", false},
    {"help", "show help", false},
    {"list", "scan: list files", false},
    {"offset", "dump: start offset", true},
    {"end", "dump: end offset", true},
    {"depth", "dump: max tree depth", true},
    {"children", "dump: max children per node", true},
    {"entities", "map: list entities", false},
    {"calls", "map: the calls of the scripts of item 25 and the arrows of the spatial ones", false},
    {"unknown", "catalog: list unknown record classes", false},
    {"expansion", "catalog: filter by expansion", false},
    {"kind", "catalog: filter by asset kind", true},
    {"search", "catalog: filter by text", true},
    {"cache", "catalog: folder holding catalog.bin", true},
    {"all", "extract: every record of the main list", true},
    {"root", "model/map: game root, resolves other packs / map template ids", true},
    {"face", "texture: cube map face to read", true},
    {"mip", "texture/export: mip level to read", true},
    {"csv", "map: write entities as CSV to this file (needs --root)", true},
    {"frame", "video: frame to decode and write", true},
    {"table", "text: rows of the string table with this tag", true},
    {"key", "text: the row named by TAG@SCENE ID@TEXT ID", true},
    {"lang", "text/quests: language column to read", true},
    {"source", "script: print the source decompiled from the byte code instead of the listing", false},
    {"disasm", "shader: print the byte code instruction by instruction", false},
    {"slots", "action: the slots of item 78 of the system pack", false},
    {"priorities", "action: the target priority sets of item 71 of the system pack", false},
    {"out", "export: output folder", true},
    {"preset", "export: named preset applied before the flags below, Blender | Unity | Godot | Archive | Custom", true},
    {"layout", "export: mirror the installation or flatten it, mirror | flat", true},
    {"no-overwrite", "export: keep a file already at the target path instead of replacing it", false},
    {"dry-run", "export: print the plan and its collisions, write nothing", false},
    {"texture-format", "export: picture format, png | tga | dds", true},
    {"flip", "export: write pictures with the first row at the bottom", false},
    {"model-format", "export: model format, gltf | glb | obj", true},
    {"embed-textures", "export: pictures inside the model file", false},
    {"animations", "export: clips a model carries, own | all | none", true},
    {"audio-format", "export: sound format, wav | stored", true},
    {"video-format", "export: video format, png-sequence | mp4", true},
    {"script-listing", "export: write a byte code listing beside every script", false},
    {"map-terrain-texture", "export: side of the baked landscape picture of a map, 0 for none", true},
    {"map-empty-nodes", "export: a map keeps an empty node for an entity that draws nothing", false},
    {"text-only", "export: the text of the installation and nothing else", false},
    {"class", "lab stats: record class a,b,c,d, a schema class name or an asset kind name", true},
    {"field", "lab stats: report this field id alone", true},
    {"path", "lab stats: field ids to descend into before the survey, 1.16 or 1/16", true},
    {"walk", "lab unknown: path to the records inside one file, 21/20/1/*/32/1/*", true},
    {"min-share", "lab unknown: smallest share of the records a field is reported at, per cent", true},
    {"width", "lab hex: bytes per line", true},
    {"f32", "lab find: float value or range lo:hi", true},
    {"i32", "lab find: signed 32 bit value", true},
    {"bytes", "lab find: hex byte pattern", true},
    {"limit", "lab find: hits to print, 0 for every one", true},
    {"aligned", "lab find: match numbers only where the offset is a multiple of four", false},
    {"fields", "lab find: look only inside the leaf fields of the list tree", false},
    {"ignore-case", "lab find: match the string without regard to case", false},
    {"markdown", "lab schema: print the field table the format notes carry, path/name/type/confidence only", false},
    {"value", "lab set: the new value of the field", true},
    {"value-file", "lab set: a file whose bytes are the new value", true},
    {"entity", "lab set: id or script name of the map entity to edit", true},
    {"position", "lab copy: x,y,z where the copy of an entity stands", true},
    {"id", "lab copy: the id of the copy (an entity id, the global id of a record)", true},
    {"chunk", "lab copy: the chunk of the copy of a record", true},
    {"keep-name", "lab copy: the copy of an entity keeps the script name", false},
    {"template", "lab add: the global id or the name of the template", true},
    {"group", "lab add: the group of the map the entity goes into, BASE unless named", true},
    {"rotation", "lab add: yaw,pitch,roll in degrees", true},
    {"seed", "lab add: the seed byte of field 41, 0 to 255", true},
    {"game", "mod: the game root the edits are made to", true},
    {"batch", "mod recipe: every --set line as one batch of that name", true},
    {"language", "lab set: the language of the string --text names", true},
};

/// The options of the table, the command and its arguments, and `--text`: a
/// string of `lab find`, a flag of `export`.
void declareOptions(cxxopts::Options& opts, int argc, char** argv)
{
    for (const OptionRow& row : kOptionRows) {
        if (row.value) {
            opts.add_options()(row.name, row.help, cxxopts::value<std::string>());
        } else {
            opts.add_options()(row.name, row.help);
        }
    }
    opts.add_options()("command", "command", cxxopts::value<std::string>())("positional", "command arguments",
                                                                            cxxopts::value<std::vector<std::string>>());
    if (isLabCommand(argc, argv)) {
        opts.add_options()("text", "lab find: ASCII string", cxxopts::value<std::string>());
    } else {
        opts.add_options()("text", "export: add the text of the installation - tables, quests, XML blocks");
    }
    opts.parse_positional({"command", "positional"});
}

/// The repeated option taken out of the line before cxxopts sees it, its
/// values into `args`; what is left of the line.
std::vector<char*> takeRepeated(int argc, char** argv, Args& args)
{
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
    return rest;
}

/// The command, its arguments and the options cxxopts read, flags as "true".
void fillArgs(const cxxopts::ParseResult& result, int argc, char** argv, Args& args)
{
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
}

} // namespace

Args parseArgs(int argc, char** argv)
{
    cxxopts::Options opts("thcli", kProductName);
    declareOptions(opts, argc, argv);

    Args args;
    std::vector<char*> rest = takeRepeated(argc, argv, args);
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
    fillArgs(result, argc, argv, args);
    return args;
}

bool matches(const std::string& candidate, const std::string& wanted)
{
    return !candidate.empty() && str::iequals(candidate, wanted);
}

u64 instructionCount(const script::LuaFunction& function)
{
    u64 total = function.code.size();
    for (const script::LuaFunction& child : function.children) {
        total += instructionCount(child);
    }
    return total;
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

} // namespace th::cli
