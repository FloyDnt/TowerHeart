#include "commands.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>

#include <map>
#include <utility>

namespace th::cli {

namespace {

constexpr Argument kScanArguments[] = {
    {.name = "game root", .kind = Kind::GameRoot, .meaning = "the folder of the installation"},
};
constexpr Option kScanOptions[] = {
    {.name = "list", .meaning = "list files: every content file with its kind, size and path"},
    kJsonOption,
};
constexpr Form kScanForms[] = {
    {.id = "scan",
     .usage = "thcli scan <game root> [--list] [--json]",
     .description = "list the content files of an installation",
     .arguments = kScanArguments,
     .options = kScanOptions},
};

} // namespace

const Description kScanDescription{.summary = "list the content files of an installation", .forms = kScanForms};

namespace {

/// The content files of the installation by kind: how many and their bytes.
json::Value scanJson(const ContentRoot& root, const std::vector<ContentFile>& files,
                     const std::map<ContentKind, std::pair<size_t, u64>>& totals)
{
    json::Value kinds = json::Value::array();
    for (const auto& [kind, total] : totals) {
        json::Value item = json::Value::object();
        item.set("kind", contentKindName(kind));
        item.set("files", total.first);
        item.set("bytes", total.second);
        kinds.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("root", file::toUtf8(root.path()));
    out.set("files", files.size());
    out.set("kinds", std::move(kinds));
    return out;
}

/// Every content file with its kind, size and path below the root.
json::Value fileListJson(const std::vector<ContentFile>& files)
{
    json::Value list = json::Value::array();
    for (const ContentFile& f : files) {
        json::Value item = json::Value::object();
        item.set("kind", contentKindName(f.kind));
        item.set("bytes", f.size);
        item.set("path", file::toUtf8(f.relative));
        list.push(std::move(item));
    }
    return list;
}

} // namespace

int runScan(const Args& args)
{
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
    if (args.has("json")) {
        json::Value out = scanJson(root, files, totals);
        if (args.has("list")) {
            out.set("list", fileListJson(files));
        }
        printJson(out);
        return 0;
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

} // namespace th::cli
