#pragma once

#include "project_part.hpp"

#include <th/core/asset.hpp>
#include <th/export/export_job.hpp>

#include <QObject>
#include <QString>

#include <memory>
#include <optional>
#include <vector>

namespace th::app {

/// The exports of the application: one at a time on a worker (a row in Jobs,
/// with progress and a cancel button), with the exporters this build carries,
/// the report of the last one, and the export of the --export switch held back
/// until the catalog can resolve its key. A part of AppContext.
class ExportsPart : public QObject
{
    Q_OBJECT
public:
    ExportsPart(JobsPart& jobs, ProjectPart& project, QObject* parent = nullptr);

    /// Writes the assets into `options.outputDir` on the worker pool. The
    /// outcome reaches the status bar together with the path of report.json. A
    /// second call replaces the export that is running.
    ///
    /// When `assets` names a map, the job shares the application's own
    /// template index with the export instead of building a second one of the
    /// installation - the same index a map document already keeps cached.
    ///
    /// `installationText` adds the text of the installation - the string
    /// tables, the quests, the XML blocks of the packs - which is no record of
    /// the catalog and is listed by the job itself, since reading the tables
    /// of 192 packs is no work for the interface thread.
    void exportAssets(std::vector<AssetRef> assets, exporter::ExportOptions options, exporter::ExportLayout layout,
                      bool installationText);
    /// The same, for one asset named by a key rather than resolved already:
    /// held back until there is a catalog to resolve it against. Entry point of
    /// the --export switch.
    void exportWhenReady(const AssetRef& ref, exporter::ExportOptions options, exporter::ExportLayout layout);
    /// The export held back for the catalog, now that it is in.
    void exportHeld();

    /// The exporters this build carries, shared by every export.
    [[nodiscard]] const exporter::ExporterRegistry& exporters() const { return m_exporters; }
    /// The report of the last finished export, or null.
    [[nodiscard]] const std::shared_ptr<const exporter::ExportReport>& report() const { return m_exportReport; }

signals:
    /// An export finished; the report says what came of it.
    void exportFinished();
    /// An export failed; "Export stopped" (the user cancelled it) is neither
    /// this nor exportFinished() and stays a status bar line only.
    void exportFailed(const QString& message);
    void statusMessage(const QString& message, int timeoutMs);

private:
    /// Result slot of the export job, read on the UI thread after the job
    /// reports itself finished.
    struct ExportSlot
    {
        std::shared_ptr<exporter::ExportReport> report;
    };

    /// What one export job is asked: the request, and where the template
    /// index of a map and the text of the installation come from.
    struct ExportJob
    {
        exporter::ExportRequest request;
        std::shared_ptr<const project::Catalog> catalog;
        std::filesystem::path gameRoot;
        std::filesystem::path cacheFile;
        bool needsTemplates = false;
        bool installationText = false;
    };

    void onJobFinished(quint64 id);
    /// The work of the export job on the worker.
    Status runExport(ExportJob& job, ExportSlot& slot, const JobsPart::JobProgress& progress,
                     const CancelToken& cancel);
    void adoptExport(quint64 id);

    JobsPart& m_jobs;
    ProjectPart& m_project;
    exporter::ExporterRegistry m_exporters;
    std::shared_ptr<const exporter::ExportReport> m_exportReport;
    std::shared_ptr<ExportSlot> m_exportSlot;
    u64 m_exportJob = 0;
    /// A --export switch waiting for the catalog.
    std::optional<AssetRef> m_pendingExportRef;
    exporter::ExportOptions m_pendingExportOptions;
    exporter::ExportLayout m_pendingExportLayout = exporter::ExportLayout::Mirror;
};

} // namespace th::app
