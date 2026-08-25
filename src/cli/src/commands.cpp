#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/core/version.hpp>
#include <th/map/map.hpp>
#include <th/project/catalog.hpp>
#include <th/video/video.hpp>

#include <cstdio>
#include <cxxopts.hpp>
#include <iostream>
#include <map>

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
constexpr const char* kValueOptions[] = {"log", "offset", "end", "depth", "children", "kind", "search", "cache", "all"};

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
    line("  thcli catalog <game root> [--unknown]        asset catalog of the whole installation");
    line("                            [--kind name] [--search text] [--cache dir] [--json]");
    line("  thcli extract <pack> <chunk> [<out>]         raw bytes of one main list record");
    line("  thcli extract <pack> --all <outDir> [--json] raw bytes of every main list record");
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
            out.set("audio", info->audioChannels != 0);
            printJson(out);
            return 0;
        }
        line("  codec      : {}", info->codec);
        line("  size       : {} x {}", info->width, info->height);
        line("  frames     : {} at {} fps ({} s)", info->frameCount, info->fps, info->durationSeconds);
        line("  audio      : {}", info->audioChannels ? "yes" : "no");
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
        return fail("usage: thcli map <file.omp> [--entities]");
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
                    entity.set("enabled", e.enabled);
                    entity.set("script", e.scriptName);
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

} // namespace th::cli
