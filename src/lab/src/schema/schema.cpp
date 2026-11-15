#include "tables.hpp"

#include <th/core/strings.hpp>
#include <th/lab/schema.hpp>

#include <algorithm>
#include <vector>

namespace th::lab {

namespace {

/// One flat list of every table, built once. The tables themselves are
/// constexpr, so this only copies pointers.
const std::vector<ClassSchema>& registry()
{
    static const std::vector<ClassSchema> all = [] {
        std::vector<ClassSchema> out;
        for (std::span<const ClassSchema> table :
             {tables::models(), tables::materials(), tables::audio(), tables::maps(), tables::text(),
              tables::templates(), tables::packs(), tables::interfaceLayouts()}) {
            out.insert(out.end(), table.begin(), table.end());
        }
        return out;
    }();
    return all;
}

/// The next segment of a path and what is left of it.
std::string_view head(std::string_view path, std::string_view& rest)
{
    const size_t slash = path.find('/');
    if (slash == std::string_view::npos) {
        rest = {};
        return path;
    }
    rest = path.substr(slash + 1);
    return path.substr(0, slash);
}

} // namespace

std::string ClassFlag::text() const
{
    std::string out = "(";
    for (size_t i = 0; i < 4; ++i) {
        if (i != 0) {
            out += ',';
        }
        out += m_fixed[i] ? std::to_string(m_bytes[i]) : std::string("x");
    }
    out += ')';
    return out;
}

const char* typeName(FieldType type)
{
    switch (type) {
    case FieldType::Empty: return "empty";
    case FieldType::Byte: return "byte";
    case FieldType::Bool8: return "bool8";
    case FieldType::Int32: return "int32";
    case FieldType::UInt32: return "uint32";
    case FieldType::UInt64: return "uint64";
    case FieldType::Float32: return "float32";
    case FieldType::Id: return "id";
    case FieldType::String: return "string";
    case FieldType::Strings: return "strings";
    case FieldType::Bytes: return "bytes";
    case FieldType::Ints: return "ints";
    case FieldType::Floats: return "floats";
    case FieldType::Vec3: return "vec3";
    case FieldType::Quaternion: return "quaternion";
    case FieldType::Box: return "box";
    case FieldType::Sphere: return "sphere";
    case FieldType::Color: return "color";
    case FieldType::Colors: return "colors";
    case FieldType::Ref: return "ref";
    case FieldType::List: return "list";
    case FieldType::Record: return "record";
    case FieldType::Records: return "records";
    }
    return "?";
}

std::optional<FieldType> fieldTypeNamed(std::string_view name)
{
    for (int i = 0; i <= static_cast<int>(FieldType::Records); ++i) {
        const auto type = static_cast<FieldType>(i);
        if (str::iequals(typeName(type), name)) {
            return type;
        }
    }
    return std::nullopt;
}

const char* confidenceName(Confidence confidence)
{
    return confidence == Confidence::Fact ? "fact" : "hypothesis";
}

const char* scopeName(Scope scope)
{
    return scope == Scope::Pack ? "pack" : "map";
}

std::span<const ClassSchema> allClasses()
{
    return registry();
}

const ClassSchema* classSchema(const std::array<u8, 4>& flag, Scope scope)
{
    const ClassSchema* best = nullptr;
    for (const ClassSchema& schema : registry()) {
        if (!schema.flagged || schema.scope != scope || !schema.flag.matches(flag)) {
            continue;
        }
        // an exact class beats a family: the quest record (92,0,70,0) is not
        // an object template even though (x,y,70,0) covers its bytes
        if (!best || schema.flag.fixedBytes() > best->flag.fixedBytes()) {
            best = &schema;
        }
    }
    return best;
}

const ClassSchema* classSchema(std::string_view name)
{
    for (const ClassSchema& schema : registry()) {
        if (schema.name == name) {
            return &schema;
        }
    }
    return nullptr;
}

const ClassSchema* fileSchema(container::FileKind kind, std::string_view extension)
{
    switch (kind) {
    case container::FileKind::MapFile: return classSchema("map");
    case container::FileKind::ResourcePack: return classSchema("pack");
    case container::FileKind::BareList:
        // the bytes of both bare lists of the game are just a list; only the
        // extension tells the preset beside a map from the quest file
        if (str::iequals(extension, "env")) {
            return classSchema("environmentPreset");
        }
        if (str::iequals(extension, "spf")) {
            return classSchema("questFile");
        }
        return nullptr;
    default: return nullptr;
    }
}

bool pathMatches(std::string_view schemaPath, std::string_view path)
{
    while (!schemaPath.empty() || !path.empty()) {
        if (schemaPath.empty() || path.empty()) {
            return false;
        }
        std::string_view schemaRest;
        std::string_view rest;
        const std::string_view want = head(schemaPath, schemaRest);
        const std::string_view have = head(path, rest);
        if (want != "*" && want != have) {
            return false;
        }
        schemaPath = schemaRest;
        path = rest;
    }
    return true;
}

const FieldEntry* fieldEntry(const ClassSchema& schema, std::string_view path)
{
    for (const FieldEntry& field : schema.fields) {
        if (pathMatches(field.path, path)) {
            return &field;
        }
    }
    return nullptr;
}

const FieldEntry* fieldEntry(const std::array<u8, 4>& flag, std::string_view path, Scope scope)
{
    const ClassSchema* schema = classSchema(flag, scope);
    return schema ? fieldEntry(*schema, path) : nullptr;
}

namespace {

/// Which nested classes a walk down a path enters: those without class bytes
/// alone, or those with class bytes too, picked by the records on the way.
struct NestWalk
{
    bool flagged = false;
    std::span<const RecordOnPath> records;
};

/// Segments [from, to) of a path joined again.
std::string joinParts(const std::vector<std::string>& parts, size_t from, size_t to)
{
    std::string out;
    for (size_t i = from; i < to; ++i) {
        out += (i > from ? "/" : "") + parts[i];
    }
    return out;
}

/// Do the segments of `parts` from `from` on start with `outer`, "*" standing
/// for any segment?
bool startsWith(const std::vector<std::string>& parts, size_t from, const std::vector<std::string>& outer)
{
    for (size_t i = 0; i < outer.size(); ++i) {
        if (from + i >= parts.size() || (outer[i] != "*" && outer[i] != parts[from + i])) {
            return false;
        }
    }
    return true;
}

/// Does the record at `recordPath` belong to `nested`, a class with class
/// bytes standing at the outer path `outer`? Its bytes say so when the walk
/// has them; without them a class is taken that stands there alone.
bool standsAt(const ClassSchema& nested, const std::string& outer, const std::string& recordPath,
              std::span<const RecordOnPath> records)
{
    for (const RecordOnPath& record : records) {
        if (record.path == recordPath) {
            return classSchema(record.flag, nested.scope) == &nested;
        }
    }
    for (const ClassSchema& other : registry()) {
        if (&other == &nested || !other.flagged || other.outer != nested.outer) {
            continue;
        }
        const std::vector<std::string> paths = str::split(other.outerPath, ' ');
        if (std::find(paths.begin(), paths.end(), outer) != paths.end()) {
            return false;
        }
    }
    return true;
}

/// The field at the segments of `parts` from `from` on, read as `root` and
/// through the classes nested in it that the walk enters.
NamedField walkNested(const ClassSchema& root, const std::vector<std::string>& parts, size_t from, const NestWalk& walk)
{
    const std::string path = joinParts(parts, from, parts.size());
    if (const FieldEntry* entry = fieldEntry(root, path)) {
        return NamedField{&root, entry, path};
    }
    for (const ClassSchema& nested : registry()) {
        if (nested.outer != root.name || (nested.flagged && !walk.flagged)) {
            continue;
        }
        for (const std::string& outer : str::split(nested.outerPath, ' ')) {
            // the outer path, then at least one segment of the field behind it
            const std::vector<std::string> outerParts = str::split(outer, '/');
            const size_t inner = from + outerParts.size();
            if (outer.empty() || parts.size() <= inner || !startsWith(parts, from, outerParts)) {
                continue;
            }
            if (nested.flagged && !standsAt(nested, outer, joinParts(parts, 0, inner), walk.records)) {
                continue;
            }
            if (NamedField found = walkNested(nested, parts, inner, walk); found.schema != nullptr) {
                return found;
            }
        }
    }
    return {};
}

} // namespace

NamedField namedField(const ClassSchema& root, std::string_view path)
{
    return walkNested(root, str::split(path, '/'), 0, NestWalk{});
}

NamedField nestedField(const ClassSchema& root, std::string_view path, std::span<const RecordOnPath> records)
{
    return walkNested(root, str::split(path, '/'), 0, NestWalk{true, records});
}

std::string_view fieldName(const std::array<u8, 4>& flag, std::string_view path, Scope scope)
{
    const FieldEntry* entry = fieldEntry(flag, path, scope);
    return entry ? entry->name : std::string_view();
}

std::string joinPath(std::string_view parent, u32 id)
{
    std::string out(parent);
    if (!out.empty()) {
        out += '/';
    }
    out += std::to_string(id);
    return out;
}

} // namespace th::lab
