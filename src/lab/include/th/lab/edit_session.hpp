#pragma once

#include <th/container/pack.hpp>
#include <th/core/json.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/slot_edit.hpp>
#include <th/lab/texture_edit.hpp>
#include <th/lab/texture_forms.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::map {
class TemplateIndex;
} // namespace th::map

namespace th::lab {

/// Where an edit of a session lands, named by what survives every edit in
/// front of it: a record of a pack by its chunk, an entity of a map by its id
/// (field 10), a field of the top list by its path, a record of a list of
/// records on that path by its id ("70/92/#7/44"). An offset would not: an
/// edit that changes a size moves every record behind it, so an offset of the
/// catalog holds for the original file alone.
struct EditLocator
{
    enum class Kind
    {
        Record,
        Entity,
        Walk,
        Group // a group of a map by its name, where a new entity goes
    };

    Kind kind = Kind::Walk;
    std::string chunk; // Record: "[2196]0\0"
    u32 entity = 0;    // Entity: the id of the entity
    std::string path;  // Walk: the walk path from the top list, "28/12" or "70/92/#7/44"
    std::string group; // Group: "BASE"

    [[nodiscard]] static EditLocator record(std::string chunk);
    [[nodiscard]] static EditLocator ofEntity(u32 id);
    [[nodiscard]] static EditLocator walk(std::string path);
    [[nodiscard]] static EditLocator ofGroup(std::string group);

    /// "record=[2196]0\0", "entity=33554756", "walk=28/12" or "group=BASE":
    /// the form the command line takes and parse() reads back.
    [[nodiscard]] std::string text() const;
    [[nodiscard]] static Result<EditLocator> parse(std::string_view text);

    [[nodiscard]] bool operator==(const EditLocator& other) const = default;
};

/// One edit: a field to set (where, which field of the record or the entity,
/// a path of the schema or the name it gives the field, and the value; a walk
/// names the field by its own path and leaves `field` empty), a copy of a
/// record or an entity, its removal, a new entity from a template, or one
/// string of a string table.
struct EditRequest
{
    enum class Kind
    {
        Set,     // the field of the record or the entity set to the value, put in when the record lacks it
        Copy,    // a copy of the entity or the record put at the end of its list
        Remove,  // the entity or the record taken out of its list
        Add,     // a new entity from a template put at the end of the list of a group
        Text,    // the string of a key in one language set to the value, in the table of the file that carries it
        Script,  // the source of a script (the value) compiled and written into the block of its chunk
        Texture, // the picture of the texture, cube map or interface picture of the locator made from the picture
        Slot     // the slot `field` of the material of the locator set to a texture by its chunk and its name
    };

    EditLocator locator;
    std::string field;
    EditValue value;
    Kind kind = Kind::Set;
    /// Copy and Add: the id of the new record, field 10 of an entity or field
    /// 22 of a record of a pack. Zero asks for the next id the rule gives (one
    /// above the highest id of the map; item 19 of the pack), and the request
    /// a session logs then carries the id it gave, so a replay gives the same
    /// one.
    u32 newId = 0;
    /// Copy of a record: the chunk of the copy; empty asks for the next index
    /// of the namespace and kind of the original.
    std::string newChunk;
    /// Copy of a record: field 21 of the copy, the name of a texture added;
    /// empty keeps the name of the original.
    std::string newName;
    /// Copy of an entity: "x,y,z" for field 20; empty keeps the position of
    /// the original. Add: where the new entity stands.
    std::string position;
    /// Copy of an entity: the copy keeps field 12, the script name. Off by
    /// default, since a second entity with the name of the first would answer
    /// to the scripts of the first.
    bool keepName = false;
    /// Add: the global id of the template, and the rotation "x,y,z,w" as the
    /// file stores field 21 (empty: the identity, or no field where the
    /// family stores none) and the seed of field 41 (-1: none).
    u32 templateId = 0;
    std::string rotation;
    int seed = -1;
    /// Text: the key TAG@SCENE ID@TEXT ID and the language, "english" ..
    /// "italian"; the new string is `value`. The locator is not used: the
    /// table of the file that carries the key is found by its tag.
    std::string key;
    std::string language;
    /// Script: the script as `thcli script` names it in the file (the name of
    /// a map record or its number, the chunk or name of a pack record, the
    /// path of a campaign record, the walk to the block of any other chunk of
    /// a map), `#<n>` behind it for one chunk of a record holding several;
    /// the source is `value`, UTF-8.
    std::string script;
    /// Texture: where the picture comes from, read once when the request is
    /// made (writeTexturePlan()); the texture is the record of the locator.
    std::shared_ptr<const TexturePicture> picture;
    /// Texture of a cube map: six pictures, +X, -X, +Y, -Y, +Z, -Z, in place
    /// of `picture`.
    std::vector<std::shared_ptr<const TexturePicture>> faces;
    /// Texture: what a replace asks beyond keeping the record as it is.
    TextureForm form;
    /// Slot: the texture the slot `field` (its id) of the material is set to.
    SlotTexture slotTexture;

    /// The pictures of the request, the six faces or the one picture.
    [[nodiscard]] std::vector<const TexturePicture*> pictures() const;
};

/// One edit written on one line, as the command line and the automation of
/// the window take it. A field set: "<locator> <field> <value>", the locator
/// record=<chunk>, entity=<id> or walk=<path>; a walk names its field itself
/// (placeOnWalk(): "walk=70/92/#7/44 1234", a quoted record name may hold
/// spaces) and the value follows it directly. The value runs to the end of the line
/// and may hold spaces; "@<path>" stands for the bytes of a file, "@@" at the
/// start for a text that starts with "@". A copy: "copy entity=<id>
/// [position=<x,y,z>] [id=<new id>] [keep-name]" or "copy record=<chunk>
/// [chunk=<new chunk>] [id=<global id>]". A removal: "remove entity=<id>" or
/// "remove record=<chunk>". A new entity: "add template=<global id>
/// position=<x,y,z> [group=<name>] [id=<id>] [rotation=<x,y,z,w>]
/// [seed=<0..255>]", the group BASE unless named. A string: "text=<key>
/// <language> <text>": the key runs to the first word that names a language
/// (a tag may hold spaces), the text is the rest of the line after one space
/// and may be empty. A script: "script=<name> <source>", the name one word (a
/// walk whose quoted record names hold spaces among them),
/// the source the rest of the line or "@<path>" for the text of a file (read
/// as UTF-8, or as Windows-1252 when it is not UTF-8). A texture:
/// "texture=<chunk> [size=picture] [format=<dxt1|dxt3|dxt5|bgr|bgra>]
/// [levels=whole|top] [normal=turn] @<picture file>" (the file read here, the
/// rest of the line its path), "texture=<chunk> faces=@<file>|@<file>|..."
/// (the six faces of a cube map, +X to -Z, a bar between them since no path
/// holds one) or the same with "<pack>|<chunk>", a
/// texture of the game by the path of its pack below the game root, which
/// loadGameTexture() reads. A copy of a record may name the copy:
/// "name=<name>" (a word). A slot: "slot=<material chunk> <field or role>
/// <texture chunk>" for a texture of the pack, or "... <pack>|<chunk>" for one
/// of a system pack, whose name loadSlotTexture() reads.
[[nodiscard]] Result<EditRequest> parseEditRequest(std::string_view text);

/// The head of the line a request is written as, which a message about the
/// line names: "script=<name>" and "text=<key>" for those kinds, the locator
/// (record=, entity=, group=, walk=) for the rest.
[[nodiscard]] std::string lineHead(const EditRequest& request);

/// Reads the name of the texture a slot request names in a system pack of the
/// installation when the request carries none; any other request is left as
/// it is.
[[nodiscard]] Status loadSlotTexture(EditRequest& request, const std::filesystem::path& gameRoot);

/// What a session needs of a template to place an entity from it: its class
/// bytes, which pick the class of the entity, and its name for the log.
struct TemplateFacts
{
    u32 id = 0;
    std::array<u8, 4> flag{};
    std::string name;
    std::string pack; // the file name of the pack that holds the record
    /// Field 70 of a point light template as stored, which a new light takes
    /// as its field 3080; empty for every other template.
    Bytes lightBlock;
    /// The records of other classes that carry the same global id, "owl
    /// (3,64,70,0) in Env Halfling.prp"; an add from such an id is refused.
    std::vector<std::string> otherClasses;
};

/// The facts of the template the index finds by its global id; none when no
/// pack of the index carries it.
[[nodiscard]] std::optional<TemplateFacts> templateFacts(const map::TemplateIndex& index, u32 globalId);

/// Finds a template by its global id for the add requests of a session; the
/// index of the installation behind it is the caller's (the session reads one
/// file). A session without one refuses every add.
using TemplateLookup = std::function<std::optional<TemplateFacts>(u32 globalId)>;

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
    /// An add: the fields the record got and from where, one line each, and
    /// the fields the rule left out. A text request: the table, the row and
    /// the column it changed and how.
    std::vector<std::string> fields;
    /// A batch (EditSession::applyBatch()): its name and the requests it
    /// applied as one edit, each as it was logged, in order. Empty for a
    /// single request, which the members above describe. A batch leaves
    /// `request` empty, sizes `result` from the file before its first part to
    /// the file after its last, and gathers the recomputed fields, the
    /// warnings and the references of its parts.
    std::string batch;
    std::vector<SessionEdit> parts;

    [[nodiscard]] bool isBatch() const { return !parts.empty(); }

    /// "position of PQ_BLOCKER_01", "copy of PQ_BLOCKER_01", "removal of
    /// PQ_BLOCKER_01", "Forge Torch added", "text SYSTEM_RPK@MAINMENU@NEW_GAME
    /// english", the name of a batch ("move of 3 entities"): the name the Edit
    /// menu gives the edit.
    [[nodiscard]] std::string label() const;
};

/// An ordered session of field edits over one file. Every request is resolved
/// on the bytes the session holds at the time it is applied and goes through
/// setField(); undo rebuilds the bytes from the original by applying every
/// request but the last again, so the session keeps two buffers whatever the
/// number of edits. A request that fails leaves the session as it was.
///
/// The kind of the file decides how a request lands: a pack, a map and a bare
/// list take every request on their lists; a text request on a pack rewrites
/// the block of item 28 (or 82-85, 90 of System.psp) that carries its key and
/// sets field 12 of the block; a Language/*.8ld file takes text requests
/// alone, its text deciphered, rewritten and enciphered again with its seed.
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
    /// Applies the requests in order, each on the bytes the one before it
    /// left, as one edit: the log takes one SessionEdit that holds them all
    /// under `label` ("move of 3 entities"), undo takes them back as one and
    /// redo applies them again as one. A part that is refused leaves the
    /// session as it was, the parts before it with it: the parts run on bytes
    /// of their own, which the session takes once the last one applied.
    [[nodiscard]] Result<SessionEdit> applyBatch(const std::string& label, const std::vector<EditRequest>& requests);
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

    /// The edits the bytes hold, in the order they were applied; a batch is
    /// one of them, its requests in its parts.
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

    /// How the add requests find their templates; copied with the session.
    void setTemplateLookup(TemplateLookup lookup) { m_templates = std::move(lookup); }
    [[nodiscard]] const TemplateLookup& templateLookup() const { return m_templates; }

private:
    /// Takes the bytes and the logged edit of an apply.
    void commit(SessionEdit edit, EditableFile file);

    std::filesystem::path m_relative;
    std::shared_ptr<const Bytes> m_original;
    EditableFile m_file;
    std::vector<SessionEdit> m_edits;
    std::vector<SessionEdit> m_undone;
    TemplateLookup m_templates;
    /// Number of edits the state last written out held; kNeverSaved once that
    /// state is gone (it lay among undone edits a new one dropped).
    size_t m_savedAt = 0;
    static constexpr size_t kNeverSaved = static_cast<size_t>(-1);
};

/// The session holds an edit of a picture: a texture, a cube map or an
/// interface picture given a picture, a texture record added, or a slot of a
/// material pointed at a texture (the parts of a batch counted).
[[nodiscard]] bool holdsTextureEdits(const EditSession& session);

/// The original bytes of the file with the picture edits of the session
/// applied again in their order (every picture given, every texture record
/// added and every slot pointed at a texture) and nothing else of the
/// session: a reader that wants the pictures of the session and the other
/// records as installed reads these. A picture
/// that keeps its record as it is writes its levels in place, so the result
/// lays out as the original does; one of another size, format or count of
/// levels, or a texture added, moves what lies behind it.
[[nodiscard]] Result<Bytes> sessionPictures(const EditSession& session);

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
/// `{"remove": {"record": "<chunk>"}}`; a new entity `{"add": {"template":
/// <global id>}, "to": {"group": "BASE", "position": "x,y,z", "id": <id>}}`
/// with `"rotation": "x,y,z,w"` and `"seed": <n>` in "to" when they were asked
/// for. A string is `{"text": "<key>", "language": "<english|...>", "value":
/// "<text>"}`, the request as it was given. A script is `{"script": "<name>",
/// "source": "<text>"}`. A texture is `{"texture": "<chunk>", "picture":
/// "<path>"}`, the picture file by its path relative to the mod folder
/// (saveAsMod() puts it at "<file>.pictures/<name>"), or `{"texture":
/// "<chunk>", "from": {"pack": "<path below the game root>", "chunk":
/// "<chunk>"}}`, a texture of the game read as installed. A batch is
/// `{"batch": "<label>", "edits": [ ... ]}` with the same edit objects inside (no batch within a
/// batch), replayed as one edit; a recipe without batches reads as before.
inline constexpr int kRecipeVersion = 1;

[[nodiscard]] Result<json::Value> recipeOf(const EditSession& session);
/// One edit as the recipe keeps it, the object described above.
[[nodiscard]] json::Value recipeEditJson(const SessionEdit& edit);

/// "<file name>.recipe.json" beside the file.
[[nodiscard]] std::filesystem::path recipePathOf(const std::filesystem::path& file);

/// A picture file of a texture edit as the mod folder keeps it.
struct RecipePicture
{
    std::string path; // relative to the mod folder, forward slashes
    std::shared_ptr<const Bytes> bytes;
};

/// The picture files the texture edits of the session name, each once, with
/// the path the recipe gives it: "<file>.pictures/<name>" beside the file
/// ("Resources/Env Elf.prp.pictures/brick.png"), a name taken already by other
/// bytes followed by " (2)", " (3)" ... A picture of a replayed recipe keeps
/// its path.
[[nodiscard]] std::vector<RecipePicture> recipePictures(const EditSession& session);

/// Where saveAsMod() put the files.
struct SavedMod
{
    std::filesystem::path file;
    std::filesystem::path recipe;
    std::vector<std::filesystem::path> pictures;
};

/// The bytes of the session at `modRoot` / the path of the file under the game
/// root, the recipe beside them and the picture files of its texture edits
/// (recipePictures()). Refused when the mod folder or the file would
/// lie inside `gameRoot`, or be the game root itself: the tool never writes
/// into the game.
[[nodiscard]] Result<SavedMod> saveAsMod(const EditSession& session, const std::filesystem::path& modRoot,
                                         const std::filesystem::path& gameRoot);

/// The folders a recipe is replayed with: the installation its file and the
/// textures of the game it names are read from, and the mod folder the paths
/// of its picture files are relative to (none: such a texture edit is refused).
struct RecipeFolders
{
    std::filesystem::path game;
    std::filesystem::path mod;
};

/// The session a recipe describes, rebuilt on the installation: the original
/// read from there, refused when its size or its first or last bytes are not
/// the ones the recipe was made for, then every edit replayed; an add edit
/// needs the template lookup, a texture edit its picture, a file read from the
/// mod folder (one the folder does not hold is refused by its name) or a
/// texture read from the installation.
[[nodiscard]] Result<EditSession> applyRecipe(const json::Value& recipe, const RecipeFolders& folders,
                                              TemplateLookup templates = {});
/// The same for a recipe file; the mod folder is the one the recipe lies in
/// as saveAsMod() put it, "<mod folder>/<file>.recipe.json".
[[nodiscard]] Result<EditSession> applyRecipeFile(const std::filesystem::path& recipe,
                                                  const std::filesystem::path& gameRoot, TemplateLookup templates = {});

/// A path relative to a game root that stays below it: no root, no "..". The
/// recipe carries it, so a recipe from elsewhere cannot point a write outside
/// the mod folder or a read outside the installation.
[[nodiscard]] Result<std::filesystem::path> gameRelativePath(std::string_view text);

} // namespace th::lab
