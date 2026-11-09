#pragma once

#include <th/core/result.hpp>
#include <th/lab/edit_session.hpp>
#include <th/text/localisation.hpp>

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

    /// One step of the edits of a file: what it is, and what it works on.
    struct StepRequest
    {
        /// The session of the file, or null while the file is as installed,
        /// and the original is then read from `path`.
        Session base;
        std::filesystem::path path;
        /// The path of the file below the game root, the session's own.
        std::filesystem::path relative;
        StepKind kind = StepKind::Apply;
        /// The request an apply applies, unless `batch` holds requests: those
        /// are applied as one batch named `label`
        /// (lab::EditSession::applyBatch()) and `request` is left aside.
        lab::EditRequest request;
        /// How the session finds a template by its global id (an add request).
        lab::TemplateLookup templates;
        std::string label;
        std::vector<lab::EditRequest> batch;
    };

    /// The work of one step. Touches nothing but its request, so it runs on a
    /// worker.
    [[nodiscard]] static Result<StepResult> step(const StepRequest& request);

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

    /// The steps the scene follows for `edit`: the one mapStepOf() gives for a
    /// single request; for a batch what its parts answer, in the order they
    /// were applied, the last first when the batch is taken back. None when
    /// any of them has none (the map is read again): a batch of moves, copies
    /// and removals is followed in place part by part, anything else reloads.
    [[nodiscard]] static std::optional<std::vector<MapStep>> mapStepsOf(const lab::SessionEdit& edit, StepKind kind);

    /// The selection of an open map: the ids of the entities selected, in the
    /// order they were added, and the current one among them (0: none).
    struct MapSelection
    {
        std::vector<u32> ids;
        u32 current = 0;

        [[nodiscard]] bool operator==(const MapSelection& other) const = default;
    };

    /// The selection after `edit` took a step of `kind`, by ids: an entity
    /// taken out leaves it; the copies of selected entities take it over (a
    /// copy applied or applied again), the current one passing to the copy of
    /// the current one; a new entity from a template takes it alone; when every
    /// selected entity was a copy taken back, the originals come back. The
    /// current one is the first left when it went.
    [[nodiscard]] static MapSelection selectionAfter(const lab::SessionEdit& edit, StepKind kind,
                                                     MapSelection selection);

    /// The request that sets the string of `row` of `table` in `language` to
    /// `value`: the key as the table spells it, TAG@SCENE ID@TEXT ID, and the
    /// language by its lower case name. The file of the table is the one the
    /// request goes to.
    [[nodiscard]] static lab::EditRequest textRequest(const text::StringTable& table, const text::StringRow& row,
                                                      text::Language language, std::string value);

    /// The edit sets a string of a table, or a batch does among its parts.
    [[nodiscard]] static bool setsText(const lab::SessionEdit& edit);

    /// The string tables of a file as its session holds them: read from the
    /// bytes of `session`, or from the file at `path` while it reads as
    /// installed (no session, after a discard). `relative` is its path below
    /// the game root; the tables say they come from `path`. Touches nothing
    /// but its arguments, so it runs on a worker.
    [[nodiscard]] static Result<std::vector<text::StringTable>>
    tablesOf(const Session& session, const std::filesystem::path& path, const std::filesystem::path& relative);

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
    /// Whether the session of the file holds an edit of the string of `key`
    /// in `language`, the keys compared the way the dictionary looks them up.
    [[nodiscard]] bool editedText(std::string_view file, std::string_view key, text::Language language) const;
    /// The same in any language.
    [[nodiscard]] bool editedText(std::string_view file, std::string_view key) const;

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
    [[nodiscard]] bool editedText(std::string_view file, std::string_view key,
                                  std::optional<text::Language> language) const;

    std::map<std::string, Session, std::less<>> m_sessions;
    /// The file of every edit the sessions hold, in the order they were made.
    std::vector<std::string> m_order;
};

} // namespace th::app
