#pragma once

#include "edit_sessions.hpp"
#include "project_part.hpp"

#include <th/lab/edit_session.hpp>
#include <th/map/map.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>

#include <QObject>
#include <QString>
#include <QStringList>

#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace th::app {

/// The edit sessions of the project and the steps that change them. An edited
/// file is held by its session, created on the first edit and kept until it is
/// discarded or the project closes. A catalog offset holds for the original file
/// alone, so what reads an edited file reads the bytes of its session, by record
/// chunk or entity id. Every step (apply, undo, redo) runs as a job on a copy
/// of the session; the steps of one file run one after another in the order
/// asked, and a save of the mod folder holds them back while it runs. A part of
/// AppContext: the map and the text parts follow the steps through the signals
/// at the end.
class EditsPart : public QObject
{
    Q_OBJECT
public:
    /// The open map parsed from the bytes a step of its session made, in the
    /// step's own job, so the scene can follow it in place: empty when the step
    /// is no step the scene follows, or the bytes did not parse.
    struct StepMap
    {
        std::shared_ptr<const map::Map> map;
        std::shared_ptr<const map::MapScriptIndex> scripts;
        std::shared_ptr<const Bytes> bytes;
        map::MapScriptCalls calls;
    };

    EditsPart(JobsPart& jobs, ProjectPart& project, QObject* parent = nullptr);

    /// The sessions of the project.
    [[nodiscard]] const EditSessions& sessions() const { return m_edits; }
    /// The session of the file, or null while it reads as installed.
    [[nodiscard]] EditSessions::Session session(const std::filesystem::path& file) const;
    /// An edit, undo or redo is on its way, or a save: the Edit menu waits.
    [[nodiscard]] bool busy() const;

    /// Applies the request to the file on a worker (a row in Jobs): the session
    /// is created on the first edit, the request resolved on the bytes it holds
    /// then. Steps of one file run one after another in the order asked; the
    /// outcome comes back as editApplied() or editFailed().
    void apply(const std::filesystem::path& file, lab::EditRequest request);
    /// The requests applied to the file as one batch named `label`, one step
    /// of the Edit menu (lab::EditSession::applyBatch()).
    void applyBatch(const std::filesystem::path& file, std::string label, std::vector<lab::EditRequest> requests);
    /// Takes the last edit of the file back, or applies the one undone last
    /// again, the same way: editUndone() / editRedone() or editFailed().
    void undo(const std::string& file);
    void redo(const std::string& file);

    /// Writes every dirty session into `folder` in the layout of the game, a
    /// recipe beside each file, on a worker: editsSaved() or editsSaveFailed().
    /// Refused while an edit is on its way, and for a folder inside the game.
    void saveAsMod(const std::filesystem::path& folder);
    /// A save under way stops (the project closes).
    void cancelSave();
    /// The edits of one file, or of every file, go; the files read as
    /// installed again and the undo stack is rebuilt (editHistoryReset()).
    void discard(const std::string& file);
    void discardAll();

    /// The file (its key) of the open map, empty while none is open: a step of
    /// it parses the map again in its job, so the scene can follow in place.
    void setOpenMap(std::string file) { m_openMap = std::move(file); }

signals:
    /// An edit of `file` (its key) was applied, taken back or applied again;
    /// `label` names it, "position of PQ_BLOCKER_01".
    void editApplied(const QString& file, const QString& label);
    void editUndone(const QString& file, const QString& label);
    void editRedone(const QString& file, const QString& label);
    /// A step of `file` was refused; the session is as it was.
    void editFailed(const QString& file, const QString& message);
    /// The session of `file` changed (empty: every session), or its dirty mark
    /// did; the title, the menus and the inspector follow.
    void editsChanged(const QString& file);
    /// A session went away: the undo stack is built again from sessions().history().
    void editHistoryReset();
    /// A save wrote these files (paths under the folder) and their recipes.
    void editsSaved(const QStringList& files, const QString& folder);
    void editsSaveFailed(const QString& message);

    /// A step of `file` was refused, before editFailed(): `requests` are the
    /// requests it carried.
    void stepRefused(const std::string& file, const std::vector<th::lab::EditRequest>& requests);
    /// A step of `file` was taken, after editsChanged(): `edit` is what it
    /// applied or took back, `parsed` the open map read from its bytes.
    void stepLanded(const std::string& file, const th::lab::SessionEdit& edit, th::app::EditSessions::StepKind kind,
                    const std::shared_ptr<th::app::EditsPart::StepMap>& parsed);
    /// The session of `file` went with a discard: it reads as installed.
    void sessionDropped(const std::string& file);
    /// The bytes of `file` changed with a step or a discard: what reads its
    /// string tables reads them again.
    void bytesChanged(const std::string& file);
    /// The pack the window shows for `file` changed its pictures: the pack
    /// cache hands out the pictures of its session, or the file again.
    void picturesChanged(const std::string& file);

private:
    /// One step of the edits of a file, waiting for the one before it: one
    /// request, or the requests of a batch under its name.
    struct EditOp
    {
        EditSessions::StepKind kind = EditSessions::StepKind::Apply;
        lab::EditRequest request;
        std::string label;
        std::vector<lab::EditRequest> batch;
    };

    /// Result slot of an edit job, read on the UI thread after the job
    /// reports itself finished.
    struct EditSlot
    {
        std::optional<EditSessions::StepResult> result;
        EditSessions::StepKind kind = EditSessions::StepKind::Apply;
        lab::EditRequest request;
        std::vector<lab::EditRequest> batch;
        /// The open map parsed from the bytes after the step, when the step is
        /// one its scene follows in place (EditSessions::mapStepsOf).
        std::shared_ptr<StepMap> map = std::make_shared<StepMap>();
        /// The pack the window shows for the file after a step of a session
        /// that held or holds a texture edit (null: the file as installed);
        /// nothing when the pictures of the file are not touched.
        std::optional<std::shared_ptr<const container::Pack>> shown;
    };

    /// The steps of one file: the one running, the ones waiting behind it.
    struct EditQueue
    {
        std::deque<EditOp> waiting;
        u64 job = 0;
        std::shared_ptr<EditSlot> slot;
    };

    /// Result slot of the save job: what it wrote, for which sessions.
    struct SaveSlot
    {
        std::vector<std::pair<std::string, EditSessions::Session>> sessions;
        std::vector<lab::SavedMod> saved;
        std::filesystem::path folder;
    };

    void onJobFinished(quint64 id);
    /// Queues one step of the edits of a file and starts it when nothing of
    /// that file runs.
    void queueEdit(const std::string& file, EditOp op);
    void startNextEdit(const std::string& file);
    void adoptEdit(const std::string& file, quint64 id);
    /// A step the session refused: the log, stepRefused(), editFailed().
    void refuseEdit(const std::string& file, const JobInfo& info, const std::shared_ptr<EditSlot>& slot);
    /// The log lines and the signal of a step taken.
    void announceEdit(const std::string& file, const lab::SessionEdit& edit, EditSessions::StepKind kind);
    void adoptSave(quint64 id);
    /// The pack cache hands out `pack` for the file from now on (null: the
    /// file as installed).
    void showPack(const std::string& file, std::shared_ptr<const container::Pack> pack);
    /// How the sessions find a template by its global id: through the index
    /// the project holds now (none before the first map is open).
    [[nodiscard]] lab::TemplateLookup templateLookup() const;

    JobsPart& m_jobs;
    ProjectPart& m_project;
    EditSessions m_edits;
    std::map<std::string, EditQueue, std::less<>> m_editQueues;
    std::unordered_map<u64, std::string> m_editJobs; // job id -> the file it edits
    std::shared_ptr<SaveSlot> m_saveSlot;
    u64 m_saveJob = 0;
    std::string m_openMap;
};

} // namespace th::app
