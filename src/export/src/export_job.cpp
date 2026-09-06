#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/core/version.hpp>
#include <th/export/export_job.hpp>

#include <chrono>
#include <ctime>
#include <utility>

namespace th::exporter {

namespace {

using Clock = std::chrono::system_clock;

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
    out.set("includeAnimations", options.includeAnimations);
    out.set("textureFormat", options.textureFormat);
    out.set("textureMip", options.textureMip);
    out.set("modelFormat", options.modelFormat);
    out.set("audioFormat", options.audioFormat);
    out.set("videoFormat", options.videoFormat);
    return out;
}

ExportOptions optionsFromJson(const json::Value& value)
{
    ExportOptions options;
    options.overwrite = value.get("overwrite").asBool(options.overwrite);
    options.flipTextures = value.get("flipTextures").asBool(options.flipTextures);
    options.embedTextures = value.get("embedTextures").asBool(options.embedTextures);
    options.includeAnimations = value.get("includeAnimations").asBool(options.includeAnimations);
    options.textureFormat = value.get("textureFormat").asString(options.textureFormat);
    options.textureMip = static_cast<u32>(value.get("textureMip").asInt(options.textureMip));
    options.modelFormat = value.get("modelFormat").asString(options.modelFormat);
    options.audioFormat = value.get("audioFormat").asString(options.audioFormat);
    options.videoFormat = value.get("videoFormat").asString(options.videoFormat);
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
    case AssetKind::Map: return "10.6";
    case AssetKind::Sound:
    case AssetKind::Voice:
    case AssetKind::Speech:
    case AssetKind::Video: return "10.7";
    case AssetKind::Script:
    case AssetKind::Text:
    case AssetKind::Editor: return "10.8";
    default: return nullptr;
    }
}

ExportTarget exportTargetFor(const AssetRef& asset, const std::filesystem::path& outputDir, ExportLayout layout)
{
    ExportTarget target;
    target.baseName = file::safeFileName(asset.chunk.empty() ? file::toUtf8(asset.file.stem()) : asset.chunk);
    if (layout == ExportLayout::Flat) {
        target.directory = outputDir;
        return target;
    }
    // a record goes under the pack that carries it; an asset that is a file of
    // its own keeps the folder it lies in, so the output mirrors the install
    const std::filesystem::path container =
        asset.chunk.empty() ? asset.file.parent_path()
                            : file::fromUtf8(file::safeFileName(file::toUtf8(asset.file.filename())));
    target.directory = outputDir / container / file::fromUtf8(assetKindName(asset.kind));
    return target;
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
        AssetRef asset = request.assets[index];
        if (context.catalog != nullptr) {
            // the key carries kind and name only for display, and a key typed
            // on a command line carries neither: take them from the catalog
            if (const project::AssetEntry* entry = context.catalog->find(asset); entry != nullptr) {
                asset = context.catalog->refOf(*entry);
            }
        }
        const std::string label = asset.name.empty() ? asset.toString() : asset.name;
        if (progress) {
            progress({share(index, 0.0f), label});
        }

        ExportEntry line;
        line.asset = asset;
        line.kind = asset.kind;
        const std::vector<IExporter*> exporters = registry.exportersFor(asset.kind);
        if (exporters.empty()) {
            line.status = ExportStatus::Skipped;
            line.message = std::string("no exporter for ") + assetKindName(asset.kind);
            if (const char* task = plannedExporterTask(asset.kind); task != nullptr) {
                line.message += " (planned: ";
                line.message += task;
                line.message += ")";
            }
        } else {
            const ExportTarget target = exportTargetFor(asset, report.outputDir, request.layout);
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
