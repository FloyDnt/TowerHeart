#pragma once

#include <th/core/result.hpp>
#include <th/lab/edit_session.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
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
                                                 const lab::EditRequest& request,
                                                 const lab::TemplateLookup& templates = {});

    /// How the scene of an open map follows one step of the session of that
    /// map without reading the map from scratch: an entity moved or turned
    /// (field 20 or 21 set), an entity added (a copy applied or applied again)
    /// or one taken out (a removal applied or applied again, a copy or a new
    /// entity taken back). A new entity put in names no entity to copy: the
    /// context finds one of the same template, or reads the map again.
    struct MapStep
    {
        enum class Kind
        {
            Move,
            Add,
            Remove
        };

        Kind kind = Kind::Move;
        u32 entity = 0; // the entity moved, added or taken out
        u32 source = 0; // Add: the entity the new one is a copy of
    };

    /// The step `edit` took (applied, taken back or applied again) as the scene
    /// of its map can follow it, or none when the map has to be read again:
    /// any other field, an edit of a pack or of the top list, a removal taken
    /// back (the scene no longer holds what the entity drew).
    [[nodiscard]] static std::optional<MapStep> mapStepOf(const lab::SessionEdit& edit, StepKind kind);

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
