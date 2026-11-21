#include "geometry_builders.hpp"
#include "test_env.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/map/template_index.hpp>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

/// The fields of a template record the index reads, in the shape the packs
/// store them.
struct TemplateSpec
{
    u32 id = 0;
    bool hasGlobalId = true;
    std::array<u8, 4> flag{11, 70, 70, 0}; // an object by default
    std::string chunk = "[100]0\\0";
    std::string name = "Template";
    u32 modelField = 31;
    std::string modelChunk;
    std::string modelName = "Model";
    bool numbers = false; // fields 33, 34, 36, 37 as floats
    f32 viewDistance = 0;
    f32 fadeDistance = 0;
    f32 scaleMin = 0;
    f32 scaleMax = 0;
    /// Field 70 as a list of states, entry 40 + n per link; none when empty.
    std::vector<map::TemplateState> states;
};

Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

/// One entry of a list of states: field 42 a chunk with a name, a name alone,
/// or one zero byte, between the empty fields the packs store around it.
ListBuilder stateEntry(const map::TemplateState& link)
{
    ListBuilder entry;
    entry.add(40, test::u8Bytes(0));
    entry.add(41, test::u8Bytes(0));
    if (link.chunk.empty() && link.name.empty()) {
        entry.add(42, test::u8Bytes(0));
    } else {
        ListBuilder model;
        if (!link.chunk.empty()) {
            model.add(20, std::string_view{link.chunk});
        }
        model.add(21, std::string_view{link.name});
        entry.addList(42, model);
    }
    ListBuilder empty20;
    empty20.add(20, test::u8Bytes(0));
    ListBuilder empty1;
    empty1.add(1, test::u8Bytes(0));
    entry.addList(43, empty20);
    entry.addList(44, empty1);
    entry.addList(45, empty1);
    return entry;
}

Bytes templateRecord(const TemplateSpec& spec)
{
    ListBuilder fields;
    fields.add(20, std::string_view{spec.chunk});
    fields.add(21, std::string_view{spec.name});
    if (spec.hasGlobalId) {
        fields.add(22, test::i32Bytes(static_cast<i32>(spec.id)));
    }
    if (!spec.modelChunk.empty()) {
        fields.addList(spec.modelField, test::referenceBlock(spec.modelChunk, spec.modelName));
    }
    if (spec.numbers) {
        fields.add(33, f32Bytes(spec.viewDistance));
        fields.add(34, f32Bytes(spec.fadeDistance));
        fields.add(36, f32Bytes(spec.scaleMin));
        fields.add(37, f32Bytes(spec.scaleMax));
    }
    if (!spec.states.empty()) {
        ListBuilder states;
        for (size_t n = 0; n < spec.states.size(); ++n) {
            states.addList(40 + static_cast<u32>(n), stateEntry(spec.states[n]));
        }
        states.add(60, test::i32Bytes(0));
        fields.addList(70, states);
    }
    return test::recordBytes(spec.flag, fields);
}

/// A pack with one namespace item holding `templates` and a main asset list
/// holding one drawable record per chunk of `models`.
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
    top.addList(31, space); // a namespace item, the id Character Beetle.prp uses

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

/// The pack every cache test starts from: one object with a model, one
/// structure without.
std::vector<Bytes> twoTemplates()
{
    TemplateSpec pine;
    pine.id = 7;
    pine.name = "Pine";
    pine.chunk = "[100]0\\0";
    pine.modelChunk = "[TEST]OBJ\\1";
    pine.modelName = "Pine mesh";

    TemplateSpec wall;
    wall.id = 8;
    wall.flag = {5, 80, 70, 0};
    wall.name = "Wall";
    wall.chunk = "[100]0\\1";
    return {templateRecord(pine), templateRecord(wall)};
}

/// Every field the cache round-trips, collapsed into few assertions so the
/// installation wide case stays cheap to run.
void checkSameIndex(const map::TemplateIndex& a, const map::TemplateIndex& b)
{
    REQUIRE(a.files() == b.files());
    REQUIRE(a.templates().size() == b.templates().size());
    REQUIRE(a.modelPacks() == b.modelPacks());
    REQUIRE(a.packFiles() == b.packFiles());
    CHECK(a.stats().namespaceRecords == b.stats().namespaceRecords);
    CHECK(a.stats().templateRecords == b.stats().templateRecords);
    CHECK(a.stats().duplicateIds == b.stats().duplicateIds);
    CHECK(a.stats().duplicateRecords == b.stats().duplicateRecords);
    CHECK(a.stats().modelDisagreements == b.stats().modelDisagreements);
    CHECK(a.stats().packIdCollisions == b.stats().packIdCollisions);
    CHECK(a.stats().modelRecords == b.stats().modelRecords);

    u32 firstDifferent = 0;
    bool different = false;
    for (const auto& [id, left] : a.templates()) {
        const map::ObjectTemplate* right = b.find(id);
        if (right == nullptr || left.flag != right->flag || left.chunk != right->chunk || left.name != right->name ||
            left.modelChunk != right->modelChunk || left.modelName != right->modelName ||
            left.sourceFile != right->sourceFile || left.viewDistance != right->viewDistance ||
            left.fadeDistance != right->fadeDistance || left.scaleMin != right->scaleMin ||
            left.scaleMax != right->scaleMax || left.states != right->states) {
            firstDifferent = id;
            different = true;
            break;
        }
    }
    INFO("template " << firstDifferent);
    CHECK_FALSE(different);
}

} // namespace

TEST_CASE("the model of a template is read from the field its family uses", "[templates]")
{
    const std::filesystem::path root = scratchInstallation("th_template_index_fields");

    TemplateSpec pine;
    pine.id = 100;
    pine.name = "Pine";
    pine.chunk = "[100]0\\0";
    pine.modelChunk = "[TEST]OBJ\\0";
    pine.modelName = "Pine mesh";
    pine.numbers = true;
    pine.viewDistance = 150.0f;
    pine.fadeDistance = 60.0f;
    pine.scaleMin = 0.9f;
    pine.scaleMax = 1.1f;

    TemplateSpec club; // an item keeps the model in field 30
    club.id = 101;
    club.flag = {27, 32, 70, 0};
    club.name = "Club";
    club.chunk = "[100]0\\1";
    club.modelField = 30;
    club.modelChunk = "[TEST]OBJ\\1";

    TemplateSpec beetle; // a spawner keeps it in field 67
    beetle.id = 102;
    beetle.flag = {3, 64, 70, 0};
    beetle.name = "Beetle";
    beetle.chunk = "[100]0\\2";
    beetle.modelField = 67;
    beetle.modelChunk = "[TEST]OBJ\\2";

    TemplateSpec wall; // a structure keeps it in field 50, and its 33/36 are not numbers
    wall.id = 103;
    wall.flag = {5, 80, 70, 0};
    wall.name = "Wall";
    wall.chunk = "[100]0\\3";
    wall.modelField = 50;
    wall.modelChunk = "[TEST]OBJ\\3";
    wall.numbers = true;
    wall.viewDistance = 3.6e-43f; // the small integer the packs store there
    wall.scaleMin = 3.6e-43f;

    TemplateSpec bolt; // a destructible prop falls back to field 30
    bolt.id = 104;
    bolt.flag = {21, 48, 70, 0};
    bolt.name = "Bolt";
    bolt.chunk = "[100]0\\4";
    bolt.modelField = 30;
    bolt.modelChunk = "[TEST]OBJ\\4";

    TemplateSpec logic; // logic templates name no model
    logic.id = 105;
    logic.flag = {46, 0, 70, 0};
    logic.name = "Bomb 8s";
    logic.chunk = "[100]0\\5";

    TemplateSpec effect = pine; // a namespace record that is not a template
    effect.id = 106;
    effect.flag = {52, 0, 115, 0};
    effect.chunk = "[100]0\\6";

    TemplateSpec anonymous = pine; // a template record without a global id
    anonymous.hasGlobalId = false;
    anonymous.chunk = "[100]0\\7";

    const Bytes pack =
        templatePack(1, "Fields",
                     {templateRecord(pine), templateRecord(club), templateRecord(beetle), templateRecord(wall),
                      templateRecord(bolt), templateRecord(logic), templateRecord(effect), templateRecord(anonymous)},
                     {"[TEST]OBJ\\0", "[TEST]OBJ\\1", "[TEST]OBJ\\2", "[TEST]OBJ\\3", "[TEST]MESH\\0"});
    REQUIRE(file::writeAll(root / "Resources" / "Fields.prp", pack));

    Result<map::TemplateIndex> index = map::TemplateIndex::build(packsOf(root));
    REQUIRE(index);
    CHECK(index->stats().namespaceRecords == 8);
    CHECK(index->stats().templateRecords == 7); // the effect is not one
    CHECK(index->templates().size() == 6);      // the record without an id is dropped

    const map::ObjectTemplate* tree = index->find(100);
    REQUIRE(tree != nullptr);
    CHECK(tree->name == "Pine");
    CHECK(tree->chunk == "[100]0\\0");
    CHECK(tree->family() == map::EntityFamily::Object);
    CHECK(tree->modelChunk == "[TEST]OBJ\\0");
    CHECK(tree->modelName == "Pine mesh");
    CHECK(tree->viewDistance == 150.0f);
    CHECK(tree->fadeDistance == 60.0f);
    CHECK(tree->scaleMin == 0.9f);
    CHECK(tree->scaleMax == 1.1f);
    CHECK(tree->sourceFile == root / "Resources" / "Fields.prp");

    REQUIRE(index->find(101) != nullptr);
    CHECK(index->find(101)->modelChunk == "[TEST]OBJ\\1");
    REQUIRE(index->find(102) != nullptr);
    CHECK(index->find(102)->modelChunk == "[TEST]OBJ\\2");
    REQUIRE(index->find(104) != nullptr);
    CHECK(index->find(104)->modelChunk == "[TEST]OBJ\\4");

    // a structure names its model in 50; 33 and 36 mean something else there,
    // so the distance and the scale range keep their defaults
    const map::ObjectTemplate* structure = index->find(103);
    REQUIRE(structure != nullptr);
    CHECK(structure->family() == map::EntityFamily::Structure);
    CHECK(structure->modelChunk == "[TEST]OBJ\\3");
    CHECK(structure->viewDistance == 0.0f);
    CHECK(structure->scaleMin == 1.0f);
    CHECK(structure->scaleMax == 1.0f);

    REQUIRE(index->find(105) != nullptr);
    CHECK(index->find(105)->modelChunk.empty());
    CHECK(index->find(106) == nullptr);

    // the id encodes the pack that created the template, whichever pack stores it
    CHECK(index->find(100)->creatorPackId() == 0);
    CHECK(index->find(100)->index() == 100);

    // only the drawable records of the main list are indexed by chunk
    CHECK(index->stats().modelRecords == 4);
    CHECK(index->modelPacks().size() == 4);
    REQUIRE(index->modelPacksOf("[TEST]OBJ\\0").size() == 1);
    CHECK(index->modelPacksOf("[TEST]OBJ\\0").front() == root / "Resources" / "Fields.prp");
    CHECK(index->modelPacksOf("[TEST]OBJ\\4").empty()); // named, but no pack has it
    CHECK(index->modelPacksOf("[TEST]MESH\\0").empty());

    CHECK(index->packFiles().size() == 1);
    CHECK(index->packFiles().at(1) == root / "Resources" / "Fields.prp");
    CHECK(index->stats().packIdCollisions == 0);

    std::filesystem::remove_all(root);
}

TEST_CASE("a template copied into another pack keeps the first pack by path", "[templates]")
{
    const std::filesystem::path root = scratchInstallation("th_template_index_copies");

    TemplateSpec fern;
    fern.id = 67;
    fern.name = "Fern A";
    fern.chunk = "[100]0\\0";
    fern.modelChunk = "[DWARF]OBJ\\19";

    TemplateSpec copy = fern; // the same template, pointing at the pack's own geometry
    copy.chunk = "[200]0\\0";
    copy.modelChunk = "[ELF]OBJ\\19";

    TemplateSpec sameModel = fern; // a copy that agrees, so only the id is counted
    sameModel.id = 68;
    sameModel.name = "Fern B";
    sameModel.modelChunk = "[SHARED]OBJ\\20";

    TemplateSpec own; // only the second pack has this one
    own.id = 69;
    own.name = "Fern C";
    own.chunk = "[200]0\\2";
    own.modelChunk = "[ELF]OBJ\\21";

    REQUIRE(file::writeAll(root / "Resources" / "A Env.prp",
                           templatePack(1, "A", {templateRecord(fern), templateRecord(sameModel)},
                                        {"[DWARF]OBJ\\19", "[SHARED]OBJ\\20"})));
    REQUIRE(file::writeAll(root / "Resources" / "B Env.prp",
                           templatePack(2, "B", {templateRecord(copy), templateRecord(sameModel), templateRecord(own)},
                                        {"[ELF]OBJ\\19", "[SHARED]OBJ\\20", "[ELF]OBJ\\21"})));

    Result<map::TemplateIndex> index = map::TemplateIndex::build(packsOf(root));
    REQUIRE(index);
    CHECK(index->stats().templateRecords == 5);
    CHECK(index->templates().size() == 3);
    CHECK(index->stats().duplicateIds == 2);
    CHECK(index->stats().duplicateRecords == 2);
    CHECK(index->stats().modelDisagreements == 1);

    REQUIRE(index->find(67) != nullptr);
    CHECK(index->find(67)->sourceFile == root / "Resources" / "A Env.prp");
    CHECK(index->find(67)->modelChunk == "[DWARF]OBJ\\19");
    REQUIRE(index->find(69) != nullptr);
    CHECK(index->find(69)->sourceFile == root / "Resources" / "B Env.prp");

    // a chunk stored by both packs keeps both, sorted by path, so the map can
    // prefer its own environment pack later
    REQUIRE(index->modelPacksOf("[SHARED]OBJ\\20").size() == 2);
    CHECK(index->modelPacksOf("[SHARED]OBJ\\20")[0] == root / "Resources" / "A Env.prp");
    CHECK(index->modelPacksOf("[SHARED]OBJ\\20")[1] == root / "Resources" / "B Env.prp");
    // the model of the copy that lost the dedup is indexed all the same
    REQUIRE(index->modelPacksOf("[ELF]OBJ\\19").size() == 1);
    CHECK(index->modelPacksOf("[ELF]OBJ\\19").front() == root / "Resources" / "B Env.prp");

    CHECK(index->packFiles().size() == 2);
    CHECK(index->stats().packIdCollisions == 0);

    std::filesystem::remove_all(root);
}

TEST_CASE("damaged packs and records cost their own templates and nothing else", "[templates]")
{
    const std::filesystem::path root = scratchInstallation("th_template_index_damaged");

    TemplateSpec good;
    good.id = 10;
    good.name = "Good";
    good.modelChunk = "[TEST]OBJ\\0";

    // the model field is a string where a sub list belongs
    TemplateSpec strayModel;
    strayModel.id = 11;
    strayModel.chunk = "[100]0\\1";
    strayModel.name = "Stray model";

    TemplateSpec emptyChunk; // a model reference naming nothing
    emptyChunk.id = 12;
    emptyChunk.chunk = "[100]0\\2";
    emptyChunk.name = "Empty";
    emptyChunk.modelChunk = "no namespace";

    ListBuilder stray;
    stray.add(20, std::string_view{strayModel.chunk});
    stray.add(21, std::string_view{strayModel.name});
    stray.add(22, test::i32Bytes(static_cast<i32>(strayModel.id)));
    stray.add(31, std::string_view{"not a list"});

    // a global id field too short to hold one
    ListBuilder shortId;
    shortId.add(20, std::string_view{"[100]0\\3"});
    shortId.add(21, std::string_view{"Short"});
    shortId.add(22, test::u8Bytes(13));

    const Bytes pack = templatePack(1, "Damaged",
                                    {templateRecord(good), test::recordBytes({11, 70, 70, 0}, stray),
                                     templateRecord(emptyChunk), test::recordBytes({11, 70, 70, 0}, shortId)},
                                    {"[TEST]OBJ\\0"});
    REQUIRE(file::writeAll(root / "Resources" / "A Damaged.prp", pack));

    // a file that is not a pack at all
    REQUIRE(file::writeAll(root / "Resources" / "B Broken.prp", Bytes(200, 0x7F)));

    Result<map::TemplateIndex> index = map::TemplateIndex::build(packsOf(root));
    REQUIRE(index);
    CHECK(index->files().size() == 2);
    CHECK(index->stats().templateRecords == 4);
    CHECK(index->templates().size() == 3); // the one with the short id is dropped
    REQUIRE(index->find(10) != nullptr);
    CHECK(index->find(10)->modelChunk == "[TEST]OBJ\\0");
    REQUIRE(index->find(11) != nullptr);
    CHECK(index->find(11)->modelChunk.empty());
    REQUIRE(index->find(12) != nullptr);
    CHECK(index->find(12)->modelChunk.empty()); // a chunk without a namespace is none
    CHECK(index->find(13) == nullptr);

    std::filesystem::remove_all(root);
}

TEST_CASE("the template index cache is written once and reused on the next build", "[templates]")
{
    const std::filesystem::path root = scratchInstallation("th_template_index_cache");
    const std::filesystem::path packFile = root / "Resources" / "Clips.prp";
    REQUIRE(file::writeAll(packFile, templatePack(1, "Cache", twoTemplates(), {"[TEST]OBJ\\1"})));
    const std::filesystem::path cacheFile = root / "cache" / "templates.bin";

    Result<map::TemplateIndex> cold = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
    REQUIRE(cold);
    CHECK_FALSE(cold->cacheStats().loaded);
    CHECK(cold->cacheStats().scanned == 1);
    CHECK(cold->cacheStats().reused == 0);
    CHECK(cold->templates().size() == 2);
    CHECK(std::filesystem::exists(cacheFile));

    Result<map::TemplateIndex> warm = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
    REQUIRE(warm);
    CHECK(warm->cacheStats().loaded);
    CHECK(warm->cacheStats().reused == 1);
    CHECK(warm->cacheStats().scanned == 0);
    checkSameIndex(*cold, *warm);

    // the same numbers as a build that never saw a cache
    Result<map::TemplateIndex> plain = map::TemplateIndex::build(packsOf(root));
    REQUIRE(plain);
    checkSameIndex(*plain, *warm);

    // a rewritten pack is read again and the cache carries the new records
    TemplateSpec added;
    added.id = 9;
    added.name = "Rock";
    added.chunk = "[100]0\\2";
    added.modelChunk = "[TEST]OBJ\\2";
    std::vector<Bytes> wider = twoTemplates();
    wider.push_back(templateRecord(added));
    REQUIRE(file::writeAll(packFile, templatePack(1, "Cache", wider, {"[TEST]OBJ\\1", "[TEST]OBJ\\2"})));

    Result<map::TemplateIndex> updated = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
    REQUIRE(updated);
    CHECK(updated->cacheStats().scanned == 1);
    CHECK(updated->templates().size() == 3);
    CHECK(updated->modelPacks().size() == 2);
    Result<map::TemplateIndex> again = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
    REQUIRE(again);
    CHECK(again->cacheStats().reused == 1);
    checkSameIndex(*updated, *again);

    std::filesystem::remove_all(root);
}

TEST_CASE("a damaged template index cache falls back to a full pass", "[templates]")
{
    const std::filesystem::path root = scratchInstallation("th_template_index_cache_damaged");
    REQUIRE(
        file::writeAll(root / "Resources" / "Cache.prp", templatePack(1, "Cache", twoTemplates(), {"[TEST]OBJ\\1"})));
    const std::filesystem::path cacheFile = root / "cache" / "templates.bin";

    Result<map::TemplateIndex> cold = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
    REQUIRE(cold);

    const u64 full = std::filesystem::file_size(cacheFile);
    for (const u64 cut : {u64{0}, u64{3}, u64{9}, full / 2, full - 1}) {
        Result<Bytes> raw = file::readAll(cacheFile);
        REQUIRE(raw);
        raw->resize(static_cast<size_t>(cut));
        REQUIRE(file::writeAll(cacheFile, *raw));

        INFO("truncated to " << cut << " of " << full << " bytes");
        Result<map::TemplateIndex> rebuilt = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
        REQUIRE(rebuilt);
        CHECK_FALSE(rebuilt->cacheStats().loaded);
        CHECK(rebuilt->cacheStats().scanned == 1);
        checkSameIndex(*cold, *rebuilt);
    }

    // a cache written by another layout version is discarded, not misread
    {
        Result<Bytes> raw = file::readAll(cacheFile);
        REQUIRE(raw);
        REQUIRE(raw->size() > 8);
        (*raw)[4] = static_cast<u8>(map::kTemplateIndexCacheVersion + 1);
        REQUIRE(file::writeAll(cacheFile, *raw));

        Result<map::TemplateIndex> rebuilt = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
        REQUIRE(rebuilt);
        CHECK_FALSE(rebuilt->cacheStats().loaded);
        checkSameIndex(*cold, *rebuilt);
    }

    std::filesystem::remove_all(root);
}

namespace {

const std::string kStandIn{map::kStateStandIn};

/// A structure with its models in a list of states, beside the stand-in in
/// field 50: the three forms of a link and a link that names the stand-in.
TemplateSpec throneSpec()
{
    TemplateSpec throne;
    throne.id = 200;
    throne.flag = {19, 80, 70, 0};
    throne.name = "Throne";
    throne.chunk = "[100]0\\0";
    throne.modelField = 50;
    throne.modelChunk = kStandIn;
    throne.modelName = "Dummy Model [DO NOT REMOVE]";
    throne.states = {{"[TEST]OBJ\\10", "Throne Broken"},
                     {"[TEST]OBJ\\11", "Throne Fixed"},
                     {"", "Throne Fixed"},
                     {kStandIn, "Dummy Model [DO NOT REMOVE]"},
                     {},
                     {},
                     {},
                     {}};
    return throne;
}

/// The pack of the state tests: the throne; a door with a model of its own in
/// 50 and a list of two entries; a structure without a list; a structure whose
/// 70 is another list; a destructible prop with a list.
std::vector<Bytes> stateTemplates()
{
    TemplateSpec door = throneSpec();
    door.id = 201;
    door.name = "Door";
    door.chunk = "[100]0\\1";
    door.modelChunk = "[TEST]OBJ\\20";
    door.states = {{}, {"[TEST]OBJ\\21", "Door Open"}};

    TemplateSpec wall = door;
    wall.id = 202;
    wall.chunk = "[100]0\\2";
    wall.states.clear();

    ListBuilder other; // the shape class (33,80,70,0) keeps in 70
    other.add(1, test::u8Bytes(0));
    ListBuilder rope;
    rope.add(20, std::string_view{"[100]0\\3"});
    rope.add(21, std::string_view{"Rope"});
    rope.add(22, test::i32Bytes(203));
    rope.addList(70, other);

    TemplateSpec barrel = door;
    barrel.id = 204;
    barrel.flag = {24, 48, 70, 0};
    barrel.chunk = "[100]0\\4";
    barrel.modelField = 31;
    return {templateRecord(throneSpec()), templateRecord(door), templateRecord(wall),
            test::recordBytes({33, 80, 70, 0}, rope), templateRecord(barrel)};
}

} // namespace

TEST_CASE("the states of a structure template are read from the list of its field 70", "[templates]")
{
    const std::filesystem::path root = scratchInstallation("th_template_index_states");
    REQUIRE(file::writeAll(root / "Resources" / "States.prp",
                           templatePack(1, "States", stateTemplates(), {"[TEST]OBJ\\10", "[TEST]OBJ\\11"})));
    const std::filesystem::path cacheFile = root / "cache" / "templates.bin";

    Result<map::TemplateIndex> index = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
    REQUIRE(index);
    const map::ObjectTemplate* throne = index->find(200);
    REQUIRE(throne != nullptr);
    CHECK(throne->modelChunk == kStandIn); // field 50 is read as before
    REQUIRE(throne->states.size() == map::kTemplateStateCount);
    CHECK(throne->states[0] == map::TemplateState{"[TEST]OBJ\\10", "Throne Broken"});
    CHECK(throne->states[1] == map::TemplateState{"[TEST]OBJ\\11", "Throne Fixed"});
    CHECK(throne->states[2] == map::TemplateState{"", "Throne Fixed"}); // a name alone
    CHECK(throne->states[3] == map::TemplateState{kStandIn, "Dummy Model [DO NOT REMOVE]"});
    CHECK(throne->states[4] == map::TemplateState{}); // one zero byte

    // a list that lacks entries gives the empty link for each of them
    REQUIRE(index->find(201) != nullptr);
    REQUIRE(index->find(201)->states.size() == map::kTemplateStateCount);
    CHECK(index->find(201)->states[1].chunk == "[TEST]OBJ\\21");
    CHECK(index->find(201)->states[7] == map::TemplateState{});
    for (const u32 id : {202u, 203u}) { // no list, another list
        INFO("template " << id);
        REQUIRE(index->find(id) != nullptr);
        CHECK_FALSE(index->find(id)->hasStates());
    }
    // a destructible prop keeps the same list beside its model of field 31
    const map::ObjectTemplate* barrel = index->find(204);
    REQUIRE(barrel != nullptr);
    CHECK(barrel->hasStates());
    CHECK(barrel->states == index->find(201)->states);

    // the cache carries the states, and a cache of the layout before them is
    // read again from the packs
    Result<map::TemplateIndex> warm = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
    REQUIRE(warm);
    CHECK(warm->cacheStats().loaded);
    checkSameIndex(*index, *warm);
    Result<Bytes> raw = file::readAll(cacheFile);
    REQUIRE(raw);
    REQUIRE(raw->size() > 8);
    (*raw)[4] = 1; // the version, little endian behind the four magic bytes
    REQUIRE(file::writeAll(cacheFile, *raw));
    Result<map::TemplateIndex> again = map::TemplateIndex::buildCached(packsOf(root), cacheFile);
    REQUIRE(again);
    CHECK_FALSE(again->cacheStats().loaded);
    CHECK(again->cacheStats().scanned == 1);
    checkSameIndex(*index, *again);

    std::filesystem::remove_all(root);
}

TEST_CASE("the model of a template in a state is the model of its link, else its own", "[templates]")
{
    map::ObjectTemplate throne;
    throne.flag = {19, 80, 70, 0};
    throne.modelChunk = kStandIn;
    throne.states = {
        {"[TEST]OBJ\\10", "Throne Broken"}, {"", "Throne Broken"}, {kStandIn, "Dummy"}, {}, {}, {}, {}, {}};
    CHECK(map::stateModel(throne, 0) == "[TEST]OBJ\\10");
    CHECK(map::stateModel(throne, 1).empty()); // a name alone leaves field 50, the stand-in
    CHECK(map::stateModel(throne, 2).empty()); // the stand-in named by the link
    CHECK(map::stateModel(throne, 3).empty()); // nothing
    CHECK(map::stateModel(throne, -1).empty());
    CHECK(map::stateModel(throne, 8).empty());

    map::ObjectTemplate door = throne; // a model of its own in field 50
    door.modelChunk = "[TEST]OBJ\\20";
    CHECK(map::stateModel(door, 0) == "[TEST]OBJ\\10");
    CHECK(map::stateModel(door, 1) == "[TEST]OBJ\\20");
    CHECK(map::stateModel(door, 2).empty());
    CHECK(map::stateModel(door, 3) == "[TEST]OBJ\\20");
    CHECK(map::stateModel(door, 9).empty());

    map::ObjectTemplate wall; // no states: no model in any
    wall.modelChunk = "[TEST]OBJ\\30";
    CHECK(map::stateModel(wall, 0).empty());
}

namespace {

/// Seven structures with a list of states: a gate that links no chunk, a tomb
/// that links one in state 0 alone (both with a model in field 50), a throne
/// that links one in 0 and in 1, a statue that links one in 1 alone (both on
/// the stand-in), a well that links the model of its state 0 in state 1, a
/// cart that links the model of its field 50 in state 1, a fence whose state 1
/// links the stand-in.
std::vector<Bytes> offeredTemplates()
{
    TemplateSpec gate = throneSpec();
    gate.id = 300;
    gate.modelChunk = "[TEST]OBJ\\30";
    gate.states.assign(map::kTemplateStateCount, {});
    TemplateSpec tomb = gate;
    tomb.id = 301;
    tomb.chunk = "[100]0\\1";
    tomb.modelChunk = "[TEST]OBJ\\31";
    tomb.states[0] = {"[TEST]OBJ\\31", "Tomb"};
    TemplateSpec throne = throneSpec();
    throne.id = 302;
    throne.chunk = "[100]0\\2";
    throne.states = {{"[TEST]OBJ\\10", "Throne Broken"}, {"[TEST]OBJ\\11", "Throne Fixed"}, {}, {}, {}, {}, {}, {}};
    TemplateSpec statue = throne;
    statue.id = 303;
    statue.chunk = "[100]0\\3";
    statue.states = {{}, {"[TEST]OBJ\\12", "Statue Bought"}, {}, {}, {}, {}, {}, {}};
    TemplateSpec well = throne;
    well.id = 304;
    well.chunk = "[100]0\\4";
    well.states = {{"[TEST]OBJ\\13", "Well"}, {"[TEST]OBJ\\13", "Well"}, {}, {}, {}, {}, {}, {}};
    TemplateSpec cart = gate;
    cart.id = 305;
    cart.chunk = "[100]0\\5";
    cart.states[1] = {"[TEST]OBJ\\30", "Cart"};
    TemplateSpec fence = gate;
    fence.id = 306;
    fence.chunk = "[100]0\\6";
    fence.states[1] = {kStandIn, "Dummy Model [DO NOT REMOVE]"};
    return {templateRecord(gate), templateRecord(tomb), templateRecord(throne), templateRecord(statue),
            templateRecord(well), templateRecord(cart), templateRecord(fence)};
}

/// A map placing one piece of each template id.
map::Map piecesOf(const std::vector<u32>& templateIds)
{
    map::Map out;
    map::EntityGroup base;
    base.name = "BASE";
    for (const u32 id : templateIds) {
        map::Entity entity;
        entity.templateId = id;
        entity.flag = {19, 80, 70, 0}; // a structure piece
        entity.hasTransform = true;
        base.entities.push_back(entity);
    }
    out.groups.push_back(std::move(base));
    return out;
}

} // namespace

TEST_CASE("a map offers state 0 and the states one of its pieces links another model in", "[templates]")
{
    const std::filesystem::path root = scratchInstallation("th_template_index_offered");
    REQUIRE(file::writeAll(root / "Resources" / "Offered.prp", templatePack(1, "Offered", offeredTemplates(), {})));
    Result<map::TemplateIndex> index = map::TemplateIndex::build(packsOf(root));
    REQUIRE(index);
    using Offered = std::vector<map::StateCount>;
    // no chunk anywhere: every state draws field 50, so no list
    CHECK(map::structureStateCounts(piecesOf({300, 300}), *index).empty());
    // a chunk in state 0 alone leaves state 0 alone: no list either
    CHECK(map::structureStateCounts(piecesOf({301, 300}), *index).empty());
    // chunks in 0 and 1; the gate has a model in both, the one of field 50
    CHECK(map::structureStateCounts(piecesOf({302, 300}), *index) == Offered{{0, 2}, {1, 2}});
    // a chunk in 1 alone: 0 is offered beside it, here with no piece drawn
    CHECK(map::structureStateCounts(piecesOf({303}), *index) == Offered{{0, 0}, {1, 1}});
    // a link in state 1 of the model the piece draws in state 0, through a link
    // of state 0 or through field 50, changes nothing: no state
    CHECK(map::structureStateCounts(piecesOf({304, 305, 300}), *index).empty());
    // the stand-in in state 1 takes the piece out of the view: a state
    CHECK(map::structureStateCounts(piecesOf({306, 304}), *index) == Offered{{0, 2}, {1, 1}});
    // a piece without a position is no piece of the map
    map::Map unplaced = piecesOf({302});
    unplaced.groups[0].entities[0].hasTransform = false;
    CHECK(map::structureStateCounts(unplaced, *index).empty());
    // a destructible prop of the same template takes its states from a stage
    // alone: the list leaves it out
    map::Map prop = piecesOf({302, 303});
    for (map::Entity& entity : prop.groups[0].entities) {
        entity.flag = {24, 48, 70, 0};
    }
    CHECK(map::structureStateCounts(prop, *index).empty());
    std::filesystem::remove_all(root);
}

TEST_CASE("the template index of the installation resolves the map references", "[templates][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::vector<ContentFile> packs;
    std::vector<ContentFile> maps;
    for (const ContentFile& cf : ContentRoot(root).scan()) {
        if (cf.kind == ContentKind::ResourcePack) {
            packs.push_back(cf);
        } else if (cf.kind == ContentKind::Map) {
            maps.push_back(cf);
        }
    }
    CHECK(packs.size() == 192);
    CHECK(maps.size() == 37);

    const std::filesystem::path cacheFile = scratchFolder("th_template_index_game") / "templates.bin";

    const auto coldStart = std::chrono::steady_clock::now();
    Result<map::TemplateIndex> cold = map::TemplateIndex::buildCached(packs, cacheFile);
    const auto coldMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - coldStart).count();
    REQUIRE(cold);
    CHECK_FALSE(cold->cacheStats().loaded);
    CHECK(cold->cacheStats().scanned == 192);

    // the namespace items of the 192 packs hold 10 930 records, 5 973 of them
    // templates; a template keeps its global id when it is copied into another
    // pack, and 554 ids arrive that way, so 5 263 remain
    const map::TemplateIndex::Stats& stats = cold->stats();
    CHECK(stats.namespaceRecords == 10'930);
    CHECK(stats.templateRecords == 5'973);
    CHECK(cold->templates().size() == 5'263);
    CHECK(stats.duplicateIds == 554);
    CHECK(stats.duplicateRecords == 710);
    // the copies are not consistent: each pack points at its own copy of the
    // geometry, the same kind and index under another namespace name
    CHECK(stats.modelDisagreements == 141);
    // pack ids are not unique either: five voice packs share 141, and the
    // debug copies of them share it again
    CHECK(cold->packFiles().size() == 179);
    CHECK(stats.packIdCollisions == 13);

    // Fire Beetle is a spawner and keeps its model in field 67
    const map::ObjectTemplate* beetle = cold->find((29u << 22) | 0u);
    REQUIRE(beetle != nullptr);
    CHECK(beetle->name == "Fire Beetle");
    CHECK(beetle->chunk == "[3729]0\\0");
    CHECK(beetle->family() == map::EntityFamily::Spawner);
    CHECK(beetle->modelChunk == "[FIRE_BEETLE]OBJ\\0");
    CHECK(beetle->modelName == "Fire_Beetle_Mesh_Lod_0");
    CHECK(beetle->sourceFile.filename() == "Character Beetle.prp");
    CHECK(cold->modelPacksOf(beetle->modelChunk).size() == 1);

    // Normal Pine is an object: model in 31, distances in 33/34, scale in 36/37
    const map::ObjectTemplate* pine = cold->find(58);
    REQUIRE(pine != nullptr);
    CHECK(pine->name == "Normal Pine");
    CHECK(pine->family() == map::EntityFamily::Object);
    CHECK(pine->modelChunk == "[DWARF_VEGETATION]OBJ\\5");
    CHECK(pine->modelName == "D0_Pine");
    CHECK(pine->viewDistance == 150.0f);
    CHECK(pine->fadeDistance == 60.0f);
    CHECK(pine->scaleMin == 0.9f);
    CHECK(pine->scaleMax == 1.1f);
    CHECK(pine->sourceFile.filename() == "Env Dwarf.prp");
    // shared vegetation is copied into several environment packs
    CHECK(cold->modelPacksOf(pine->modelChunk).size() == 3);

    // a structure names its model in field 50
    const map::ObjectTemplate* block = cold->find(285'212'677);
    REQUIRE(block != nullptr);
    CHECK(block->family() == map::EntityFamily::Structure);
    CHECK(block->modelChunk == "[STRUCTURE_QUARRY]OBJ\\0");
    CHECK(block->viewDistance == 0.0f);
    CHECK(block->scaleMin == 1.0f);

    // 7 735 drawable records of the main lists cover the model chunks of all
    // but 71 templates; those 71 are cut content, only five map entities point
    // at one
    size_t named = 0;
    size_t found = 0;
    for (const auto& [id, entry] : cold->templates()) {
        if (entry.modelChunk.empty()) {
            continue;
        }
        ++named;
        if (!cold->modelPacksOf(entry.modelChunk).empty()) {
            ++found;
        }
    }
    CHECK(stats.modelRecords == 7'735);
    CHECK(cold->modelPacks().size() == 4'844); // distinct drawable chunks
    CHECK(named == 4'965);
    CHECK(found == 4'894);
    CHECK(cold->templates().size() - named == 298); // logic and cutscene templates draw nothing

    size_t entities = 0;
    size_t withId = 0;
    size_t resolved = 0;
    size_t drawable = 0;
    size_t playerMapWithId = 0;
    size_t playerMapResolved = 0;
    std::map<u32, size_t> unresolved;
    for (const ContentFile& cf : maps) {
        Result<map::Map> m = map::loadMap(cf.path);
        INFO(cf.relative.generic_string());
        REQUIRE(m);
        const bool playerMap = cf.relative.filename() == "PlayerMap.omp";
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                ++entities;
                if (entity.templateId == 0xFFFFFFFFu) {
                    continue;
                }
                ++withId;
                playerMapWithId += playerMap ? 1 : 0;
                const map::ObjectTemplate* found2 = cold->find(entity.templateId);
                if (found2 == nullptr) {
                    ++unresolved[entity.templateId];
                    continue;
                }
                ++resolved;
                playerMapResolved += playerMap ? 1 : 0;
                if (!found2->modelChunk.empty() && !cold->modelPacksOf(found2->modelChunk).empty()) {
                    ++drawable;
                }
            }
        }
    }
    CHECK(entities == 89'782);
    CHECK(withId == 88'445); // 1 337 entities, almost all logic, carry no template id
    CHECK(resolved == 88'253);
    CHECK(unresolved.size() == 32);
    CHECK(drawable == 88'245);

    const f64 share = 100.0 * static_cast<f64>(resolved) / static_cast<f64>(withId);
    const size_t shippedWithId = withId - playerMapWithId;
    const size_t shippedResolved = resolved - playerMapResolved;
    const f64 shippedShare = 100.0 * static_cast<f64>(shippedResolved) / static_cast<f64>(shippedWithId);
    WARN("template references: " << share << " % of all 37 maps, " << shippedShare << " % of the 36 shipped ones ("
                                 << (withId - resolved) << " and " << (shippedWithId - shippedResolved)
                                 << " entities left over)");
    CHECK(share >= 99.75);
    CHECK(shippedShare >= 99.9);
    // PlayerMap.omp is a developer map: it alone accounts for 129 of the 192
    CHECK(playerMapWithId - playerMapResolved == 129);

    // every id left over names a pack the installation has, with an index
    // below the highest that pack still carries: templates deleted after the
    // maps were saved, not stray numbers
    size_t knownPack = 0;
    for (const auto& [id, count] : unresolved) {
        knownPack += cold->packFiles().count(id >> 22);
    }
    CHECK(knownPack == 32);
    CHECK(unresolved.at(71'303'177) == 83); // pack 17 (Env Halfling), index 9
    CHECK(cold->find(71'303'177) == nullptr);

    const auto warmStart = std::chrono::steady_clock::now();
    Result<map::TemplateIndex> warm = map::TemplateIndex::buildCached(packs, cacheFile);
    const auto warmMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - warmStart).count();
    REQUIRE(warm);
    CHECK(warm->cacheStats().loaded);
    CHECK(warm->cacheStats().reused == 192);
    CHECK(warm->cacheStats().scanned == 0);
    checkSameIndex(*cold, *warm);
    WARN("template index: cold " << coldMs << " ms, warm " << warmMs << " ms, cache "
                                 << std::filesystem::file_size(cacheFile) << " bytes");
    // generous: the meaningful invariant is the warm load; the cold build
    // competes with whatever else is hitting the disk
    CHECK(coldMs < 10000);
    CHECK(warmMs < 50);

    std::filesystem::remove_all(cacheFile.parent_path());
}
