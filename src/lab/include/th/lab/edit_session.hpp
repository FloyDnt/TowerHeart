#pragma once

#include <th/container/pack.hpp>
#include <th/core/json.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// Where an edit of a session lands, named by what survives every edit in
/// front of it: a record of a pack by its chunk, an entity of a map by its id
/// (field 10), a field of the top list by its path. An offset would not: an
/// edit that changes a size moves every record behind it, so an offset of the
/// catalog holds for the original file alone.
struct EditLocator
{
    enum class Kind
    {
        Record,
        Entity,
        Walk
    };

    Kind kind = Kind::Walk;
    std::string chunk; // Record: "[2196]0\0"
    u32 entity = 0;    // Entity: the id of the entity
    std::string path;  // Walk: the field path from the top list, "28/12"

    [[nodiscard]] static EditLocator record(std::string chunk);
    [[nodiscard]] static EditLocator ofEntity(u32 id);
    [[nodiscard]] static EditLocator walk(std::string path);

    /// "record=[2196]0\0", "entity=33554756" or "walk=28/12": the form the
    /// command line takes and parse() reads back.
    [[nodiscard]] std::string text() const;
    [[nodiscard]] static Result<EditLocator> parse(std::string_view text);

    [[nodiscard]] bool operator==(const EditLocator& other) const = default;
};

/// One edit: a field to set (where, which field of the record or the entity,
/// a path of the schema or the name it gives the field, and the value; a walk
/// names the field by its own path and leaves `field` empty), a copy of a
/// record or an entity, or its removal.
struct EditRequest
{
    enum class Kind
    {
        Set,   // the field of the record or the entity set to the value
        Copy,  // a copy of the entity or the record put at the end of its list
        Remove // the entity or the record taken out of its list
    };

    EditLocator locator;
    std::string field;
    EditValue value;
    Kind kind = Kind::Set;
    /// Copy: the id of the copy, field 10 of an entity or field 22 of a record
    /// of a pack. Zero asks for the next id the rule gives (one above the
    /// highest id of the map; item 19 of the pack), and the request a session
    /// logs then carries the id it gave, so a replay gives the same one.
    u32 newId = 0;
    /// Copy of a record: the chunk of the copy; empty asks for the next index
    /// of the namespace and kind of the original.
    std::string newChunk;
    /// Copy of an entity: "x,y,z" for field 20; empty keeps the position of
    /// the original.
    std::string position;
    /// Copy of an entity: the copy keeps field 12, the script name. Off by
    /// default, since a second entity with the name of the first would answer
    /// to the scripts of the first.
    bool keepName = false;
};

/// One edit written on one line, as the command line and the automation of
/// the window take it. A field set: "<locator> <field> <value>", the locator
/// record=<chunk>, entity=<id> or walk=<path>; a walk names its field itself
/// and the value follows it directly. The value runs to the end of the line
/// and may hold spaces; "@<path>" stands for the bytes of a file, "@@" at the
/// start for a text that starts with "@". A copy: "copy entity=<id>
/// [position=<x,y,z>] [id=<new id>] [keep-name]" or "copy record=<chunk>
/// [chunk=<new chunk>] [id=<global id>]". A removal: "remove entity=<id>" or
/// "remove record=<chunk>".
[[nodiscard]] Result<EditRequest> parseEditRequest(std::string_view text);

/// A request a session applied.
struct SessionEdit
{
    /// The request as it was applied: the field (the path of a walk) given as
    /// the schema path it resolved to, so a replay names the same field; the
    /// id and the chunk a copy was given.
    EditRequest request;
    std::string fieldName; // the name the schema gives the field, "position"
    std::string className; // the class the field was read in, "environmentZone"
    /// What the edit was made to: the script name of an entity (its display
    /// name, or "entity <id>" when it carries neither), the name of a record
    /// (its chunk when it has none), the file name for a field of the top list.
    std::string subject;
    /// What setField() did, or for a copy and a removal the sizes, the lists
    /// laid out again, the fields recomputed (item 19 of a pack) and the
    /// warnings; the values name the record that came or went. The bytes of
    /// the file are not kept here: the session holds the current ones and
    /// rebuilds any other from the original.
    FieldEdit result;
    /// A removal: what else in the file referred to the record by id or by
    /// name, which the removal leaves as it was (map::referencesTo).
    std::vector<std::string> references;

    /// "position of PQ_BLOCKER_01", "copy of PQ_BLOCKER_01", "removal of
    /// PQ_BLOCKER_01": the name the Edit menu gives the edit.
    [[nodiscard]] std::string label() const;
};

/// An ordered session of field edits over one file. Every request is resolved
/// on the bytes the session holds at the time it is applied and goes through
/// setField(); undo rebuilds the bytes from the original by applying every
/// request but the last again, so the session keeps two buffers whatever the
/// number of edits. A request that fails leaves the session as it was.
///
/// The buffers are shared and never written to: a copy of a session costs its
/// log, which is how the application runs an edit on a worker while the
/// interface reads the bytes the session held before.
class EditSession
{
public:
    /// A session over `original`, the bytes of the file at `relative`, the
    /// path the file has under the game root ("Maps/Tower/Tower.omp").
    [[nodiscard]] static Result<EditSession> open(Bytes original, std::filesystem::path relative);
    [[nodiscard]] static Result<EditSession> open(std::shared_ptr<const Bytes> original,
                                                  std::filesystem::path relative);

    /// Applies the request to the current bytes and adds it to the log; the
    /// edits undone before it can no longer be redone.
    [[nodiscard]] Result<SessionEdit> apply(const EditRequest& request);
    /// Takes the last edit back and returns it.
    [[nodiscard]] Result<SessionEdit> undo();
    /// Applies the edit undone last again and returns it.
    [[nodiscard]] Result<SessionEdit> redo();

    [[nodiscard]] bool canUndo() const { return !m_edits.empty(); }
    [[nodiscard]] bool canRedo() const { return !m_undone.empty(); }

    /// The bytes differ from the state last saved (the original until the
    /// first markSaved()): the session holds edits nobody has written out.
    [[nodiscard]] bool dirty() const { return m_savedAt != m_edits.size(); }
    /// The current state is written out (a mod folder holds it).
    void markSaved() { m_savedAt = m_edits.size(); }

    /// The edits the bytes hold, in the order they were applied.
    [[nodiscard]] const std::vector<SessionEdit>& edits() const { return m_edits; }
    /// The edits undone and not yet redone, the next redo last.
    [[nodiscard]] const std::vector<SessionEdit>& undone() const { return m_undone; }

    [[nodiscard]] ByteSpan bytes() const { return m_file.bytes(); }
    [[nodiscard]] ByteSpan original() const { return m_original ? ByteSpan(*m_original) : ByteSpan(); }
    [[nodiscard]] const std::shared_ptr<const Bytes>& sharedBytes() const { return m_file.data; }
    [[nodiscard]] const EditableFile& file() const { return m_file; }
    [[nodiscard]] const std::filesystem::path& relativePath() const { return m_relative; }

    /// The record of a pack with that chunk in the bytes the session holds
    /// now, found the way an edit finds it.
    [[nodiscard]] Result<container::AssetRecord> record(std::string_view chunk) const;
    /// The bytes of the entity of a map with that id in the current bytes.
    [[nodiscard]] Result<Span> entity(u32 id) const;

private:
    std::filesystem::path m_relative;
    std::shared_ptr<const Bytes> m_original;
    EditableFile m_file;
    std::vector<SessionEdit> m_edits;
    std::vector<SessionEdit> m_undone;
    /// Number of edits the state last written out held; kNeverSaved once that
    /// state is gone (it lay among undone edits a new one dropped).
    size_t m_savedAt = 0;
    static constexpr size_t kNeverSaved = static_cast<size_t>(-1);
};

/// A recipe replays the edits of a session on another installation: the path
/// of the file under the game root, its size and its first and last 16 bytes
/// (a check that the recipe meets the file it was made for), then the edits in
/// order. A field set is `{"record": "<chunk>" | "entity": <id> | "walk":
/// "<path>", "field": "<path>", "value": "<text>"}`; a value read from a file
/// carries `"file": "text"` when its bytes are UTF-8 and are stored as they
/// are, and `"file": "hex"` when they are not and the value holds them as hex
/// digits. A copy is `{"copy": {"entity": <id>}, "to": {"id": <new id>,
/// "position": "x,y,z"}}` (with `"keepName": true` in "to" when the copy keeps
/// the script name) or `{"copy": {"record": "<chunk>"}, "to": {"chunk": "<new
/// chunk>", "id": <global id>}}`; a removal `{"remove": {"entity": <id>}}` or
/// `{"remove": {"record": "<chunk>"}}`.
inline constexpr int kRecipeVersion = 1;

[[nodiscard]] Result<json::Value> recipeOf(const EditSession& session);

/// "<file name>.recipe.json" beside the file.
[[nodiscard]] std::filesystem::path recipePathOf(const std::filesystem::path& file);

/// Where saveAsMod() put the two files.
struct SavedMod
{
    std::filesystem::path file;
    std::filesystem::path recipe;
};

/// The bytes of the session at `modRoot` / the path of the file under the game
/// root, the recipe beside them. Refused when the mod folder or the file would
/// lie inside `gameRoot`, or be the game root itself: the tool never writes
/// into the game.
[[nodiscard]] Result<SavedMod> saveAsMod(const EditSession& session, const std::filesystem::path& modRoot,
                                         const std::filesystem::path& gameRoot);

/// The session a recipe describes, rebuilt on the installation at `gameRoot`:
/// the original read from there, refused when its size or its first or last
/// bytes are not the ones the recipe was made for, then every edit replayed.
[[nodiscard]] Result<EditSession> applyRecipe(const json::Value& recipe, const std::filesystem::path& gameRoot);
[[nodiscard]] Result<EditSession> applyRecipeFile(const std::filesystem::path& recipe,
                                                  const std::filesystem::path& gameRoot);

/// A path relative to a game root that stays below it: no root, no "..". The
/// recipe carries it, so a recipe from elsewhere cannot point a write outside
/// the mod folder or a read outside the installation.
[[nodiscard]] Result<std::filesystem::path> gameRelativePath(std::string_view text);

} // namespace th::lab
