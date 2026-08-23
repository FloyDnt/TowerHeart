#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/core/version.hpp>
#include <th/map/map.hpp>
#include <th/project/catalog.hpp>
#include <th/video/video.hpp>

#include <cstdio>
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
    Args args;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (str::startsWith(a, "--")) {
            const std::string key = a.substr(2);
            if (i + 1 < argc && !str::startsWith(argv[i + 1], "--")) {
                args.options.emplace_back(key, argv[++i]);
            } else {
                args.options.emplace_back(key, "true");
            }
        } else if (args.command.empty()) {
            args.command = a;
        } else {
            args.positional.push_back(a);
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
    line("  thcli info <file>                            header and record summary of a pack / map / media file");
    line("  thcli dump <file> [--offset N] [--end N]     structure tree of any list based file");
    line("                     [--depth N] [--children N]");
    line("  thcli map <file.omp> [--entities]            map summary (terrain, groups, camera, references)");
    line("  thcli catalog <game root> [--unknown]        asset catalog of the whole installation");
    line("                            [--kind name] [--search text]");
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
    line("{}: {} ({} bytes)", file::toUtf8(path.filename()), container::fileKindName(kind), str::groupDigits(fileSize));

    switch (kind) {
    case container::FileKind::ResourcePack: {
        Result<container::Pack> pack = container::Pack::open(path);
        if (!pack) {
            return fail(pack.error().message);
        }
        const container::PackHeader& h = pack->header();
        line("  title      : {}", h.title);
        line("  pack id    : {}", h.packId);
        line("  version    : {}  tag {}", h.version, h.tag);
        line("  payload    : {} bytes", str::groupDigits(h.payloadSize));
        std::string items;
        for (const container::Entry& e : pack->topList().entries) {
            items += (items.empty() ? "" : ", ") + std::to_string(e.id);
        }
        line("  top items  : {}", items);
        const std::vector<container::AssetRecord> records = pack->assetRecords();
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
        line("  codec      : {}", info->codec);
        line("  size       : {} x {}", info->width, info->height);
        line("  frames     : {} at {} fps ({} s)", info->frameCount, info->fps, info->durationSeconds);
        line("  audio      : {}", info->audioChannels ? "yes" : "no");
        return 0;
    }
    default:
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
    std::map<u8, size_t> families;
    for (const map::EntityGroup& g : m.groups) {
        line("  {}  ({})", g.name, g.entities.size());
        for (const map::Entity& e : g.entities) {
            ++families[e.flag[1]];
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
        return fail("usage: thcli catalog <game root> [--unknown] [--kind name] [--search text]");
    }
    ContentRoot root{file::fromUtf8(args.positional[0])};
    size_t lastPercent = 101;
    Result<project::Catalog> catalog =
        project::Catalog::build(root, [&](size_t done, size_t total, const std::string&) {
            const size_t percent = total ? done * 100 / total : 100;
            if (percent != lastPercent && percent % 10 == 0) {
                lastPercent = percent;
                std::fprintf(stderr, "\r%3zu%%", percent);
            }
        });
    std::fprintf(stderr, "\r     \r");
    if (!catalog) {
        return fail(catalog.error().message);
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
    if (args.has("kind") || args.has("search")) {
        const std::string kindName = args.get("kind");
        const std::string search = args.get("search");
        for (const project::AssetEntry& a : catalog->assets()) {
            if (!kindName.empty() && kindName != assetKindName(a.kind)) {
                continue;
            }
            if (!search.empty() && str::toLower(a.name).find(str::toLower(search)) == std::string::npos &&
                str::toLower(a.chunk).find(str::toLower(search)) == std::string::npos) {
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

} // namespace th::cli
