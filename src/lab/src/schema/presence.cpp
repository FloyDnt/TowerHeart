#include "walk.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/schema.hpp>
#include <th/project/catalog.hpp>

#include <map>
#include <string>
#include <unordered_map>

namespace th::lab {
namespace {

/// One class while the sweep runs: how many of its records were seen and how
/// many of them carried each named field.
struct Counter
{
    const ClassSchema* schema = nullptr;
    size_t records = 0;
    std::vector<size_t> present;
};

class Sweep
{
public:
    explicit Sweep(FieldVisit fieldVisit = {}, ListVisit listVisit = {})
        : m_fieldVisit(std::move(fieldVisit)), m_listVisit(std::move(listVisit))
    {
        for (const ClassSchema& schema : allClasses()) {
            Counter counter;
            counter.schema = &schema;
            counter.present.assign(schema.fields.size(), 0);
            m_counters.emplace(schema.name, std::move(counter));
        }
        for (const ClassSchema& schema : allClasses()) {
            if (!schema.outer.empty()) {
                m_children[schema.outer].push_back(&schema);
            }
        }
    }

    /// Counts one instance of a class and walks the classes nested in it.
    void visit(const ClassSchema& schema, ByteSpan file, const container::List& list, int depth)
    {
        if (depth > 8) {
            return;
        }
        Counter& counter = m_counters.at(schema.name);
        ++counter.records;
        if (m_listVisit) {
            m_listVisit(schema, list);
        }
        // the lists a path steps through on its way, handed to the list visit
        // under the class the path belongs to
        const walk::ListVisit onList = [&](const container::List& inner) {
            if (m_listVisit) {
                m_listVisit(schema, inner);
            }
        };
        for (size_t i = 0; i < schema.fields.size(); ++i) {
            if (m_fieldVisit || m_listVisit) {
                walk::forEachEntry(
                    file, list, schema.fields[i].path,
                    [&](const container::Entry& entry) {
                        if (m_fieldVisit) {
                            m_fieldVisit(schema, schema.fields[i], entry);
                        }
                    },
                    onList);
            } else if (walk::hasPath(file, list, schema.fields[i].path)) {
                ++counter.present[i];
            }
        }
        for (const std::string& path : str::split(std::string(schema.childPaths), ' ')) {
            if (path.empty()) {
                continue;
            }
            walk::forEach(
                file, list, path, true,
                [&](const walk::Target& target) {
                    const ClassSchema* nested = target.hasFlag ? classSchema(target.flag, schema.scope) : nullptr;
                    if (nested != nullptr && nested != &schema) {
                        visit(*nested, file, target.list, depth + 1);
                    } else if (nested == &schema) {
                        visit(schema, file, target.list, depth + 1);
                    } else if (m_listVisit) {
                        // a record of a class the schema does not name: its
                        // list is still one the walk reached
                        m_listVisit(schema, target.list);
                    }
                },
                onList);
        }
        visitChildren(schema, file, list, depth);
    }

    /// The classes nested in `schema` at their outer paths in `list`: records
    /// by their class bytes, blocks of one shape at each path a class names.
    void visitChildren(const ClassSchema& schema, ByteSpan file, const container::List& list, int depth)
    {
        const auto children = m_children.find(schema.name);
        if (children == m_children.end()) {
            return;
        }
        const walk::ListVisit onList = [&](const container::List& inner) {
            if (m_listVisit) {
                m_listVisit(schema, inner);
            }
        };
        for (const ClassSchema* child : children->second) {
            for (const std::string& outerPath : str::split(child->outerPath, ' ')) {
                walk::forEach(
                    file, list, outerPath, child->flagged,
                    [&](const walk::Target& target) {
                        if (child->flagged && (!target.hasFlag || !child->flag.matches(target.flag))) {
                            if (m_listVisit) {
                                m_listVisit(schema, target.list);
                            }
                            return;
                        }
                        // a family shares its bytes with the exact classes nested next
                        // to it, so the record goes to the class the flag really names
                        if (child->flagged && classSchema(target.flag, child->scope) != child) {
                            return;
                        }
                        visit(*child, file, target.list, depth + 1);
                    },
                    onList);
            }
        }
    }

    [[nodiscard]] std::vector<ClassPresence> build() const
    {
        std::vector<ClassPresence> out;
        for (const ClassSchema& schema : allClasses()) {
            const Counter& counter = m_counters.at(schema.name);
            if (counter.records == 0) {
                continue;
            }
            ClassPresence presence;
            presence.className = schema.name;
            presence.records = counter.records;
            for (size_t i = 0; i < schema.fields.size(); ++i) {
                presence.fields.push_back(FieldPresence{schema.fields[i].path, counter.present[i]});
            }
            out.push_back(std::move(presence));
        }
        return out;
    }

private:
    FieldVisit m_fieldVisit;
    ListVisit m_listVisit;
    std::unordered_map<std::string_view, Counter> m_counters;
    std::unordered_map<std::string_view, std::vector<const ClassSchema*>> m_children;
};

} // namespace

Result<std::vector<ClassPresence>> schemaPresence(const project::Catalog& catalog, const PresenceProgress& progress)
{
    std::map<std::filesystem::path, std::vector<const project::AssetEntry*>> byFile;
    for (const project::AssetEntry& asset : catalog.assets()) {
        if (asset.chunk.empty()) {
            continue;
        }
        const ClassSchema* schema = classSchema(asset.flag, Scope::Pack);
        if (schema && schema->outer.empty()) {
            byFile[asset.file].push_back(&asset);
        }
    }
    if (byFile.empty()) {
        return Error("no record of the catalog carries a class the schema names");
    }

    Sweep sweep;
    size_t done = 0;
    for (const auto& [path, entries] : byFile) {
        if (progress) {
            progress(done, byFile.size(), file::toUtf8(path.filename()));
        }
        ++done;
        Result<container::Pack> pack = container::Pack::open(path);
        if (!pack) {
            continue;
        }
        for (const project::AssetEntry* entry : entries) {
            const container::AssetRecord* found = pack->findRecord(entry->chunk);
            const Span span = found ? found->span : Span{entry->offset, entry->offset + entry->size};
            std::optional<container::Record> record = container::parseRecord(pack->bytes(), span);
            if (!record) {
                continue;
            }
            const ClassSchema* schema = classSchema(record->flag, Scope::Pack);
            if (!schema || !schema->outer.empty()) {
                continue;
            }
            sweep.visit(*schema, pack->bytes(), record->list, 0);
        }
    }
    if (progress) {
        progress(byFile.size(), byFile.size(), std::string());
    }
    return sweep.build();
}

Result<std::vector<ClassPresence>> schemaPresenceInFile(const std::filesystem::path& file, std::string_view root,
                                                        u64 start)
{
    const ClassSchema* schema = classSchema(root);
    if (!schema) {
        return Error("the schema holds no class called " + std::string(root));
    }
    Result<Bytes> data = th::file::readAll(file);
    if (!data) {
        return Error(data.error().message);
    }
    const ByteSpan bytes(*data);
    std::optional<container::List> list = container::parseList(bytes, Span{start, bytes.size()});
    if (!list) {
        return Error("no list starts at offset " + std::to_string(start) + " of " + th::file::toUtf8(file.filename()));
    }
    Sweep sweep;
    sweep.visit(*schema, bytes, *list, 0);
    return sweep.build();
}

void visitFields(ByteSpan file, const ClassSchema& root, const container::List& list, const FieldVisit& visit)
{
    Sweep sweep(visit);
    sweep.visit(root, file, list, 0);
}

void visitSchema(ByteSpan file, const ClassSchema& root, const container::List& list, const FieldVisit& fieldVisit,
                 const ListVisit& listVisit)
{
    Sweep sweep(fieldVisit, listVisit);
    sweep.visit(root, file, list, 0);
}

} // namespace th::lab
