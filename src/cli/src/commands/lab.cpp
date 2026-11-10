#include "commands.hpp"
#include "commands/lab_edit.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/text_exporter.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/lab/report.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <utility>

namespace th::cli {

namespace {

/// The asset kind a name spells, for `--class mesh`.
std::optional<AssetKind> kindByName(const std::string& name)
{
    for (int i = 0; i <= static_cast<int>(AssetKind::Unknown); ++i) {
        const AssetKind kind = static_cast<AssetKind>(i);
        if (str::iequals(name, assetKindName(kind))) {
            return kind;
        }
    }
    return std::nullopt;
}

/// A whole file starts where its structure starts: a pack after its header, a
/// map at its main list. Same rule as `dump`, so both commands agree.
void startAtStructure(lab::Target& target)
{
    if (target.record || target.span.offset != 0) {
        return;
    }
    const container::FileKind kind = container::detectFileKind(target.data, target.data.size());
    if (kind == container::FileKind::ResourcePack) {
        target.span.offset = container::PackHeader::kSize;
    } else if (kind == container::FileKind::MapFile) {
        Result<u64> main = map::mainListOffset(target.data);
        if (main) {
            target.span.offset = *main;
        }
    }
    target.address.span = target.span;
}

Result<lab::Target> labTarget(const Args& args, size_t first, bool windowed)
{
    if (args.positional.size() <= first) {
        return Error("a file, or a game root and a key, is expected");
    }
    Result<lab::Target> target = Error("unreachable");
    if (args.positional.size() > first + 1) {
        target = lab::openKey(file::fromUtf8(args.positional[first]), args.positional[first + 1]);
    } else {
        const std::optional<u64> offset = windowed && args.has("offset")
                                              ? std::optional<u64>(static_cast<u64>(args.getInt("offset", 0)))
                                              : std::nullopt;
        const std::optional<u64> end =
            windowed && args.has("end") ? std::optional<u64>(static_cast<u64>(args.getInt("end", 0))) : std::nullopt;
        target = lab::openFile(file::fromUtf8(args.positional[first]), offset, end);
    }
    if (target && !args.has("offset")) {
        startAtStructure(*target);
    }
    return target;
}

/// A record of a map file means something else than a record of a pack with
/// the same class bytes, so the schema is asked with the scope of the file.
lab::Scope scopeOf(const lab::Target& target)
{
    return container::detectFileKind(target.data, target.data.size()) == container::FileKind::MapFile
               ? lab::Scope::Map
               : lab::Scope::Pack;
}

const lab::ClassSchema* schemaOf(const lab::Target& target)
{
    if (target.record) {
        return lab::classSchema(target.record->flag, scopeOf(target));
    }
    // a whole file: the lists of a map or a pack, or the bare preset of a .env
    return lab::fileSchema(container::detectFileKind(target.data, target.data.size()),
                           file::extension(target.address.file));
}

/// `--class` takes the four bytes, the name of a class of the schema, or the
/// name of an asset kind; the last two stand for every class of the catalog
/// they cover.
Result<std::vector<std::array<u8, 4>>> classesOf(const project::Catalog& catalog, const std::string& text)
{
    if (const std::optional<std::array<u8, 4>> flag = lab::parseClassFlag(text)) {
        return std::vector<std::array<u8, 4>>{*flag};
    }
    if (const lab::ClassSchema* schema = lab::classSchema(text)) {
        std::vector<std::array<u8, 4>> classes;
        // a family stands for every class its bytes cover, the ones with a
        // table of their own included; an exact class stands for itself
        const bool family = schema->flag.fixedBytes() < 4;
        for (const project::AssetEntry& asset : catalog.assets()) {
            if (asset.chunk.empty() || !schema->flagged || !schema->flag.matches(asset.flag)) {
                continue;
            }
            if (!family && lab::classSchema(asset.flag, schema->scope) != schema) {
                continue;
            }
            if (std::find(classes.begin(), classes.end(), asset.flag) == classes.end()) {
                classes.push_back(asset.flag);
            }
        }
        if (classes.empty()) {
            return Error("no record of the catalog carries the class " + text);
        }
        std::sort(classes.begin(), classes.end());
        return classes;
    }
    if (const std::optional<AssetKind> kind = kindByName(text)) {
        std::vector<std::array<u8, 4>> classes = lab::classesOfKind(catalog, *kind);
        if (classes.empty()) {
            return Error("the catalog holds no record of the kind " + text);
        }
        return classes;
    }
    return Error("--class expects four bytes (53,0,65,0), a class of the schema (mesh, entity) or an asset kind");
}

/// Prints the percentage the sweeps take, on stderr so a pipe stays clean.
lab::Progress sweepProgress(size_t& lastPercent)
{
    return [&lastPercent](size_t done, size_t total, const std::string&) {
        const size_t percent = total ? done * 100 / total : 100;
        if (percent != lastPercent && percent % 10 == 0) {
            lastPercent = percent;
            std::fprintf(stderr, "\r%3zu%%", percent);
        }
    };
}

int labTree(const Args& args)
{
    Result<lab::Target> target = labTarget(args, 1, false);
    if (!target) {
        return fail(target.error().message);
    }
    container::TreeLimits limits;
    limits.maxDepth = static_cast<int>(args.getInt("depth", 6));
    limits.maxChildren = static_cast<size_t>(args.getInt("children", 48));
    line("{}", lab::describe(*target));
    const container::Node root = container::buildTree(target->bytes(), target->span, limits);
    print(lab::renderTree(root, schemaOf(*target), limits.maxDepth));
    return 0;
}

int labHex(const Args& args)
{
    const bool byKey = args.positional.size() > 2;
    Result<lab::Target> target = labTarget(args, 1, true);
    if (!target) {
        return fail(target.error().message);
    }
    lab::HexOptions options;
    options.width = static_cast<size_t>(args.getInt("width", 16));
    options.schema = schemaOf(*target);
    // a key addresses a record, so its window counts from the first byte of
    // the record; a plain file is already cut to the range that was asked for
    if (byKey && args.has("offset")) {
        options.from = static_cast<u64>(args.getInt("offset", 0));
    }
    if (byKey && args.has("end")) {
        const u64 end = static_cast<u64>(args.getInt("end", 0));
        options.count = end > options.from ? end - options.from : 0;
    }
    std::vector<lab::FieldBound> bounds;
    if (target->record) {
        bounds = lab::fieldBounds(target->bytes(), target->record->list, static_cast<int>(args.getInt("depth", 1)));
    }
    const lab::HexDump dump = lab::hexDump(target->bytes(), target->span, bounds, options);
    if (args.has("json")) {
        json::Value out = lab::targetJson(*target);
        out.set("hex", lab::hexJson(dump));
        printJson(out);
        return 0;
    }
    line("{}", lab::describe(*target));
    print(lab::renderHex(dump));
    return 0;
}

int labStats(const Args& args)
{
    if (args.positional.size() < 2 || args.get("class").empty()) {
        return fail("usage: thcli lab stats <game root> --class a,b,c,d|<kind> [--path a.b] [--field N] "
                    "[--cache dir] [--json]");
    }
    ContentRoot root{file::fromUtf8(args.positional[1])};
    Result<project::Catalog> catalog = buildCatalog(root, args.get("cache"));
    if (!catalog) {
        return fail(catalog.error().message);
    }

    Result<std::vector<std::array<u8, 4>>> classes = classesOf(*catalog, args.get("class"));
    if (!classes) {
        return fail(classes.error().message);
    }

    const std::optional<std::vector<u32>> path = lab::parseFieldPath(args.get("path"));
    if (!path) {
        return fail("--path expects field ids separated by dots or slashes, for instance 1/16");
    }
    const std::optional<u32> field =
        args.has("field") ? std::optional<u32>(static_cast<u32>(args.getInt("field", 0))) : std::nullopt;

    size_t lastPercent = 101;
    const lab::Progress progress = sweepProgress(lastPercent);

    json::Value all = json::Value::array();
    for (const std::array<u8, 4>& flag : *classes) {
        lab::StatsRequest request;
        request.flag = flag;
        request.path = *path;
        lastPercent = 101;
        Result<lab::ClassStats> stats = lab::fieldStats(*catalog, request, progress);
        std::fprintf(stderr, "\r     \r");
        if (!stats) {
            return fail(stats.error().message);
        }
        const lab::ClassSchema* schema = lab::classSchema(flag, lab::Scope::Pack);
        if (args.has("json")) {
            all.push(lab::statsJson(*stats, field, schema));
        } else {
            print(lab::renderStats(*stats, field, schema));
        }
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("gameRoot", file::toUtf8(root.path()));
        out.set("classes", std::move(all));
        printJson(out);
    }
    return 0;
}

/// The share a field has to reach before `unknown` reports it, in per cent.
double minShareOf(const Args& args)
{
    return args.has("min-share") ? static_cast<double>(args.getInt("min-share", 1)) / 100.0 : lab::kUnknownShare;
}

/// One file rather than the catalog: the records of a map are nested too deep
/// for an entry of the catalog to name them.
int labUnknownInFile(const Args& args)
{
    Result<lab::Target> target = labTarget(args, 1, false);
    if (!target) {
        return fail(target.error().message);
    }
    lab::FileStatsRequest request;
    request.start = target->span.offset;
    request.path = args.get("walk");
    const lab::ClassSchema* schema = nullptr;
    const std::string classText = args.get("class");
    if (!classText.empty()) {
        if (const std::optional<std::array<u8, 4>> flag = lab::parseClassFlag(classText)) {
            request.accept = lab::ClassFlag(*flag);
            schema = lab::classSchema(*flag, scopeOf(*target));
        } else if (const lab::ClassSchema* named = lab::classSchema(classText); named && named->flagged) {
            request.accept = named->flag;
            schema = named;
        } else {
            return fail("--class expects four bytes (53,0,65,0) or a class of the schema (entity, mapState)");
        }
    }
    Result<lab::ClassStats> stats = lab::fileStats(target->address.file, request);
    if (!stats) {
        return fail(stats.error().message);
    }
    if (args.has("json")) {
        printJson(lab::unknownJson(*stats, schema, minShareOf(args)));
    } else {
        line("{}", lab::describe(*target));
        print(lab::renderUnknown(*stats, schema, minShareOf(args)));
    }
    return 0;
}

int labUnknown(const Args& args)
{
    if (args.positional.size() < 2) {
        return fail("usage: thcli lab unknown <game root> --class a,b,c,d|<class>|<kind> [--path a.b] "
                    "[--min-share N] [--cache dir] [--json], or thcli lab unknown <file> --walk <path>");
    }
    if (args.has("walk")) {
        return labUnknownInFile(args);
    }
    if (args.get("class").empty()) {
        return fail("thcli lab unknown needs --class, or --walk to look inside one file");
    }
    ContentRoot root{file::fromUtf8(args.positional[1])};
    Result<project::Catalog> catalog = buildCatalog(root, args.get("cache"));
    if (!catalog) {
        return fail(catalog.error().message);
    }
    Result<std::vector<std::array<u8, 4>>> classes = classesOf(*catalog, args.get("class"));
    if (!classes) {
        return fail(classes.error().message);
    }
    const std::optional<std::vector<u32>> path = lab::parseFieldPath(args.get("path"));
    if (!path) {
        return fail("--path expects field ids separated by dots or slashes, for instance 1/16");
    }
    const double minShare = minShareOf(args);

    size_t lastPercent = 101;
    const lab::Progress progress = sweepProgress(lastPercent);
    json::Value all = json::Value::array();
    for (const std::array<u8, 4>& flag : *classes) {
        lab::StatsRequest request;
        request.flag = flag;
        request.path = *path;
        lastPercent = 101;
        Result<lab::ClassStats> stats = lab::fieldStats(*catalog, request, progress);
        std::fprintf(stderr, "\r     \r");
        if (!stats) {
            return fail(stats.error().message);
        }
        const lab::ClassSchema* schema = lab::classSchema(flag, lab::Scope::Pack);
        if (args.has("json")) {
            all.push(lab::unknownJson(*stats, schema, minShare));
        } else {
            print(lab::renderUnknown(*stats, schema, minShare));
        }
    }
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("gameRoot", file::toUtf8(root.path()));
        out.set("classes", std::move(all));
        printJson(out);
    }
    return 0;
}

int labDiff(const Args& args)
{
    if (args.positional.size() < 4) {
        return fail("usage: thcli lab diff <game root> <key A> <key B> [--json]");
    }
    const std::filesystem::path root = file::fromUtf8(args.positional[1]);
    Result<lab::Target> a = lab::openKey(root, args.positional[2]);
    if (!a) {
        return fail(a.error().message);
    }
    Result<lab::Target> b = lab::openKey(root, args.positional[3]);
    if (!b) {
        return fail(b.error().message);
    }
    Result<lab::RecordDiff> diff = lab::recordDiff(lab::RecordView{a->bytes(), a->span, a->label()},
                                                   lab::RecordView{b->bytes(), b->span, b->label()});
    if (!diff) {
        return fail(diff.error().message);
    }
    if (args.has("json")) {
        printJson(lab::diffJson(*diff));
    } else {
        print(lab::renderDiff(*diff, schemaOf(*a)));
    }
    return 0;
}

int labFind(const Args& args)
{
    Result<lab::Target> target = labTarget(args, 1, true);
    if (!target) {
        return fail(target.error().message);
    }
    lab::FindQuery query;
    query.alignedOnly = args.has("aligned");
    query.fieldsOnly = args.has("fields");
    query.caseSensitive = !args.has("ignore-case");
    query.maxHits = static_cast<size_t>(args.getInt("limit", 200));
    if (args.has("f32")) {
        query.mode = lab::FindQuery::Mode::F32Range;
        if (!lab::parseFloatRange(args.get("f32"), query.low, query.high)) {
            return fail("--f32 expects a value or a range, for instance 16 or 0.0001:1000");
        }
    } else if (args.has("i32")) {
        query.mode = lab::FindQuery::Mode::I32Equal;
        query.value = static_cast<i32>(args.getInt("i32", 0));
    } else if (args.has("bytes")) {
        query.mode = lab::FindQuery::Mode::ByteString;
        if (!lab::parseHexBytes(args.get("bytes"), query.pattern)) {
            return fail("--bytes expects an even number of hex digits, for instance 4f4e");
        }
    } else if (args.has("text")) {
        query.mode = lab::FindQuery::Mode::Text;
        query.text = args.get("text");
    } else {
        return fail("one of --f32 lo[:hi], --i32 N, --bytes 4f4e or --text <string> is expected");
    }

    Result<lab::FindResult> found = lab::findValues(target->bytes(), target->span, query);
    if (!found) {
        return fail(found.error().message);
    }
    if (args.has("json")) {
        json::Value out = lab::targetJson(*target);
        out.set("find", lab::findJson(*found, query));
        printJson(out);
        return 0;
    }
    line("{}", lab::describe(*target));
    print(lab::renderFind(*found, query));
    return 0;
}

/// Looks a schema class up by its name or by four flag bytes; the game root
/// and a catalog are not needed, the schema is fixed data.
const lab::ClassSchema* schemaClassOf(const std::string& text)
{
    if (const lab::ClassSchema* named = lab::classSchema(text)) {
        return named;
    }
    if (const std::optional<std::array<u8, 4>> flag = lab::parseClassFlag(text)) {
        return lab::classSchema(*flag);
    }
    return nullptr;
}

int labSchema(const Args& args)
{
    const std::string classText = args.get("class");
    if (classText.empty()) {
        if (args.has("markdown")) {
            return fail("--markdown needs --class: the markdown table is one class at a time");
        }
        if (args.has("json")) {
            printJson(lab::schemaListJson());
        } else {
            print(lab::renderSchemaList());
        }
        return 0;
    }
    const lab::ClassSchema* schema = schemaClassOf(classText);
    if (!schema) {
        return fail("--class expects a class of the schema (mesh, entity) or four bytes (53,0,65,0)");
    }
    if (args.has("markdown")) {
        print(lab::renderSchemaMarkdown(*schema));
    } else if (args.has("json")) {
        printJson(lab::schemaClassJson(*schema));
    } else {
        print(lab::renderSchemaClass(*schema));
    }
    return 0;
}

} // namespace

/// The lines of `thcli help` about this command.
void helpLab()
{
    line("");
    line("  format research bench - a record is addressed by <file>|<chunk> under a game root:");
    line("  thcli lab tree <root> <file>|<chunk>         structure tree of one record");
    line("            [--depth N] [--children N]         (dump does the same for a whole file)");
    line("  thcli lab hex <root> <file>|<chunk>          hex dump with the field starts of the record marked;");
    line("            [--offset N] [--end N] [--width N]  with a key the offsets count from the record start,");
    line("            [--depth N] [--json]                --depth marks the fields of nested lists too");
    line("  thcli lab hex <file> [--offset N] [--end N]  the same for a range of any file");
    line("  thcli lab stats <root> --class a,b,c,d       survey of every record of a class: per field id how");
    line("            [--path a.b] [--field N]            many records carry it, its sizes, the kind of its");
    line("            [--cache dir] [--json]              bytes, i32/f32 ranges and the most frequent values;");
    line("                                                --class also takes an asset kind name (mesh,");
    line("                                                material, ...) or a schema class name and surveys");
    line("                                                each of its classes, --path descends first;");
    line("                                                a field the schema names is printed by name and an");
    line("                                                unnamed one that reaches 1% is marked ?");
    line("  thcli lab unknown <root> --class a,b,c,d     only the fields no class of the schema names: what");
    line("            [--path a.b] [--min-share N]        they hold and how many records carry them - the");
    line("            [--cache dir] [--json]              backlog of the class, read off the data");
    line("  thcli lab unknown <file> --walk <path>       the same inside one file, for the records the");
    line("            [--class a,b,c,d] [--min-share N]   catalog does not index: --walk is a field path from");
    line("            [--json]                            the start of the structure, * standing for every");
    line("                                                entry (map entities: 21/20/1/*/32/1/*)");
    line("  thcli lab diff <root> <key A> <key B>        two records field by field: only A, only B, same or");
    line("            [--json]                            different with the first byte that differs");
    line("  thcli lab find <file> | <root> <key>         offsets of a value in a file or in one record");
    line("            --f32 lo[:hi] | --i32 N |           --f32 takes a value or a range, --bytes hex digits");
    line("            --bytes 4f4e | --text <string>");
    line("            [--fields] [--aligned]              --fields walks the list tree and looks only inside");
    line("            [--ignore-case] [--limit N] [--json] its leaf fields, --aligned keeps numbers on the");
    line("                                                four byte grid, --limit 0 prints every hit");
    line("  thcli lab schema [--class <name|a,b,c,d>]     classes of the schema, or the fields of one class;");
    line("            [--json | --markdown]                needs no game root, the schema is fixed data;");
    line("                                                --markdown prints the field table a format note");
    line("                                                carries, path/name/type/confidence, one class at a time");
    helpLabEdit();
}

int runLab(const Args& args)
{
    const std::string sub = args.positional.empty() ? std::string() : args.positional[0];
    if (sub == "tree") {
        return labTree(args);
    }
    if (sub == "rewrite") {
        return labRewrite(args);
    }
    if (sub == "set") {
        return labSet(args);
    }
    if (sub == "get") {
        return labGet(args);
    }
    if (sub == "copy") {
        return labCopy(args);
    }
    if (sub == "remove") {
        return labRemove(args);
    }
    if (sub == "add") {
        return labAdd(args);
    }
    if (sub == "hex") {
        return labHex(args);
    }
    if (sub == "stats") {
        return labStats(args);
    }
    if (sub == "unknown") {
        return labUnknown(args);
    }
    if (sub == "diff") {
        return labDiff(args);
    }
    if (sub == "find") {
        return labFind(args);
    }
    if (sub == "schema") {
        return labSchema(args);
    }
    return fail("usage: thcli lab tree|hex|stats|unknown|diff|find|schema|rewrite|set|get|copy|remove|add ...  "
                "(thcli help lists the arguments)");
}

} // namespace th::cli
