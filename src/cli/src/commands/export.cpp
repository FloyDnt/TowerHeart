#include "commands.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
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

#include <cstdio>
#include <map>
#include <memory>
#include <utility>

namespace th::cli {

/// The lines of `thcli help` about this command.
void helpExport()
{
    line("  thcli export <game root> --out <dir>         export assets of the catalog and write report.json");
    line("               [--kind name] [--search text]    same filters as catalog; --layout flat drops the");
    line("               [--expansion] [--layout mirror|flat] folders of the mirrored one, --cache reuses the index");
    line("               [--no-overwrite] [--dry-run]     dry-run prints the plan and its collisions, writes nothing");
    line("               [--cache dir] [--json]");
    line("               [--preset Blender|Unity|Godot|Archive|Custom] applied before the flags below, which override");
    line("                                                its fields; report.json carries the name it ran under");
    line("               [--texture-format png|tga|dds]   pictures: format, mip level, first row at the bottom");
    line("               [--mip N] [--flip]");
    line("               [--model-format gltf|glb|obj]     models: one document beside its pictures, or one file;");
    line("                                                obj carries no skin and goes out in its rest pose");
    line("               [--embed-textures] [--animations own|all|none]");
    line("               [--audio-format wav|stored]      sounds: decoded 16 bit PCM, or the payload as stored");
    line("               [--video-format png-sequence|mp4] video: numbered pictures and a wave file, or one MP4");
    line("               [--script-listing]               scripts: a byte code listing beside every source");
    line("               [--map-terrain-texture N]        maps: side of the baked landscape picture, 0 for none");
    line("               [--map-empty-nodes]              maps: a node for every entity that draws nothing");
    line("               [--text] [--text-only]           the text of the installation (string tables as CSV and");
    line("                                                JSON, quests.json, the XML blocks) beside the assets");
    line("                                                the filters name, or on its own");
}

namespace {

/// Every asset of the catalog the filter options of `args` let through.
std::vector<AssetRef> filteredAssets(const Args& args, const project::Catalog& catalog)
{
    const std::string kindName = args.get("kind");
    const std::string search = args.get("search");
    const bool expansionOnly = args.has("expansion");
    std::vector<AssetRef> assets;
    for (const project::AssetEntry& a : catalog.assets()) {
        if (matchesFilter(a, kindName, search, expansionOnly)) {
            assets.push_back(catalog.refOf(a));
        }
    }
    return assets;
}

/// Writes into `options` the field of every format flag `args` carries; the rest stay as they are.
void applyFormatFlags(const Args& args, exporter::ExportOptions& options)
{
    options.textureFormat = args.get("texture-format", options.textureFormat);
    options.textureMip = static_cast<u32>(args.getInt("mip", static_cast<long long>(options.textureMip)));
    if (args.has("flip")) {
        options.flipTextures = true;
    }
    options.modelFormat = args.get("model-format", options.modelFormat);
    if (args.has("embed-textures")) {
        options.embedTextures = true;
    }
    options.animations = args.get("animations", options.animations);
    options.audioFormat = args.get("audio-format", options.audioFormat);
    options.videoFormat = args.get("video-format", options.videoFormat);
    if (args.has("no-overwrite")) {
        options.overwrite = false;
    }
    if (args.has("script-listing")) {
        options.scriptListing = true;
    }
    options.mapTerrainTexture =
        static_cast<u32>(args.getInt("map-terrain-texture", static_cast<long long>(options.mapTerrainTexture)));
    if (args.has("map-empty-nodes")) {
        options.mapEmptyNodes = true;
    }
}

/// Applies --preset and then the format flags to `options`; returns the exit code of a failed preset, or -1.
int applyExportOptions(const Args& args, exporter::ExportOptions& options)
{
    // a preset runs before the flags below, so that a flag on the command
    // line overrides the one field it names and leaves the rest of the
    // preset standing
    if (args.has("preset")) {
        const Result<exporter::ExportOptions> withPreset = exporter::applyPreset(args.get("preset"), options);
        if (!withPreset) {
            return fail(withPreset.error().message);
        }
        options = *withPreset;
    }
    applyFormatFlags(args, options);
    return -1;
}

/// Prints the target of every entry of the plan and a line of its totals.
void printPlan(const exporter::ExportPlan& plan)
{
    for (const exporter::ExportPlanEntry& entry : plan.entries) {
        line("{}{}", file::toUtf8(entry.target.file("")), entry.renamed ? "  (renamed)" : "");
    }
    line("{} assets, {} collisions, layout {}", plan.entries.size(), plan.collisions,
         exporter::exportLayoutName(plan.layout));
}

/// Prints one progress step on stderr when its whole percent differs from the last one printed.
void printProgress(size_t& lastPercent, const JobProgress& step)
{
    const auto percent = static_cast<size_t>(step.fraction * 100.0f);
    if (percent != lastPercent) {
        lastPercent = percent;
        std::fprintf(stderr, "\r%3zu%%  %-48.48s", percent, step.message.c_str());
    }
}

/// Runs the export job with a progress line on stderr and returns its report.
Result<exporter::ExportReport> runExportJob(exporter::ExportRequest request, const exporter::ExportContext& context)
{
    const exporter::ExporterRegistry registry = exporter::defaultExporters();
    size_t lastPercent = 101;
    const ProgressCallback progress = [&lastPercent](const JobProgress& step) { printProgress(lastPercent, step); };

    // the pipeline the application runs too: one job on the pool, progress and
    // a cancel token, the report written by the job itself
    JobSystem jobs(1);
    auto cancel = std::make_shared<CancelToken>();
    std::future<Result<exporter::ExportReport>> pending =
        exporter::submitExport(jobs, std::move(request), registry, context, progress, cancel);
    Result<exporter::ExportReport> report = pending.get();
    std::fprintf(stderr, "\r%s\r", std::string(56, ' ').c_str());
    return report;
}

/// Prints the failed entries, the skipped ones by reason, the totals and the path of the report.
void printReport(const exporter::ExportReport& report)
{
    for (const exporter::ExportEntry& entry : report.entries) {
        if (entry.status == exporter::ExportStatus::Failed) {
            line("error: {}  {}", entry.asset.toString(), entry.message);
        }
    }
    std::map<std::string, size_t> skippedKinds;
    for (const exporter::ExportEntry& entry : report.entries) {
        if (entry.status == exporter::ExportStatus::Skipped) {
            ++skippedKinds[entry.message];
        }
    }
    for (const auto& [message, count] : skippedKinds) {
        line("skipped {}: {}", count, message);
    }
    line("{} assets: {} ok, {} failed, {} skipped", report.totals.assets, report.totals.ok, report.totals.failed,
         report.totals.skipped);
    line("{} files, {} bytes", report.totals.files, str::groupDigits(report.totals.bytes));
    line("report: {}", file::toUtf8(report.reportFile()));
}

/// Fills `request` with the filtered assets, the output folder, the options and the layout; returns the exit code
/// of a failure, or -1.
int buildExportRequest(const Args& args, const project::Catalog& catalog, exporter::ExportRequest& request)
{
    if (!args.has("text-only")) {
        request.assets = filteredAssets(args, catalog);
        if (request.assets.empty()) {
            return fail("no asset of the catalog matches the filter");
        }
    }
    request.options.outputDir = file::fromUtf8(args.get("out"));
    if (const int code = applyExportOptions(args, request.options); code >= 0) {
        return code;
    }
    request.layout = exporter::exportLayoutFromName(args.get("layout"));
    return -1;
}

/// Prints the plan of a dry run, or runs the export and prints its report; returns the exit code of the command.
int planOrRunExport(const Args& args, exporter::ExportRequest request, const exporter::ExportContext& context)
{
    const bool asJson = args.has("json");
    if (args.has("dry-run")) {
        const exporter::ExportPlan plan = exporter::planExport(request, context);
        if (asJson) {
            printJson(exporter::planToJson(plan));
        } else {
            printPlan(plan);
        }
        return 0;
    }

    const Result<exporter::ExportReport> report = runExportJob(std::move(request), context);
    if (!report) {
        return fail(report.error().message);
    }
    if (asJson) {
        printJson(exporter::reportToJson(*report));
    } else {
        printReport(*report);
    }
    return report->totals.failed > 0 ? 1 : 0;
}

} // namespace

int runExport(const Args& args)
{
    if (args.positional.empty() || args.get("out").empty()) {
        return fail("usage: thcli export <game root> --out <dir> [--kind name] [--search text] [--expansion] "
                    "[--preset Blender|Unity|Godot|Archive|Custom] "
                    "[--layout mirror|flat] [--no-overwrite] [--dry-run] [--cache dir] "
                    "[--texture-format png|tga|dds] [--mip N] [--flip] "
                    "[--model-format gltf|glb|obj] [--embed-textures] [--animations own|all|none] "
                    "[--audio-format wav|stored] [--video-format png-sequence|mp4] "
                    "[--map-terrain-texture N] [--map-empty-nodes] "
                    "[--script-listing] [--text|--text-only] [--json]");
    }
    ContentRoot root{file::fromUtf8(args.positional[0])};
    Result<project::Catalog> catalog = buildCatalog(root, args.get("cache"));
    if (!catalog) {
        return fail(catalog.error().message);
    }

    const bool withText = args.has("text-only") || args.has("text");
    exporter::ExportRequest request;
    if (const int code = buildExportRequest(args, *catalog, request); code >= 0) {
        return code;
    }

    project::PackCache packs;
    exporter::ExportContext context;
    context.gameRoot = root.path();
    context.packs = &packs;
    context.catalog = &*catalog;

    // the text of an installation is no record of the catalog: the tables are
    // fields of the packs, the quests are read out of a file of their own.
    // They come in as assets under keys of their own, so the plan, the report
    // and the dry run treat them like everything else
    if (withText) {
        Result<std::vector<AssetRef>> text = exporter::textAssets(context);
        if (!text) {
            return fail(text.error().message);
        }
        request.assets.insert(request.assets.end(), std::make_move_iterator(text->begin()),
                              std::make_move_iterator(text->end()));
    }
    if (request.assets.empty()) {
        return fail("this installation carries no text to export");
    }
    return planOrRunExport(args, std::move(request), context);
}

} // namespace th::cli
