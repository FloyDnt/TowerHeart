#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/report.hpp>

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace th::lab {

namespace {

std::string number(f32 value)
{
    std::ostringstream out;
    out << value;
    return out.str();
}

std::string percent(double share)
{
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << share * 100.0 << "%";
    return out.str();
}

std::string pad(std::string text, size_t width)
{
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

/// The width of a column of names: the longest of them with a blank behind
/// it, so that no name runs into the column after, and `least` at least.
size_t nameWidth(const std::vector<std::string>& names, size_t least)
{
    size_t width = least;
    for (const std::string& name : names) {
        width = std::max(width, name.size() + 1);
    }
    return width;
}

std::string quoted(const std::string& text)
{
    std::string out = "\"";
    for (char c : text) {
        out += (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7f) ? c : '.';
    }
    return out + "\"";
}

std::string kindList(const std::vector<std::pair<container::NodeKind, size_t>>& kinds)
{
    std::string out;
    for (const auto& [kind, count] : kinds) {
        out += (out.empty() ? "" : ", ");
        out += std::string(container::nodeKindName(kind)) + " x" + std::to_string(count);
    }
    return out;
}

json::Value bytesJson(const Bytes& bytes)
{
    return json::Value(str::hex(bytes, bytes.size()));
}

void appendFieldDetail(std::ostringstream& out, const FieldStats& field, const std::string& indent)
{
    if (!field.commonSizes.empty()) {
        out << indent << "sizes: " << field.minSize << ".." << field.maxSize << "  common:";
        for (const auto& [size, count] : field.commonSizes) {
            out << " " << size << "x" << count;
        }
        out << "\n";
    }
    if (!field.byteValues.empty()) {
        out << indent << "byte values (" << field.distinctBytes << " distinct):";
        for (const auto& [value, count] : field.byteValues) {
            std::ostringstream cell;
            cell << " 0x" << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(value);
            out << cell.str() << "x" << std::dec << count;
        }
        out << "\n";
    }
    if (field.words) {
        out << indent << "i32: " << field.minI32 << ".." << field.maxI32 << "  top:";
        for (const auto& [value, count] : field.topI32) {
            out << " " << value << "x" << count;
        }
        out << "\n";
        if (field.plausibleF32) {
            out << indent << "f32: " << number(field.minF32) << ".." << number(field.maxF32) << " ("
                << field.plausibleF32 << " plausible)  top:";
            for (const auto& [value, count] : field.topF32) {
                out << " " << number(value) << "x" << count;
            }
            out << "\n";
        }
    }
    if (field.lists) {
        out << indent << "lists: " << field.lists << "  elements " << field.minElements << ".." << field.maxElements
            << "\n";
    }
    if (field.strings) {
        out << indent << "strings: " << field.strings << "  top:";
        for (const auto& [text, count] : field.topStrings) {
            out << " " << quoted(text) << "x" << count;
        }
        out << "\n";
    }
    if (field.raw) {
        out << indent << "raw: " << field.raw << "  sizes:";
        for (const auto& [size, count] : field.topRawSizes) {
            out << " " << size << "x" << count;
        }
        out << "\n";
    }
}

json::Value fieldJson(const FieldStats& field)
{
    json::Value out = json::Value::object();
    out.set("id", field.id);
    out.set("present", field.present);
    out.set("share", field.share);
    out.set("minSize", field.minSize);
    out.set("maxSize", field.maxSize);

    json::Value sizes = json::Value::array();
    for (const auto& [size, count] : field.commonSizes) {
        json::Value item = json::Value::object();
        item.set("size", size);
        item.set("count", count);
        sizes.push(std::move(item));
    }
    out.set("commonSizes", std::move(sizes));

    json::Value kinds = json::Value::object();
    for (const auto& [kind, count] : field.kinds) {
        kinds.set(container::nodeKindName(kind), count);
    }
    out.set("kinds", std::move(kinds));

    if (!field.byteValues.empty()) {
        json::Value values = json::Value::array();
        for (const auto& [value, count] : field.byteValues) {
            json::Value item = json::Value::object();
            item.set("value", value);
            item.set("count", count);
            values.push(std::move(item));
        }
        out.set("byteValues", std::move(values));
        out.set("distinctBytes", field.distinctBytes);
    }
    if (field.words) {
        out.set("words", field.words);
        out.set("minI32", field.minI32);
        out.set("maxI32", field.maxI32);
        json::Value top = json::Value::array();
        for (const auto& [value, count] : field.topI32) {
            json::Value item = json::Value::object();
            item.set("value", value);
            item.set("count", count);
            top.push(std::move(item));
        }
        out.set("topI32", std::move(top));
        out.set("plausibleF32", field.plausibleF32);
        if (field.plausibleF32) {
            out.set("minF32", field.minF32);
            out.set("maxF32", field.maxF32);
            json::Value floats = json::Value::array();
            for (const auto& [value, count] : field.topF32) {
                json::Value item = json::Value::object();
                item.set("value", value);
                item.set("count", count);
                floats.push(std::move(item));
            }
            out.set("topF32", std::move(floats));
        }
    }
    if (field.lists) {
        out.set("lists", field.lists);
        out.set("minElements", field.minElements);
        out.set("maxElements", field.maxElements);
    }
    if (field.strings) {
        out.set("strings", field.strings);
        json::Value top = json::Value::array();
        for (const auto& [text, count] : field.topStrings) {
            json::Value item = json::Value::object();
            item.set("value", text);
            item.set("count", count);
            top.push(std::move(item));
        }
        out.set("topStrings", std::move(top));
    }
    if (field.raw) {
        out.set("raw", field.raw);
        json::Value top = json::Value::array();
        for (const auto& [size, count] : field.topRawSizes) {
            json::Value item = json::Value::object();
            item.set("size", size);
            item.set("count", count);
            top.push(std::move(item));
        }
        out.set("topRawSizes", std::move(top));
    }
    return out;
}

/// The schema entry of one field of a survey, empty when the schema names none.
const FieldEntry* namedField(const ClassSchema* schema, const ClassStats& stats, u32 id)
{
    return schema ? fieldEntry(*schema, joinPath(stats.pathText, id)) : nullptr;
}

/// What the nodes of one tree share on the way down: the schema that names
/// the fields, the depth the text stops at and the records passed, whose
/// class bytes name the fields of the classes nested in the schema.
struct TreeWalk
{
    const ClassSchema* schema = nullptr;
    int maxDepth = 0;
    std::vector<RecordOnPath> records;
};

/// The schema entry of the node at `path`, null at the root.
const FieldEntry* treeName(const TreeWalk& walk, const std::string& path, int depth)
{
    return (walk.schema && depth > 0) ? nestedField(*walk.schema, path, walk.records).field : nullptr;
}

/// Runs `visit` over the children of `node` with the node among the records
/// passed while it is a record below the root.
template <class Visit>
void throughChildren(const container::Node& node, const std::string& path, TreeWalk& walk, Visit&& visit)
{
    const bool passed = node.record && !path.empty();
    if (passed) {
        walk.records.push_back({path, node.record->flag});
    }
    for (const container::Node& child : node.children) {
        visit(child, joinPath(path, child.id));
    }
    if (passed) {
        walk.records.pop_back();
    }
}

/// One line per node of the structure tree, with the name the schema knows.
void renderNode(const container::Node& node, const std::string& path, int depth, TreeWalk& walk, std::string& out)
{
    out.append(static_cast<size_t>(depth) * 2, ' ');
    out += "[" + std::to_string(node.id) + "]";
    if (const FieldEntry* named = treeName(walk, path, depth)) {
        out += " " + std::string(named->name);
    }
    out +=
        " @" + std::to_string(node.span.offset) + " +" + std::to_string(node.span.size()) + "  " + node.preview + "\n";
    if (depth >= walk.maxDepth) {
        return;
    }
    throughChildren(node, path, walk, [&](const container::Node& child, const std::string& childPath) {
        renderNode(child, childPath, depth + 1, walk, out);
    });
    if (node.truncated) {
        out.append(static_cast<size_t>(depth + 1) * 2, ' ');
        out += "...\n";
    }
}

/// One node of the structure tree as JSON, with the nodes below it the text
/// prints.
json::Value nodeJson(const container::Node& node, const std::string& path, int depth, TreeWalk& walk)
{
    json::Value out = json::Value::object();
    out.set("id", node.id);
    out.set("offset", node.span.offset);
    out.set("size", node.span.size());
    out.set("type", container::nodeKindName(node.kind));
    const FieldEntry* named = treeName(walk, path, depth);
    out.set("name", named ? std::string(named->name) : std::string());
    if (node.record) {
        out.set("class", node.record->flagText());
        out.set("entries", node.record->list.size());
    } else if (node.list) {
        out.set("entries", node.list->size());
    } else {
        out.set("value", node.preview);
    }
    json::Value children = json::Value::array();
    if (depth < walk.maxDepth) {
        throughChildren(node, path, walk, [&](const container::Node& child, const std::string& childPath) {
            children.push(nodeJson(child, childPath, depth + 1, walk));
        });
    }
    out.set("children", std::move(children));
    out.set("cut", node.truncated);
    return out;
}

const char* modeName(FindQuery::Mode mode)
{
    switch (mode) {
    case FindQuery::Mode::F32Range: return "f32";
    case FindQuery::Mode::I32Equal: return "i32";
    case FindQuery::Mode::ByteString: return "bytes";
    case FindQuery::Mode::Text: return "text";
    }
    return "?";
}

std::string queryText(const FindQuery& query)
{
    switch (query.mode) {
    case FindQuery::Mode::F32Range: return number(query.low) + ":" + number(query.high);
    case FindQuery::Mode::I32Equal: return std::to_string(query.value);
    case FindQuery::Mode::ByteString: return str::hex(query.pattern, query.pattern.size());
    case FindQuery::Mode::Text: return quoted(query.text);
    }
    return std::string();
}

} // namespace

std::string describe(const Target& target)
{
    std::ostringstream out;
    out << file::toUtf8(target.address.file.filename());
    if (!target.address.chunk.empty()) {
        out << "|" << target.address.chunk;
    }
    if (!target.address.name.empty()) {
        out << "  " << quoted(target.address.name);
    }
    out << "  @" << target.span.offset << " +" << target.span.size();
    if (target.record) {
        out << "  record " << target.record->flagText() << ", " << target.record->list.size() << " fields";
    }
    return out.str();
}

json::Value targetJson(const Target& target)
{
    json::Value out = json::Value::object();
    out.set("file", file::toUtf8(target.address.file));
    out.set("chunk", target.address.chunk);
    out.set("name", target.address.name);
    out.set("offset", target.span.offset);
    out.set("size", target.span.size());
    if (target.record) {
        out.set("class", target.record->flagText());
        out.set("fields", target.record->list.size());
    }
    return out;
}

std::string renderHex(const HexDump& dump)
{
    std::ostringstream out;
    const size_t hexWidth = dump.width * 3 - 1;
    for (const HexLine& line : dump.lines) {
        for (const std::string& mark : line.marks) {
            out << pad("", 10) << mark << "\n";
        }
        std::ostringstream offset;
        offset << std::setw(8) << std::setfill('0') << line.offset;
        out << offset.str() << "  " << pad(line.hex, hexWidth);
        if (!line.ascii.empty()) {
            out << "  " << line.ascii;
        }
        out << "\n";
    }
    return out.str();
}

json::Value hexJson(const HexDump& dump)
{
    json::Value lines = json::Value::array();
    for (const HexLine& line : dump.lines) {
        json::Value item = json::Value::object();
        item.set("offset", line.offset);
        item.set("hex", line.hex);
        item.set("ascii", line.ascii);
        if (!line.marks.empty()) {
            json::Value marks = json::Value::array();
            for (const std::string& mark : line.marks) {
                marks.push(json::Value(str::trim(mark)));
            }
            item.set("fields", std::move(marks));
        }
        lines.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("offset", dump.span.offset);
    out.set("size", dump.span.size());
    out.set("width", dump.width);
    out.set("lines", std::move(lines));
    return out;
}

std::string renderTree(const container::Node& root, const ClassSchema* schema, int maxDepth)
{
    std::string out;
    TreeWalk walk{schema, maxDepth, {}};
    renderNode(root, std::string(), 0, walk, out);
    return out;
}

json::Value treeJson(const container::Node& root, const ClassSchema* schema, int maxDepth)
{
    TreeWalk walk{schema, maxDepth, {}};
    return nodeJson(root, std::string(), 0, walk);
}

std::string renderStats(const ClassStats& stats, std::optional<u32> field, const ClassSchema* schema)
{
    std::ostringstream out;
    out << "class " << stats.flagText;
    if (schema) {
        out << " " << schema->name;
    }
    out << ": " << stats.records << " records in " << stats.files << " files";
    if (!stats.pathText.empty()) {
        out << ", field path " << stats.pathText << " resolved in " << stats.surveyed;
    }
    if (!stats.walk.empty()) {
        out << ", walked to along " << stats.walk;
    }
    out << "\n";
    std::vector<std::string> labels;
    for (const FieldStats& item : stats.fields) {
        if (field && item.id != *field) {
            labels.emplace_back(); // not shown: no part of the width
            continue;
        }
        const FieldEntry* named = namedField(schema, stats, item.id);
        const bool unknown = named == nullptr && schema != nullptr && item.share >= kUnknownShare;
        labels.push_back(named ? std::string(named->name) : std::string(unknown ? "?" : ""));
    }
    const size_t width = nameWidth(labels, 20);
    for (size_t i = 0; i < stats.fields.size(); ++i) {
        const FieldStats& item = stats.fields[i];
        if (field && item.id != *field) {
            continue;
        }
        out << "  [" << pad(std::to_string(item.id), 4) << "] " << pad(labels[i], width)
            << pad(std::to_string(item.present), 7) << " " << pad(percent(item.share), 7) << " " << kindList(item.kinds)
            << "\n";
        appendFieldDetail(out, item, std::string(9 + width, ' '));
    }
    if (field && std::none_of(stats.fields.begin(), stats.fields.end(),
                              [field](const FieldStats& item) { return item.id == *field; })) {
        out << "  no record of the class carries field " << *field << "\n";
    }
    return out.str();
}

json::Value statsJson(const ClassStats& stats, std::optional<u32> field, const ClassSchema* schema)
{
    json::Value fields = json::Value::array();
    for (const FieldStats& item : stats.fields) {
        if (field && item.id != *field) {
            continue;
        }
        json::Value entry = fieldJson(item);
        if (const FieldEntry* named = namedField(schema, stats, item.id)) {
            entry.set("name", std::string(named->name));
            entry.set("type", std::string(typeName(named->type)));
            entry.set("meaning", std::string(named->meaning));
            entry.set("confidence", std::string(confidenceName(named->confidence)));
        }
        fields.push(std::move(entry));
    }
    json::Value out = json::Value::object();
    out.set("class", stats.flagText);
    if (schema) {
        out.set("schema", std::string(schema->name));
    }
    out.set("records", stats.records);
    out.set("surveyed", stats.surveyed);
    out.set("files", stats.files);
    out.set("path", stats.pathText);
    out.set("fields", std::move(fields));
    return out;
}

std::string renderUnknown(const ClassStats& stats, const ClassSchema* schema, double minShare)
{
    std::ostringstream out;
    out << "class " << stats.flagText;
    if (schema) {
        out << " " << schema->name;
    } else {
        out << " (no class of the schema)";
    }
    out << ": " << stats.records << " records in " << stats.files << " files";
    if (!stats.pathText.empty()) {
        out << ", field path " << stats.pathText << " resolved in " << stats.surveyed;
    }
    if (!stats.walk.empty()) {
        out << ", walked to along " << stats.walk;
    }
    out << "\n";
    size_t unnamed = 0;
    for (const FieldStats& item : stats.fields) {
        if (namedField(schema, stats, item.id) || item.share < minShare) {
            continue;
        }
        ++unnamed;
        out << "  [" << pad(std::to_string(item.id), 4) << "] " << pad(std::to_string(item.present), 7) << " "
            << pad(percent(item.share), 7) << " " << kindList(item.kinds) << "\n";
        appendFieldDetail(out, item, "                  ");
    }
    out << "  " << unnamed << (unnamed == 1 ? " unnamed field" : " unnamed fields") << " at " << percent(minShare)
        << " of the records or more\n";
    return out.str();
}

json::Value unknownJson(const ClassStats& stats, const ClassSchema* schema, double minShare)
{
    json::Value fields = json::Value::array();
    size_t unnamed = 0;
    for (const FieldStats& item : stats.fields) {
        if (namedField(schema, stats, item.id) || item.share < minShare) {
            continue;
        }
        ++unnamed;
        fields.push(fieldJson(item));
    }
    json::Value out = json::Value::object();
    out.set("class", stats.flagText);
    if (schema) {
        out.set("schema", std::string(schema->name));
    }
    out.set("records", stats.records);
    out.set("path", stats.pathText);
    out.set("unnamed", unnamed);
    out.set("minShare", minShare);
    out.set("fields", std::move(fields));
    return out;
}

std::string renderDiff(const RecordDiff& diff, const ClassSchema* schema)
{
    std::ostringstream out;
    out << "A " << diff.labelA << "  " << diff.flagA << "\n";
    out << "B " << diff.labelB << "  " << diff.flagB << "\n";
    if (diff.flagsDiffer) {
        out << "class flags differ\n";
    }
    std::vector<std::string> names;
    for (const FieldDiff& field : diff.fields) {
        const FieldEntry* named = schema ? fieldEntry(*schema, std::to_string(field.id)) : nullptr;
        names.push_back(named ? std::string(named->name) : std::string());
    }
    const size_t width = nameWidth(names, 20);
    for (size_t i = 0; i < diff.fields.size(); ++i) {
        const FieldDiff& field = diff.fields[i];
        out << "  [" << pad(std::to_string(field.id), 4) << "] " << pad(names[i], width)
            << pad(diffStateName(field.state), 8);
        switch (field.state) {
        case DiffState::OnlyA: out << field.sizeA << " bytes"; break;
        case DiffState::OnlyB: out << field.sizeB << " bytes"; break;
        case DiffState::Same: out << field.sizeA << " bytes"; break;
        case DiffState::Different:
            out << field.sizeA << " / " << field.sizeB << " bytes, first difference at +" << field.firstDifference;
            break;
        }
        out << "\n";
    }
    out << diff.same << " same, " << diff.different << " differ, " << diff.onlyA << " only A, " << diff.onlyB
        << " only B\n";
    return out.str();
}

json::Value diffJson(const RecordDiff& diff)
{
    json::Value fields = json::Value::array();
    for (const FieldDiff& field : diff.fields) {
        json::Value item = json::Value::object();
        item.set("id", field.id);
        item.set("state", diffStateName(field.state));
        item.set("sizeA", field.sizeA);
        item.set("sizeB", field.sizeB);
        if (field.state == DiffState::Different) {
            item.set("firstDifference", field.firstDifference);
            item.set("sizeDiffers", field.sizeDiffers);
        }
        fields.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("a", diff.labelA);
    out.set("b", diff.labelB);
    out.set("classA", diff.flagA);
    out.set("classB", diff.flagB);
    out.set("classesDiffer", diff.flagsDiffer);
    out.set("same", diff.same);
    out.set("different", diff.different);
    out.set("onlyA", diff.onlyA);
    out.set("onlyB", diff.onlyB);
    out.set("fields", std::move(fields));
    return out;
}

std::string renderFind(const FindResult& result, const FindQuery& query)
{
    std::ostringstream out;
    out << modeName(query.mode) << " " << queryText(query) << " in @" << result.span.offset << " +"
        << result.span.size() << (query.fieldsOnly ? " (list fields only)" : "") << ": " << result.total << " hits";
    if (result.truncated) {
        out << " (" << result.hits.size() << " shown)";
    }
    out << "\n";
    for (const FindHit& hit : result.hits) {
        std::ostringstream offset;
        offset << std::setw(8) << std::setfill('0') << hit.offset;
        out << "  @" << offset.str() << "  ";
        if (query.fieldsOnly) {
            out << pad(hit.fieldPath + " (" + std::to_string(hit.fieldSize) + "b)", 24);
        }
        switch (query.mode) {
        case FindQuery::Mode::F32Range: out << pad("f32=" + number(hit.asF32), 20); break;
        case FindQuery::Mode::I32Equal: out << pad("i32=" + std::to_string(hit.asI32), 20); break;
        default: out << pad(quoted(hit.text), 20); break;
        }
        out << "  " << str::hex(hit.before, hit.before.size()) << " [" << str::hex(hit.match, hit.match.size()) << "] "
            << str::hex(hit.after, hit.after.size()) << "\n";
    }
    if (!result.perPath.empty()) {
        std::vector<std::pair<std::string, size_t>> paths(result.perPath.begin(), result.perPath.end());
        std::stable_sort(paths.begin(), paths.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        out << "  hits per field path (" << paths.size() << " paths):\n";
        for (size_t i = 0; i < paths.size() && i < 20; ++i) {
            out << "    " << pad(paths[i].first, 32) << paths[i].second << "\n";
        }
    }
    return out.str();
}

namespace {

std::string flagColumn(const ClassSchema& schema)
{
    return schema.flagged ? schema.flag.text() : "-";
}

void countConfidence(const ClassSchema& schema, size_t& facts, size_t& hypotheses)
{
    facts = 0;
    hypotheses = 0;
    for (const FieldEntry& field : schema.fields) {
        (field.confidence == Confidence::Fact ? facts : hypotheses)++;
    }
}

} // namespace

std::string renderSchemaList()
{
    std::ostringstream out;
    for (const ClassSchema& schema : allClasses()) {
        size_t facts = 0;
        size_t hypotheses = 0;
        countConfidence(schema, facts, hypotheses);
        const std::string fieldWord = schema.fields.size() == 1 ? " field" : " fields";
        out << pad(std::string(schema.name), 22) << pad(flagColumn(schema), 16) << pad(scopeName(schema.scope), 6)
            << pad(std::to_string(schema.fields.size()) + fieldWord, 12) << facts
            << (facts == 1 ? " fact, " : " facts, ") << hypotheses
            << (hypotheses == 1 ? " hypothesis\n" : " hypotheses\n");
    }
    return out.str();
}

json::Value schemaListJson()
{
    json::Value classes = json::Value::array();
    for (const ClassSchema& schema : allClasses()) {
        size_t facts = 0;
        size_t hypotheses = 0;
        countConfidence(schema, facts, hypotheses);
        json::Value item = json::Value::object();
        item.set("name", std::string(schema.name));
        item.set("flag", flagColumn(schema));
        item.set("flagged", schema.flagged);
        item.set("scope", std::string(scopeName(schema.scope)));
        item.set("fieldCount", schema.fields.size());
        item.set("facts", facts);
        item.set("hypotheses", hypotheses);
        classes.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("classes", std::move(classes));
    return out;
}

std::string renderSchemaClass(const ClassSchema& schema)
{
    std::ostringstream out;
    out << "class " << schema.name << " " << flagColumn(schema) << " (" << scopeName(schema.scope)
        << "): " << schema.summary << "\n";
    if (!schema.outer.empty()) {
        out << "  nested in " << schema.outer << " at " << schema.outerPath << "\n";
    }
    if (!schema.childPaths.empty()) {
        out << "  nests records of the schema at " << schema.childPaths << "\n";
    }
    for (const FieldEntry& field : schema.fields) {
        out << "  " << pad(std::string(field.path), 10) << pad(std::string(field.name), 20)
            << pad(typeName(field.type), 12) << pad(confidenceName(field.confidence), 12)
            << pad(field.always ? "always" : "", 8) << field.meaning << "\n";
    }
    return out.str();
}

json::Value schemaClassJson(const ClassSchema& schema)
{
    json::Value fields = json::Value::array();
    for (const FieldEntry& field : schema.fields) {
        json::Value item = json::Value::object();
        item.set("path", std::string(field.path));
        item.set("name", std::string(field.name));
        item.set("type", std::string(typeName(field.type)));
        item.set("confidence", std::string(confidenceName(field.confidence)));
        item.set("always", field.always);
        item.set("meaning", std::string(field.meaning));
        fields.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("name", std::string(schema.name));
    out.set("flag", flagColumn(schema));
    out.set("flagged", schema.flagged);
    out.set("scope", std::string(scopeName(schema.scope)));
    out.set("summary", std::string(schema.summary));
    if (!schema.outer.empty()) {
        out.set("outer", std::string(schema.outer));
        out.set("outerPath", std::string(schema.outerPath));
    }
    if (!schema.childPaths.empty()) {
        out.set("childPaths", std::string(schema.childPaths));
    }
    out.set("fields", std::move(fields));
    return out;
}

std::string renderSchemaMarkdown(const ClassSchema& schema)
{
    std::ostringstream out;
    out << "| path | name | type | confidence |\n";
    out << "|---|---|---|---|\n";
    for (const FieldEntry& field : schema.fields) {
        out << "| " << field.path << " | " << field.name << " | " << typeName(field.type) << " | "
            << confidenceName(field.confidence) << " |\n";
    }
    return out.str();
}

json::Value findJson(const FindResult& result, const FindQuery& query)
{
    json::Value hits = json::Value::array();
    for (const FindHit& hit : result.hits) {
        json::Value item = json::Value::object();
        item.set("offset", hit.offset);
        if (query.fieldsOnly) {
            item.set("field", hit.fieldId);
            item.set("fieldPath", hit.fieldPath);
            item.set("fieldSize", hit.fieldSize);
        }
        if (query.mode == FindQuery::Mode::F32Range) {
            item.set("f32", hit.asF32);
        } else if (query.mode == FindQuery::Mode::I32Equal) {
            item.set("i32", hit.asI32);
        } else {
            item.set("text", hit.text);
        }
        item.set("before", bytesJson(hit.before));
        item.set("match", bytesJson(hit.match));
        item.set("after", bytesJson(hit.after));
        hits.push(std::move(item));
    }
    json::Value out = json::Value::object();
    out.set("mode", modeName(query.mode));
    out.set("query", queryText(query));
    out.set("fieldsOnly", query.fieldsOnly);
    if (!result.perPath.empty()) {
        json::Value paths = json::Value::object();
        for (const auto& [where, count] : result.perPath) {
            paths.set(where, count);
        }
        out.set("perPath", std::move(paths));
    }
    out.set("offset", result.span.offset);
    out.set("size", result.span.size());
    out.set("total", result.total);
    out.set("truncated", result.truncated);
    out.set("hits", std::move(hits));
    return out;
}

} // namespace th::lab
