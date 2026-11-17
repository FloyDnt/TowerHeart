#include "edits_part.hpp"

#include <th/core/file.hpp>
#include <th/core/log.hpp>

#include <algorithm>

namespace th::app {
namespace {

constexpr const char* kCancelledMessage = JobsPart::kCancelledMessage;

/// The open map read from the bytes a step made; left empty when they do not
/// parse, and the map is then read again the long way, which reports why.
void parseStepMap(const std::shared_ptr<const Bytes>& bytes, const std::filesystem::path& path, EditsPart::StepMap& out)
{
    if (Result<map::Map> parsed = map::parseMap(*bytes, path); parsed) {
        auto scripts = std::make_shared<const map::MapScriptIndex>(map::MapScriptIndex::build(*parsed));
        out.calls = map::buildScriptCalls(*parsed, *scripts);
        out.scripts = std::move(scripts);
        out.map = std::make_shared<const map::Map>(std::move(*parsed));
        out.bytes = bytes;
    }
}

/// The pack the window reads for a file whose session holds new pictures: the
/// file as installed with those pictures (lab::sessionPictures), the rest of
/// the session left out, so a template edited in the pack still shows as
/// installed; null when the session holds no texture edit.
std::shared_ptr<const container::Pack> picturesPack(const lab::EditSession& session, const std::filesystem::path& path)
{
    if (!lab::holdsTextureEdits(session)) {
        return nullptr;
    }
    Result<Bytes> bytes = lab::sessionPictures(session);
    Result<container::Pack> pack =
        bytes ? container::Pack::fromMemory(std::move(*bytes), path) : Result<container::Pack>(bytes.error());
    if (!pack) {
        log::error("edit", "{}: the pictures of the session are not shown: {}", file::toUtf8(path),
                   pack.error().message);
        return nullptr;
    }
    return std::make_shared<const container::Pack>(std::move(*pack));
}

} // namespace

EditsPart::EditsPart(JobsPart& jobs, ProjectPart& project, QObject* parent)
    : QObject(parent), m_jobs(jobs), m_project(project)
{
    connect(&m_jobs, &JobsPart::jobFinished, this, &EditsPart::onJobFinished);
}

void EditsPart::onJobFinished(quint64 id)
{
    if (const auto edit = m_editJobs.find(id); edit != m_editJobs.end()) {
        const std::string file = edit->second;
        m_editJobs.erase(edit);
        adoptEdit(file, id);
        return;
    }
    if (id == m_saveJob) {
        adoptSave(id);
    }
}

EditSessions::Session EditsPart::session(const std::filesystem::path& file) const
{
    return m_edits.find(m_project.editKey(file));
}

bool EditsPart::busy() const
{
    if (m_saveJob != 0) {
        return true;
    }
    return std::any_of(m_editQueues.begin(), m_editQueues.end(),
                       [](const auto& entry) { return entry.second.job != 0 || !entry.second.waiting.empty(); });
}

void EditsPart::apply(const std::filesystem::path& file, lab::EditRequest request)
{
    if (!m_project.file()) {
        return;
    }
    queueEdit(m_project.editKey(file), EditOp{EditSessions::StepKind::Apply, std::move(request)});
}

void EditsPart::applyBatch(const std::filesystem::path& file, std::string label, std::vector<lab::EditRequest> requests)
{
    if (!m_project.file() || requests.empty()) {
        return;
    }
    EditOp op;
    op.kind = EditSessions::StepKind::Apply;
    op.label = std::move(label);
    op.batch = std::move(requests);
    queueEdit(m_project.editKey(file), std::move(op));
}

void EditsPart::undo(const std::string& file)
{
    queueEdit(file, EditOp{EditSessions::StepKind::Undo, {}});
}

void EditsPart::redo(const std::string& file)
{
    queueEdit(file, EditOp{EditSessions::StepKind::Redo, {}});
}

void EditsPart::queueEdit(const std::string& file, EditOp op)
{
    if (!m_project.file() || file.empty()) {
        return;
    }
    m_editQueues[file].waiting.push_back(std::move(op));
    startNextEdit(file);
}

lab::TemplateLookup EditsPart::templateLookup() const
{
    // the index is immutable once built, so the worker reads it without the lock
    const std::shared_ptr<const map::TemplateIndex> index = m_project.templateIndex();
    if (!index) {
        return {};
    }
    return [index](u32 id) -> std::optional<lab::TemplateFacts> {
        const map::ObjectTemplate* found = index->find(id);
        if (found == nullptr) {
            return std::nullopt;
        }
        lab::TemplateFacts facts;
        facts.id = found->id;
        facts.flag = found->flag;
        facts.name = found->name;
        return facts;
    };
}

void EditsPart::startNextEdit(const std::string& file)
{
    const auto found = m_editQueues.find(file);
    // a save reads the sessions, so the steps wait for it to end
    if (found == m_editQueues.end() || found->second.job != 0 || found->second.waiting.empty() || m_saveJob != 0 ||
        !m_project.file()) {
        return;
    }
    EditQueue& queue = found->second;
    const EditOp op = std::move(queue.waiting.front());
    queue.waiting.pop_front();
    auto slot = std::make_shared<EditSlot>();
    slot->kind = op.kind;
    slot->request = op.request;
    slot->batch = op.batch;
    queue.slot = slot;
    // a step of the open map is parsed here as well, so the scene can follow
    // it in place: the parse is a few milliseconds, the build of a scene reads
    // every model of the map again
    const bool openMap = !m_openMap.empty() && m_openMap == file;
    EditSessions::StepRequest step;
    step.base = m_edits.find(file);
    step.relative = file::fromUtf8(file);
    step.path = m_project.file()->gameRoot / step.relative;
    step.kind = op.kind;
    step.request = op.request;
    step.templates = templateLookup();
    step.label = op.label;
    step.batch = op.batch;
    const QString verb = op.kind == EditSessions::StepKind::Apply  ? QStringLiteral("Editing")
                         : op.kind == EditSessions::StepKind::Undo ? QStringLiteral("Undoing an edit of")
                                                                   : QStringLiteral("Redoing an edit of");
    // the bytes of a 50 MB pack are copied by every edit, which is why the
    // step runs here and not on the interface thread
    queue.job = m_jobs.runTracked(
        QStringLiteral("%1 %2").arg(verb, QString::fromStdString(file::toUtf8(step.relative.filename()))),
        [step, slot, openMap](const JobsPart::JobProgress& progress, const CancelToken&) {
            progress(0.1f, "setting the field");
            Result<EditSessions::StepResult> result = EditSessions::step(step);
            if (!result) {
                return Status(result.error());
            }
            // a new entity is parsed as well: the scene follows it in place
            // when it holds the model already
            const bool added = !result->edit.isBatch() && result->edit.request.kind == lab::EditRequest::Kind::Add;
            if (openMap && (EditSessions::mapStepsOf(result->edit, step.kind) || added)) {
                progress(0.6f, "reading the map");
                parseStepMap(result->session.sharedBytes(), step.path, *slot->map);
            }
            if ((step.base && lab::holdsTextureEdits(*step.base)) || lab::holdsTextureEdits(result->session)) {
                progress(0.8f, "reading the pictures");
                slot->shown = picturesPack(result->session, step.path);
            }
            slot->result = std::move(*result);
            progress(1.0f, "done");
            return Status::success();
        });
    m_editJobs[queue.job] = file;
}

void EditsPart::adoptEdit(const std::string& file, quint64 id)
{
    const auto found = m_editQueues.find(file);
    if (found == m_editQueues.end() || found->second.job != id) {
        return; // the edits of the file were discarded meanwhile
    }
    EditQueue& queue = found->second;
    const std::shared_ptr<EditSlot> slot = std::move(queue.slot);
    queue.job = 0;
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (!info || info->state == JobState::Cancelled) {
        startNextEdit(file);
        return;
    }
    if (info->state == JobState::Failed || !slot || !slot->result) {
        refuseEdit(file, *info, slot);
        startNextEdit(file);
        return;
    }
    EditSessions::StepResult& result = *slot->result;
    m_edits.adopt(file, std::make_shared<const lab::EditSession>(std::move(result.session)), slot->kind);
    if (slot->shown) {
        showPack(file, *slot->shown);
    }
    announceEdit(file, result.edit, slot->kind);
    emit editsChanged(QString::fromStdString(file));
    // the scene of the open map follows the step, then the string tables of
    // the file: the grid, the quests and the lines of the inspector read the
    // new text
    emit stepLanded(file, result.edit, slot->kind, slot->map);
    emit bytesChanged(file);
    startNextEdit(file);
}

void EditsPart::refuseEdit(const std::string& file, const JobInfo& info, const std::shared_ptr<EditSlot>& slot)
{
    const QString message =
        info.message.empty() ? QStringLiteral("the edit produced nothing") : QString::fromStdString(info.message);
    log::error("edit", "{}: {}", file, message.toStdString());
    if (slot) {
        emit stepRefused(file, slot->batch.empty() ? std::vector<lab::EditRequest>{slot->request} : slot->batch);
    }
    emit editFailed(QString::fromStdString(file), message);
    if (slot && slot->kind != EditSessions::StepKind::Apply) {
        // the undo stack moved before the session refused: it is built
        // again from what the sessions hold
        emit editHistoryReset();
    }
}

void EditsPart::announceEdit(const std::string& file, const lab::SessionEdit& edit, EditSessions::StepKind kind)
{
    const QString key = QString::fromStdString(file);
    const QString label = QString::fromStdString(edit.label());
    switch (kind) {
    case EditSessions::StepKind::Apply:
        if (edit.isBatch()) {
            log::info("edit", "{}: {}, {} requests", file, edit.label(), edit.parts.size());
            for (const lab::SessionEdit& part : edit.parts) {
                log::info("edit", "{}:   {} {} -> {}", file, part.label(), part.result.oldValue, part.result.newValue);
            }
        } else {
            log::info("edit", "{}: {} {} -> {}", file, edit.label(), edit.result.oldValue, edit.result.newValue);
        }
        // the derived fields the edit left as stored go to the Console
        for (const std::string& warning : edit.result.warnings) {
            log::warning("edit", "{}: {}", file, warning);
        }
        emit editApplied(key, label);
        break;
    case EditSessions::StepKind::Undo:
        log::info("edit", "{}: undone {}", file, edit.label());
        emit editUndone(key, label);
        break;
    case EditSessions::StepKind::Redo:
        log::info("edit", "{}: redone {}", file, edit.label());
        emit editRedone(key, label);
        break;
    }
}

void EditsPart::saveAsMod(const std::filesystem::path& folder)
{
    if (!m_project.file()) {
        return;
    }
    if (m_saveJob != 0) {
        emit editsSaveFailed(QStringLiteral("a save is already under way"));
        return;
    }
    if (std::any_of(m_editQueues.begin(), m_editQueues.end(),
                    [](const auto& entry) { return entry.second.job != 0 || !entry.second.waiting.empty(); })) {
        emit editsSaveFailed(QStringLiteral("an edit is still being applied; save once it is done"));
        return;
    }
    const std::filesystem::path gameRoot = m_project.file()->gameRoot;
    if (file::liesUnder(folder, gameRoot)) {
        emit editsSaveFailed(
            QStringLiteral("%1 lies inside the game folder %2; the tool never writes into the game, "
                           "so the mod goes elsewhere and is carried in by hand")
                .arg(QString::fromStdString(file::toUtf8(folder)), QString::fromStdString(file::toUtf8(gameRoot))));
        return;
    }
    auto slot = std::make_shared<SaveSlot>();
    slot->folder = folder;
    for (const std::string& file : m_edits.dirtyFiles()) {
        slot->sessions.emplace_back(file, m_edits.find(file));
    }
    if (slot->sessions.empty()) {
        emit editsSaveFailed(QStringLiteral("no edited file holds edits a mod folder does not hold already"));
        return;
    }
    m_saveSlot = slot;
    m_saveJob =
        m_jobs.runTracked(QStringLiteral("Saving a mod folder"),
                          [slot, gameRoot](const JobsPart::JobProgress& progress, const CancelToken& cancel) {
                              for (size_t i = 0; i < slot->sessions.size(); ++i) {
                                  if (cancel.cancelled()) {
                                      return Status(Error(kCancelledMessage));
                                  }
                                  const auto& [file, session] = slot->sessions[i];
                                  progress(static_cast<float>(i) / static_cast<float>(slot->sessions.size()), file);
                                  Result<lab::SavedMod> saved = lab::saveAsMod(*session, slot->folder, gameRoot);
                                  if (!saved) {
                                      return Status(saved.error());
                                  }
                                  slot->saved.push_back(std::move(*saved));
                              }
                              progress(1.0f, "done");
                              return Status::success();
                          });
}

void EditsPart::cancelSave()
{
    m_jobs.cancel(m_saveJob);
    m_saveJob = 0;
    m_saveSlot.reset();
}

void EditsPart::adoptSave(quint64 id)
{
    m_saveJob = 0;
    const std::shared_ptr<SaveSlot> slot = std::move(m_saveSlot);
    const std::optional<JobInfo> info = m_jobs.registry().find(id);
    if (info && info->state == JobState::Finished && slot && slot->saved.size() == slot->sessions.size()) {
        QStringList files;
        for (size_t i = 0; i < slot->sessions.size(); ++i) {
            // a session the save read is the one the file still holds: no step
            // runs while a save does
            if (m_edits.find(slot->sessions[i].first) == slot->sessions[i].second) {
                m_edits.markSaved(slot->sessions[i].first);
            }
            files << QString::fromStdString(file::toUtf8(slot->saved[i].file.lexically_relative(slot->folder)));
        }
        log::info("edit", "saved {} edited files into {}", files.size(), file::toUtf8(slot->folder));
        emit editsChanged(QString());
        emit editsSaved(files, QString::fromStdString(file::toUtf8(slot->folder)));
    } else if (info && info->state != JobState::Cancelled) {
        const QString message =
            info->message.empty() ? QStringLiteral("the save wrote nothing") : QString::fromStdString(info->message);
        log::error("edit", "save as a mod folder: {}", message.toStdString());
        emit editsSaveFailed(message);
    }
    // the steps asked for while the save ran
    std::vector<std::string> waiting;
    for (const auto& [file, queue] : m_editQueues) {
        if (!queue.waiting.empty()) {
            waiting.push_back(file);
        }
    }
    for (const std::string& file : waiting) {
        startNextEdit(file);
    }
}

void EditsPart::discard(const std::string& file)
{
    if (const auto found = m_editQueues.find(file); found != m_editQueues.end()) {
        m_jobs.cancel(found->second.job);
        m_editQueues.erase(found);
    }
    if (!m_edits.find(file)) {
        return;
    }
    m_edits.discard(file);
    showPack(file, nullptr);
    log::info("edit", "{}: the edits were discarded", file);
    emit editHistoryReset();
    emit editsChanged(QString::fromStdString(file));
    // the open map reads the file again, then the string tables of it
    emit sessionDropped(file);
    emit bytesChanged(file);
}

void EditsPart::showPack(const std::string& file, std::shared_ptr<const container::Pack> pack)
{
    if (!m_project.file()) {
        return;
    }
    const std::filesystem::path path = m_project.file()->gameRoot / file::fromUtf8(file);
    const bool shown = m_project.packs().shows(path);
    const bool changed = shown || pack;
    m_project.packs().show(path, std::move(pack));
    if (changed) {
        emit picturesChanged(file);
    }
}

void EditsPart::discardAll()
{
    for (auto& [file, queue] : m_editQueues) {
        m_jobs.cancel(queue.job);
    }
    m_editQueues.clear();
    m_editJobs.clear();
    if (m_edits.empty()) {
        return;
    }
    const bool mapEdited = !m_openMap.empty() && m_edits.find(m_openMap) != nullptr;
    std::vector<std::string> files;
    for (const EditSessions::Session& session : m_edits.sessions()) {
        if (session) {
            files.push_back(file::toUtf8(session->relativePath()));
        }
    }
    m_edits.clear();
    for (const std::string& file : files) {
        showPack(file, nullptr);
        emit bytesChanged(file);
    }
    emit editHistoryReset();
    emit editsChanged(QString());
    if (mapEdited) {
        emit sessionDropped(m_openMap);
    }
}

} // namespace th::app
