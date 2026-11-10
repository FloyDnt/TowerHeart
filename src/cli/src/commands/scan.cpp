#include "commands.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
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
};
constexpr Form kScanForms[] = {
    {.id = "scan",
     .usage = "thcli scan <game root> [--list]",
     .description = "list the content files of an installation",
     .arguments = kScanArguments,
     .options = kScanOptions},
};

} // namespace

const Description kScanDescription{.summary = "list the content files of an installation", .forms = kScanForms};

int runScan(const Args& args)
{
    if (args.positional.empty()) {
        return refuseCall(args, missingFrom(args, "scan"));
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

} // namespace th::cli
