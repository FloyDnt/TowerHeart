#include "commands.hpp"

#include "map_report.hpp"

#include <th/audio/audio.hpp>
#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/core/version.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/loader.hpp>
#include <th/map/map.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/video/video.hpp>

#include <algorithm>
#include <cstdio>
#include <cxxopts.hpp>
#include <iostream>
#include <map>
#include <memory>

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

// Boolean flags: no value on the command line, recorded as "true" like the old parser did.
constexpr const char* kBoolOptions[] = {"verbose", "quiet", "json", "help", "list", "entities", "unknown", "expansion"};
// Options that take a value.
constexpr const char* kValueOptions[] = {"log",   "offset", "end",  "depth", "children", "kind", "search",
                                         "cache", "all",    "root", "face",  "mip",      "csv",  "frame"};

/// Chunk name turned into a filesystem-safe file name: reserved Windows path
/// characters replaced with '_'.
std::string safeFileName(const std::string& chunk)
{
    std::string out = chunk;
    for (char& c : out) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            c = '_';
        }
    }
    return out;
}

/// Uncompressed 32 bit TGA, first row on top: BGRA bytes as the decoder hands
/// them out, no conversion needed.
Status writeTga(const std::filesystem::path& path, u32 width, u32 height, const Bytes& rgba)
{
    ByteWriter w;
    w.u8v(0);
    w.u8v(0);
    w.u8v(2); // uncompressed true colour
    for (u32 i = 0; i < 5; ++i) {
        w.u8v(0);
    }
    w.u16v(0);
    w.u16v(0);
    w.u16v(static_cast<u16>(width));
    w.u16v(static_cast<u16>(height));
    w.u8v(32);
    w.u8v(0x28); // eight alpha bits, first row on top
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        w.u8v(rgba[i + 2]);
        w.u8v(rgba[i + 1]);
        w.u8v(rgba[i]);
        w.u8v(rgba[i + 3]);
    }
    return file::writeAll(path, w.buffer());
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
        "unknown", "catalog: list unknown record classes")("expansion", "catalog: filter by expansion")(
        "kind", "catalog: filter by asset kind", cxxopts::value<std::string>())("search", "catalog: filter by text",
                                                                                cxxopts::value<std::string>())(
        "cache", "catalog: folder holding catalog.bin",
        cxxopts::value<std::string>())("all", "extract: every record of the main list", cxxopts::value<std::string>())(
        "root", "model/map: game root, resolves other packs / map template ids", cxxopts::value<std::string>())(
        "face", "texture: cube map face to read", cxxopts::value<std::string>())("mip", "texture: mip level to read",
                                                                                 cxxopts::value<std::string>())(
        "csv", "map: write entities as CSV to this file (needs --root)",
        cxxopts::value<std::string>())("frame", "video: frame to decode and write", cxxopts::value<std::string>())(
        "command", "command", cxxopts::value<std::string>())("positional", "command arguments",
                                                             cxxopts::value<std::vector<std::string>>());
    opts.parse_positional({"command", "positional"});

    Args args;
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
    return args;
}

int runHelp(const Args&)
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
    line("           [--root <gameRoot>] [--csv <out>]    --root resolves template names, --csv writes entities");
    line("  thcli catalog <game root> [--unknown]        asset catalog of the whole installation");
    line("                            [--kind name] [--search text] [--cache dir] [--json]");
    line("  thcli extract <pack> <chunk> [<out>]         raw bytes of one main list record");
    line("  thcli extract <pack> --all <outDir> [--json] raw bytes of every main list record");
    line("  thcli model <pack> <chunk> [--json]          model: skeleton, mesh slots, animations");
    line("             [--root <gameRoot>]                --root resolves slots of other packs");
    line("  thcli texture <pack> <chunk> [<out.tga>]     texture: size, mips, faces, colour key");
    line("               [--face N] [--mip N] [--json]    <out.tga> writes the chosen face/mip");
    line("  thcli sound <pack> <chunk|name> [--json]     sound: record fields, codec, frames, loop");
    line("  thcli sound <file.mp3> [--json]              the same for a loose dialogue file");
    line("  thcli video <file.bik> [--json]              video: size, fps, frames, audio track");
    line("              [--frame N <out.tga>]             --frame writes one decoded frame");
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
    case container::FileKind::ResourcePack: {
        Result<container::Pack> pack = container::Pack::open(path);
        if (!pack) {
            return fail(pack.error().message);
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
            out.set("topItems", std::move(topItems));
            out.set("recordCount", records.size());
            out.set("classes", std::move(classes));
            out.set("namespaces", std::move(namespaces));
            printJson(out);
            return 0;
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
        return fail("usage: thcli map <file.omp> [--entities] [--json] [--root <gameRoot>] [--csv <out.csv>]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<map::Map> loaded = map::loadMap(path);
    if (!loaded) {
        return fail(loaded.error().message);
    }
    const map::Map& m = *loaded;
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

    if (args.has("csv")) {
        const std::filesystem::path out = file::fromUtf8(args.get("csv"));
        if (const Status status = file::writeText(out, cli::buildEntityCsv(m, *templates)); !status) {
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
                    if (templates) {
                        cli::addResolvedEntityFields(entity, e, m, *templates);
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
            const cli::MapTemplateCounts c = cli::computeMapTemplateCounts(m, *templates);
            counts = json::Value::object();
            counts.set("entities", c.entities);
            counts.set("resolved", c.resolved);
            counts.set("families", c.families);
            counts.set("groups", c.groups);
            counts.set("spawnGroups", c.spawnGroups);
            counts.set("cameras", c.cameras);
        }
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
        out.set("groups", std::move(groups));
        out.set("families", std::move(familiesJson));
        out.set("warnings", std::move(warnings));
        if (templates) {
            out.set("counts", std::move(counts));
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
    line("groups     : {}  entities {}", m.groups.size(), m.entityCount());
    for (const map::EntityGroup& g : m.groups) {
        line("  {}  ({})", g.name, g.entities.size());
        for (const map::Entity& e : g.entities) {
            if (args.has("entities")) {
                line("    id {} tpl {} class ({},{}) {} pos ({}, {}, {}) {}", e.id, e.templateId, e.flag[0], e.flag[1],
                     e.displayName, e.position.x, e.position.y, e.position.z, e.scriptName);
            }
        }
    }
    line("families   :");
    for (const auto& [family, count] : families) {
        line("  kind {}: {}", static_cast<int>(family), count);
    }
    if (templates) {
        const cli::MapTemplateCounts c = cli::computeMapTemplateCounts(m, *templates);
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
    size_t lastPercent = 101;
    const project::Catalog::Progress progress = [&](size_t done, size_t total, const std::string&) {
        const size_t percent = total ? done * 100 / total : 100;
        if (percent != lastPercent && percent % 10 == 0) {
            lastPercent = percent;
            std::fprintf(stderr, "\r%3zu%%", percent);
        }
    };
    const std::string cacheFolder = args.get("cache");
    Result<project::Catalog> catalog =
        cacheFolder.empty()
            ? project::Catalog::build(root, progress)
            : project::Catalog::buildCached(root, file::fromUtf8(cacheFolder) / "catalog.bin", progress);
    std::fprintf(stderr, "\r     \r");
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
                if (!kindName.empty() && kindName != assetKindName(a.kind)) {
                    continue;
                }
                if (!search.empty() && str::toLower(a.name).find(str::toLower(search)) == std::string::npos &&
                    str::toLower(a.chunk).find(str::toLower(search)) == std::string::npos) {
                    continue;
                }
                if (expansionOnly && !a.expansion) {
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
            if (!kindName.empty() && kindName != assetKindName(a.kind)) {
                continue;
            }
            if (!search.empty() && str::toLower(a.name).find(str::toLower(search)) == std::string::npos &&
                str::toLower(a.chunk).find(str::toLower(search)) == std::string::npos) {
                continue;
            }
            if (expansionOnly && !a.expansion) {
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
            const std::filesystem::path file = outDir / file::fromUtf8(safeFileName(record.chunk) + ".bin");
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
        args.positional.size() >= 3 ? file::fromUtf8(args.positional[2]) : file::fromUtf8(safeFileName(chunk));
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

    line("meshes     : {}", model->meshes.size());
    for (const geometry::ModelMesh& slot : model->meshes) {
        if (!slot.mesh) {
            line("  {}  {}  unresolved", slot.chunk, slot.name);
            continue;
        }
        const std::string material = effectiveMaterial(slot);
        const bool materialResolved = !material.empty() && bool(loader.material(material));
        line("  {}  {}  {} vertices, {} triangles, {}  material {} ({})", slot.chunk, slot.name,
             slot.mesh->vertices.size(), slot.mesh->indices.size() / 3, slot.mesh->skinned ? "skinned" : "rigid",
             material.empty() ? "none" : material, materialResolved ? "resolved" : "unresolved");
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

} // namespace th::cli
