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

/// The file or the record behind the subcommand word; `windowed` reads
/// --offset and --end as the range of a whole file, where they also keep the
/// start where it is.
Result<lab::Target> labTarget(const Args& args, size_t first, bool windowed)
{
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
    if (target && !(windowed && args.has("offset"))) {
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
    const container::Node root = container::buildTree(target->bytes(), target->span, limits);
    if (args.has("json")) {
        json::Value out = lab::targetJson(*target);
        out.set("tree", lab::treeJson(root, schemaOf(*target), limits.maxDepth));
        printJson(out);
        return 0;
    }
    line("{}", lab::describe(*target));
    print(lab::renderTree(root, schemaOf(*target), limits.maxDepth));
    return 0;
}

int labHex(const Args& args)
{
    const bool byKey = args.fits("lab.hex.record");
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
    if (args.fits("lab.unknown.file")) {
        return labUnknownInFile(args);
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
    } else {
        // the forms take exactly one of the four, and --text is the last
        query.mode = lab::FindQuery::Mode::Text;
        query.text = args.get("text");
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

constexpr std::string_view kNoSchemaClass =
    "--class expects a class of the schema (mesh, entity) or four bytes (53,0,65,0)";

/// lab schema --class <c> --markdown: the field table a format note carries,
/// or with --json the class and that table as one string.
int labSchemaMarkdown(const Args& args)
{
    const lab::ClassSchema* schema = schemaClassOf(args.get("class"));
    if (!schema) {
        return fail(std::string(kNoSchemaClass));
    }
    const std::string table = lab::renderSchemaMarkdown(*schema);
    if (args.has("json")) {
        json::Value out = json::Value::object();
        out.set("class", std::string(schema->name));
        out.set("markdown", table);
        printJson(out);
        return 0;
    }
    print(table);
    return 0;
}

int labSchema(const Args& args)
{
    if (args.fits("lab.schema.markdown")) {
        return labSchemaMarkdown(args);
    }
    const std::string classText = args.get("class");
    if (classText.empty()) {
        if (args.has("json")) {
            printJson(lab::schemaListJson());
        } else {
            print(lab::renderSchemaList());
        }
        return 0;
    }
    const lab::ClassSchema* schema = schemaClassOf(classText);
    if (!schema) {
        return fail(std::string(kNoSchemaClass));
    }
    if (args.has("json")) {
        printJson(lab::schemaClassJson(*schema));
    } else {
        print(lab::renderSchemaClass(*schema));
    }
    return 0;
}

constexpr Argument kLabFile{.name = "file", .kind = Kind::File, .meaning = "any list based file"};
constexpr Option kDepth{
    .name = "depth", .kind = Kind::Number, .placeholder = "N", .meaning = "max tree depth, 6 unless given"};
constexpr Option kChildren{
    .name = "children", .kind = Kind::Number, .placeholder = "N", .meaning = "max children per node, 48 unless given"};
constexpr Option kWidth{
    .name = "width", .kind = Kind::Number, .placeholder = "N", .meaning = "bytes per line, 16 unless given"};
constexpr Option kCache{.name = "cache",
                        .kind = Kind::Cache,
                        .placeholder = "dir",
                        .meaning = "folder holding catalog.bin, the index kept for the next run"};
constexpr Option kPath{.name = "path",
                       .kind = Kind::Text,
                       .placeholder = "a.b",
                       .meaning = "field ids to descend into before the survey, 1.16 or 1/16"};
constexpr Option kMinShare{.name = "min-share",
                           .kind = Kind::Number,
                           .placeholder = "N",
                           .meaning = "smallest share of the records a field is reported at, per cent"};

constexpr Argument kTreeRecordArguments[] = {kLabRoot, kLabRecord};
constexpr Argument kTreeFileArguments[] = {kLabFile};
constexpr Option kTreeOptions[] = {kDepth, kChildren, kJsonOption};
constexpr Form kTreeForms[] = {
    {.id = "lab.tree.record",
     .usage = "thcli lab tree <root> <file>|<chunk> [--depth N] [--children N] [--json]",
     .description = "structure tree of one record (dump does the same for a whole file)",
     .arguments = kTreeRecordArguments,
     .options = kTreeOptions},
    {.id = "lab.tree.file",
     .usage = "thcli lab tree <file> [--depth N] [--children N] [--json]",
     .description = "structure tree of a whole file",
     .arguments = kTreeFileArguments,
     .options = kTreeOptions},
};
constexpr Description kTreeDescription{.summary = "structure tree of one record or of a whole file",
                                       .forms = kTreeForms};

constexpr Option kHexRecordOptions[] = {
    {.name = "offset",
     .kind = Kind::Number,
     .placeholder = "N",
     .meaning = "where the dump starts, counted from the record start"},
    {.name = "end",
     .kind = Kind::Number,
     .placeholder = "N",
     .meaning = "where the dump ends, counted from the record start"},
    kWidth,
    {.name = "depth",
     .kind = Kind::Number,
     .placeholder = "N",
     .meaning = "marks the fields of nested lists to this depth, 1 unless given"},
    kJsonOption,
};
constexpr Option kHexFileOptions[] = {
    {.name = "offset", .kind = Kind::Number, .placeholder = "N", .meaning = "where the range starts"},
    {.name = "end", .kind = Kind::Number, .placeholder = "N", .meaning = "where the range ends"},
    kWidth,
    kJsonOption,
};
constexpr Argument kHexFileArguments[] = {{.name = "file", .kind = Kind::File, .meaning = "any file"}};
constexpr Form kHexForms[] = {
    {.id = "lab.hex.record",
     .usage = "thcli lab hex <root> <file>|<chunk> [--offset N] [--end N] [--width N] [--depth N] [--json]",
     .description = "hex dump with the field starts of the record marked; with a key the offsets count from the "
                    "record start, --depth marks the fields of nested lists too",
     .arguments = kTreeRecordArguments,
     .options = kHexRecordOptions},
    {.id = "lab.hex.file",
     .usage = "thcli lab hex <file> [--offset N] [--end N] [--width N] [--json]",
     .description = "the same for a range of any file",
     .arguments = kHexFileArguments,
     .options = kHexFileOptions},
};
constexpr Description kHexDescription{.summary = "hex dump of a record with its field starts marked, or of a range",
                                      .forms = kHexForms};

constexpr Argument kRootArguments[] = {kLabRoot};
constexpr Option kStatsOptions[] = {
    {.name = "class",
     .kind = Kind::Text,
     .placeholder = "a,b,c,d",
     .required = true,
     .meaning = "record class a,b,c,d, a schema class name or an asset kind name"},
    kPath,
    {.name = "field", .kind = Kind::Number, .placeholder = "N", .meaning = "report this field id alone"},
    kCache,
    kJsonOption,
};
constexpr Form kStatsForms[] = {
    {.id = "lab.stats",
     .usage = "thcli lab stats <root> --class a,b,c,d [--path a.b] [--field N] [--cache dir] [--json]",
     .description = "survey of every record of a class: per field id how many records carry it, its sizes, the "
                    "kind of its bytes, i32/f32 ranges and the most frequent values; --class also takes an asset "
                    "kind name (mesh, material, ...) or a schema class name and surveys each of its classes, --path "
                    "descends first; a field the schema names is printed by name and an unnamed one that reaches 1% "
                    "is marked ?",
     .arguments = kRootArguments,
     .options = kStatsOptions},
};
constexpr Description kStatsDescription{.summary = "survey of every record of a class", .forms = kStatsForms};

constexpr Option kUnknownCatalogOptions[] = {
    {.name = "class",
     .kind = Kind::Text,
     .placeholder = "a,b,c,d",
     .required = true,
     .meaning = "record class a,b,c,d, a schema class name or an asset kind name"},
    kPath,
    kMinShare,
    kCache,
    kJsonOption,
};
constexpr Option kUnknownFileOptions[] = {
    {.name = "walk",
     .kind = Kind::Text,
     .placeholder = "<path>",
     .required = true,
     .meaning = "path to the records inside the file, * for every entry: 21/20/1/*/32/1/*"},
    {.name = "class",
     .kind = Kind::Text,
     .placeholder = "a,b,c,d",
     .meaning = "the records of this class alone: four bytes or a class of the schema"},
    kMinShare,
    kJsonOption,
};
constexpr Argument kUnknownFileArguments[] = {
    {.name = "file", .kind = Kind::File, .meaning = "a map or another list based file"},
};
constexpr Form kUnknownForms[] = {
    {.id = "lab.unknown.catalog",
     .usage = "thcli lab unknown <root> --class a,b,c,d [--path a.b] [--min-share N] [--cache dir] [--json]",
     .description = "only the fields no class of the schema names: what they hold and how many records carry them "
                    "- the backlog of the class, read off the data",
     .arguments = kRootArguments,
     .options = kUnknownCatalogOptions},
    {.id = "lab.unknown.file",
     .usage = "thcli lab unknown <file> --walk <path> [--class a,b,c,d] [--min-share N] [--json]",
     .description = "the same inside one file, for the records the catalog does not index: --walk is a field path "
                    "from the start of the structure, * standing for every entry (map entities: 21/20/1/*/32/1/*)",
     .arguments = kUnknownFileArguments,
     .options = kUnknownFileOptions},
};
constexpr Description kUnknownDescription{.summary = "the fields no class of the schema names", .forms = kUnknownForms};

constexpr Argument kDiffArguments[] = {
    kLabRoot,
    {.name = "key A", .kind = Kind::FileChunk, .meaning = "the first record: <file>|<chunk> under the root"},
    {.name = "key B", .kind = Kind::FileChunk, .meaning = "the second record: <file>|<chunk> under the root"},
};
constexpr Option kDiffOptions[] = {kJsonOption};
constexpr Form kDiffForms[] = {
    {.id = "lab.diff",
     .usage = "thcli lab diff <root> <key A> <key B> [--json]",
     .description = "two records field by field: only A, only B, same or different with the first byte that "
                    "differs",
     .arguments = kDiffArguments,
     .options = kDiffOptions},
};
constexpr Description kDiffDescription{.summary = "two records field by field", .forms = kDiffForms};

constexpr Option kF32{.name = "f32",
                      .kind = Kind::Text,
                      .placeholder = "lo[:hi]",
                      .group = "query",
                      .meaning = "float value or range lo:hi"};
constexpr Option kI32{
    .name = "i32", .kind = Kind::Number, .placeholder = "N", .group = "query", .meaning = "signed 32 bit value"};
constexpr Option kBytes{
    .name = "bytes", .kind = Kind::Text, .placeholder = "4f4e", .group = "query", .meaning = "hex byte pattern"};
constexpr Option kText{
    .name = "text", .kind = Kind::Text, .placeholder = "<string>", .group = "query", .meaning = "ASCII string"};
constexpr Option kFields{.name = "fields", .meaning = "look only inside the leaf fields of the list tree"};
constexpr Option kAligned{.name = "aligned", .meaning = "match numbers only where the offset is a multiple of four"};
constexpr Option kIgnoreCase{.name = "ignore-case", .meaning = "match the string without regard to case"};
constexpr Option kLimit{.name = "limit",
                        .kind = Kind::Number,
                        .placeholder = "N",
                        .meaning = "hits to print, 0 for every one; 200 unless given"};
constexpr Option kFindFileOptions[] = {
    {.name = "offset", .kind = Kind::Number, .placeholder = "N", .meaning = "where the search starts"},
    {.name = "end", .kind = Kind::Number, .placeholder = "N", .meaning = "where the search ends"},
    kF32,
    kI32,
    kBytes,
    kText,
    kFields,
    kAligned,
    kIgnoreCase,
    kLimit,
    kJsonOption,
};
constexpr Option kFindRecordOptions[] = {kF32,     kI32,        kBytes, kText,      kFields,
                                         kAligned, kIgnoreCase, kLimit, kJsonOption};
constexpr Argument kFindFileArguments[] = {{.name = "file", .kind = Kind::File, .meaning = "any file"}};
constexpr Argument kFindRecordArguments[] = {
    kLabRoot,
    {.name = "key", .kind = Kind::FileChunk, .meaning = "a record: <file>|<chunk> under the root"},
};
constexpr Form kFindForms[] = {
    {.id = "lab.find.file",
     .usage = "thcli lab find <file> [--offset N] [--end N] --f32 lo[:hi] | --i32 N | --bytes 4f4e | "
              "--text <string> [--fields] [--aligned] [--ignore-case] [--limit N] [--json]",
     .description = "offsets of a value in a file or in one record; --f32 takes a value or a range, --bytes hex "
                    "digits; --fields walks the list tree and looks only inside its leaf fields, --aligned keeps "
                    "numbers on the four byte grid, --limit 0 prints every hit",
     .arguments = kFindFileArguments,
     .options = kFindFileOptions},
    {.id = "lab.find.record",
     .usage = "thcli lab find <root> <key> --f32 lo[:hi] | --i32 N | --bytes 4f4e | --text <string> [--fields] "
              "[--aligned] [--ignore-case] [--limit N] [--json]",
     .description = "offsets of a value in one record",
     .arguments = kFindRecordArguments,
     .options = kFindRecordOptions},
};
constexpr Description kFindDescription{.summary = "offsets of a value in a file or in one record", .forms = kFindForms};

constexpr std::string_view kSchemaClassMeaning = "a class of the schema by its name or its four bytes";
constexpr Option kSchemaOptions[] = {
    {.name = "class", .kind = Kind::Text, .placeholder = "<name|a,b,c,d>", .meaning = kSchemaClassMeaning},
    kJsonOption,
};
constexpr Option kSchemaMarkdownOptions[] = {
    {.name = "class",
     .kind = Kind::Text,
     .placeholder = "<name|a,b,c,d>",
     .required = true,
     .meaning = kSchemaClassMeaning},
    {.name = "markdown",
     .required = true,
     .meaning = "the field table the format notes carry, path/name/type/confidence only"},
    kJsonOption,
};
constexpr Form kSchemaForms[] = {
    {.id = "lab.schema",
     .usage = "thcli lab schema [--class <name|a,b,c,d>] [--json]",
     .description = "classes of the schema, or the fields of one class; needs no game root, the schema is fixed data",
     .options = kSchemaOptions},
    {.id = "lab.schema.markdown",
     .usage = "thcli lab schema --class <name|a,b,c,d> --markdown [--json]",
     .description = "the field table a format note carries, path/name/type/confidence, one class at a time; --json "
                    "gives the class and the table as one string",
     .options = kSchemaMarkdownOptions},
};
constexpr Description kSchemaDescription{.summary = "classes of the schema, or the fields of one class",
                                         .forms = kSchemaForms};

/// The subcommands in the order of the help.
constexpr Command kLabSubcommands[] = {
    {"tree", labTree, &kTreeDescription},       {"hex", labHex, &kHexDescription},
    {"stats", labStats, &kStatsDescription},    {"unknown", labUnknown, &kUnknownDescription},
    {"diff", labDiff, &kDiffDescription},       {"find", labFind, &kFindDescription},
    {"schema", labSchema, &kSchemaDescription}, {"rewrite", labRewrite, &kLabRewriteDescription},
    {"set", labSet, &kLabSetDescription},       {"get", labGet, &kLabGetDescription},
    {"copy", labCopy, &kLabCopyDescription},    {"remove", labRemove, &kLabRemoveDescription},
    {"add", labAdd, &kLabAddDescription},
};

} // namespace

const Description kLabDescription{
    .summary = "format research bench: the records of the files read, compared and changed in copies",
    .subcommands = kLabSubcommands,
    .heading = "format research bench - a record is addressed by <file>|<chunk> under a game root:"};

int runLab(const Args& args)
{
    return runSubcommand(*findCommand("lab"), args);
}

} // namespace th::cli
