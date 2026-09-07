#pragma once

#include <th/core/json.hpp>
#include <th/export/exporter.hpp>

#include <future>
#include <string>
#include <vector>

namespace th::exporter {

/// What one asset came to in a run.
enum class ExportStatus
{
    Ok,
    Failed,
    Skipped // no exporter registered for the kind
};

[[nodiscard]] const char* exportStatusName(ExportStatus status);
/// Reads back what exportStatusName() writes; anything else stays Failed.
[[nodiscard]] ExportStatus exportStatusFromName(std::string_view name);

/// Message an exporter and the pipeline agree on for a stopped run: it ends
/// the job as cancelled instead of failed.
inline constexpr const char* kCancelledMessage = "cancelled";

/// Name of the side-car the pipeline leaves in the output folder.
inline constexpr const char* kReportFileName = "report.json";

/// One line of the report: what happened to one asset.
struct ExportEntry
{
    AssetRef asset;
    AssetKind kind = AssetKind::Unknown;
    ExportStatus status = ExportStatus::Ok;
    std::vector<std::string> exporters; // the ones that produced the files
    std::vector<std::string> files;     // relative to the output folder, forward slashes
    u64 bytes = 0;
    std::string message; // why it failed, or which task will bring the exporter
    std::vector<std::string> warnings;
};

struct ExportTotals
{
    size_t assets = 0; // assets the request named
    size_t ok = 0;
    size_t failed = 0;
    size_t skipped = 0;
    size_t notRun = 0; // left over after a run was stopped
    size_t files = 0;
    u64 bytes = 0;
};

/// A batch to export: which assets, with which options, laid out which way.
struct ExportRequest
{
    std::vector<AssetRef> assets;
    ExportOptions options; // options.outputDir is where the run writes
    ExportLayout layout = ExportLayout::Mirror;
};

/// The result of a run, and what report.json carries.
struct ExportReport
{
    std::filesystem::path outputDir;
    std::filesystem::path gameRoot;
    ExportLayout layout = ExportLayout::Mirror;
    ExportOptions options;
    std::string startedAt;  // ISO 8601 in UTC
    std::string finishedAt; //
    double durationSeconds = 0;
    bool cancelled = false;
    std::vector<ExportEntry> entries;
    ExportTotals totals;

    /// Where report.json of this run went.
    [[nodiscard]] std::filesystem::path reportFile() const;
};

/// Folder and base name one asset lands on. Mirror keeps the shape of the
/// installation - <out>/<pack file>/<kind>/<name> - while Flat drops
/// everything into the output folder; this alone tells nothing of another
/// asset landing on the same name - that is what a plan resolves.
[[nodiscard]] ExportTarget exportTargetFor(const AssetRef& asset, const std::filesystem::path& outputDir,
                                           ExportLayout layout);

/// Task of the plan that is to bring an exporter for that kind, or nullptr
/// when none is planned.
[[nodiscard]] const char* plannedExporterTask(AssetKind kind);

/// One asset's place in a plan: the target after collisions and the path
/// length were settled, and why it moved from the bare exportTargetFor()
/// answer, if it did.
struct ExportPlanEntry
{
    AssetRef asset; // resolved through the catalog, same as a run would use
    ExportTarget target;
    bool renamed = false; // the base name took a collision suffix
    std::string warning;  // set together with renamed
};

/// Every asset of a request, laid out on the output folder ahead of writing
/// anything: what the batch as a whole would produce, not just one asset in
/// isolation. Two assets whose layout and safe name would otherwise land on
/// the same path (compared case-insensitively - Windows does not tell
/// `Attack01` from `attack01`) are told apart deterministically: the first
/// keeps the clean name, the rest take a suffix built from a short hash of
/// their own asset key, so the same request always resolves the same way.
/// The base name is then cut, keeping any such suffix whole, so that
/// `directory / name` never crosses the Windows path limit.
struct ExportPlan
{
    std::filesystem::path outputDir;
    ExportLayout layout = ExportLayout::Mirror;
    std::vector<ExportPlanEntry> entries; // one per request.assets, same order
    size_t collisions = 0;
};

/// Computes the plan a run would follow without reading or writing a single
/// byte - the dry run, and what exportAssets() itself lays out a request on
/// before calling the first exporter.
[[nodiscard]] ExportPlan planExport(const ExportRequest& request, const ExportContext& context);

[[nodiscard]] json::Value planToJson(const ExportPlan& plan);

/// Runs the request: every asset through every exporter the registry holds for
/// its kind, in registration order. The progress callback is called once per
/// asset (and forwards whatever an exporter reports inside its own share), the
/// token is read between assets and handed to the exporters. Writes
/// report.json into the output folder and returns the same report.
[[nodiscard]] Result<ExportReport> exportAssets(const ExportRequest& request, const ExporterRegistry& registry,
                                                const ExportContext& context, const ProgressCallback& progress = {},
                                                const CancelToken* cancel = nullptr);

/// The same run on the worker pool. The registry and the context are borrowed
/// for as long as the job lives, so the caller keeps them alive until the
/// future is ready.
[[nodiscard]] std::future<Result<ExportReport>> submitExport(JobSystem& jobs, ExportRequest request,
                                                             const ExporterRegistry& registry,
                                                             const ExportContext& context, ProgressCallback progress,
                                                             std::shared_ptr<CancelToken> cancel);

[[nodiscard]] json::Value reportToJson(const ExportReport& report);
[[nodiscard]] Result<ExportReport> reportFromJson(const json::Value& value);
[[nodiscard]] Status writeReport(const std::filesystem::path& file, const ExportReport& report);

} // namespace th::exporter
