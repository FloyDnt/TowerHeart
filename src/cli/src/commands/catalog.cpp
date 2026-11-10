#include "commands.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/text_exporter.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>

#include <utility>

namespace th::cli {

namespace {

constexpr Argument kCatalogArguments[] = {
    {.name = "game root", .kind = Kind::GameRoot, .meaning = "the folder of the installation"},
};
constexpr Option kCatalogOptions[] = {
    {.name = "unknown", .meaning = "list unknown record classes, each with the count of its records"},
    {.name = "kind",
     .kind = Kind::Choice,
     .placeholder = "name",
     .choices = kAssetKindNames,
     .meaning = "filter by asset kind: the assets of this kind are listed"},
    {.name = "search",
     .kind = Kind::Text,
     .placeholder = "text",
     .meaning = "filter by text: the assets whose name or chunk holds it, case aside"},
    {.name = "expansion", .meaning = "filter by expansion: the assets of the expansion alone"},
    {.name = "cache",
     .kind = Kind::Cache,
     .placeholder = "dir",
     .meaning = "folder holding catalog.bin, the index kept for the next run"},
    kJsonOption,
};
constexpr Form kCatalogForms[] = {
    {.id = "catalog",
     .usage = "thcli catalog <game root> [--unknown] [--kind name] [--search text] [--expansion] [--cache dir] "
              "[--json]",
     .description = "asset catalog of the whole installation",
     .arguments = kCatalogArguments,
     .options = kCatalogOptions},
};

} // namespace

const Description kCatalogDescription{.summary = "asset catalog of the whole installation", .forms = kCatalogForms};

namespace {

/// Every pack of the catalog as a JSON array of objects.
json::Value packsJson(const project::Catalog& catalog)
{
    json::Value packs = json::Value::array();
    for (const project::PackSummary& p : catalog.packs()) {
        json::Value item = json::Value::object();
        item.set("file", file::toUtf8(p.file));
        item.set("title", p.title);
        item.set("packId", p.packId);
        item.set("version", p.version);
        item.set("records", p.recordCount);
        packs.push(std::move(item));
    }
    return packs;
}

/// One asset of the catalog as a JSON object.
json::Value assetJson(const project::AssetEntry& a)
{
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
    return item;
}

/// The assets of the catalog the filter options of `args` let through, as a JSON array.
json::Value filteredAssetsJson(const Args& args, const project::Catalog& catalog)
{
    const std::string kindName = args.get("kind");
    const std::string search = args.get("search");
    const bool expansionOnly = args.has("expansion");
    json::Value assets = json::Value::array();
    for (const project::AssetEntry& a : catalog.assets()) {
        if (!matchesFilter(a, kindName, search, expansionOnly)) {
            continue;
        }
        assets.push(assetJson(a));
    }
    return assets;
}

/// Prints the packs, the kind and unknown class histograms and the filtered assets as one JSON object.
void printCatalogJson(const Args& args, const ContentRoot& root, const project::Catalog& catalog)
{
    json::Value packs = packsJson(catalog);
    json::Value kinds = json::Value::object();
    for (const auto& [kind, count] : catalog.kindHistogram()) {
        kinds.set(assetKindName(kind), count);
    }
    json::Value unknownClasses = json::Value::object();
    for (const auto& [flag, count] : catalog.unknownClassHistogram()) {
        unknownClasses.set(flag, count);
    }
    json::Value out = json::Value::object();
    out.set("gameRoot", file::toUtf8(root.path()));
    out.set("packs", std::move(packs));
    out.set("kinds", std::move(kinds));
    out.set("unknownClasses", std::move(unknownClasses));
    if (args.has("kind") || args.has("search") || args.has("expansion")) {
        out.set("assets", filteredAssetsJson(args, catalog));
    }
    printJson(out);
}

/// Prints one line for every asset of the catalog the filter options of `args` let through.
void printFilteredAssets(const Args& args, const project::Catalog& catalog)
{
    const std::string kindName = args.get("kind");
    const std::string search = args.get("search");
    const bool expansionOnly = args.has("expansion");
    for (const project::AssetEntry& a : catalog.assets()) {
        if (!matchesFilter(a, kindName, search, expansionOnly)) {
            continue;
        }
        line("{}  {}  {}  {}", assetKindName(a.kind), a.name, a.chunk, file::toUtf8(a.file.filename()));
    }
}

/// Prints the totals, the kind histogram, the unknown classes, the filtered assets and the warnings as text.
void printCatalogText(const Args& args, const project::Catalog& catalog)
{
    line("{} packs, {} assets", catalog.packs().size(), catalog.assets().size());
    for (const auto& [kind, count] : catalog.kindHistogram()) {
        line("  {}: {}", assetKindName(kind), count);
    }
    if (args.has("unknown")) {
        line("unknown record classes:");
        for (const auto& [flag, count] : catalog.unknownClassHistogram()) {
            line("  {}  x{}", flag, count);
        }
    }
    if (args.has("kind") || args.has("search") || args.has("expansion")) {
        printFilteredAssets(args, catalog);
    }
    for (const std::string& w : catalog.warnings()) {
        line("warning: {}", w);
    }
}

} // namespace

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
        printCatalogJson(args, root, *catalog);
        return 0;
    }
    printCatalogText(args, *catalog);
    return 0;
}

} // namespace th::cli
