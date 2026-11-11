#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/lab/report.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>

#include <filesystem>
#include <utility>

namespace th::cli {

namespace {

constexpr Argument kDumpArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "any list based file: a pack, a map, a .env, a .spf"},
};
constexpr Option kDumpOptions[] = {
    {.name = "offset",
     .kind = Kind::Number,
     .placeholder = "N",
     .meaning = "start offset; where the structure of the file starts unless given"},
    {.name = "end",
     .kind = Kind::Number,
     .placeholder = "N",
     .meaning = "end offset; the end of the file unless given"},
    {.name = "depth", .kind = Kind::Number, .placeholder = "N", .meaning = "max tree depth, 6 unless given"},
    {.name = "children", .kind = Kind::Number, .placeholder = "N", .meaning = "max children per node, 48 unless given"},
    kJsonOption,
};
constexpr Form kDumpForms[] = {
    {.id = "dump",
     .usage = "thcli dump <file> [--offset N] [--end N] [--depth N] [--children N] [--json]",
     .description = "structure tree of any list based file",
     .arguments = kDumpArguments,
     .options = kDumpOptions},
};

} // namespace

const Description kDumpDescription{.summary = "structure tree of any list based file", .forms = kDumpForms};

int runDump(const Args& args)
{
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
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("offset", offset);
        out.set("end", end);
        out.set("tree", lab::treeJson(root, nullptr, limits.maxDepth));
        printJson(out);
        return 0;
    }
    print(container::renderTree(root, *data, limits.maxDepth));
    return 0;
}

} // namespace th::cli
