#include "window_part.hpp"

#include <th/core/file.hpp>
#include <th/core/strings.hpp>

#include <map>
#include <utility>

namespace th::app {

namespace {

constexpr std::string_view kBasePack = "Interface.prp";
constexpr std::string_view kPatchPack = "Interface Patch.prp";

/// The two interface packs beside the pack of a window.
std::vector<std::filesystem::path> interfacePacks(const std::filesystem::path& pack)
{
    return {pack.parent_path() / std::filesystem::path(kBasePack),
            pack.parent_path() / std::filesystem::path(kPatchPack)};
}

} // namespace

WindowPart::WindowPart(JobsPart& jobs, ProjectPart& project, EditsPart& edits, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project), m_edits(edits)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &WindowPart::onJobFinished);
    connect(&m_edits, &EditsPart::editsChanged, this, &WindowPart::onEditsChanged);
}

void WindowPart::onJobFinished(quint64 id)
{
    if (id == m_job) {
        adoptWindow(id);
    }
}

void WindowPart::onEditsChanged(const QString& file)
{
    if (!m_window || !m_windowRef) {
        return;
    }
    for (const std::filesystem::path& pack : interfacePacks(m_window->packPath)) {
        if (file.isEmpty() || file.toStdString() == m_project.editKey(pack)) {
            readWindowOf(*m_windowRef, true);
            return;
        }
    }
}

WindowSource WindowPart::sourceOf(const std::filesystem::path& file, const std::string& chunk) const
{
    // a pack with a session is read from the bytes of its session
    std::map<std::filesystem::path, EditSessions::Session> sessions;
    for (const std::filesystem::path& pack : interfacePacks(file)) {
        if (EditSessions::Session session = m_edits.session(pack)) {
            sessions.emplace(pack, std::move(session));
        }
    }
    WindowSource source;
    source.pack = file;
    source.chunk = chunk;
    source.gameRoot = m_project.file()->gameRoot;
    ProjectPart* project = &m_project;
    source.open = [project,
                   sessions](const std::filesystem::path& path) -> Result<std::shared_ptr<const container::Pack>> {
        const auto edited = sessions.find(path);
        if (edited == sessions.end()) {
            return project->packs().open(path);
        }
        const ByteSpan bytes = edited->second->bytes();
        Result<container::Pack> pack = container::Pack::fromMemory(Bytes(bytes.begin(), bytes.end()), path);
        if (!pack) {
            return pack.error();
        }
        return std::make_shared<const container::Pack>(std::move(*pack));
    };
    return source;
}

void WindowPart::openWindow(const AssetRef& ref)
{
    m_project.dropHeldAsset();
    readWindowOf(ref, false);
}

void WindowPart::readWindowOf(const AssetRef& ref, bool again)
{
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
    slot->again = again;
    WindowSource source = sourceOf(entry->file, slot->ref.chunk);
    m_jobs.cancel(m_job);
    m_slot = slot;
    const QString verb = again ? QStringLiteral("Reading %1 again") : QStringLiteral("Opening %1");
    m_job = m_jobs.runTracked(
        verb.arg(QString::fromStdString(slot->ref.name)),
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
    if (slot->again && m_window && m_windowRef && *m_windowRef == slot->ref) {
        m_window = slot->window;
        emit windowReread(QString::fromStdString(m_windowRef->name));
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
