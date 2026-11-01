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

NamedField namedField(const ClassSchema& root, std::string_view path)
{
    if (const FieldEntry* entry = fieldEntry(root, path)) {
        return NamedField{&root, entry, std::string(path)};
    }
    for (const ClassSchema& nested : registry()) {
        if (nested.flagged || nested.outer != root.name) {
            continue;
        }
        const std::vector<std::string> parts = str::split(path, '/');
        for (const std::string& outer : str::split(nested.outerPath, ' ')) {
            // the outer path, then at least one segment of the field behind it
            const std::vector<std::string> outerParts = str::split(outer, '/');
            if (outer.empty() || parts.size() <= outerParts.size()) {
                continue;
            }
            bool inside = true;
            for (size_t i = 0; i < outerParts.size() && inside; ++i) {
                inside = outerParts[i] == "*" || outerParts[i] == parts[i];
            }
            if (!inside) {
                continue;
            }
            std::string rest = parts[outerParts.size()];
            for (size_t i = outerParts.size() + 1; i < parts.size(); ++i) {
                rest += "/" + parts[i];
            }
            if (NamedField found = namedField(nested, rest); found.schema != nullptr) {
                return found;
            }
        }
    }
    return {};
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
