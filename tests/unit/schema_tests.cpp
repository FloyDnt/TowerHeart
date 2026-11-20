// The schema of the known fields: it has to be well formed on its own, and
// every field it names has to be there in the files of the game. The [game]
// cases also pin how many fields of the busiest classes are still unnamed -
// that count is the research backlog of the class, read off the data. That
// question is asked twice: over one pack and one map in a plain run, and over
// every record of the installation in the [.sweep] case, which is left out of
// one.

#include "test_env.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/container/tree.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/lab/address.hpp>
#include <th/lab/report.hpp>
#include <th/lab/schema.hpp>
#include <th/lab/stats.hpp>
#include <th/map/map.hpp>
#include <th/project/catalog.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

/// One catalog for every [game] case of this file.
const project::Catalog* gameCatalog()
{
    static std::optional<project::Catalog> catalog;
    static bool attempted = false;
    if (!attempted) {
        attempted = true;
        const std::filesystem::path root = gameRoot();
        if (!root.empty()) {
            Result<project::Catalog> built = project::Catalog::build(ContentRoot(root));
            if (built) {
                catalog = std::move(*built);
            }
        }
    }
    return catalog ? &*catalog : nullptr;
}

bool isIdentifier(std::string_view name)
{
    if (name.empty() || std::isalpha(static_cast<unsigned char>(name.front())) == 0) {
        return false;
    }
    return std::all_of(name.begin(), name.end(),
                       [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
}

/// The maps the [game] cases walk. Between them they carry every layer a map
/// can hold: SlaveCamp the plain one, HalflingMain the states and the water,
/// Tower the cutscenes, their bodies and the camera rails, the spawn pit the
/// one event class of the cutscene bodies (a video) the other three lack.
std::vector<std::filesystem::path> sampleMaps()
{
    const std::filesystem::path root = gameRoot();
    std::vector<std::filesystem::path> maps;
    for (const char* name :
         {"Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp", "Maps/domain_01/Main Domain/HalflingMain.omp",
          "Maps/Tower/Tower.omp", "Maps/Tower/Tower_Spawnpit.omp"}) {
        std::filesystem::path path = root / name;
        if (std::filesystem::exists(path)) {
            maps.push_back(std::move(path));
        }
    }
    return maps;
}

/// Adds one run of the walker into the totals.
void merge(std::map<std::string, lab::ClassPresence>& totals, const std::vector<lab::ClassPresence>& run)
{
    for (const lab::ClassPresence& one : run) {
        auto [it, inserted] = totals.emplace(std::string(one.className), one);
        if (inserted) {
            continue;
        }
        it->second.records += one.records;
        for (size_t i = 0; i < one.fields.size() && i < it->second.fields.size(); ++i) {
            it->second.fields[i].present += one.fields[i].present;
        }
    }
}

/// Records of the class the catalog holds, surveyed at `path`.
Result<lab::ClassStats> surveyOf(const project::Catalog& catalog, std::array<u8, 4> flag, std::vector<u32> path)
{
    lab::StatsRequest request;
    request.flag = flag;
    request.path = std::move(path);
    return lab::fieldStats(catalog, request);
}

/// Field ids of the survey the schema of `flag` does not name.
std::set<u32> unnamedOf(const lab::ClassStats& stats, const lab::ClassSchema* schema, double minShare)
{
    std::set<u32> out;
    for (const lab::FieldStats& field : stats.fields) {
        if (field.share < minShare) {
            continue;
        }
        if (!schema || !lab::fieldEntry(*schema, lab::joinPath(stats.pathText, field.id))) {
            out.insert(field.id);
        }
    }
    return out;
}

} // namespace

TEST_CASE("every class of the schema is well formed", "[lab]")
{
    std::set<std::string_view> classNames;
    REQUIRE(lab::allClasses().size() > 30);
    for (const lab::ClassSchema& schema : lab::allClasses()) {
        INFO("class " << schema.name);
        CHECK(isIdentifier(schema.name));
        CHECK(classNames.insert(schema.name).second);
        CHECK_FALSE(schema.summary.empty());
        CHECK_FALSE(schema.fields.empty());
        CHECK(schema.outer.empty() == schema.outerPath.empty());
        if (!schema.outer.empty()) {
            CHECK(lab::classSchema(schema.outer) != nullptr);
        }

        std::set<std::string_view> paths;
        std::set<std::string_view> names;
        for (const lab::FieldEntry& field : schema.fields) {
            INFO("field " << field.path << " " << field.name);
            CHECK_FALSE(field.path.empty());
            CHECK(paths.insert(field.path).second);
            CHECK(isIdentifier(field.name));
            CHECK(names.insert(field.name).second);
            CHECK(std::string_view(lab::typeName(field.type)) != "?");
            CHECK_FALSE(field.meaning.empty());
            CHECK(field.meaning.back() == '.');
        }
    }
}

TEST_CASE("a family of class flags stands for every class that shares its layout", "[lab]")
{
    // materials are (x,6,65,0): the shader class is the first byte, and the
    // fourteen classes with a table of their own beat the family; the one
    // record of class 55 falls back to it
    const lab::ClassSchema* metal = lab::classSchema(std::array<u8, 4>{36, 6, 65, 0});
    REQUIRE(metal != nullptr);
    CHECK(metal->name == "materialMetal");
    REQUIRE(lab::classSchema(std::array<u8, 4>{8, 6, 65, 0}) != nullptr);
    CHECK(lab::classSchema(std::array<u8, 4>{8, 6, 65, 0})->name == "materialDefaultVL");
    const lab::ClassSchema* material = lab::classSchema(std::array<u8, 4>{55, 6, 65, 0});
    REQUIRE(material != nullptr);
    CHECK(material->name == "material");
    CHECK(lab::classSchema("material") == material);

    // an exact class beats the family that covers its bytes
    const lab::ClassSchema* quest = lab::classSchema(std::array<u8, 4>{92, 0, 70, 0});
    REQUIRE(quest != nullptr);
    CHECK(quest->name == "quest");
    const lab::ClassSchema* prefab = lab::classSchema(std::array<u8, 4>{46, 0, 70, 0});
    REQUIRE(prefab != nullptr);
    CHECK(prefab->name == "objectTemplate");

    // the same bytes mean a placed entity inside a map
    const lab::ClassSchema* entity = lab::classSchema(std::array<u8, 4>{46, 0, 70, 0}, lab::Scope::Map);
    REQUIRE(entity != nullptr);
    CHECK(entity->name == "entity");

    CHECK(lab::fieldName(std::array<u8, 4>{53, 0, 65, 0}, "1/16") == "boundingBox");
    CHECK(lab::fieldName(std::array<u8, 4>{53, 0, 65, 0}, "16").empty());
    CHECK(lab::fieldName(std::array<u8, 4>{53, 0, 65, 0}, "50") == "volumes");
    CHECK(lab::fieldName(std::array<u8, 4>{0, 0, 161, 0}, "100") == "sourceFile");

    CHECK(lab::pathMatches("30/1/*", "30/1/7"));
    CHECK_FALSE(lab::pathMatches("30/1/*", "30/1"));
    CHECK_FALSE(lab::pathMatches("30/1/*", "30/1/7/20"));
    CHECK(lab::joinPath("1", 16) == "1/16");
    CHECK(lab::joinPath("", 16) == "16");
}

TEST_CASE("thcli lab schema --json round trips through th_core json with the totals of allClasses()", "[lab]")
{
    const Result<json::Value> parsed = json::parse(json::stringify(lab::schemaListJson()));
    REQUIRE(parsed);
    const json::Value::Array& classes = parsed->get("classes").asArray();
    CHECK(classes.size() == lab::allClasses().size());

    size_t totalFields = 0;
    for (const lab::ClassSchema& schema : lab::allClasses()) {
        totalFields += schema.fields.size();
    }
    size_t jsonFields = 0;
    for (const json::Value& item : classes) {
        jsonFields += static_cast<size_t>(item.get("fieldCount").asInt());
    }
    CHECK(jsonFields == totalFields);
}

TEST_CASE("thcli lab schema --class --json round trips one class with all of its fields", "[lab]")
{
    const lab::ClassSchema* mesh = lab::classSchema("mesh");
    REQUIRE(mesh != nullptr);
    const Result<json::Value> parsed = json::parse(json::stringify(lab::schemaClassJson(*mesh)));
    REQUIRE(parsed);
    CHECK(parsed->get("name").asString() == "mesh");
    CHECK(parsed->get("fields").asArray().size() == mesh->fields.size());
}

TEST_CASE("thcli lab schema --markdown gives one row per field and a header", "[lab]")
{
    const lab::ClassSchema* mesh = lab::classSchema("mesh");
    REQUIRE(mesh != nullptr);
    const std::string table = lab::renderSchemaMarkdown(*mesh);
    const auto lines = static_cast<size_t>(std::count(table.begin(), table.end(), '\n'));
    CHECK(lines == mesh->fields.size() + 2); // the header row and the separator row
    CHECK(table.rfind("| path | name | type | confidence |\n|---|---|---|---|\n", 0) == 0);
    CHECK(table.find(" | fact |\n") != std::string::npos);
    CHECK(table.find(" | hypothesis |\n") != std::string::npos);
    // the table is plain ASCII: no byte of it belongs to another script
    CHECK(std::none_of(table.begin(), table.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; }));
}

TEST_CASE("thcli lab schema --class refuses a name neither the schema nor the flag parser knows", "[lab]")
{
    CHECK(lab::classSchema("notAClass") == nullptr);
    CHECK_FALSE(lab::parseClassFlag("notAClass").has_value());
}

TEST_CASE("a whole file gets the schema of its structure, a bare .env that of the environment preset", "[lab]")
{
    CHECK(lab::fileSchema(container::FileKind::MapFile, "omp") == lab::classSchema("map"));
    CHECK(lab::fileSchema(container::FileKind::ResourcePack, "prp") == lab::classSchema("pack"));
    CHECK(lab::fileSchema(container::FileKind::ResourcePack, "psp") == lab::classSchema("pack"));
    // the two bare lists of the game are told apart by their extension alone
    CHECK(lab::fileSchema(container::FileKind::BareList, "env") == lab::classSchema("environmentPreset"));
    CHECK(lab::fileSchema(container::FileKind::BareList, "ENV") == lab::classSchema("environmentPreset"));
    CHECK(lab::fileSchema(container::FileKind::BareList, "spf") == lab::classSchema("questFile"));
    CHECK(lab::fileSchema(container::FileKind::BareList, "dat") == nullptr);
    // a file whose bytes carry no named fields gets no schema, whatever its name
    CHECK(lab::fileSchema(container::FileKind::DdsTexture, "dds") == nullptr);
    CHECK(lab::fileSchema(container::FileKind::Text, "env") == nullptr);
    CHECK(lab::fileSchema(container::FileKind::Unknown, "omp") == nullptr);
}

namespace {

/// What the tree of item 120 of a map names: the rows with a name, the records
/// and those of a class the schema does not know, and the paths of the fields
/// the class of their record names that read no name.
struct BodyNames
{
    size_t named = 0;
    size_t records = 0;
    size_t unknownRecords = 0;
    std::vector<std::string> missed;
};

/// The class bytes of the text "(83,6,70,0)".
std::array<u8, 4> flagOfText(const std::string& text)
{
    std::array<u8, 4> flag{};
    size_t at = 1;
    for (u8& byte : flag) {
        const size_t end = text.find_first_of(",)", at);
        byte = static_cast<u8>(std::stoi(text.substr(at, end - at)));
        at = end + 1;
    }
    return flag;
}

/// Walks the children of a node of treeJson; `cls` is the class of the record
/// they stand in and `path` the path of the node inside it.
void walkNames(const json::Value& node, const lab::ClassSchema* cls, const std::string& path, BodyNames& out)
{
    for (const json::Value& child : node.get("children").asArray()) {
        const std::string inner = lab::joinPath(path, static_cast<u32>(child.get("id").asInt()));
        const bool named = !child.get("name").asString().empty();
        out.named += named ? 1 : 0;
        if (cls != nullptr && !named && lab::fieldEntry(*cls, inner) != nullptr) {
            out.missed.push_back(std::string(cls->name) + " " + inner);
        }
        if (child.has("class")) {
            const lab::ClassSchema* record =
                lab::classSchema(flagOfText(child.get("class").asString()), lab::Scope::Map);
            ++out.records;
            out.unknownRecords += record != nullptr ? 0 : 1;
            walkNames(child, record, std::string(), out);
        } else {
            walkNames(child, cls, inner, out);
        }
    }
}

BodyNames namesBelow(const json::Value& bodies)
{
    BodyNames out;
    walkNames(bodies, lab::classSchema("map"), "120", out);
    return out;
}

} // namespace

TEST_CASE("a field of a record nested in a map is named through the outer paths of its classes", "[lab]")
{
    const lab::ClassSchema* map = lab::classSchema("map");
    REQUIRE(map != nullptr);
    const auto named = [map](std::string_view path, std::vector<lab::RecordOnPath> records = {}) {
        const lab::NamedField field = lab::nestedField(*map, path, records);
        return field.schema != nullptr
                   ? std::string(field.schema->name) + "." + std::string(field.field->name) + " " + field.path
                   : std::string();
    };
    CHECK(named("120") == "map.cutsceneBodies 120");
    // a body at 120/1/*, a track at 20/1/* of a body, a hook at 40/*/10/1/*
    CHECK(named("120/1/3/12") == "cutsceneBody.name 12");
    CHECK(named("120/1/0/20/1/1/20") == "cutsceneTrack.title 20");
    CHECK(named("120/1/0/40/2/10/1/0/10") == "scriptHook.scriptId 10");
    // the kinds of event of a track share their outer path: the class bytes of
    // the record say which, without them none is taken
    const std::string event = "120/1/0/20/1/0/34/30/1/2";
    CHECK(named(event + "/40/20").empty());
    CHECK(named(event + "/40/20", {{event, {99, 6, 70, 0}}}) == "cutsceneDialogue.textKey 40/20");
    CHECK(named(event + "/40/20", {{event, {97, 6, 70, 0}}}).empty()); // a script has no 40/20
    // bytes of another class at the place of a body name nothing there
    CHECK(named("120/1/3/12", {{"120/1/3", {9, 0, 70, 0}}}).empty());
    // the walk of the classes without class bytes stays as it was
    CHECK(lab::namedField(*map, "120/1/3/12").schema == nullptr);
}

TEST_CASE("the tree of a whole map names the fields of its cutscene bodies", "[lab][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path slaveCamp = root / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp";
    const Result<Bytes> bytes = file::readAll(slaveCamp);
    REQUIRE(bytes);
    const Result<u64> main = map::mainListOffset(*bytes);
    REQUIRE(main);
    const Result<lab::Target> target = lab::openFile(slaveCamp, *main, std::nullopt);
    REQUIRE(target);
    container::TreeLimits limits;
    limits.maxDepth = 16;
    limits.maxChildren = 65536;
    limits.maxNodes = 2'000'000;
    const container::Node tree = container::buildTree(target->bytes(), target->span, limits);
    const lab::ClassSchema* schema = lab::fileSchema(container::FileKind::MapFile, "omp");
    REQUIRE(schema != nullptr);
    const json::Value doc = lab::treeJson(tree, schema, limits.maxDepth);
    const json::Value* bodies = nullptr;
    for (const json::Value& item : doc.get("children").asArray()) {
        bodies = item.get("id").asInt() == 120 ? &item : bodies;
    }
    REQUIRE(bodies != nullptr);
    CHECK(bodies->get("name").asString() == "cutsceneBodies");
    const BodyNames names = namesBelow(*bodies);
    // 2 bodies, 2 tracks, 40 events and 5 script hooks, all of known classes;
    // 291 of the 635 rows below item 120 carry a name, the fields 32 and 33 of
    // a track and 24 of an event among them
    CHECK(names.named == 291);
    CHECK(names.records == 49);
    CHECK(names.unknownRecords == 0);
    // every field the class of its record names carries the name
    CHECK(names.missed.empty());
}

TEST_CASE("the bare preset beside the Blue Cave map opens with the names of the environment preset", "[lab][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    // the way the bench opens it: the key names the file and no chunk
    const Result<lab::Target> target = lab::openKey(root, "Maps/domain_03/Sub 01 - Blue Cave/Env_Bluecave.env");
    REQUIRE(target);
    const container::FileKind kind = container::detectFileKind(target->bytes(), target->data.size());
    CHECK(kind == container::FileKind::BareList);
    const lab::ClassSchema* schema = lab::fileSchema(kind, file::extension(target->address.file));
    REQUIRE(schema != nullptr);
    CHECK(schema->name == "environmentPreset");

    // the file is the field list of the record "Blue cave_07" without the
    // record around it: 33 fields, the ones the schema names get their names
    const std::optional<container::List> fields = container::parseList(target->bytes(), target->span);
    REQUIRE(fields);
    CHECK(fields->entries.size() == 33);
    size_t named = 0;
    std::set<std::string_view> names;
    for (const container::Entry& field : fields->entries) {
        if (const lab::FieldEntry* entry = lab::fieldEntry(*schema, std::to_string(field.id))) {
            ++named;
            names.insert(entry->name);
        }
    }
    CHECK(names.contains("fogColor"));
    CHECK(names.contains("fogStart"));
    CHECK(names.contains("light0Color"));
    CHECK(names.contains("waterAlpha"));
    // the head of a record (chunk, name, global id) is not in the file; of the
    // 33 fields the schema names 21 - the range, the fog, the two lights, the
    // avatar light, the sky grid, the water alpha, the two wave scales, the
    // specular colour and power - and the 12 others are the open questions of
    // the preset
    CHECK_FALSE(names.contains("chunk"));
    CHECK(names.contains("skyColors"));
    CHECK(names.contains("waveScaleB"));
    CHECK(named == 21);
}

TEST_CASE("every shader class of the installation resolves to a material table", "[lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (!catalog) {
        SKIP("TH_GAME_ROOT is not set");
    }

    std::map<std::array<u8, 4>, std::string_view> classes;
    size_t records = 0;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.chunk.empty() || asset.kind != AssetKind::Material) {
            continue;
        }
        const lab::ClassSchema* schema = lab::classSchema(asset.flag);
        REQUIRE(schema != nullptr);
        CHECK(schema->flag.matches(asset.flag));
        CHECK(schema->name.rfind("material", 0) == 0);
        classes[asset.flag] = schema->name;
        ++records;
    }
    CHECK(classes.size() == 15);
    CHECK(records == 2969);
    // fourteen tables of their own, the family for the one record of class 55
    size_t exact = 0;
    for (const auto& [flag, name] : classes) {
        exact += name != "material" ? 1 : 0;
    }
    CHECK(exact == 14);
    CHECK(classes[std::array<u8, 4>{55, 6, 65, 0}] == "material");
    CHECK(classes[std::array<u8, 4>{36, 6, 65, 0}] == "materialMetal");
}

TEST_CASE("every field the schema names is there in the files of the game", "[lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (!catalog) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path root = gameRoot();

    std::map<std::string, lab::ClassPresence> totals;
    Result<std::vector<lab::ClassPresence>> packs = lab::schemaPresence(*catalog);
    REQUIRE(packs);
    merge(totals, *packs);

    // the classes no catalog entry names: they are walked from the file they
    // live in - a map, a pack, the quest settings
    const std::vector<std::filesystem::path> maps = sampleMaps();
    REQUIRE_FALSE(maps.empty());
    for (const std::filesystem::path& map : maps) {
        Result<Bytes> bytes = file::readAll(map);
        REQUIRE(bytes);
        Result<u64> main = map::mainListOffset(*bytes);
        REQUIRE(main);
        Result<std::vector<lab::ClassPresence>> inMap = lab::schemaPresenceInFile(map, "map", *main);
        REQUIRE(inMap);
        merge(totals, *inMap);
        Result<std::vector<lab::ClassPresence>> header = lab::schemaPresenceInFile(map, "mapHeader", 0x2B);
        REQUIRE(header);
        merge(totals, *header);
    }

    const std::filesystem::path pack = root / "Resources/Character Beetle.prp";
    Result<std::vector<lab::ClassPresence>> inPack =
        lab::schemaPresenceInFile(pack, "pack", container::PackHeader::kSize);
    REQUIRE(inPack);
    merge(totals, *inPack);

    const std::filesystem::path system = root / "Resources/System.psp";
    Result<std::vector<lab::ClassPresence>> inSystem =
        lab::schemaPresenceInFile(system, "systemTables", container::PackHeader::kSize);
    REQUIRE(inSystem);
    merge(totals, *inSystem);

    Result<std::vector<lab::ClassPresence>> inQuests =
        lab::schemaPresenceInFile(root / "Resources/System_Quests.spf", "questFile", 0);
    REQUIRE(inQuests);
    merge(totals, *inQuests);

    for (const lab::ClassSchema& schema : lab::allClasses()) {
        INFO("class " << schema.name);
        const auto found = totals.find(std::string(schema.name));
        REQUIRE(found != totals.end());
        const lab::ClassPresence& presence = found->second;
        CHECK(presence.records > 0);
        for (size_t i = 0; i < schema.fields.size(); ++i) {
            INFO("field " << schema.fields[i].path << " " << schema.fields[i].name);
            CHECK(presence.fields[i].present > 0);
            if (schema.fields[i].always) {
                CHECK(presence.fields[i].present == presence.records);
            }
        }
    }
}

TEST_CASE("the fields the schema leaves unnamed on the records of one pack and one map", "[lab][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const double share = lab::kUnknownShare;

    // one pack carrying meshes, models and materials, walked to its records
    // rather than surveyed over the whole installation: the same question of
    // the same classes, at the cost of one file
    const std::filesystem::path pack = root / "Resources/Character Beetle.prp";
    const std::array<std::pair<std::array<u8, 4>, size_t>, 4> classes = {{
        {{53, 0, 65, 0}, 5}, // mesh
        {{75, 0, 65, 0}, 6}, // model
        {{36, 6, 65, 0}, 3}, // materialMetal
        {{8, 6, 65, 0}, 2},  // materialDefaultVL
    }};
    for (const auto& [flag, count] : classes) {
        const lab::ClassSchema* schema = lab::classSchema(flag);
        REQUIRE(schema != nullptr);
        INFO(schema->name);
        lab::FileStatsRequest request;
        request.start = container::PackHeader::kSize;
        request.path = "26/1/*";
        request.accept = lab::ClassFlag(flag[0], flag[1], flag[2], flag[3]);
        Result<lab::ClassStats> stats = lab::fileStats(pack, request);
        REQUIRE(stats);
        CHECK(stats->records == count);
        CHECK(unnamedOf(*stats, schema, share).empty());
    }

    // the entities of a map: the nested records that belong to one class of
    // entity and nothing else
    const std::filesystem::path slaveCamp = root / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp";
    Result<Bytes> bytes = file::readAll(slaveCamp);
    REQUIRE(bytes);
    Result<u64> main = map::mainListOffset(*bytes);
    REQUIRE(main);
    lab::FileStatsRequest request;
    request.start = *main;
    request.path = "21/20/1/*/32/1/*";
    const lab::ClassSchema* entity = lab::classSchema(std::array<u8, 4>{46, 0, 70, 0}, lab::Scope::Map);
    REQUIRE(entity != nullptr);
    request.accept = entity->flag;
    Result<lab::ClassStats> entities = lab::fileStats(slaveCamp, request);
    REQUIRE(entities);
    CHECK(entities->records == 1505);
    CHECK(unnamedOf(*entities, entity, share).size() == 21);
}

TEST_CASE("the fields the schema leaves unnamed are the backlog of their class", "[.sweep][lab][game]")
{
    const project::Catalog* catalog = gameCatalog();
    if (!catalog) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const double share = lab::kUnknownShare;

    // the mesh record itself: nothing left, the array of boxes of field 50
    // got its name in 11.8
    const std::array<u8, 4> meshClass{53, 0, 65, 0};
    const lab::ClassSchema* mesh = lab::classSchema(meshClass);
    Result<lab::ClassStats> record = surveyOf(*catalog, meshClass, {});
    REQUIRE(record);
    CHECK(record->records == 26666);
    CHECK(unnamedOf(*record, mesh, share).empty());

    // its geometry: nothing left either, the byte of element 17 and the
    // declaration byte got their names in 11.18
    Result<lab::ClassStats> geometry = surveyOf(*catalog, meshClass, {1});
    REQUIRE(geometry);
    CHECK(unnamedOf(*geometry, mesh, share).empty());

    // the model has nothing left unnamed
    const std::array<u8, 4> modelClass{75, 0, 65, 0};
    Result<lab::ClassStats> model = surveyOf(*catalog, modelClass, {});
    REQUIRE(model);
    CHECK(model->records == 7741);
    CHECK(unnamedOf(*model, lab::classSchema(modelClass), share).empty());

    // the materials, each class against its own table: what is left unnamed
    // is the zero of field 48 on Overlord and the five odd fields of the one
    // record of class 55
    std::set<u32> materialUnnamed;
    size_t materials = 0;
    for (const std::array<u8, 4>& flag : lab::classesOfKind(*catalog, AssetKind::Material)) {
        Result<lab::ClassStats> stats = surveyOf(*catalog, flag, {});
        REQUIRE(stats);
        materials += stats->records;
        const std::set<u32> unnamed = unnamedOf(*stats, lab::classSchema(flag), share);
        materialUnnamed.insert(unnamed.begin(), unnamed.end());
    }
    CHECK(materials == 2969);
    CHECK(materialUnnamed == std::set<u32>{48, 50, 51, 59, 62, 63});

    // the entities of a map: the nested records that belong to one class of
    // entity and nothing else
    const std::filesystem::path slaveCamp = gameRoot() / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp";
    Result<Bytes> bytes = file::readAll(slaveCamp);
    REQUIRE(bytes);
    Result<u64> main = map::mainListOffset(*bytes);
    REQUIRE(main);
    lab::FileStatsRequest request;
    request.start = *main;
    request.path = "21/20/1/*/32/1/*";
    const lab::ClassSchema* entity = lab::classSchema(std::array<u8, 4>{46, 0, 70, 0}, lab::Scope::Map);
    REQUIRE(entity != nullptr);
    request.accept = entity->flag;
    Result<lab::ClassStats> entities = lab::fileStats(slaveCamp, request);
    REQUIRE(entities);
    CHECK(entities->records == 1505);
    CHECK(unnamedOf(*entities, entity, share).size() == 21);
}
