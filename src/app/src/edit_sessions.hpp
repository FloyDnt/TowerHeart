#pragma once

#include <th/core/result.hpp>
#include <th/lab/edit_session.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// The edit sessions of the open project, one per edited file, each under the
/// path of its file below the game root ("Maps/Tower/Tower.omp"), and the order
/// the edits were made in across the files, which is the order the Edit menu
/// takes them back in. Free of Qt: the application runs the work of a step on
/// a worker (step()) and hands the session it produced back here (adopt());
/// the undo stack of the window mirrors history().
///
/// A session is held as a shared pointer to a session nobody changes: a step
/// works on a copy, which shares the bytes, so whatever reads the bytes of an
/// edited file on the interface thread keeps them while the next step runs.
class EditSessions
{
public:
    using Session = std::shared_ptr<const lab::EditSession>;

    enum class StepKind
    {
        Apply,
        Undo,
        Redo
    };

    /// What one step left: the session after it and the edit it applied or
    /// took back.
    struct StepResult
    {
        lab::EditSession session;
        lab::SessionEdit edit;
    };

    /// The work of one step: `base` is the session of the file, or null while
    /// the file is as installed, and the original is then read from `path`.
    /// Touches nothing but its arguments, so it runs on a worker.
    [[nodiscard]] static Result<StepResult> step(const Session& base, const std::filesystem::path& path,
                                                 const std::filesystem::path& relative, StepKind kind,
                                                 const lab::EditRequest& request);

    /// Takes the session a step of that kind produced for the file.
    void adopt(const std::string& file, Session session, StepKind kind);

    [[nodiscard]] Session find(std::string_view file) const;
    [[nodiscard]] bool empty() const { return m_sessions.empty(); }
    /// Some session holds edits no mod folder holds.
    [[nodiscard]] bool dirty() const;
    [[nodiscard]] std::vector<std::string> dirtyFiles() const;
    [[nodiscard]] std::vector<Session> sessions() const;

    /// Whether the session of the file holds an edit of the field at that
    /// place; `field` is the schema path ("20"), or the path of a walk.
    [[nodiscard]] bool edited(std::string_view file, const lab::EditLocator& locator, std::string_view field) const;

    /// One edit the sessions hold, in the order the edits were made.
    struct HistoryStep
    {
        std::string file;
        std::string label;
    };
    [[nodiscard]] std::vector<HistoryStep> history() const;

    /// The session of the file as written out: no longer dirty.
    void markSaved(const std::string& file);
    /// The session of the file and its edits go; the file reads as installed.
    void discard(std::string_view file);
    void clear();

private:
    std::map<std::string, Session, std::less<>> m_sessions;
    /// The file of every edit the sessions hold, in the order they were made.
    std::vector<std::string> m_order;
};

} // namespace th::app
