#pragma once

#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace th::project {
class Catalog;
}

namespace th::lab {

/// The four class bytes of a record. A byte spelled `kAny` stands for a family
/// that shares one layout: materials are (x,6,65,0), the placed objects of a
/// map (x,y,70,0). A default built flag matches every class.
class ClassFlag
{
public:
    static constexpr int kAny = -1;

    constexpr ClassFlag() = default;
    constexpr ClassFlag(int a, int b, int c, int d)
        : m_bytes{byteOf(a), byteOf(b), byteOf(c), byteOf(d)}, m_fixed{a >= 0, b >= 0, c >= 0, d >= 0}
    {}
    constexpr explicit ClassFlag(const std::array<u8, 4>& flag) : m_bytes(flag), m_fixed{true, true, true, true} {}

    [[nodiscard]] constexpr bool matches(const std::array<u8, 4>& flag) const
    {
        for (size_t i = 0; i < 4; ++i) {
            if (m_fixed[i] && m_bytes[i] != flag[i]) {
                return false;
            }
        }
        return true;
    }

    /// How many of the four bytes are spelled out: an exact class beats a
    /// family when both match the same record.
    [[nodiscard]] constexpr int fixedBytes() const
    {
        int count = 0;
        for (bool fixed : m_fixed) {
            count += fixed ? 1 : 0;
        }
        return count;
    }

    [[nodiscard]] constexpr const std::array<u8, 4>& bytes() const { return m_bytes; }
    [[nodiscard]] constexpr bool fixed(size_t index) const { return m_fixed[index]; }

    /// "(x,6,65,0)"
    [[nodiscard]] std::string text() const;

private:
    static constexpr u8 byteOf(int value) { return value >= 0 ? static_cast<u8>(value) : u8{0}; }

    std::array<u8, 4> m_bytes{};
    std::array<bool, 4> m_fixed{};
};

/// What a named field holds. The shapes come from the format notes, not from
/// a guess made while reading: a field whose content is not settled carries no
/// entry at all.
enum class FieldType
{
    Empty,      // a one byte empty list
    Byte,       // a single byte that is not a flag
    Bool8,      // a single byte, 0 or 1
    Int32,      // signed, four bytes
    UInt32,     // unsigned, four bytes
    UInt64,     // unsigned, eight bytes
    Float32,    // four bytes
    Id,         // a four byte identifier (entity, template, global)
    String,     // int32 length followed by the characters
    Strings,    // int32 count followed by that many strings
    Bytes,      // a blob whose layout the note describes
    Ints,       // an array of int32
    Floats,     // an array of float32
    Vec3,       // three floats
    Quaternion, // four floats, x y z w
    Box,        // 60 bytes: three axes, half sizes and the centre
    Sphere,     // 16 bytes: centre and radius
    Color,      // a packed colour, bytes R G B by rising address
    Colors,     // several packed colours in a row
    Ref,        // a reference block, usually {20 chunk, 21 name}
    List,       // a nested list with named fields of its own
    Record,     // a nested record
    Records     // a wrapped list of records, {1 -> records}
};

[[nodiscard]] const char* typeName(FieldType type);

/// The type typeName() spells `name`, case aside.
[[nodiscard]] std::optional<FieldType> fieldTypeNamed(std::string_view name);

/// How firmly the note holds the meaning below.
enum class Confidence
{
    Fact,
    Hypothesis
};

[[nodiscard]] const char* confidenceName(Confidence confidence);

/// Where the records of a class live. The same four bytes mean different
/// records in a pack and in a map: (x,y,70,0) is an object template inside a
/// resource pack and a placed entity inside a map.
enum class Scope
{
    Pack,
    Map
};

[[nodiscard]] const char* scopeName(Scope scope);

/// One named field. `path` runs from the record the class describes: "16" is
/// a field of the record itself, "1/16" a field of the list stored in field 1,
/// and a "*" segment stands for any element of a wrapped record list.
struct FieldEntry
{
    std::string_view path;
    std::string_view name;
    FieldType type = FieldType::Bytes;
    std::string_view meaning;
    Confidence confidence = Confidence::Fact;
    bool always = false; // the note counted the field in every record of the class
};

/// One record class of the game.
struct ClassSchema
{
    std::string_view name; // unique key of the class inside the schema
    ClassFlag flag;
    bool flagged = true; // the header and the main list of a map carry no class bytes
    Scope scope = Scope::Pack;
    std::string_view summary;
    std::span<const FieldEntry> fields;
    /// Records the catalog does not index of its own: `outer` names the class
    /// the walk starts from and `outerPath` the path inside it, or several
    /// paths separated by spaces where blocks of one shape stand side by side
    /// (the nine morale levels of item 60 of the system pack).
    std::string_view outer;
    std::string_view outerPath;
    /// Paths inside a record of this class where records of other classes
    /// of the schema nest, separated by spaces: the controls inside a panel
    /// of a window. The class of each nested record is read off its flag.
    std::string_view childPaths;
};

[[nodiscard]] std::span<const ClassSchema> allClasses();

/// The class the flag belongs to. An exact class wins over a family: the quest
/// record (92,0,70,0) is not an object template even though (x,y,70,0) is.
[[nodiscard]] const ClassSchema* classSchema(const std::array<u8, 4>& flag, Scope scope = Scope::Pack);
[[nodiscard]] const ClassSchema* classSchema(std::string_view name);

/// The schema of a file opened whole: the main list of a map, the top list of
/// a pack, and for a file that is nothing but a list the class its extension
/// names - a .env is the field list of an environment preset without the
/// record around it, a .spf the quest file. Null for a file whose bytes carry
/// no named fields.
[[nodiscard]] const ClassSchema* fileSchema(container::FileKind kind, std::string_view extension);

[[nodiscard]] const FieldEntry* fieldEntry(const ClassSchema& schema, std::string_view path);
[[nodiscard]] const FieldEntry* fieldEntry(const std::array<u8, 4>& flag, std::string_view path,
                                           Scope scope = Scope::Pack);

/// A field named by a class, or by a class without class bytes nested in it.
struct NamedField
{
    const ClassSchema* schema = nullptr; // null when no class names the field
    const FieldEntry* field = nullptr;
    std::string path; // the path inside `schema`
};

/// The field at `path` of a list read as `root`: an entry of `root` itself,
/// or of a class nested in it at one of its outer paths, which then names the
/// rest of the path ("60/37/20" of the system tables is field 20 of the
/// moraleLevel nested at 60/37). Records nested in `root` are not looked into:
/// their class bytes say what they are.
[[nodiscard]] NamedField namedField(const ClassSchema& root, std::string_view path);

/// A record on the way down to a field: its path inside the list read as the
/// root and its class bytes.
struct RecordOnPath
{
    std::string path;
    std::array<u8, 4> flag{};
};

/// The field at `path` of a list read as `root`, through every class the
/// schema nests in it at an outer path, with class bytes or without (a field of
/// a cutsceneTrack at 20/1/* of a cutsceneBody at 120/1/* of a map). Where a
/// record stands at an outer path, its class bytes among `records` say which
/// class it is (the kinds of event of a track share one outer path); without
/// them a class is taken that stands at that outer path alone.
[[nodiscard]] NamedField nestedField(const ClassSchema& root, std::string_view path,
                                     std::span<const RecordOnPath> records = {});

/// The name of a field, empty when the schema does not carry one.
[[nodiscard]] std::string_view fieldName(const std::array<u8, 4>& flag, std::string_view path,
                                         Scope scope = Scope::Pack);

/// "1/16" from the path a survey descended into and the id of a field in it.
[[nodiscard]] std::string joinPath(std::string_view parent, u32 id);

/// Whether the observed path matches a schema path, "*" standing for any
/// single segment.
[[nodiscard]] bool pathMatches(std::string_view schemaPath, std::string_view path);

/// How often each named field of a class is really there. The walk follows
/// only the paths the schema names, so it costs one pass over the records.
struct FieldPresence
{
    std::string_view path;
    size_t present = 0;
};

struct ClassPresence
{
    std::string_view className;
    size_t records = 0;
    std::vector<FieldPresence> fields;
};

using PresenceProgress = std::function<void(size_t done, size_t total, const std::string& current)>;

/// Walks every catalog record whose class the schema names, and the classes
/// nested in them. Classes rooted in a file of their own (the lists of a map,
/// the top level of a pack) are left to schemaPresenceInFile().
[[nodiscard]] Result<std::vector<ClassPresence>> schemaPresence(const project::Catalog& catalog,
                                                                const PresenceProgress& progress = {});

/// The same for a class that has no catalog record: `root` names the class the
/// bytes at `start` hold, and the classes nested in it are walked as well.
[[nodiscard]] Result<std::vector<ClassPresence>> schemaPresenceInFile(const std::filesystem::path& file,
                                                                      std::string_view root, u64 start);

/// One field the schema names, met in the bytes of a file: the class and the
/// entry of the schema, and the entry of the list that holds its bytes.
using FieldVisit =
    std::function<void(const ClassSchema& schema, const FieldEntry& field, const container::Entry& entry)>;

/// Calls `visit` on every field of the schema in `list`, read as a record of
/// class `root`, and in the classes nested in it: the walk schemaPresence()
/// counts, handing out the bytes instead of a count.
void visitFields(ByteSpan file, const ClassSchema& root, const container::List& list, const FieldVisit& visit);

/// One list the schema walk steps through: `list` itself under `root`, the
/// lists on the way to every named field and every nested class, and the
/// lists of the nested records themselves. A list the walk reaches by more
/// than one path is handed out once per path.
using ListVisit = std::function<void(const ClassSchema& schema, const container::List& list)>;

/// Both visits in one walk: `fieldVisit` as visitFields() calls it, and
/// `listVisit` on every list that walk steps through, so a caller sees the
/// whole structure the schema knows below `list` without a heuristic of its
/// own. The entries of the named fields themselves are not read as lists:
/// their type says what they hold.
void visitSchema(ByteSpan file, const ClassSchema& root, const container::List& list, const FieldVisit& fieldVisit,
                 const ListVisit& listVisit);

} // namespace th::lab
