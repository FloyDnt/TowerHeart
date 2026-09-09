// The entity report of a map (7.9): resolving a placed entity's template
// name, model chunk, family and scale, and turning a map into a CSV or JSON
// report. The map command of the command line tool and the map exporter (10.6)
// are both thin wrappers over these, which is why they live in th_export.

#include "geometry_builders.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/export/map_report.hpp>
#include <th/map/map.hpp>
#include <th/map/template_index.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// The fields of a template record, in the shape TemplateIndex reads them.
struct TemplateSpec
{
    u32 id = 0;
    std::array<u8, 4> flag{11, 70, 70, 0}; // an object by default
    std::string chunk = "[100]0\\0";
    std::string name = "Template";
    u32 modelField = 31;
    std::string modelChunk;
    std::string modelName = "Model";
    bool numbers = false;
    f32 scaleMin = 0;
    f32 scaleMax = 0;
};

Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

Bytes templateRecord(const TemplateSpec& spec)
{
    ListBuilder fields;
    fields.add(20, std::string_view{spec.chunk});
    fields.add(21, std::string_view{spec.name});
    fields.add(22, test::i32Bytes(static_cast<i32>(spec.id)));
    if (!spec.modelChunk.empty()) {
        fields.addList(spec.modelField, test::referenceBlock(spec.modelChunk, spec.modelName));
    }
    if (spec.numbers) {
        fields.add(33, f32Bytes(0));
        fields.add(34, f32Bytes(0));
        fields.add(36, f32Bytes(spec.scaleMin));
        fields.add(37, f32Bytes(spec.scaleMax));
    }
    return test::recordBytes(spec.flag, fields);
}

/// A pack with one namespace item holding `templates` and a main asset list
/// holding one drawable record per chunk of `models` (the shape
/// template_index_tests.cpp builds packs in).
Bytes templatePack(u32 packId, std::string_view title, const std::vector<Bytes>& templates,
                   const std::vector<std::string>& models)
{
    ListBuilder records;
    for (size_t i = 0; i < templates.size(); ++i) {
        records.add(static_cast<u32>(i), templates[i]);
    }
    ListBuilder wrapper;
    wrapper.addList(1, records);
    ListBuilder space;
    space.add(20, std::string_view{"100"});
    space.addList(21, wrapper);

    ListBuilder mainRecords;
    for (size_t i = 0; i < models.size(); ++i) {
        ListBuilder record;
        record.add(20, std::string_view{models[i]});
        record.add(21, std::string_view{"Model"});
        mainRecords.add(static_cast<u32>(i), test::recordBytes({75, 0, 65, 0}, record));
    }
    ListBuilder item26;
    item26.addList(1, mainRecords);

    ListBuilder top;
    top.add(container::packItem::kPackId, test::i32Bytes(static_cast<i32>(packId)));
    top.add(container::packItem::kTitle, title);
    top.addList(container::packItem::kRecords, item26);
    top.addList(31, space);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);
    w.u16v(70);
    w.u32v(packId);
    w.u32v(0);
    w.fixedString(title, container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

std::filesystem::path makeRoot(const std::string& name)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Resources");
    std::filesystem::create_directories(root / "Maps");
    return root;
}

std::vector<ContentFile> packsOf(const std::filesystem::path& root)
{
    std::vector<ContentFile> out;
    for (const ContentFile& cf : ContentRoot(root).scan()) {
        if (cf.kind == ContentKind::ResourcePack) {
            out.push_back(cf);
        }
    }
    return out;
}

/// A small installation with a scaled tree (100), a fixed size guard post
/// (200) and no template at all named 300: enough to exercise every branch of
/// resolvedScale() and addResolvedEntityFields().
map::TemplateIndex smallIndex()
{
    const std::filesystem::path root = makeRoot("th_map_report_templates");

    TemplateSpec pine;
    pine.id = 100;
    pine.name = "Pine";
    pine.chunk = "[100]0\\0";
    pine.modelChunk = "[TEST]OBJ\\0";
    pine.numbers = true;
    pine.scaleMin = 0.9f;
    pine.scaleMax = 1.1f;

    TemplateSpec post;
    post.id = 200;
    post.name = "Guard Post";
    post.flag = {5, 80, 70, 0};
    post.chunk = "[100]0\\1";
    post.modelChunk = "[TEST]OBJ\\1";

    REQUIRE(file::writeAll(
        root / "Resources" / "Small.prp",
        templatePack(1, "Small", {templateRecord(pine), templateRecord(post)}, {"[TEST]OBJ\\0", "[TEST]OBJ\\1"})));

    Result<map::TemplateIndex> built = map::TemplateIndex::build(packsOf(root));
    REQUIRE(built);
    std::filesystem::remove_all(root);
    return std::move(*built);
}

/// One entity with the fields the map report reads; every other field of
/// map::Entity keeps its default.
map::Entity makeEntity(u32 id, u32 templateId, u8 family, Vec3 position, bool hasTransform = true)
{
    map::Entity e;
    e.id = id;
    e.templateId = templateId;
    e.flag = {1, family, 70, 0};
    e.hasTransform = hasTransform;
    e.position = position;
    return e;
}

/// The four entity map every test below shares: a seeded pine, a fixed size
/// guard post, a spawner pointing at the post and a logic entity with no
/// template and no position.
map::Map smallMap()
{
    map::Map m;
    map::EntityGroup base;
    base.name = "BASE";

    // never rolled, so its scale sits at the plain size clamped into range
    map::Entity pine = makeEntity(1, 100, 70, Vec3{10.0f, 1.0f, 20.0f});

    map::Entity post = makeEntity(2, 200, 80, Vec3{30.0f, 2.0f, 40.0f});

    map::Entity spawner = makeEntity(3, map::kNoTemplateId, 64, Vec3{50.0f, 3.0f, 60.0f});
    spawner.targetId = 2; // the guard post above

    map::Entity strayTarget = makeEntity(4, map::kNoTemplateId, 64, Vec3{0.0f, 0.0f, 0.0f});
    strayTarget.targetId = 999; // no entity of the map carries this id

    map::Entity logic = makeEntity(5, map::kNoTemplateId, 0, Vec3{}, false);
    logic.scriptName = "Player 1";
    logic.displayName = "b_thrower1"; // the name a script agent carries in field 60

    map::Entity agentSpawner = makeEntity(6, map::kNoTemplateId, 64, Vec3{5.0f, 0.0f, 5.0f});
    agentSpawner.targetId = 5; // the script agent above

    base.entities = {pine, post, spawner, strayTarget, logic, agentSpawner};
    m.groups.push_back(std::move(base));
    m.spawnGroups.resize(2);
    m.cameras.resize(3);
    return m;
}

std::vector<std::string> splitCsvLine(const std::string& line)
{
    // none of the fixture's values need quoting, so a plain split is enough;
    // std::getline drops a trailing empty field (nothing left to read once
    // the last comma is consumed), so a line ending in a comma is padded by
    // hand
    std::vector<std::string> fields;
    std::string field;
    std::istringstream stream(line);
    while (std::getline(stream, field, ',')) {
        fields.push_back(field);
    }
    if (!line.empty() && line.back() == ',') {
        fields.emplace_back();
    }
    return fields;
}

} // namespace

TEST_CASE("familyName names every family the game uses", "[map][cli]")
{
    CHECK(exporter::familyName(map::EntityFamily::Object) == "object");
    CHECK(exporter::familyName(map::EntityFamily::Structure) == "structure");
    CHECK(exporter::familyName(map::EntityFamily::DestructibleProp) == "prop");
    CHECK(exporter::familyName(map::EntityFamily::Item) == "item");
    CHECK(exporter::familyName(map::EntityFamily::Spawner) == "spawner");
    CHECK(exporter::familyName(map::EntityFamily::LightOrZone) == "light_zone");
    CHECK(exporter::familyName(map::EntityFamily::Logic) == "logic");
}

TEST_CASE("resolvedScale rolls the seed over the template's range", "[map][cli]")
{
    const map::TemplateIndex index = smallIndex();
    map::Entity entity;

    CHECK(exporter::resolvedScale(nullptr, entity) == 1.0f);

    const map::ObjectTemplate* post = index.find(200);
    REQUIRE(post != nullptr);
    CHECK(exporter::resolvedScale(post, entity) == 1.0f); // no range: min == max == 1

    const map::ObjectTemplate* pine = index.find(100);
    REQUIRE(pine != nullptr);
    CHECK(exporter::resolvedScale(pine, entity) == 1.0f); // a range, but never rolled

    entity.seedPresent = true;
    entity.seed = 128;
    CHECK(exporter::resolvedScale(pine, entity) == Approx(0.9f + (1.1f - 0.9f) * 128.0f / 255.0f));
    entity.seed = 0;
    CHECK(exporter::resolvedScale(pine, entity) == Approx(0.9f));
    entity.seed = 255;
    CHECK(exporter::resolvedScale(pine, entity) == Approx(1.1f));
}

TEST_CASE("yawDegrees reads the heading straight off the quaternion", "[map][cli]")
{
    CHECK(exporter::yawDegrees(Quat{}) == Approx(0.0f).margin(0.001));
    // a 90 degree turn around Y carries local +Z onto world +X
    const f32 half = 0.70710678f;
    CHECK(exporter::yawDegrees(Quat{0.0f, half, 0.0f, half}) == Approx(90.0f));
    // a zero quaternion (no rotation stored at all) is read as no turn
    CHECK(exporter::yawDegrees(Quat{0.0f, 0.0f, 0.0f, 0.0f}) == 0.0f);
}

TEST_CASE("computeMapTemplateCounts resolves entities against the template index", "[map][cli]")
{
    const map::TemplateIndex index = smallIndex();
    const map::Map map = smallMap();

    const exporter::MapTemplateCounts counts = exporter::computeMapTemplateCounts(map, index);
    CHECK(counts.entities == 6);
    CHECK(counts.resolved == 2); // pine and the guard post; the rest name no template
    CHECK(counts.families == 4); // object (70), structure (80), spawner (64), logic (0)
    CHECK(counts.groups == 1);
    CHECK(counts.spawnGroups == 2);
    CHECK(counts.cameras == 3);
}

TEST_CASE("findMapEntity searches every group for an id", "[map][cli]")
{
    const map::Map map = smallMap();
    const map::Entity* post = exporter::findMapEntity(map, 2);
    REQUIRE(post != nullptr);
    CHECK(post->templateId == 200);
    CHECK(exporter::findMapEntity(map, 999) == nullptr);
}

TEST_CASE("addResolvedEntityFields fills in the template name, model, family and scale", "[map][cli]")
{
    const map::TemplateIndex index = smallIndex();
    const map::Map map = smallMap();

    json::Value pineJson = json::Value::object();
    exporter::addResolvedEntityFields(pineJson, map.groups[0].entities[0], map, index);
    CHECK(pineJson.get("templateName").asString() == "Pine");
    CHECK(pineJson.get("modelChunk").asString() == "[TEST]OBJ\\0");
    CHECK(pineJson.get("family").asString() == "object");
    CHECK(pineJson.get("scale").asNumber() == Approx(1.0)); // never rolled, clamped into its range
    CHECK_FALSE(pineJson.has("targetName"));

    // the spawner names no template of its own, but its target resolves
    json::Value spawnerJson = json::Value::object();
    exporter::addResolvedEntityFields(spawnerJson, map.groups[0].entities[2], map, index);
    CHECK(spawnerJson.get("templateName").asString().empty());
    CHECK(spawnerJson.get("family").asString() == "spawner");
    CHECK(spawnerJson.get("targetName").asString() == "Guard Post");

    // a spawner whose target names no entity of the map gets no targetName
    json::Value strayJson = json::Value::object();
    exporter::addResolvedEntityFields(strayJson, map.groups[0].entities[3], map, index);
    CHECK_FALSE(strayJson.has("targetName"));

    // most spawner targets are script agents named through field 60 rather
    // than a template, and that name wins over an (absent) template one
    json::Value agentJson = json::Value::object();
    exporter::addResolvedEntityFields(agentJson, map.groups[0].entities[5], map, index);
    CHECK(agentJson.get("targetName").asString() == "b_thrower1");
}

TEST_CASE("csvField quotes only the values that need it", "[map][cli]")
{
    CHECK(exporter::csvField("Pine") == "Pine");
    CHECK(exporter::csvField("") == "");
    CHECK(exporter::csvField("A, B") == "\"A, B\"");
    CHECK(exporter::csvField("say \"hi\"") == "\"say \"\"hi\"\"\"");
    CHECK(exporter::csvField("line one\nline two") == "\"line one\nline two\"");
}

TEST_CASE("buildEntityCsv lists every entity with its resolved fields", "[map][cli]")
{
    const map::TemplateIndex index = smallIndex();
    const map::Map map = smallMap();

    const std::string csv = exporter::buildEntityCsv(map, index);
    std::istringstream stream(csv);
    std::string header;
    std::getline(stream, header);
    CHECK(header == "id,template,templateName,family,group,x,y,z,yaw,scale,script,modelChunk,targetId");

    std::vector<std::string> rows;
    std::string row;
    while (std::getline(stream, row)) {
        if (!row.empty()) {
            rows.push_back(row);
        }
    }
    REQUIRE(rows.size() == 6);

    const std::vector<std::string> pine = splitCsvLine(rows[0]);
    REQUIRE(pine.size() == 13);
    CHECK(pine[0] == "1");
    CHECK(pine[1] == "100");
    CHECK(pine[2] == "Pine");
    CHECK(pine[3] == "object");
    CHECK(pine[4] == "BASE");
    CHECK(pine[5] == "10");
    CHECK(pine[9] == "1"); // scale: never rolled, clamped into its range
    CHECK(pine[11] == "[TEST]OBJ\\0");

    // the logic entity has no position and no template: those columns sit empty
    const std::vector<std::string> logic = splitCsvLine(rows[4]);
    CHECK(logic[1].empty());
    CHECK(logic[5].empty());
    CHECK(logic[10] == "Player 1");
}

TEST_CASE("thcli map's CSV and JSON augmentation agree with the installation", "[map][cli][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    std::filesystem::path slaveCamp;
    for (const ContentFile& cf : ContentRoot(root).scan()) {
        if (cf.kind == ContentKind::Map && cf.path.filename() == "SlaveCamp.omp") {
            slaveCamp = cf.path;
            break;
        }
    }
    REQUIRE_FALSE(slaveCamp.empty());

    std::vector<ContentFile> packs;
    for (const ContentFile& cf : ContentRoot(root).scan()) {
        if (cf.kind == ContentKind::ResourcePack) {
            packs.push_back(cf);
        }
    }
    const std::filesystem::path cacheFile =
        std::filesystem::temp_directory_path() / "th_map_report_game" / "templates.bin";
    Result<map::TemplateIndex> index = map::TemplateIndex::buildCached(packs, cacheFile);
    REQUIRE(index);

    const Result<map::Map> map = map::loadMap(slaveCamp);
    REQUIRE(map);

    const exporter::MapTemplateCounts counts = exporter::computeMapTemplateCounts(*map, *index);
    CHECK(counts.entities == map->entityCount());
    CHECK(counts.groups == map->groups.size());
    CHECK(counts.spawnGroups == map->spawnGroups.size());
    CHECK(counts.cameras == map->cameras.size());

    const std::string csv = exporter::buildEntityCsv(*map, *index);
    const size_t lines = static_cast<size_t>(std::count(csv.begin(), csv.end(), '\n'));
    CHECK(lines == map->entityCount() + 1); // header plus one row per entity

    // the palisade stair of 7.5's manual check (entity 33554776, template
    // 0x0f400033): a structure of BASE, its model chunk named, standing
    // where the note recorded it
    bool found = false;
    for (const map::EntityGroup& group : map->groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id != 33554776u) {
                continue;
            }
            REQUIRE(entity.templateId == 0x0f400033u);
            found = true;
            json::Value entityJson = json::Value::object();
            exporter::addResolvedEntityFields(entityJson, entity, *map, *index);
            CHECK(entityJson.get("family").asString() == "structure");
            CHECK(entityJson.get("modelChunk").asString() == "[STRUCTURE_PALISADE]OBJ\\24");
            CHECK(entity.position.x == Approx(250.0f));
            CHECK(entity.position.y == Approx(18.0f));
            CHECK(entity.position.z == Approx(234.0f));
        }
    }
    CHECK(found);

    std::filesystem::remove_all(cacheFile.parent_path());
}
