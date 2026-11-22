#pragma once

#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/container/writer.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/schema.hpp>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// One field of one file changed and the file written back: the field is
/// found by the path the schema gives it, the value is read by the type the
/// schema gives it, and the edit goes through container::replaceEntry, so
/// every list above the field is laid out again.

/// A file opened for an edit: its bytes and the lists at its top. A pack has
/// one, its top list; a map two, the header list and the main list; a file
/// that is nothing but a list has that list. The bytes are shared and never
/// change: an edit writes a new buffer, so an edit session and whoever reads
/// the file through it hold the same bytes without a copy.
struct EditableFile
{
    container::FileKind kind = container::FileKind::Unknown;
    std::string extension; // without the dot, decides the class of a bare list
    std::shared_ptr<const Bytes> data;
    std::vector<container::List> tops;

    [[nodiscard]] ByteSpan bytes() const { return data ? ByteSpan(*data) : ByteSpan(); }
    [[nodiscard]] u64 size() const { return data ? data->size() : 0; }
};

/// Reads the lists at the top of `data`. A console pack is refused, since
/// there is no compressor to write it back, and so is every file that is not
/// built from lists but a Language/*.8ld file (the extension 8ld and the
/// magic M8LD), which opens with no list: its one string table lies behind
/// a cipher, and only a text request of a session changes it.
[[nodiscard]] Result<EditableFile> openEditable(Bytes data, std::string_view extension);
[[nodiscard]] Result<EditableFile> openEditable(std::shared_ptr<const Bytes> data, std::string_view extension);

/// The file is a Language/*.8ld file opened by openEditable().
[[nodiscard]] bool isEncryptedText(const EditableFile& file);

/// One step from a list into one of its entries: the index of the entry and,
/// on every step but the last, how far into the entry the next list starts
/// (four class bytes for a record, none for a plain list).
struct RouteStep
{
    size_t entry = 0;
    u64 prefix = 0;
};

/// Where a field lives in a file: the list at the top it is reached from and
/// the steps from there to its entry.
struct FieldPlace
{
    size_t top = 0;
    std::vector<RouteStep> route;
    const ClassSchema* schema = nullptr; // the record's class, or the class of the file
    const FieldEntry* field = nullptr;
    std::string path; // the field path inside the record, or from the top list
    bool inRecord = false;
    std::array<u8, 4> flag{}; // class bytes of the record
};

/// Where a record lives in a file: the steps from a list at the top to its
/// list, the last one past its four class bytes, and the classes of the
/// schema it is read in, its own first, then the families its bytes belong to.
struct RecordPlace
{
    size_t top = 0;
    std::vector<RouteStep> route;
    std::array<u8, 4> flag{};
    std::vector<const ClassSchema*> classes;
};

/// The record whose bytes (class bytes and list) are `record`, reached from
/// the top of the file through the entries that hold it, each read as a list
/// and as a record; a record that two readings of the bytes reach is refused,
/// and so is one whose class the schema does not name.
[[nodiscard]] Result<RecordPlace> findRecord(const EditableFile& file, Span record, Scope scope);

/// The field `path` of a record: a path of the schema ("36", "1/16") or the
/// name the schema gives the field ("minScale").
[[nodiscard]] Result<FieldPlace> placeInRecord(const EditableFile& file, const RecordPlace& record,
                                               std::string_view path);

/// A field of the schema looked up in a record: the class and the entry of
/// the schema that name it, its concrete path, and its place when the record
/// carries it.
struct FieldLookup
{
    const ClassSchema* schema = nullptr;
    const FieldEntry* field = nullptr;
    std::string path;
    std::optional<FieldPlace> place; // none when the record lacks the field
};

/// The field `path` of the record, whether the record carries it or not;
/// refused when the schema of the record's class names no such field.
[[nodiscard]] Result<FieldLookup> lookupField(const EditableFile& file, const RecordPlace& record,
                                              std::string_view path);

/// A field named by a walk path from the top list of a pack, the main list of
/// a map or the list of a bare file. The steps are field ids separated by
/// slashes ("28/12"), or the name the schema gives the whole run of them
/// ("maxMoralePoints"), and two more kinds:
/// - `#<id>` names a record of a list of records by the id it carries in
///   field 1, `#"<name>"` by the name in the field its class names "name"
///   (a sub map carries no id). The step takes the list of records itself or
///   a list that holds one in its field 1 ({10 next id, 1 -> records}) and
///   enters the record past its four class bytes; its class names the fields
///   behind it. So "70/92/#7/44" is the cost of the buyable with id 7 wherever
///   it stands among the others, and "buyables/#7/cost" names it as well.
/// - `:<type>` behind the last step types a field the schema does not name,
///   which is then read and written raw by that type ("66/41:float32").
/// A field the schema types a reference block is reached through it: the
/// string key in its field 20 is the field ("70/92/#7/40" gives 40/20).
struct WalkField
{
    FieldPlace place;
    std::string path;      // the walk in ids, the record steps as given: "70/92/#7/44"
    std::string names;     // the same in the names of the schema where it gives them: "buyables/#7/cost"
    std::string fieldName; // the name of the field, or its id when the schema names none
    /// The record the walk entered, by its name (the step when it has none),
    /// or the list that holds a field of the system tables ("minionSettings");
    /// empty for a field of the file's own class, which its file name stands for.
    std::string subject;
};

[[nodiscard]] Result<WalkField> placeOnWalk(const EditableFile& file, std::string_view path);

/// The records a `#` step of a walk chooses among at `list`: the list itself
/// when it is a wrapped record list (its entries numbered 0, 1, 2 ... and
/// every one a record), or the one its field 1 holds ({10 next id, 1 ->
/// records}), `field1` then the place of that entry; none when neither is.
struct RecordList
{
    container::List records;
    std::optional<size_t> field1;
};

[[nodiscard]] std::optional<RecordList> recordListAt(ByteSpan file, const container::List& list);

/// The id a record carries in field 1, when it carries one of four bytes:
/// the key of a `#<id>` step.
[[nodiscard]] std::optional<i32> recordId(ByteSpan file, const container::Record& record);

/// The name a record carries in the field its class names "name" (field 2 of
/// most classes, 21 of a debug command), or, for a class that names none, in
/// its "scriptName" (field 12 of an entity of a map); empty when it carries
/// neither.
[[nodiscard]] std::string recordName(ByteSpan file, const container::Record& record, Scope scope);

/// The place of the field a walk path names (placeOnWalk()).
[[nodiscard]] Result<FieldPlace> placeInFile(const EditableFile& file, std::string_view path);

/// The steps of a walk path: split at the slashes outside a quoted name, which
/// runs from a double or a single quote to the next of the same. Refused for a
/// quote left open and for an empty step.
[[nodiscard]] Result<std::vector<std::string>> walkSegments(std::string_view path);

/// The lists the route of `place` runs through in `file`; refused when the
/// bytes no longer hold them.
[[nodiscard]] Result<std::vector<container::ChainStep>> chainOf(const EditableFile& file, const FieldPlace& place);

/// The file with the entry the route of `place` ends on replaced by `bytes`,
/// every list above it laid out again (container::editEntry; the payload size
/// of a pack recomputed), and what that did to the lists of the way.
[[nodiscard]] Result<container::EntryReplacement> replaceAt(const EditableFile& file, const FieldPlace& place,
                                                            ByteSpan bytes);

/// The lists from the top of the file down to the entry that holds the record
/// of `place`: the last step is the wrapped record list the record sits in
/// (the records of a group, of item 26, of a namespace) and the index of the
/// record among them.
[[nodiscard]] Result<std::vector<container::ChainStep>> chainOfRecord(const EditableFile& file,
                                                                      const RecordPlace& place);

/// A record put into a file or taken out of it, and what that did.
struct RecordEdit
{
    Bytes file;
    u64 oldSize = 0;
    u64 newSize = 0;
    size_t index = 0; // the place of the record in its list
    u32 entryId = 0;  // the entry id it took, or had
    std::vector<container::ListChange> lists;
};

/// `bytes` (four class bytes and a list) put at the end of the wrapped record
/// list that holds the record of `sibling`, with the entry id the list gives
/// its last place (the game's lists number their records 0, 1, 2 ...), every
/// list above laid out again (container::insertEntry).
[[nodiscard]] Result<RecordEdit> insertRecordBeside(const EditableFile& file, const RecordPlace& sibling,
                                                    ByteSpan bytes);

/// The record of `place` taken out of its list; the records behind it move
/// up one place and take its number (container::removeEntry).
[[nodiscard]] Result<RecordEdit> removeRecord(const EditableFile& file, const RecordPlace& place);

/// The entity list of a group of a map: the lists from the main list down
/// to the wrapped record list the entities of the group sit in (item 21,
/// then 20, then the group record by its field 31, then its field 32), and
/// how many it holds.
struct GroupPlace
{
    std::vector<container::ChainStep> chain;
    std::string name;
    size_t entities = 0;
    size_t index = 0; // the place of the group among the groups
};

[[nodiscard]] Result<GroupPlace> entityListOfGroup(const EditableFile& file, std::string_view group);

/// `bytes` (four class bytes and a list) put at the end of the entity list
/// of `group`, numbered as its last place; every list above laid out again.
[[nodiscard]] Result<RecordEdit> appendEntityToGroup(const EditableFile& file, const GroupPlace& group, ByteSpan bytes);

/// What a copy of an entity differs in from the original.
struct EntityCopy
{
    u32 id = 0;            // field 10 of the copy
    std::string position;  // "x,y,z" for field 20; empty keeps the position of the original
    bool keepName = false; // the copy keeps field 12, the script name; else the field is left out
};

/// The bytes of a copy of the entity record at `span` of `file`: field 10 set
/// to the new id, field 20 to the position when one is given and fields 22
/// and 23, the navigation cell, following it (twice x and z, rounded down),
/// field 12 left out unless the copy keeps the name; every other field as
/// stored and in the stored order, the list laid out by the game's rule.
/// Refused when the record has no field 10 of four bytes, or a position is
/// given for a record without one.
[[nodiscard]] Result<Bytes> entityCopyBytes(const EditableFile& file, Span span, const EntityCopy& copy);

/// What a copy of a record of a pack differs in from the original.
struct RecordCopy
{
    std::string chunk;        // field 20 of the copy
    std::string name;         // field 21 of the copy; empty keeps the stored one
    bool hasGlobalId = false; // field 22 set to globalId; the record has to carry one then
    u32 globalId = 0;
};

/// The bytes of a copy of the record at `span` of `file`: field 20 set to the
/// chunk (with the NUL the stored chunk carries), field 21 to the name when
/// one is given (laid out as the stored name), field 22 to the global id when
/// one is given, the rest as stored.
[[nodiscard]] Result<Bytes> recordCopyBytes(const EditableFile& file, Span span, const RecordCopy& copy);

/// The chunk a new record takes beside the record with `chunk` in a pack:
/// the namespace and the kind (or group number) of that chunk with the
/// highest index the pack holds for the pair plus one; the chunks of a pack
/// are unique and gaps are left where records were deleted, so the index
/// is never reused. Refused for a chunk without the `[namespace]kind\index`
/// shape.
[[nodiscard]] Result<std::string> nextChunkBeside(const EditableFile& file, std::string_view chunk);

/// The global id a new record of a pack takes: item 19 of the pack is the
/// next index the pack hands out, so the id is (pack id << 22) | item 19 and
/// the item goes up by one (`fromCounter`); a pack without item 19 gives one
/// above the highest index of its own ids (the records whose high bits are
/// its pack id) and nothing is written.
struct NewGlobalId
{
    u32 id = 0;
    bool fromCounter = false;
    i32 counter = 0; // the value of item 19 before, when fromCounter
};

[[nodiscard]] Result<NewGlobalId> nextGlobalId(const EditableFile& file);

/// The bytes of the field.
[[nodiscard]] Result<Bytes> fieldBytes(const EditableFile& file, const FieldPlace& place);

/// How the bytes of a field are read and written.
struct FieldCodec
{
    FieldType type = FieldType::Bytes;
    /// The text is UTF-8 (the localisation spreadsheets); every other string
    /// of the game is Windows-1252.
    bool utf8 = false;
    /// The text fills the field, its trailing NUL included, with no length in
    /// front; another field holds the size (item 28/12 of a pack, 28/11).
    bool textBlock = false;
};

[[nodiscard]] FieldCodec codecOf(const ClassSchema& schema, const FieldEntry& field);

/// A value for a field: text as typed (UTF-8), or the bytes of a file.
struct EditValue
{
    std::string text;
    bool fromFile = false;
};

/// The value a field holds, as the text encodeValue() takes back to the same
/// bytes: numbers in decimal (floats with nine digits), vectors as numbers
/// separated by commas, strings as UTF-8, blobs as hex. Refused when the bytes
/// do not have the shape of the type.
[[nodiscard]] Result<std::string> valueText(const FieldCodec& codec, ByteSpan stored);

/// The bytes `value` takes in a field that holds `stored` now. A number or a
/// vector takes the size the field has; a string keeps the layout it has: an
/// i32 length in front, with the NUL inside the counted length when the
/// stored string had one, or the whole field for a text block. A string goes
/// to Windows-1252 unless the codec says UTF-8, and a character the code page
/// lacks is an error.
[[nodiscard]] Result<Bytes> encodeValue(const FieldCodec& codec, ByteSpan stored, const EditValue& value);

/// The derived fields an edit of `place` leaves as stored, one sentence each:
/// the counts, sizes and bounds the game keeps beside the field.
[[nodiscard]] std::vector<std::string> derivedFieldNotes(const FieldPlace& place);

/// One field set, and what that did.
struct FieldEdit
{
    Bytes file;
    std::string oldValue;
    std::string newValue;
    u64 oldSize = 0;
    u64 newSize = 0;
    std::vector<container::ListChange> lists; // the chain of the field, the top list first
    std::vector<std::string> recomputed;      // derived fields the edit set, "28/11 519570 -> 519583"
    std::vector<std::string> warnings;
    /// The record lacked the field and it was put in (insertField): at which
    /// place of the record, and behind which field.
    bool inserted = false;
    size_t insertIndex = 0;
    u32 insertAfter = 0; // 0 when it went first
    /// The field the value went into when it is not the one named: a turn of
    /// a structure piece without field 21 goes into its quarter turns, 61.
    u32 writtenAs = 0;
};

/// Sets the field to `value`: the entry replaced, the lists above it laid out
/// again, the payload size of a pack recomputed, the size field of a text
/// block set to the new size, the navigation cell 22 and 23 of an entity set
/// from a new position (and the cell 60 of a structure piece), the quarter
/// turns 61 of a structure piece set from a new rotation, then the result
/// opened again and the field read back from it.
[[nodiscard]] Result<FieldEdit> setField(const EditableFile& file, const FieldPlace& place, const EditValue& value);

/// Puts a field the record lacks into it with `value`, at the place the
/// stored order of its class gives: for an entity the one sequence its
/// family follows on every map of the game (entityFieldSequence), for a
/// record of a pack the order the records of the same class in the same file
/// keep; refused when neither names the field, and for a field below the
/// record's own list. The size of a number comes from its type, a string
/// takes the layout the records of the class store (the NUL counted when
/// they count one). The derived fields follow as for setField().
[[nodiscard]] Result<FieldEdit> insertField(const EditableFile& file, const RecordPlace& record,
                                            const FieldLookup& lookup, const EditValue& value);

/// A field set through a walk, and where the walk led.
struct WalkEdit
{
    WalkField walked;
    FieldEdit edit;
};

/// Sets the field a walk names (placeOnWalk(), setField()), and beyond a
/// field that is there:
/// - a field of the record the walk entered that the record lacks is put in
///   at the place the other records of its list keep it, a number by the size
///   of its type (CounterMax of a quest that carries none);
/// - field 20 of a block the record leaves at a zero byte is put in with its
///   block, {20 value}: the key of a text a quest has none of, the domain of a
///   quest without one;
/// - an empty value for field 20 of a block that holds nothing else takes it
///   out: the block goes back to the zero byte the game writes for a property
///   that is not set.
/// An edit below the copy of the quest file in the system pack (70/99/11)
/// sets the size beside it, 70/99/10.
[[nodiscard]] Result<WalkEdit> setOnWalk(const EditableFile& file, std::string_view path, const EditValue& value);

} // namespace th::lab
