#pragma once

#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/container/writer.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/schema.hpp>

#include <array>
#include <memory>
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
/// built from lists.
[[nodiscard]] Result<EditableFile> openEditable(Bytes data, std::string_view extension);
[[nodiscard]] Result<EditableFile> openEditable(std::shared_ptr<const Bytes> data, std::string_view extension);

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

/// A field of the top list of the file: `path` from the top list of a pack,
/// the main list of a map or the list of a bare file (28/12 of a pack).
[[nodiscard]] Result<FieldPlace> placeInFile(const EditableFile& file, std::string_view path);

/// The lists the route of `place` runs through in `file`; refused when the
/// bytes no longer hold them.
[[nodiscard]] Result<std::vector<container::ChainStep>> chainOf(const EditableFile& file, const FieldPlace& place);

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
};

/// Sets the field to `value`: the entry replaced, the lists above it laid out
/// again, the payload size of a pack recomputed, the size field of a text
/// block set to the new size, then the result opened again and the field
/// read back from it.
[[nodiscard]] Result<FieldEdit> setField(const EditableFile& file, const FieldPlace& place, const EditValue& value);

} // namespace th::lab
