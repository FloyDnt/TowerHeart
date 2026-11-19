#include "window_part.hpp"

#include <th/core/file.hpp>

#include <utility>

namespace th::app {

WindowPart::WindowPart(JobsPart& jobs, ProjectPart& project, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &WindowPart::onJobFinished);
}

void WindowPart::onJobFinished(quint64 id)
{
    if (id == m_job) {
        adoptWindow(id);
    }
}

void WindowPart::openWindow(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    if (!m_project.file()) {
        return;
    }
    const std::shared_ptr<const project::Catalog> catalog = m_project.sharedCatalog();
    if (!catalog) {
        m_project.holdForCatalog(ref); // opened as soon as the catalog arrives
        return;
    }
    const project::AssetEntry* entry = catalog->find(ref);
    if (entry == nullptr || entry->kind != AssetKind::Layout) {
        emit windowFailed(QStringLiteral("no window %1 in the catalog").arg(QString::fromStdString(ref.toString())));
        return;
    }
    auto slot = std::make_shared<WindowSlot>();
    slot->ref = catalog->refOf(*entry);
    WindowSource source;
    source.pack = entry->file;
    source.chunk = slot->ref.chunk;
    source.gameRoot = m_project.file()->gameRoot;
    source.open = [this](const std::filesystem::path& path) { return m_project.packs().open(path); };
    m_jobs.cancel(m_job);
    m_slot = slot;
    m_job = m_jobs.runTracked(
        QStringLiteral("Opening %1").arg(QString::fromStdString(slot->ref.name)),
        [this, source, slot, catalog](const JobsPart::JobProgress& progress, const CancelToken& cancel) mutable {
            progress(0.2f, "reading the window and its pictures");
            source.chunks = m_project.chunkIndexFor(catalog);
            auto window = std::make_shared<OpenWindow>();
            if (Status status = readWindow(source, *window); !status) {
                return status;
            }
            if (cancel.cancelled()) {
                return Status(Error(JobsPart::kCancelledMessage));
            }
            slot->window = std::move(window);
            progress(1.0f, "done");
            return Status::success();
        });
}

void WindowPart::cancelWindow()
{
    m_jobs.cancel(m_job);
    m_job = 0;
    m_slot.reset();
}

void WindowPart::closeWindow()
{
    cancelWindow();
    if (!m_window) {
        return;
    }
    emit windowLeaving();
    m_window.reset();
    m_windowRef.reset();
    emit windowClosed();
}

void WindowPart::adoptWindow(quint64 id)
{
    m_job = 0;
    const std::shared_ptr<WindowSlot> slot = std::move(m_slot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->window) {
        emit windowFailed(info->message.empty() ? QStringLiteral("the window produced nothing")
                                                : QString::fromStdString(info->message));
        return;
    }
    if (m_window) {
        emit windowLeaving();
    }
    m_window = slot->window;
    m_windowRef = slot->ref;
    emit windowOpened(QString::fromStdString(m_windowRef->name));
}

} // namespace th::app
