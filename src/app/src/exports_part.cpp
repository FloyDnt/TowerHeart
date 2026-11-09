#include "exports_part.hpp"

#include <th/core/file.hpp>
#include <th/export/text_exporter.hpp>

#include <algorithm>
#include <iterator>
#include <utility>

namespace th::app {

ExportsPart::ExportsPart(JobsPart& jobs, ProjectPart& project, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &ExportsPart::onJobFinished);
    m_exporters = exporter::defaultExporters();
}

void ExportsPart::onJobFinished(quint64 id)
{
    if (id == m_exportJob) {
        adoptExport(id);
    }
}

void ExportsPart::exportAssets(std::vector<AssetRef> assets, exporter::ExportOptions options,
                               exporter::ExportLayout layout, bool installationText)
{
    if ((assets.empty() && !installationText) || options.outputDir.empty() || !m_project.file()) {
        return;
    }
    m_jobs.cancel(m_exportJob);
    auto slot = std::make_shared<ExportSlot>();
    m_exportSlot = slot;
    ExportJob job;
    job.request.assets = std::move(assets);
    job.request.options = std::move(options);
    job.request.layout = layout;
    const auto count = static_cast<qulonglong>(job.request.assets.size());
    job.catalog = m_project.sharedCatalog();
    job.gameRoot = m_project.file()->gameRoot;
    job.cacheFile = m_project.file()->cacheDir / kTemplateIndexCacheName;
    job.needsTemplates = std::any_of(job.request.assets.begin(), job.request.assets.end(),
                                     [](const AssetRef& asset) { return asset.kind == AssetKind::Map; });
    job.installationText = installationText;
    m_exportJob = m_jobs.runTracked(
        installationText ? QStringLiteral("Exporting the text of the installation")
                         : QStringLiteral("Exporting %1 assets").arg(count),
        [this, job = std::move(job), slot](const JobsPart::JobProgress& progress, const CancelToken& cancel) mutable {
            return runExport(job, *slot, progress, cancel);
        });
}

Status ExportsPart::runExport(ExportJob& job, ExportSlot& slot, const JobsPart::JobProgress& progress,
                              const CancelToken& cancel)
{
    exporter::ExportContext context;
    context.gameRoot = job.gameRoot;
    context.packs = &m_project.packs();
    context.catalog = job.catalog.get();
    // the application already builds and caches this index to open a
    // map of its own; sharing it here is what keeps a map export from
    // the browser or File -> Export from indexing the installation a
    // second time (the export side already hands a shared index
    // straight back - see ExportContext::templateIndex())
    if (job.needsTemplates && job.catalog) {
        const Result<std::shared_ptr<const map::TemplateIndex>> templates = m_project.templateIndexFor(
            job.catalog, job.cacheFile,
            [&progress](float /*fraction*/, const std::string& message) { progress(0.0f, message); }, cancel);
        if (templates) {
            context.templates = *templates;
        }
    }
    if (job.installationText) {
        Result<std::vector<AssetRef>> text = exporter::textAssets(context);
        if (!text) {
            return Status(text.error());
        }
        job.request.assets.insert(job.request.assets.end(), std::make_move_iterator(text->begin()),
                                  std::make_move_iterator(text->end()));
    }
    Result<exporter::ExportReport> report = exporter::exportAssets(
        job.request, m_exporters, context,
        [&progress](const th::JobProgress& step) { progress(step.fraction, step.message); }, &cancel);
    if (!report) {
        return Status(report.error());
    }
    slot.report = std::make_shared<exporter::ExportReport>(std::move(*report));
    return Status::success();
}

void ExportsPart::exportWhenReady(const AssetRef& ref, exporter::ExportOptions options, exporter::ExportLayout layout)
{
    if (const project::Catalog* catalog = m_project.catalog()) {
        const project::AssetEntry* entry = catalog->find(ref);
        if (entry == nullptr) {
            emit exportFailed(QStringLiteral("no asset %1 in the catalog").arg(QString::fromStdString(ref.toString())));
            return;
        }
        exportAssets({catalog->refOf(*entry)}, std::move(options), layout, false);
        return;
    }
    m_pendingExportRef = ref;
    m_pendingExportOptions = std::move(options);
    m_pendingExportLayout = layout;
}

void ExportsPart::exportHeld()
{
    if (m_pendingExportRef) {
        const AssetRef ref = *m_pendingExportRef;
        exporter::ExportOptions options = std::move(m_pendingExportOptions);
        const exporter::ExportLayout layout = m_pendingExportLayout;
        m_pendingExportRef.reset();
        exportWhenReady(ref, std::move(options), layout);
    }
}

void ExportsPart::adoptExport(quint64 id)
{
    m_exportJob = 0;
    const std::shared_ptr<ExportSlot> slot = std::move(m_exportSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info) {
        return;
    }
    if (info->state == JobState::Cancelled) {
        emit statusMessage(QStringLiteral("Export stopped"), 6000);
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->report) {
        emit statusMessage(info->message.empty()
                               ? QStringLiteral("The export produced nothing")
                               : QStringLiteral("Export failed: %1").arg(QString::fromStdString(info->message)),
                           10000);
        emit exportFailed(info->message.empty() ? QStringLiteral("the export produced nothing")
                                                : QString::fromStdString(info->message));
        return;
    }
    m_exportReport = slot->report;
    const exporter::ExportTotals& totals = m_exportReport->totals;
    emit statusMessage(QStringLiteral("Exported %1 of %2 assets (%3 failed, %4 skipped) - %5")
                           .arg(static_cast<qulonglong>(totals.ok))
                           .arg(static_cast<qulonglong>(totals.assets))
                           .arg(static_cast<qulonglong>(totals.failed))
                           .arg(static_cast<qulonglong>(totals.skipped))
                           .arg(QString::fromStdString(file::toUtf8(m_exportReport->reportFile()))),
                       15000);
    emit exportFinished();
}

} // namespace th::app
