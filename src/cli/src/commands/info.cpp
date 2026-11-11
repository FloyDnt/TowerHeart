#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/video/video.hpp>

#include <filesystem>
#include <optional>
#include <utility>

namespace th::cli {

namespace {

/// The file as `thcli info` first sees it: its head, its size and the kind they say it is.
struct FileProbe
{
    const std::filesystem::path& path;
    const Bytes& head;
    u64 fileSize;
    container::FileKind kind;
    bool asJson;
};

/// An opened pack with the LZX header of a console pack and the records of its record list.
struct PackSummary
{
    const container::Pack& pack;
    std::optional<container::PackedPackHeader> packed;
    std::vector<container::AssetRecord> records;
};

/// Reads the LZX header of a console pack into `packed`; returns 0, or the exit code of the failure.
int readPackedHeader(const std::filesystem::path& path, std::optional<container::PackedPackHeader>& packed)
{
    Result<Bytes> whole = file::readAll(path);
    if (!whole) {
        return fail(whole.error().message);
    }
    Result<container::PackedPackHeader> header = container::readPackedPackHeader(*whole);
    if (!header) {
        return fail(header.error().message);
    }
    packed = *header;
    return 0;
}

/// Returns the flag classes of the records with their counts and first record, as JSON.
json::Value recordClassesJson(const PackSummary& summary)
{
    json::Value classes = json::Value::array();
    for (const auto& [flag, count] : summary.pack.recordHistogram()) {
        json::Value example = json::Value::object();
        for (const container::AssetRecord& r : summary.records) {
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
    return classes;
}

/// Returns the top items that hold records with their counts and first record, as JSON.
json::Value recordNamespacesJson(const container::Pack& pack)
{
    json::Value namespaces = json::Value::array();
    for (const container::Entry& e : pack.topList().entries) {
        if (e.id == container::packItem::kRecords || e.id == container::packItem::kPackId) {
            continue;
        }
        const std::vector<container::AssetRecord> ns = pack.recordsOf(e.id);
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
    return namespaces;
}

/// Returns the LZX header of a console pack as JSON.
json::Value packedHeaderJson(const container::PackedPackHeader& packed)
{
    json::Value console = json::Value::object();
    console.set("unpackedSize", packed.unpackedSize);
    console.set("packedSize", packed.packedSize);
    console.set("blockSize", packed.blockSize);
    console.set("windowSize", packed.windowSize);
    return console;
}

/// Prints the header and the record summary of a pack as JSON.
void printPackJson(const FileProbe& probe, const PackSummary& summary)
{
    const container::PackHeader& h = summary.pack.header();
    json::Value topItems = json::Value::array();
    for (const container::Entry& e : summary.pack.topList().entries) {
        topItems.push(e.id);
    }
    json::Value classes = recordClassesJson(summary);
    json::Value namespaces = recordNamespacesJson(summary.pack);
    json::Value out = json::Value::object();
    out.set("file", file::toUtf8(probe.path));
    out.set("kind", container::fileKindName(probe.kind));
    out.set("title", h.title);
    out.set("packId", h.packId);
    out.set("version", h.version);
    out.set("tag", h.tag);
    out.set("payloadSize", h.payloadSize);
    if (summary.packed) {
        out.set("packed", packedHeaderJson(*summary.packed));
    }
    out.set("topItems", std::move(topItems));
    out.set("recordCount", summary.records.size());
    out.set("classes", std::move(classes));
    out.set("namespaces", std::move(namespaces));
    printJson(out);
}

/// Prints one line per flag class of the records: its count and its first record.
void printRecordClasses(const PackSummary& summary)
{
    for (const auto& [flag, count] : summary.pack.recordHistogram()) {
        std::string example;
        for (const container::AssetRecord& r : summary.records) {
            if (r.record.flagText() == flag) {
                example = r.chunk + "  " + r.name;
                break;
            }
        }
        line("    {}  x{}   e.g. {}", flag, count, example);
    }
}

/// Prints one line per top item that holds records: its count and its first record.
void printRecordNamespaces(const container::Pack& pack)
{
    for (const container::Entry& e : pack.topList().entries) {
        if (e.id == container::packItem::kRecords || e.id == container::packItem::kPackId) {
            continue;
        }
        const std::vector<container::AssetRecord> ns = pack.recordsOf(e.id);
        if (!ns.empty()) {
            line("  item {}: {} records, e.g. {} {}", e.id, ns.size(), ns.front().record.flagText(),
                 ns.front().name.empty() ? ns.front().chunk : ns.front().name);
        }
    }
}

/// Prints the header and the record summary of a pack as text.
void printPackText(const PackSummary& summary)
{
    const container::Pack& pack = summary.pack;
    const container::PackHeader& h = pack.header();
    if (summary.packed) {
        line("  packed     : {} bytes of LZX in blocks of {}, {} bytes unpacked",
             str::groupDigits(summary.packed->packedSize), str::groupDigits(summary.packed->blockSize),
             str::groupDigits(summary.packed->unpackedSize));
    }
    if (pack.topList().has(container::kConsoleMarkerItem)) {
        line("  console    : item {} - the values inside the lists are big endian", container::kConsoleMarkerItem);
    }
    line("  title      : {}", h.title);
    line("  pack id    : {}", h.packId);
    line("  version    : {}  tag {}", h.version, h.tag);
    line("  payload    : {} bytes", str::groupDigits(h.payloadSize));
    std::string items;
    for (const container::Entry& e : pack.topList().entries) {
        items += (items.empty() ? "" : ", ") + std::to_string(e.id);
    }
    line("  top items  : {}", items);
    line("  records    : {}", summary.records.size());
    printRecordClasses(summary);
    printRecordNamespaces(pack);
}

/// Prints the summary of a resource pack or a console pack; returns the exit code.
int runPackInfo(const FileProbe& probe)
{
    Result<container::Pack> pack = container::Pack::open(probe.path);
    if (!pack) {
        return fail(pack.error().message);
    }
    std::optional<container::PackedPackHeader> packed;
    if (probe.kind == container::FileKind::PackedPack) {
        const int failed = readPackedHeader(probe.path, packed);
        if (failed != 0) {
            return failed;
        }
    }
    const PackSummary summary{*pack, packed, pack->assetRecords()};
    if (probe.asJson) {
        printPackJson(probe, summary);
        return 0;
    }
    printPackText(summary);
    return 0;
}

/// Prints the stream properties of a Bink video; returns the exit code.
int runBinkInfo(const FileProbe& probe)
{
    Result<video::VideoInfo> info = video::probeBink(probe.head);
    if (!info) {
        return fail(info.error().message);
    }
    if (probe.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(probe.path));
        out.set("kind", container::fileKindName(probe.kind));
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

/// Prints the first bytes of a file of no known kind; returns the exit code.
int runRawInfo(const FileProbe& probe)
{
    if (probe.asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(probe.path));
        out.set("kind", container::fileKindName(probe.kind));
        out.set("size", probe.fileSize);
        printJson(out);
        return 0;
    }
    line("  first bytes: {}", str::hex(probe.head, 32));
    line("  ascii      : {}", str::printable(probe.head, 48));
    return 0;
}

constexpr Argument kInfoArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a pack, a map, a video, a sound or any other file"},
};
constexpr Option kInfoOptions[] = {kJsonOption};
constexpr Form kInfoForms[] = {
    {.id = "info",
     .usage = "thcli info <file> [--json]",
     .description = "header and record summary of a pack / map / media file",
     .arguments = kInfoArguments,
     .options = kInfoOptions},
};

} // namespace

const Description kInfoDescription{.summary = "header and record summary of a pack / map / media file",
                                   .forms = kInfoForms};

int runInfo(const Args& args)
{
    if (args.positional.empty()) {
        return refuseCall(args, missingFrom(args, "info"));
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<Bytes> head = file::readHead(path, 512);
    if (!head) {
        return fail(head.error().message);
    }
    std::error_code sizeError;
    const u64 fileSize = std::filesystem::file_size(path, sizeError);
    if (sizeError) {
        return fail("cannot stat " + file::toUtf8(path) + ": " + sizeError.message());
    }
    const container::FileKind kind = container::detectFileKind(*head, fileSize);
    const bool asJson = args.has("json");
    if (!asJson) {
        line("{}: {} ({} bytes)", file::toUtf8(path.filename()), container::fileKindName(kind),
             str::groupDigits(fileSize));
    }
    const FileProbe probe{path, *head, fileSize, kind, asJson};

    switch (kind) {
    case container::FileKind::PackedPack:
    case container::FileKind::ResourcePack: return runPackInfo(probe);
    case container::FileKind::MapFile: {
        // the summary of map, read with its description: the line gave the
        // options of info alone
        Args mapArgs = args;
        mapArgs.described = findCommand("map");
        return runMap(mapArgs);
    }
    case container::FileKind::BinkVideo: return runBinkInfo(probe);
    default: return runRawInfo(probe);
    }
}

} // namespace th::cli
