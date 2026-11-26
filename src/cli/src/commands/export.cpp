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
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>

#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace th::cli {

namespace {

constexpr std::string_view kPresets[] = {"Blender", "Unity", "Godot", "Archive", "Custom"};
constexpr std::string_view kLayouts[] = {"mirror", "flat"};
constexpr std::string_view kTextureFormats[] = {"png", "tga", "dds"};
constexpr std::string_view kModelFormats[] = {"gltf", "glb", "obj"};
constexpr std::string_view kAnimations[] = {"own", "all", "none"};
constexpr std::string_view kAudioFormats[] = {"wav", "stored"};
constexpr std::string_view kVideoFormats[] = {"png-sequence", "mp4"};

constexpr Argument kExportArguments[] = {
    {.name = "game root", .kind = Kind::GameRoot, .meaning = "the folder of the installation"},
};
constexpr Option kExportOptions[] = {
    {.name = "out",
     .kind = Kind::OutFolder,
     .placeholder = "<dir>",
     .required = true,
     .meaning = "output folder: the exported files and report.json"},
    {.name = "kind",
     .kind = Kind::Choice,
     .placeholder = "name",
     .choices = kAssetKindNames,
     .meaning = "filter by asset kind, as catalog takes it"},
    {.name = "search", .kind = Kind::Text, .placeholder = "text", .meaning = "filter by text, as catalog takes it"},
    {.name = "expansion", .meaning = "filter by expansion, as catalog takes it"},
    {.name = "layout",
     .kind = Kind::Choice,
     .placeholder = "mirror|flat",
     .choices = kLayouts,
     .meaning = "mirror the installation or flatten it"},
    {.name = "no-overwrite", .meaning = "keep a file already at the target path instead of replacing it"},
    {.name = "dry-run",
     .meaning = "print the plan and its collisions and write nothing, the index of --cache aside: the form then "
                "writes no export"},
    {.name = "cache",
     .kind = Kind::Cache,
     .placeholder = "dir",
     .meaning = "folder holding catalog.bin, the index kept for the next run"},
    kJsonOption,
    {.name = "preset",
     .kind = Kind::Choice,
     .placeholder = "Blender|Unity|Godot|Archive|Custom",
     .choices = kPresets,
     .meaning = "named preset applied before the format flags, which override the fields they name"},
    {.name = "texture-format",
     .kind = Kind::Choice,
     .placeholder = "png|tga|dds",
     .choices = kTextureFormats,
     .meaning = "picture format"},
    {.name = "mip", .kind = Kind::Number, .placeholder = "N", .meaning = "mip level of a picture to write"},
    {.name = "flip", .meaning = "write pictures with the first row at the bottom"},
    {.name = "model-format",
     .kind = Kind::Choice,
     .placeholder = "gltf|glb|obj",
     .choices = kModelFormats,
     .meaning = "model format"},
    {.name = "embed-textures", .meaning = "pictures inside the model file"},
    {.name = "animations",
     .kind = Kind::Choice,
     .placeholder = "own|all|none",
     .choices = kAnimations,
     .meaning = "clips a model carries"},
    {.name = "audio-format",
     .kind = Kind::Choice,
     .placeholder = "wav|stored",
     .choices = kAudioFormats,
     .meaning = "sound format"},
    {.name = "video-format",
     .kind = Kind::Choice,
     .placeholder = "png-sequence|mp4",
     .choices = kVideoFormats,
     .meaning = "video format"},
    {.name = "script-listing", .meaning = "write a byte code listing beside every script"},
    {.name = "map-terrain-texture",
     .kind = Kind::Number,
     .placeholder = "N",
     .meaning = "side of the baked landscape picture of a map, 0 for none"},
    {.name = "map-empty-nodes", .meaning = "a map keeps an empty node for an entity that draws nothing"},
    {.name = "map-stage",
     .kind = Kind::Text,
     .placeholder = "<script>[,<script>]",
     .meaning = "a map goes out at the stage of the story the scripts named set, in order, over state 0; a map "
                "that does not hold one of them, or holds one that sets a piece to several numbers, fails by its "
                "name"},
    {.name = "helper-boxes",
     .meaning = "keep the helper boxes of the models (a unit cube about the origin of a model or a bone), which an "
                "export leaves out of a model that has another mesh, and write the stand-in of the Tower and the "
                "models of helper boxes alone where a piece names them"},
    {.name = "map-structure-state",
     .kind = Kind::Number,
     .placeholder = "N",
     .meaning = "a map goes out with its structure pieces in state N (0 to 7) where no script of --map-stage sets "
                "them, 0 when not given"},
    {.name = "map-ints",
     .kind = Kind::Text,
     .placeholder = "<name>=<n>[,<name>=<n>]",
     .meaning = "the meta ints the scripts of --map-stage read, over those of --map-save-slot"},
    {.name = "map-save-slot",
     .kind = Kind::File,
     .placeholder = "<slot>",
     .meaning = "a save slot of a profile: its meta table gives the meta ints of --map-stage"},
    {.name = "text", .meaning = "add the text of the installation - tables, quests, XML blocks"},
    {.name = "text-only", .meaning = "the text of the installation and nothing else"},
};
constexpr Form kExportForms[] = {
    {.id = "export",
     .usage = "thcli export <game root> --out <dir> [--kind name] [--search text] [--expansion] "
              "[--layout mirror|flat] [--no-overwrite] [--dry-run] [--cache dir] [--json] "
              "[--preset Blender|Unity|Godot|Archive|Custom] [--texture-format png|tga|dds] [--mip N] [--flip] "
              "[--model-format gltf|glb|obj] [--embed-textures] [--animations own|all|none] "
              "[--audio-format wav|stored] [--video-format png-sequence|mp4] [--script-listing] "
              "[--map-terrain-texture N] [--map-empty-nodes] [--map-stage <script>[,<script>]] "
              "[--helper-boxes] [--map-structure-state N] [--map-ints <name>=<n>[,<name>=<n>]] [--map-save-slot "
              "<slot>] [--text] "
              "[--text-only]",
     .description = "export assets of the catalog and write report.json; same filters as catalog; --layout flat "
                    "drops the folders of the mirrored one, --cache reuses the index; dry-run prints the plan and "
                    "its collisions, writes nothing; --preset applied before the flags below, which override its "
                    "fields; report.json carries the name it ran under; pictures: format, mip level, first row at "
                    "the bottom; models: one document beside its pictures, or one file; obj carries no skin and "
                    "goes out in its rest pose; sounds: decoded 16 bit PCM, or the payload as stored; video: "
                    "numbered pictures and a wave file, or one MP4; scripts: a byte code listing beside every "
                    "source; maps: side of the baked landscape picture, 0 for none; maps: a node for every entity "
                    "that draws nothing; maps: the states of a stage of the story and the meta ints its scripts read; "
                    "--text: the text of the "
                    "installation (string tables as CSV and JSON, "
                    "quests.json, the XML blocks) beside the assets the filters name, or on its own",
     .arguments = kExportArguments,
     .options = kExportOptions,
     .writes = true},
};

} // namespace

const Description kExportDescription{.summary = "export assets of the catalog and write report.json",
                                     .forms = kExportForms};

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
    if (args.has("map-stage")) {
        options.mapStage = map::splitStageNames(args.get("map-stage"));
    }
    if (args.has("helper-boxes")) {
        options.helperBoxes = true;
    }
}

/// --map-structure-state, a state of the lists (0 to 7), and the meta ints of
/// --map-ints and --map-save-slot, which --map-stage alone reads; returns the
/// exit code of a refusal, or -1.
int applyStageOptions(const Args& args, exporter::ExportOptions& options)
{
    const long long state = args.getInt("map-structure-state", static_cast<long long>(options.mapStructureState));
    if (state < 0 || state >= static_cast<long long>(map::kTemplateStateCount)) {
        return fail("--map-structure-state takes a state from 0 to " + std::to_string(map::kTemplateStateCount - 1) +
                    ", the eight a list of states holds, not " + std::to_string(state));
    }
    options.mapStructureState = static_cast<int>(state);
    Result<map::MetaInts> ints = metaIntsOf(args, "map-save-slot", "map-ints");
    if (!ints) {
        return fail(ints.error().message);
    }
    if (!ints->empty()) {
        options.mapInts = std::move(*ints);
    }
    if ((args.has("map-ints") || args.has("map-save-slot")) && options.mapStage.empty()) {
        warn("--map-ints and --map-save-slot give the meta ints the scripts of --map-stage read; without "
             "--map-stage nothing reads them");
    }
    return -1;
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
    return applyStageOptions(args, options);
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

/// What an export wrote, as the member `written` lists it: the folder, its
/// report and the totals of the files the report names.
json::Value exportWrittenJson(const exporter::ExportReport& report)
{
    json::Value folder = json::Value::object();
    folder.set("folder", file::toUtf8(report.outputDir));
    folder.set("report", file::toUtf8(report.reportFile()));
    folder.set("files", report.totals.files);
    folder.set("bytes", report.totals.bytes);
    json::Value written = json::Value::array();
    written.push(std::move(folder));
    return written;
}

/// Prints the plan of a dry run, or runs the export and prints its report; returns the exit code of the command.
int planOrRunExport(const Args& args, exporter::ExportRequest request, const exporter::ExportContext& context)
{
    const bool asJson = args.has("json");
    if (args.has("dry-run")) {
        const exporter::ExportPlan plan = exporter::planExport(request, context);
        if (asJson) {
            // a dry run writes nothing
            json::Value out = exporter::planToJson(plan);
            out.set("written", json::Value::array());
            printJson(out);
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
        json::Value out = exporter::reportToJson(*report);
        out.set("written", exportWrittenJson(*report));
        printJson(out);
    } else {
        printReport(*report);
    }
    if (report->totals.failed > 0) {
        return fail(str::format("{} of {} assets could not be exported; the report names them", report->totals.failed,
                                report->totals.assets));
    }
    return 0;
}

} // namespace

int runExport(const Args& args)
{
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
