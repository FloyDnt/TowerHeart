#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>

#include <filesystem>
#include <utility>

namespace th::cli {

/// The lines of `thcli help` about this command.
void helpExtract()
{
    line("  thcli extract <pack> <chunk> [<out>]         raw bytes of one main list record");
    line("  thcli extract <pack> --all <outDir> [--json] raw bytes of every main list record");
}

namespace {

/// Writes every main list record of the pack into the folder of --all and prints a line, or one JSON
/// object, of what it wrote; returns the exit code of the command.
int extractAll(const Args& args, const std::filesystem::path& path, const container::Pack& pack)
{
    const bool asJson = args.has("json");
    const std::filesystem::path outDir = file::fromUtf8(args.get("all"));
    if (const Status status = file::ensureDirectory(outDir); !status) {
        return fail(status.error().message);
    }
    json::Value extracted = json::Value::array();
    for (const container::AssetRecord& record : pack.assetRecords()) {
        const ByteSpan bytes = pack.recordBytes(record);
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

/// Writes the one record the second positional names and prints a line, or one JSON object, of what it
/// wrote; returns the exit code of the command.
int extractOne(const Args& args, const std::filesystem::path& path, const container::Pack& pack)
{
    if (args.positional.size() < 2) {
        return fail("usage: thcli extract <pack> <chunk> [<out>]");
    }
    const std::string& chunk = args.positional[1];
    const container::AssetRecord* record = pack.findRecord(chunk);
    if (record == nullptr) {
        return fail("no such record: " + chunk);
    }
    const std::filesystem::path out =
        args.positional.size() >= 3 ? file::fromUtf8(args.positional[2]) : file::fromUtf8(file::safeFileName(chunk));
    const ByteSpan bytes = pack.recordBytes(*record);
    if (const Status status = file::writeAll(out, bytes); !status) {
        return fail(status.error().message);
    }
    if (args.has("json")) {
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

} // namespace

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
    if (args.has("all")) {
        return extractAll(args, path, *pack);
    }
    return extractOne(args, path, *pack);
}

} // namespace th::cli
