#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/core/version.hpp>
#include <th/export/export_job.hpp>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <unordered_map>
#include <utility>

namespace th::exporter {

namespace {

using Clock = std::chrono::system_clock;

/// Windows' own limit (MAX_PATH, 260) less room for whatever extension an
/// exporter appends - a texture's ".dds" costs little, but a cube map's
/// "_negz.png" or a model's ".bin" want more, so the budget stops well short.
constexpr size_t kPathBudget = 240;

/// The asset a request names, resolved through the catalog the way a run
/// reads it: a bare key on a command line carries neither kind nor name, and
/// the catalog is what fills them in.
AssetRef resolveAsset(const AssetRef& requested, const ExportContext& context)
{
    if (context.catalog == nullptr) {
        return requested;
    }
    if (const project::AssetEntry* entry = context.catalog->find(requested); entry != nullptr) {
        return context.catalog->refOf(*entry);
    }
    return requested;
}

/// A short, deterministic tag for one asset: same key, same suffix, every
/// time and on every machine, which is all a collision suffix has to be.
/// FNV-1a needs no seed and no library, and six hex digits are far more than
/// this installation's few thousand collisions ever ask of it.
std::string collisionSuffix(const AssetRef& asset)
{
    u64 hash = 1469598103934665603ull;
    for (const char c : asset.toString()) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ull;
    }
    char text[8];
    std::snprintf(text, sizeof(text), "_%06llx", static_cast<unsigned long long>(hash & 0xffffffull));
    return text;
}

/// Cuts `name` so `directory / name` stays inside kPathBudget, trimming the
/// head and keeping `suffix` (a collision suffix, or empty) whole - that is
/// the part a truncation must never touch, since it is what keeps the name
/// unique.
std::string capToPathBudget(std::string name, const std::filesystem::path& directory, std::string_view suffix)
{
    const size_t used = file::toUtf8(directory).size() + 1; // the separator before the name
    if (used >= kPathBudget) {
        return name; // the directory alone is already past hope; leave the name be
    }
    const size_t allowed = kPathBudget - used;
    if (name.size() <= allowed) {
        return name;
    }
    if (allowed <= suffix.size()) {
        return name.substr(0, allowed);
    }
    std::string head = name.substr(0, name.size() - suffix.size());
    head.resize(allowed - suffix.size());
    return head + std::string(suffix);
}

/// A case-insensitive key for the collision table: Windows does not tell
/// `Attack01` from `attack01`, so neither does this.
std::string collisionKey(const ExportTarget& target)
{
    return str::toLower(file::toUtf8(target.directory)) + "/" + str::toLower(target.baseName);
}

std::string isoTime(Clock::time_point when)
{
    const std::time_t seconds = Clock::to_time_t(when);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &seconds);
#else
    gmtime_r(&seconds, &utc);
#endif
    char text[32] = {};
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return text;
}

/// A written file as the report spells it: relative to the output folder when
/// it lies inside it, absolute otherwise.
std::string relativeToOutput(const std::filesystem::path& file, const std::filesystem::path& outputDir)
{
    const std::filesystem::path relative = file.lexically_relative(outputDir);
    if (relative.empty() || file::toUtf8(relative).starts_with("..")) {
        return file::toUtf8(file);
    }
    return file::toUtf8(relative);
}

json::Value stringArray(const std::vector<std::string>& items)
{
    json::Value array = json::Value::array();
    for (const std::string& item : items) {
        array.push(item);
    }
    return array;
}

std::vector<std::string> stringArrayOf(const json::Value& value)
{
    std::vector<std::string> items;
    for (const json::Value& item : value.asArray()) {
        items.push_back(item.asString());
    }
    return items;
}

json::Value optionsToJson(const ExportOptions& options)
{
    json::Value out = json::Value::object();
    out.set("overwrite", options.overwrite);
    out.set("flipTextures", options.flipTextures);
    out.set("embedTextures", options.embedTextures);
    out.set("animations", options.animations);
    out.set("textureFormat", options.textureFormat);
    out.set("textureMip", options.textureMip);
    out.set("modelFormat", options.modelFormat);
    out.set("audioFormat", options.audioFormat);
    out.set("videoFormat", options.videoFormat);
    out.set("scriptListing", options.scriptListing);
    out.set("mapTerrainTexture", options.mapTerrainTexture);
    out.set("mapEmptyNodes", options.mapEmptyNodes);
    json::Value stage = json::Value::array();
    for (const std::string& script : options.mapStage) {
        stage.push(script);
    }
    out.set("mapStage", std::move(stage));
    json::Value ints = json::Value::object();
    for (const auto& [name, value] : options.mapInts) {
        ints.set(name, value);
    }
    out.set("mapInts", std::move(ints));
    out.set("mapStructureState", options.mapStructureState);
    out.set("helperBoxes", options.helperBoxes);
    out.set("preset", options.preset);
    return out;
}

ExportOptions optionsFromJson(const json::Value& value)
{
    ExportOptions options;
    options.overwrite = value.get("overwrite").asBool(options.overwrite);
    options.flipTextures = value.get("flipTextures").asBool(options.flipTextures);
    options.embedTextures = value.get("embedTextures").asBool(options.embedTextures);
    options.animations = value.get("animations").asString(options.animations);
    options.textureFormat = value.get("textureFormat").asString(options.textureFormat);
    options.textureMip = static_cast<u32>(value.get("textureMip").asInt(options.textureMip));
    options.modelFormat = value.get("modelFormat").asString(options.modelFormat);
    options.audioFormat = value.get("audioFormat").asString(options.audioFormat);
    options.videoFormat = value.get("videoFormat").asString(options.videoFormat);
    options.scriptListing = value.get("scriptListing").asBool(options.scriptListing);
    options.mapTerrainTexture = static_cast<u32>(value.get("mapTerrainTexture").asInt(options.mapTerrainTexture));
    options.mapEmptyNodes = value.get("mapEmptyNodes").asBool(options.mapEmptyNodes);
    for (const json::Value& script : value.get("mapStage").asArray()) {
        options.mapStage.push_back(script.asString());
    }
    for (const auto& [name, number] : value.get("mapInts").asObject()) {
        options.mapInts[name] = static_cast<i32>(number.asInt());
    }
    options.mapStructureState = static_cast<int>(value.get("mapStructureState").asInt(options.mapStructureState));
    options.helperBoxes = value.get("helperBoxes").asBool(options.helperBoxes);
    options.preset = value.get("preset").asString(options.preset);
    return options;
}

AssetKind kindFromName(std::string_view name)
{
    for (int i = 0; i <= static_cast<int>(AssetKind::Unknown); ++i) {
        const auto kind = static_cast<AssetKind>(i);
        if (name == assetKindName(kind)) {
            return kind;
        }
    }
    return AssetKind::Unknown;
}

} // namespace

const char* exportStatusName(ExportStatus status)
{
    switch (status) {
    case ExportStatus::Ok: return "ok";
    case ExportStatus::Failed: return "error";
    case ExportStatus::Skipped: return "skipped";
    }
    return "error";
}

ExportStatus exportStatusFromName(std::string_view name)
{
    if (name == "ok") {
        return ExportStatus::Ok;
    }
    if (name == "skipped") {
        return ExportStatus::Skipped;
    }
    return ExportStatus::Failed;
}

std::filesystem::path ExportReport::reportFile() const
{
    return outputDir / kReportFileName;
}

const char* plannedExporterTask(AssetKind kind)
{
    switch (kind) {
    case AssetKind::Texture: return "10.2";
    case AssetKind::Model:
    case AssetKind::Mesh:
    case AssetKind::Material: return "10.3";
    case AssetKind::Animation: return "10.4";
    case AssetKind::Sound:
    case AssetKind::Voice:
    case AssetKind::Speech:
    case AssetKind::Video: return "10.7";
    // a map goes out whole since 10.6 - its scene and its scripts both, so it
    // never reaches this table. Nothing is planned for a font, or for the file
    // that names the language of an installation - the one `text` asset no
    // exporter takes
    default: return nullptr;
    }
}

/// The name a record goes out under. The chunk is the key, and for most
/// classes it is also the readable name; a sound names itself
/// `[<namespace>]SFX\<index>`, which says nothing about the sound, so those
/// take the display name of the record instead - the one the game shows and
/// the one the file was imported under. Two records of one pack do share a
/// display name here and there (117 pairs over the installation), which is
/// what the collision pass of the plan is for. The text of an installation
/// goes the same way: `text:82` names an item, the name names the file the
/// block records itself under. A script record of a pack goes the same way:
/// its key is the field path that reaches it, and the record itself carries
/// the name.
std::string recordBaseName(const AssetRef& asset)
{
    const bool named = asset.kind == AssetKind::Sound || asset.kind == AssetKind::Voice ||
                       asset.kind == AssetKind::Text || asset.kind == AssetKind::Script ||
                       asset.kind == AssetKind::Layout;
    return named && !asset.name.empty() ? asset.name : asset.chunk;
}

ExportTarget exportTargetFor(const AssetRef& asset, const std::filesystem::path& outputDir, ExportLayout layout)
{
    ExportTarget target;
    target.baseName = file::safeFileName(asset.chunk.empty() ? file::toUtf8(asset.file.stem()) : recordBaseName(asset));
    if (layout == ExportLayout::Flat) {
        target.directory = outputDir;
        return target;
    }
    // a record goes under the pack that carries it; an asset that is a file of
    // its own keeps the folder it lies in, so the output mirrors the install.
    // A file lying in the root of the installation has no folder to keep, and
    // is named after itself rather than dropped into one bucket per kind
    std::filesystem::path container = asset.chunk.empty() ? asset.file.parent_path() : std::filesystem::path();
    if (container.is_absolute()) {
        // a key is spelled relative to the installation, but nothing stops a
        // caller from naming a file outright; appending an absolute path
        // would throw the output folder away and write over the installation
        container = container.relative_path();
    }
    if (container.empty()) {
        container = file::fromUtf8(file::safeFileName(file::toUtf8(asset.file.filename())));
    }
    target.directory = outputDir / container / file::fromUtf8(assetKindName(asset.kind));
    return target;
}

ExportPlan planExport(const ExportRequest& request, const ExportContext& context)
{
    ExportPlan plan;
    plan.outputDir = request.options.outputDir;
    plan.layout = request.layout;
    plan.entries.reserve(request.assets.size());

    std::unordered_map<std::string, size_t> taken; // collision key -> index into plan.entries
    for (const AssetRef& requested : request.assets) {
        ExportPlanEntry line;
        line.asset = resolveAsset(requested, context);
        line.target = exportTargetFor(line.asset, plan.outputDir, plan.layout);
        const std::string rawName = line.target.baseName;

        // compared the way two assets without a collision would end up: cut to
        // the path budget, no suffix. Checking against this - rather than the
        // bare exportTargetFor() answer - is what catches two names distinct
        // enough on their own but identical once both are cut to the same
        // length, the way two long chunk names in one flat folder are
        line.target.baseName = capToPathBudget(rawName, line.target.directory, {});
        if (const auto found = taken.find(collisionKey(line.target)); found != taken.end()) {
            const std::string suffix = collisionSuffix(line.asset);
            line.target.baseName = capToPathBudget(rawName + suffix, line.target.directory, suffix);
            line.renamed = true;
            line.warning = "renamed " + line.asset.toString() +
                           " to avoid a name already taken: " + file::toUtf8(line.target.file(""));
            ++plan.collisions;
        }
        taken.emplace(collisionKey(line.target), plan.entries.size());
        plan.entries.push_back(std::move(line));
    }
    return plan;
}

json::Value planToJson(const ExportPlan& plan)
{
    json::Value entries = json::Value::array();
    for (const ExportPlanEntry& line : plan.entries) {
        json::Value item = json::Value::object();
        item.set("asset", line.asset.toString());
        item.set("kind", assetKindName(line.asset.kind));
        item.set("path", file::toUtf8(line.target.file("")));
        item.set("renamed", line.renamed);
        if (!line.warning.empty()) {
            item.set("warning", line.warning);
        }
        entries.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("outputDir", file::toUtf8(plan.outputDir));
    out.set("layout", exportLayoutName(plan.layout));
    out.set("collisions", plan.collisions);
    out.set("entries", std::move(entries));
    return out;
}

Result<ExportReport> exportAssets(const ExportRequest& request, const ExporterRegistry& registry,
                                  const ExportContext& context, const ProgressCallback& progress,
                                  const CancelToken* cancel)
{
    ExportReport report;
    report.outputDir = request.options.outputDir;
    report.gameRoot = context.gameRoot;
    report.layout = request.layout;
    report.options = request.options;
    report.totals.assets = request.assets.size();
    if (report.outputDir.empty()) {
        return Error("the export names no output folder");
    }
    if (const Status status = file::ensureDirectory(report.outputDir); !status) {
        return status.error();
    }

    const ExportPlan plan = planExport(request, context);
    const Clock::time_point started = Clock::now();
    report.startedAt = isoTime(started);
    const size_t total = request.assets.size();
    const auto share = [total](size_t index, float within) {
        return total == 0 ? 1.0f : (static_cast<float>(index) + within) / static_cast<float>(total);
    };

    for (size_t index = 0; index < total; ++index) {
        if (cancel != nullptr && cancel->cancelled()) {
            report.cancelled = true;
            break;
        }
        const ExportPlanEntry& planned = plan.entries[index];
        const AssetRef& asset = planned.asset;
        const std::string label = asset.name.empty() ? asset.toString() : asset.name;
        if (progress) {
            progress({share(index, 0.0f), label});
        }

        ExportEntry line;
        line.asset = asset;
        line.kind = asset.kind;
        if (planned.renamed) {
            line.warnings.push_back(planned.warning);
        }
        const std::vector<IExporter*> exporters = registry.exportersFor(asset);
        if (exporters.empty()) {
            line.status = ExportStatus::Skipped;
            line.message = std::string("no exporter for ") + assetKindName(asset.kind);
            if (const char* task = plannedExporterTask(asset.kind); task != nullptr) {
                line.message += " (planned: ";
                line.message += task;
                line.message += ")";
            }
        } else {
            const ExportTarget& target = planned.target;
            const auto count = static_cast<float>(exporters.size());
            const CancelToken idle;
            for (size_t slot = 0; slot < exporters.size(); ++slot) {
                IExporter* exporter = exporters[slot];
                // always a callable: an exporter reports without asking
                // whether anyone listens
                const ProgressCallback inner = [&progress, &share, index, slot, count,
                                                &label](const JobProgress& step) {
                    if (!progress) {
                        return;
                    }
                    const float within = (static_cast<float>(slot) + step.fraction) / count;
                    progress({share(index, within), step.message.empty() ? label : label + ": " + step.message});
                };
                Result<ExportOutput> output =
                    exporter->run(asset, target, request.options, context, inner, cancel != nullptr ? *cancel : idle);
                if (!output) {
                    line.status = ExportStatus::Failed;
                    line.message =
                        line.message.empty() ? output.error().message : line.message + "; " + output.error().message;
                    continue;
                }
                line.exporters.push_back(exporter->name());
                for (const std::filesystem::path& written : output->written) {
                    line.files.push_back(relativeToOutput(written, report.outputDir));
                }
                line.bytes += output->bytes;
                for (std::string& warning : output->warnings) {
                    line.warnings.push_back(std::move(warning));
                }
            }
        }

        switch (line.status) {
        case ExportStatus::Ok: ++report.totals.ok; break;
        case ExportStatus::Failed: ++report.totals.failed; break;
        case ExportStatus::Skipped: ++report.totals.skipped; break;
        }
        report.totals.files += line.files.size();
        report.totals.bytes += line.bytes;
        report.entries.push_back(std::move(line));
        if (progress) {
            progress({share(index, 1.0f), label});
        }
        if (cancel != nullptr && cancel->cancelled()) {
            report.cancelled = true;
            break;
        }
    }

    report.totals.notRun = total - report.entries.size();
    const Clock::time_point finished = Clock::now();
    report.finishedAt = isoTime(finished);
    report.durationSeconds = std::chrono::duration<double>(finished - started).count();
    if (const Status status = writeReport(report.reportFile(), report); !status) {
        return status.error();
    }
    log::info("export", "{} assets: {} ok, {} failed, {} skipped -> {}", report.totals.assets, report.totals.ok,
              report.totals.failed, report.totals.skipped, file::toUtf8(report.outputDir));
    return report;
}

std::future<Result<ExportReport>> submitExport(JobSystem& jobs, ExportRequest request, const ExporterRegistry& registry,
                                               const ExportContext& context, ProgressCallback progress,
                                               std::shared_ptr<CancelToken> cancel)
{
    return jobs.submit(JobPriority::Normal, nullptr,
                       [request = std::move(request), &registry, &context, progress = std::move(progress),
                        cancel = std::move(cancel)]() -> Result<ExportReport> {
                           return exportAssets(request, registry, context, progress, cancel.get());
                       });
}

json::Value reportToJson(const ExportReport& report)
{
    json::Value entries = json::Value::array();
    for (const ExportEntry& line : report.entries) {
        json::Value item = json::Value::object();
        item.set("asset", line.asset.toString());
        item.set("name", line.asset.name);
        item.set("kind", assetKindName(line.kind));
        item.set("status", exportStatusName(line.status));
        if (!line.exporters.empty()) {
            item.set("exporters", stringArray(line.exporters));
        }
        if (!line.files.empty()) {
            item.set("files", stringArray(line.files));
        }
        item.set("bytes", line.bytes);
        if (!line.message.empty()) {
            item.set("message", line.message);
        }
        if (!line.warnings.empty()) {
            item.set("warnings", stringArray(line.warnings));
        }
        entries.push(std::move(item));
    }

    json::Value totals = json::Value::object();
    totals.set("assets", report.totals.assets);
    totals.set("ok", report.totals.ok);
    totals.set("failed", report.totals.failed);
    totals.set("skipped", report.totals.skipped);
    totals.set("notRun", report.totals.notRun);
    totals.set("files", report.totals.files);
    totals.set("bytes", report.totals.bytes);

    json::Value out = json::Value::object();
    out.set("tool", kProductName);
    out.set("version", kVersionString);
    out.set("gameRoot", file::toUtf8(report.gameRoot));
    out.set("outputDir", file::toUtf8(report.outputDir));
    out.set("layout", exportLayoutName(report.layout));
    out.set("options", optionsToJson(report.options));
    out.set("startedAt", report.startedAt);
    out.set("finishedAt", report.finishedAt);
    out.set("durationSeconds", report.durationSeconds);
    out.set("cancelled", report.cancelled);
    out.set("totals", std::move(totals));
    out.set("entries", std::move(entries));
    return out;
}

Result<ExportReport> reportFromJson(const json::Value& value)
{
    if (!value.isObject() || !value.get("entries").isArray()) {
        return Error("this is no export report");
    }
    ExportReport report;
    report.gameRoot = file::fromUtf8(value.get("gameRoot").asString());
    report.outputDir = file::fromUtf8(value.get("outputDir").asString());
    report.layout = exportLayoutFromName(value.get("layout").asString());
    report.options = optionsFromJson(value.get("options"));
    report.options.outputDir = report.outputDir;
    report.startedAt = value.get("startedAt").asString();
    report.finishedAt = value.get("finishedAt").asString();
    report.durationSeconds = value.get("durationSeconds").asNumber();
    report.cancelled = value.get("cancelled").asBool();

    const json::Value& totals = value.get("totals");
    report.totals.assets = static_cast<size_t>(totals.get("assets").asInt());
    report.totals.ok = static_cast<size_t>(totals.get("ok").asInt());
    report.totals.failed = static_cast<size_t>(totals.get("failed").asInt());
    report.totals.skipped = static_cast<size_t>(totals.get("skipped").asInt());
    report.totals.notRun = static_cast<size_t>(totals.get("notRun").asInt());
    report.totals.files = static_cast<size_t>(totals.get("files").asInt());
    report.totals.bytes = static_cast<u64>(totals.get("bytes").asInt());

    for (const json::Value& item : value.get("entries").asArray()) {
        ExportEntry line;
        line.asset = AssetRef::fromString(item.get("asset").asString());
        line.asset.name = item.get("name").asString();
        line.kind = kindFromName(item.get("kind").asString());
        line.asset.kind = line.kind;
        line.status = exportStatusFromName(item.get("status").asString());
        line.exporters = stringArrayOf(item.get("exporters"));
        line.files = stringArrayOf(item.get("files"));
        line.bytes = static_cast<u64>(item.get("bytes").asInt());
        line.message = item.get("message").asString();
        line.warnings = stringArrayOf(item.get("warnings"));
        report.entries.push_back(std::move(line));
    }
    return report;
}

Status writeReport(const std::filesystem::path& file, const ExportReport& report)
{
    if (const Status status = file::ensureDirectory(file.parent_path()); !status) {
        return status;
    }
    return file::writeText(file, json::stringify(reportToJson(report)) + "\n");
}

} // namespace th::exporter
