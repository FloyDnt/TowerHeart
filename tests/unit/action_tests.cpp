// The sound actions of the namespace items: an action made of the event
// records of the effect system, each naming one sound record; the target
// priority sets of item 71 and the action slots of item 78 of the system
// pack; the behaviour of a character that names a priority set. The synthetic
// cases build records by hand; the [game] case reads every action of the
// installation and pins what the survey of 11.12 found.

#include "effect_builders.hpp"
#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/effect/effect.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/action_playback.hpp>
#include <th/lab/schema.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <unordered_map>

using namespace th;
using namespace th::test;
using namespace th::test::fx;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::filesystem::path makeOutputDir(std::string_view name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

} // namespace

TEST_CASE("a sound action parses into its events and their sounds", "[action]")
{
    const Bytes record = sendMinionVoice();
    const container::AssetRecord asset = assetRecordOf(record);
    REQUIRE(effect::recordClass::isAction(asset.record.flag));
    CHECK_FALSE(effect::recordClass::isEffect(asset.record.flag));

    const Result<effect::Action> parsed = effect::parseAction(ByteSpan(record), asset);
    REQUIRE(parsed);
    CHECK(parsed->chunk == "[23]0\\0");
    CHECK(parsed->name == "Send Minion Voice");
    CHECK(parsed->globalId == 278);
    CHECK(parsed->flag == 1);
    CHECK(parsed->nextEventId == 3);
    REQUIRE(parsed->maxSimultaneous);
    CHECK(*parsed->maxSimultaneous == 10);
    REQUIRE(parsed->nextDelay);
    CHECK(*parsed->nextDelay == Approx(0.3f));
    REQUIRE(parsed->nextDelaySpread);
    CHECK(*parsed->nextDelaySpread == Approx(0.1f));
    REQUIRE(parsed->events.size() == 2);
    const effect::Event& first = parsed->events[0];
    CHECK(first.id == 1);
    CHECK(first.name == "Send Minion");
    CHECK(first.soundChunk == "[OVERLORD]SFX\\304");
    CHECK(first.soundName == "BodyImpact07");
    CHECK_FALSE(first.targetEmitter);
    REQUIRE(first.field(63) != nullptr);
    CHECK(first.field(63)->asFloat == Approx(0.85f));
    CHECK(parsed->events[1].field(61)->asInt == 45000);
    CHECK(parsed->event(2) == &parsed->events[1]);
    CHECK(parsed->event(7) == nullptr);
}

TEST_CASE("an action without events and a broken one are told apart", "[action]")
{
    const Bytes empty = actionRecord("[23]0\\1", "Silence", 279, {}, 1, false);
    const Result<effect::Action> parsed = effect::parseAction(ByteSpan(empty), assetRecordOf(empty));
    REQUIRE(parsed);
    CHECK(parsed->events.empty());
    CHECK(parsed->nextEventId == 1);
    CHECK_FALSE(parsed->maxSimultaneous);
    CHECK_FALSE(parsed->nextDelay);

    // a record of another class is refused before anything is read
    ListBuilder fields;
    fields.add(20, std::string_view("[23]0\\2"));
    fields.add(21, std::string_view("Not an action"));
    const Bytes other = recordBytes(effect::recordClass::kEffect, fields);
    CHECK_FALSE(effect::parseAction(ByteSpan(other), assetRecordOf(other)));

    // an event list holding a record of the wrong class
    ListBuilder strayFields;
    strayFields.add(1, i32Bytes(1));
    strayFields.add(2, std::string_view("Spark"));
    const Bytes stray =
        actionRecord("[23]0\\3", "Stray", 280, {recordBytes(effect::recordClass::kEmitter, strayFields)}, 2, false);
    const Result<effect::Action> refused = effect::parseAction(ByteSpan(stray), assetRecordOf(stray));
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("(4,0,115,0)") != std::string::npos);

    // a record without the event list
    ListBuilder bare;
    bare.add(20, std::string_view("[23]0\\4"));
    bare.add(21, std::string_view("Bare"));
    bare.add(22, i32Bytes(281));
    const Bytes noEvents = recordBytes(effect::recordClass::kAction, bare);
    const Result<effect::Action> missing = effect::parseAction(ByteSpan(noEvents), assetRecordOf(noEvents));
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message.find("field 40") != std::string::npos);
}

TEST_CASE("the actions, priority sets and slots of a system pack load", "[action]")
{
    const std::filesystem::path dir = makeOutputDir("th_action_system");
    const std::filesystem::path packPath = dir / "Resources" / "System.psp";
    REQUIRE(file::ensureDirectory(packPath.parent_path()));
    REQUIRE(file::writeAll(
        packPath,
        systemPack({sendMinionVoice(),
                    actionRecord("[23]0\\1", "Recall Minion", 279,
                                 {soundEvent(1, "Event1", "[OVERLORD]SFX\\9", "Recall01", 1.0f, -1)}, 2, false)})));
    const Result<container::Pack> pack = container::Pack::open(packPath);
    REQUIRE(pack);

    const effect::ActionLoader loader(*pack);
    REQUIRE(loader.actions().size() == 2);
    CHECK(loader.find("recall minion").size() == 1);
    CHECK(loader.find("[23]0\\0").size() == 1);
    CHECK(loader.find("nothing").empty());
    REQUIRE(loader.byGlobalId(279) != nullptr);
    CHECK(loader.byGlobalId(279)->name == "Recall Minion");
    CHECK(loader.byGlobalId(140) == nullptr); // the effect is not an action
    const Result<effect::Action> recall = loader.load(*loader.byGlobalId(279));
    REQUIRE(recall);
    CHECK(recall->events.size() == 1);
    // the effect loader of the same pack sees the effect alone
    const effect::EffectLoader effects(*pack);
    CHECK(effects.effects().size() == 1);

    const Result<effect::TargetPriorities> priorities = effect::loadTargetPriorities(*pack);
    REQUIRE(priorities);
    CHECK(priorities->range == Approx(10.0f));
    CHECK(priorities->rangeTwo == Approx(10.0f));
    CHECK(priorities->flag == 0);
    CHECK(priorities->nextSetId == 11);
    REQUIRE(priorities->sets.size() == 3);
    const effect::TargetPrioritySet* wisp = priorities->set(6);
    REQUIRE(wisp != nullptr);
    CHECK(wisp->name == "Wisp - Minions (BRG) Only");
    CHECK(wisp->brown == 1);
    CHECK(wisp->red == 1);
    CHECK(wisp->green == 1);
    CHECK_FALSE(wisp->blue);
    CHECK(wisp->others == 0);
    CHECK_FALSE(wisp->overlord);
    const effect::TargetPrioritySet* chase = priorities->set(10);
    REQUIRE(chase != nullptr);
    CHECK_FALSE(chase->brown);
    CHECK(chase->overlord == 100);
    CHECK(priorities->set(5) == nullptr);
    CHECK(priorities->sets[0].field(20)->asInt == 1000);

    const Result<effect::ActionSlots> slots = effect::loadActionSlots(*pack);
    REQUIRE(slots);
    CHECK(slots->version == 5121);
    REQUIRE(slots->parameters.size() == 2);
    CHECK(slots->parameters[1].id == 43);
    CHECK(slots->parameters[1].asInt == 128);
    REQUIRE(slots->entries.size() == 3);
    CHECK(slots->entries[0].slot == 42);
    CHECK(slots->entries[0].targetId == 140);
    CHECK(slots->entries[0].name == "Cursor");
    CHECK(slots->entries[1].slot == 44);
    CHECK(slots->entries[1].targetId == 279);
    CHECK(slots->entries[2].slot == 99);

    // the slots resolve to the records of the pack: an effect, an action, nothing
    const json::Value document = exporter::actionSlotsJson(*slots, &loader, &effects);
    CHECK(document.get("version").asInt() == 5121);
    const json::Value::Array& rows = document.get("slots").asArray();
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].get("kind").asString() == "effect");
    CHECK(rows[0].get("chunk").asString() == "[15]2\\1");
    CHECK(rows[1].get("kind").asString() == "action");
    CHECK(rows[1].get("chunk").asString() == "[23]0\\1");
    CHECK_FALSE(rows[2].get("resolved").asBool());

    const json::Value sets = exporter::targetPrioritiesJson(*priorities);
    CHECK(sets.get("nextSetId").asInt() == 11);
    CHECK(sets.get("sets").asArray()[1].get("name").asString() == "Wisp - Minions (BRG) Only");
    CHECK(sets.get("sets").asArray()[1].get("fields").get("brownPriority").asInt() == 1);

    // a pack without the items says so
    const Bytes plain = packOf({soundRecord("[X]SFX\\0", "beep")}, "Plain");
    const std::filesystem::path plainPath = dir / "Resources" / "Plain.prp";
    REQUIRE(file::writeAll(plainPath, plain));
    const Result<container::Pack> plainPack = container::Pack::open(plainPath);
    REQUIRE(plainPack);
    CHECK_FALSE(effect::loadTargetPriorities(*plainPack));
    CHECK_FALSE(effect::loadActionSlots(*plainPack));
    CHECK(effect::ActionLoader(*plainPack).actions().empty());
    std::filesystem::remove_all(dir);
}

TEST_CASE("a chase behaviour of a character names its target priority set", "[action]")
{
    // two behaviours: an avoidance without the set and a chase pointing at set 6
    ListBuilder avoid;
    avoid.add(20, std::string_view("Avoid Enemy"));
    avoid.add(24, u8Bytes(0));
    avoid.add(30, f32Bytes(30.0f));
    ListBuilder setRef;
    setRef.add(20, i32Bytes(6));
    ListBuilder chase;
    chase.add(20, std::string_view("Chase Enemy"));
    chase.add(24, u8Bytes(0));
    chase.add(30, f32Bytes(25.0f));
    chase.addList(32, setRef);
    ListBuilder behaviours;
    behaviours.addList(20, wrappedRecords({recordBytes({81, 64, 70, 0}, avoid), recordBytes({61, 64, 70, 0}, chase)}));
    behaviours.add(22, i32Bytes(6));
    ListBuilder fields;
    fields.add(20, std::string_view("[11281]0\\0"));
    fields.add(21, std::string_view("Wisp"));
    fields.add(22, i32Bytes(99));
    fields.addList(112, behaviours);
    const Bytes record = recordBytes({3, 64, 70, 0}, fields);

    const std::vector<effect::PriorityLink> links = effect::priorityLinksOf(ByteSpan(record), assetRecordOf(record));
    REQUIRE(links.size() == 1);
    CHECK(links[0].behaviourName == "Chase Enemy");
    CHECK(links[0].behaviourClass == std::array<u8, 4>{61, 64, 70, 0});
    CHECK(links[0].setId == 6);

    // a template without behaviours has no links
    ListBuilder bare;
    bare.add(20, std::string_view("[11281]0\\1"));
    bare.add(21, std::string_view("Rock"));
    const Bytes rock = recordBytes({97, 70, 70, 0}, bare);
    CHECK(effect::priorityLinksOf(ByteSpan(rock), assetRecordOf(rock)).empty());
}

TEST_CASE("the schema and the catalog know the sound actions", "[action][lab]")
{
    const lab::ClassSchema* action = lab::classSchema(effect::recordClass::kAction);
    REQUIRE(action != nullptr);
    CHECK(action->name == "action");
    CHECK(action->childPaths == "40/1/*");
    CHECK(lab::fieldName(effect::recordClass::kAction, "40/10") == "nextEventId");
    CHECK(lab::fieldName(effect::recordClass::kAction, "40/20") == "maxSimultaneous");
    CHECK(lab::fieldName(effect::recordClass::kEvent, "70/20") == "soundChunk");
    CHECK(lab::fieldName(effect::recordClass::kEvent, "62") == "soundFrequencySpread");
    const lab::ClassSchema* set = lab::classSchema(effect::recordClass::kTargetPrioritySet);
    REQUIRE(set != nullptr);
    CHECK(set->name == "targetPrioritySet");
    CHECK(set->outer == "systemTables");
    CHECK(set->outerPath == "71/45/1/*");
    CHECK(lab::fieldName(effect::recordClass::kTargetPrioritySet, "26") == "overlordPriority");
    CHECK(lab::fieldName(effect::recordClass::kSoundLink, "40/20/19") == "targetId");
    CHECK(project::classifyNamespaceRecord(effect::recordClass::kAction) == AssetKind::Action);
    CHECK(std::string_view(assetKindName(AssetKind::Action)) == "action");
}

TEST_CASE("the action json names the sounds and the exporter writes it", "[action][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_action_export");
    const std::filesystem::path packPath = dir / "Resources" / "System.psp";
    REQUIRE(file::ensureDirectory(packPath.parent_path()));
    REQUIRE(file::writeAll(packPath, systemPack({sendMinionVoice()})));
    const Result<container::Pack> pack = container::Pack::open(packPath);
    REQUIRE(pack);

    const effect::ActionLoader loader(*pack);
    REQUIRE(loader.actions().size() == 1);
    const Result<effect::Action> action = loader.load(loader.actions()[0]);
    REQUIRE(action);
    exporter::ActionResolver resolver;
    resolver.pack = &*pack;
    resolver.gameRoot = dir;
    const json::Value document = exporter::actionJson(*action, resolver);
    CHECK(document.get("name").asString() == "Send Minion Voice");
    CHECK(document.get("globalId").asInt() == 278);
    CHECK(document.get("maxSimultaneous").asInt() == 10);
    CHECK(document.get("nextDelay").asNumber() == Approx(0.3));
    const json::Value::Array& events = document.get("events").asArray();
    REQUIRE(events.size() == 2);
    // the first sound lies in the main list of the pack, the second nowhere
    CHECK(events[0].get("sound").get("chunk").asString() == "[OVERLORD]SFX\\304");
    CHECK(events[0].get("sound").get("resolved").asBool());
    CHECK(events[0].get("sound").get("file").asString() == "Resources/System.psp");
    CHECK_FALSE(events[1].get("sound").get("resolved").asBool());
    CHECK(events[0].get("fields").get("soundVolume").asNumber() == Approx(0.85));
    CHECK(events[1].get("fields").get("soundFrequency").asInt() == 45000);
    CHECK(events[0].get("fields").get("soundMaxDistance").asNumber() == Approx(80.0));

    exporter::ActionExporter actionExporter;
    CHECK(actionExporter.name() == "action");
    CHECK(actionExporter.accepts(AssetKind::Action));
    CHECK_FALSE(actionExporter.accepts(AssetKind::Effect));

    exporter::ExportContext context;
    context.gameRoot = dir;
    AssetRef asset;
    asset.kind = AssetKind::Action;
    asset.file = "Resources/System.psp";
    asset.chunk = "[23]0\\0";
    asset.name = "Send Minion Voice";
    exporter::ExportTarget target;
    target.directory = dir / "out";
    target.baseName = "[23]0_0";
    exporter::ExportOptions options;
    options.outputDir = dir / "out";
    const CancelToken idle;
    const Result<exporter::ExportOutput> output =
        actionExporter.run(asset, target, options, context, [](const JobProgress&) {}, idle);
    REQUIRE(output);
    REQUIRE(output->written.size() == 1);
    CHECK(output->written[0].filename() == "[23]0_0.json");
    const Result<Bytes> written = file::readAll(output->written[0]);
    REQUIRE(written);
    const Result<json::Value> doc =
        json::parse(std::string_view(reinterpret_cast<const char*>(written->data()), written->size()));
    REQUIRE(doc);
    CHECK(doc->get("events").asArray().size() == 2);

    // a chunk the pack does not hold is refused
    asset.chunk = "[23]0\\7";
    const Result<exporter::ExportOutput> missing =
        actionExporter.run(asset, target, options, context, [](const JobProgress&) {}, idle);
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message.find("no sound action") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("every sound action of the installation parses and the survey numbers hold", "[action][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const ContentRoot content(root);
    REQUIRE(content.valid());

    size_t actions = 0;
    size_t files = 0;
    size_t events = 0;
    size_t withoutEvents = 0;
    size_t eventsWithSound = 0;
    size_t soundsInOwnPack = 0;
    size_t withLimits = 0;
    size_t nextAboveMax = 0;
    std::map<std::string, size_t> namespaceNumbers;
    std::unordered_map<u32, std::vector<std::string>> actionNames; // global id -> names over the packs
    std::set<u32> effectIds;
    struct Link
    {
        u32 globalId;
        std::string name;
    };
    std::vector<Link> soundLinks;
    std::vector<effect::PriorityLink> priorityLinks;
    std::vector<std::string> priorityHosts;

    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);
        const effect::ActionLoader loader(*pack);
        if (!loader.actions().empty()) {
            ++files;
        }
        for (const container::AssetRecord& record : loader.actions()) {
            INFO(record.chunk);
            Result<effect::Action> parsed = loader.load(record);
            REQUIRE(parsed);
            ++actions;
            CHECK(parsed->flag == 1);
            actionNames[parsed->globalId].push_back(parsed->name);
            namespaceNumbers[record.chunk.substr(0, record.chunk.find(']') + 1)] += 1;
            withLimits += parsed->maxSimultaneous ? 1 : 0;
            if (parsed->events.empty()) {
                ++withoutEvents;
                continue;
            }
            i32 maxId = -1;
            for (const effect::Event& event : parsed->events) {
                ++events;
                maxId = std::max(maxId, event.id);
                if (!event.soundChunk.empty() && !event.soundName.empty()) {
                    ++eventsWithSound;
                    soundsInOwnPack += pack->findRecord(event.soundChunk) != nullptr ? 1 : 0;
                }
                CHECK_FALSE(event.targetEmitter);
            }
            nextAboveMax += parsed->nextEventId > maxId ? 1 : 0;
        }
        const effect::EffectLoader effects(*pack);
        for (const container::AssetRecord& record : effects.effects()) {
            if (const container::Entry* id = record.record.list.find(effect::effectField::kGlobalId);
                id != nullptr && id->size() == 4) {
                effectIds.insert(container::readU32(pack->bytes(), *id));
            }
        }
        // the templates of the pack: their sound links and chase behaviours
        for (const container::Entry& item : pack->topList().entries) {
            if (item.id == 19 || item.id == 20 || item.id == 22 || item.id == 26 || item.id == 28) {
                continue;
            }
            for (const container::AssetRecord& record : pack->recordsOf(item.id)) {
                if (record.record.flag[2] != 70) {
                    continue;
                }
                for (const effect::EffectLink& link : effect::effectLinksOf(pack->bytes(), record)) {
                    if (link.sound) {
                        soundLinks.push_back({link.globalId, link.name});
                    }
                }
                for (effect::PriorityLink& link : effect::priorityLinksOf(pack->bytes(), record)) {
                    priorityHosts.push_back(record.name);
                    priorityLinks.push_back(std::move(link));
                }
            }
        }
    }

    CHECK(actions == 1984);
    CHECK(files == 101);
    CHECK(events == 8561);
    CHECK(withoutEvents == 1);
    CHECK(eventsWithSound == 8561);
    CHECK(withLimits == 572);
    // the next id is a counter of the editor: above the largest event id on most actions, not on all
    CHECK(nextAboveMax == 1875);
    // the system pack keeps its actions in namespace 23
    CHECK(namespaceNumbers["[23]"] == 311);
    // a global id is one record, kept in one pack or copied into several, four copies renamed
    size_t copiedIds = 0;
    size_t renamedCopies = 0;
    for (const auto& [id, names] : actionNames) {
        if (names.size() > 1) {
            ++copiedIds;
            for (const std::string& name : names) {
                renamedCopies += name != names.front() ? 1 : 0;
            }
        }
    }
    CHECK(actionNames.size() == 1783);
    CHECK(copiedIds == 148);
    CHECK(renamedCopies == 4);
    // half the sounds lie in the pack of the action, the rest in other packs of the installation
    CHECK(soundsInOwnPack == 4110);

    // the sound links of the templates name actions by global id: nearly all
    // find a record, most of them under the name the link cached
    size_t resolved = 0;
    size_t sameName = 0;
    for (const Link& link : soundLinks) {
        const auto found = actionNames.find(link.globalId);
        if (found == actionNames.end()) {
            CHECK(effectIds.count(link.globalId) == 0); // never an effect
            continue;
        }
        ++resolved;
        for (const std::string& name : found->second) {
            if (name == link.name) {
                ++sameName;
                break;
            }
        }
    }
    CHECK(soundLinks.size() == 3074);
    CHECK(resolved == 3066);
    CHECK(sameName == 2892);

    // the chase and guard behaviours name the sets of item 71: the Wisp, the
    // Zombie and the Fallen Knight point at the sets named after them
    CHECK(priorityLinks.size() == 46);
    std::map<std::array<u8, 4>, size_t> byClass;
    std::map<i32, size_t> bySet;
    std::map<std::string, std::set<i32>> byHost;
    for (size_t i = 0; i < priorityLinks.size(); ++i) {
        byClass[priorityLinks[i].behaviourClass] += 1;
        bySet[priorityLinks[i].setId] += 1;
        byHost[priorityHosts[i]].insert(priorityLinks[i].setId);
    }
    CHECK(byClass == std::map<std::array<u8, 4>, size_t>{{{61, 64, 70, 0}, 39}, {{1, 73, 70, 0}, 7}});
    CHECK(bySet == std::map<i32, size_t>{{4, 24}, {5, 5}, {6, 2}, {7, 10}, {9, 2}, {10, 3}});
    CHECK(byHost["Wisp"] == std::set<i32>{6});
    CHECK(byHost["Zombie"] == std::set<i32>{5});
    CHECK(byHost["Fallen Knight"] == std::set<i32>{7});
    CHECK(byHost["Khan"] == std::set<i32>{9});
    CHECK(byHost["Dwarf War Machine"] == std::set<i32>{10});
    CHECK(byHost.count("Rolling Beast") == 0);

    Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    const Result<effect::TargetPriorities> priorities = effect::loadTargetPriorities(*system);
    REQUIRE(priorities);
    CHECK(priorities->range == Approx(10.0f));
    CHECK(priorities->rangeTwo == Approx(10.0f));
    CHECK(priorities->nextSetId == 11);
    REQUIRE(priorities->sets.size() == 7);
    std::vector<i32> ids;
    for (const effect::TargetPrioritySet& set : priorities->sets) {
        ids.push_back(set.id);
    }
    CHECK(ids == std::vector<i32>{4, 5, 6, 7, 8, 9, 10});
    const effect::TargetPrioritySet* defaults = priorities->set(4);
    REQUIRE(defaults != nullptr);
    CHECK(defaults->name == "Default Target");
    CHECK(defaults->brown == 1000);
    CHECK(defaults->red == 900);
    CHECK(defaults->green == 800);
    CHECK(defaults->blue == 600);
    CHECK(defaults->others == 0);
    CHECK(defaults->overlord == 700);
    const effect::TargetPrioritySet* wisp = priorities->set(6);
    REQUIRE(wisp != nullptr);
    CHECK(wisp->name == "Wisp - Minions (BRG) Only");
    CHECK(wisp->brown == 1);
    CHECK(wisp->red == 1);
    CHECK(wisp->green == 1);
    CHECK_FALSE(wisp->blue);
    CHECK_FALSE(wisp->overlord);
    const effect::TargetPrioritySet* beast = priorities->set(8);
    REQUIRE(beast != nullptr);
    CHECK(beast->name == "Cut Scene Rolling Beast - NPCs Only");
    CHECK(beast->others == 1);
    CHECK_FALSE(beast->brown);
    CHECK_FALSE(beast->overlord);
    const effect::TargetPrioritySet* chase = priorities->set(10);
    REQUIRE(chase != nullptr);
    CHECK(chase->name.find("Overlord Only [Chase]") != std::string::npos);
    CHECK(chase->overlord == 100);
    CHECK_FALSE(chase->brown);
    for (const effect::TargetPrioritySet& set : priorities->sets) {
        CHECK(set.field(24) == nullptr);
    }

    const Result<effect::ActionSlots> slots = effect::loadActionSlots(*system);
    REQUIRE(slots);
    CHECK(slots->version == 5121);
    CHECK(slots->entries.size() == 57);
    CHECK(slots->parameters.size() == 13);
    CHECK(slots->entries.front().slot == 41);
    CHECK(slots->entries.back().slot == 115);
    const effect::ActionLoader systemActions(*system);
    const effect::EffectLoader systemEffects(*system);
    const json::Value document = exporter::actionSlotsJson(*slots, &systemActions, &systemEffects);
    size_t slotActions = 0;
    size_t slotEffects = 0;
    size_t slotNamesAgree = 0;
    for (const json::Value& row : document.get("slots").asArray()) {
        REQUIRE(row.get("resolved").asBool());
        const std::string kind = row.get("kind").asString();
        slotActions += kind == "action" ? 1 : 0;
        slotEffects += kind == "effect" ? 1 : 0;
        const auto names = actionNames.find(static_cast<u32>(row.get("globalId").asInt()));
        if (names != actionNames.end() && names->second.front() == row.get("name").asString()) {
            ++slotNamesAgree;
        }
    }
    CHECK(slotActions == 54);
    CHECK(slotEffects == 3);
    // two slots keep a name the action has since lost
    CHECK(slotNamesAgree == 52);
    const effect::ActionSlot& recall = slots->entries[3];
    CHECK(recall.slot == 44);
    CHECK(recall.targetId == 279);
    CHECK(recall.name == "Recall Minion");
}

namespace {

/// The draws of a test: the numbers handed in, one per call, then zeros; the
/// count of calls is kept so a plan can be seen to draw only where it must.
struct FixedDraws
{
    std::vector<f64> values;
    size_t taken = 0;

    exporter::UnitRandom generator()
    {
        return [this]() {
            const f64 value = taken < values.size() ? values[taken] : 0.0;
            ++taken;
            return value;
        };
    }
};

effect::Action threeSteps()
{
    // three footsteps, MaxSimultaneous 10, NextDelay 0.3 +- 0.1
    const Bytes record = actionRecord("[3735]0\\2", "Beetle Walk", 121634819,
                                      {soundEvent(1, "Event1", "[FIRE_BEETLE]SFX\\14", "beetwalk01", 0.9f, 35000),
                                       soundEvent(2, "Event2", "[FIRE_BEETLE]SFX\\15", "beetwalk02", 0.85f, -1),
                                       soundEvent(3, "Event3", "[FIRE_BEETLE]SFX\\16", "beetwalk03", 0.8f, 35000)},
                                      4, true);
    Result<effect::Action> parsed = effect::parseAction(ByteSpan(record), assetRecordOf(record));
    REQUIRE(parsed);
    return std::move(*parsed);
}

} // namespace

TEST_CASE("the player rows of an action carry the sound and the event numbers", "[action]")
{
    const effect::Action action = threeSteps();
    const std::vector<exporter::ActionEventRow> rows = exporter::actionRows(action, {});
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].index == 0);
    CHECK(rows[0].id == 1);
    CHECK(rows[0].name == "Event1");
    CHECK(rows[0].soundChunk == "[FIRE_BEETLE]SFX\\14");
    CHECK(rows[0].soundName == "beetwalk01");
    REQUIRE(rows[0].volume);
    CHECK(*rows[0].volume == Approx(0.9f));
    CHECK_FALSE(rows[0].volumeSpread);
    REQUIRE(rows[0].frequency);
    CHECK(*rows[0].frequency == 35000);
    // -1 is the editor's "no frequency"
    CHECK_FALSE(rows[1].frequency);
    REQUIRE(rows[2].minDistance);
    REQUIRE(rows[2].maxDistance);
    CHECK(*rows[2].minDistance == Approx(3.0f));
    CHECK(*rows[2].maxDistance == Approx(80.0f));
    // nothing to look the sounds up in: no row can be played
    CHECK(exporter::playableRows(rows) == std::vector<bool>{false, false, false});
    FixedDraws draws{{0.5}};
    CHECK_FALSE(exporter::pickVariant(exporter::playableRows(rows), draws.generator()));
}

TEST_CASE("a variant is drawn evenly among the playable events", "[action]")
{
    const std::vector<bool> all{true, true, true};
    FixedDraws draws{{0.0, 0.34, 0.5, 0.67, 0.99, 1.0, -3.0}};
    const exporter::UnitRandom random = draws.generator();
    std::vector<size_t> picked;
    for (size_t i = 0; i < draws.values.size(); ++i) {
        const std::optional<exporter::ActionStep> step = exporter::pickVariant(all, random);
        REQUIRE(step);
        CHECK(step->pause == 0.0f);
        picked.push_back(step->event);
    }
    // thirds of [0, 1); a draw out of range is held to its ends
    CHECK(picked == std::vector<size_t>{0, 1, 1, 2, 2, 2, 0});
    CHECK(draws.taken == 7);

    // the middle sound is not in the installation: halves over the other two
    FixedDraws halves{{0.4, 0.6, 0.9}};
    const exporter::UnitRandom half = halves.generator();
    CHECK(exporter::pickVariant({true, false, true}, half)->event == 0);
    CHECK(exporter::pickVariant({true, false, true}, half)->event == 2);
    // a mask shorter than the action leaves the rest out; an empty one plays nothing
    CHECK(exporter::pickVariant({false, true}, half)->event == 1);
    CHECK_FALSE(exporter::pickVariant({}, half));
    CHECK_FALSE(exporter::pickVariant({false, false, false}, half));
}

TEST_CASE("play all walks the events in order with the pause of the record", "[action]")
{
    effect::Action action = threeSteps();
    REQUIRE(action.nextDelay);
    REQUIRE(action.nextDelaySpread);

    // NextDelay 0.3 +- 0.1: a draw of 0 is the low end, 0.75 halfway up
    FixedDraws draws{{0.0, 0.75}};
    std::vector<exporter::ActionStep> steps = exporter::playAllSteps(action, {true, true, true}, draws.generator());
    REQUIRE(steps.size() == 3);
    CHECK(steps[0].event == 0);
    CHECK(steps[0].pause == 0.0f); // the first sound starts at once
    CHECK(steps[1].event == 1);
    CHECK(steps[1].pause == Approx(0.2f));
    CHECK(steps[2].event == 2);
    CHECK(steps[2].pause == Approx(0.35f));
    CHECK(draws.taken == 2); // one draw per pause, none for the first sound

    // an event without its sound is left out, the pause goes to the next one
    FixedDraws skip{{0.5}};
    steps = exporter::playAllSteps(action, {true, false, true}, skip.generator());
    REQUIRE(steps.size() == 2);
    CHECK(steps[0].event == 0);
    CHECK(steps[1].event == 2);
    CHECK(steps[1].pause == Approx(0.3f));
    CHECK(skip.taken == 1);
    CHECK(exporter::playAllSteps(action, {false, false, false}, skip.generator()).empty());

    // a spread wider than the delay never makes the pause negative
    action.nextDelay = 0.05f;
    action.nextDelaySpread = 0.2f;
    FixedDraws low{{0.0, 1.0}};
    const exporter::UnitRandom lowRandom = low.generator();
    CHECK(exporter::actionPause(action, lowRandom) == 0.0f);
    CHECK(exporter::actionPause(action, lowRandom) == Approx(0.25f));

    // a record without NextDelay waits for nothing and draws nothing
    action.nextDelay.reset();
    FixedDraws none{{0.9}};
    steps = exporter::playAllSteps(action, {true, true, true}, none.generator());
    REQUIRE(steps.size() == 3);
    CHECK(steps[1].pause == 0.0f);
    CHECK(steps[2].pause == 0.0f);
    CHECK(none.taken == 0);
    // nor does one with a delay and no spread
    action.nextDelay = 0.4f;
    action.nextDelaySpread.reset();
    CHECK(exporter::actionPause(action, none.generator()) == Approx(0.4f));
    CHECK(none.taken == 0);
}

TEST_CASE("the sounds of Send Minion Voice lie in the English voice pack", "[action][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const project::ChunkIndex chunks = project::ChunkIndex::build(*catalog);

    struct Listed
    {
        effect::Action action;
        std::vector<exporter::ActionEventRow> rows;
    };
    const auto listed = [&](const std::filesystem::path& packPath, std::string_view name) {
        Listed out;
        const Result<container::Pack> pack = container::Pack::open(packPath);
        REQUIRE(pack);
        const effect::ActionLoader loader(*pack);
        const std::vector<const container::AssetRecord*> found = loader.find(name);
        REQUIRE(found.size() == 1);
        Result<effect::Action> action = loader.load(*found.front());
        REQUIRE(action);
        exporter::ActionResolver resolver;
        resolver.pack = &*pack;
        resolver.chunks = &chunks;
        resolver.gameRoot = root;
        out.rows = exporter::actionRows(*action, resolver);
        out.action = std::move(*action);
        return out;
    };

    // none of the 42 lines is in the system pack: the chunk index finds them
    // all, 34 spoken lines in the English voice pack and eight charge cries
    // ([MINION]SFX\46..53) in System Content2.prp
    const Listed voice = listed(root / "Resources" / "System.psp", "Send Minion Voice");
    REQUIRE(voice.rows.size() == 42);
    std::map<std::string, size_t> byPack;
    for (const exporter::ActionEventRow& row : voice.rows) {
        INFO(row.soundChunk);
        REQUIRE(row.sound.resolved);
        const std::string pack = file::toUtf8(row.sound.path.filename());
        byPack[pack] += 1;
        CHECK(row.soundChunk.starts_with(pack == "MinionVoiceData_ENGLISH.pvp" ? "[MINIONVOICE_BASIC_ENG]SFX\\"
                                                                               : "[MINION]SFX\\"));
        // the key the player opens the sound by names an entry of the catalog
        const AssetRef key = AssetRef::makeRef(AssetKind::Sound, row.sound.path, row.soundChunk, row.soundName, root);
        CHECK(catalog->find(key) != nullptr);
    }
    CHECK(byPack == std::map<std::string, size_t>{{"MinionVoiceData_ENGLISH.pvp", 34}, {"System Content2.prp", 8}});
    CHECK(voice.rows[30].soundName == "ChargeCry01");
    CHECK(exporter::playableRows(voice.rows) == std::vector<bool>(42, true));

    // three footsteps in the pack of the action itself, with the pause of the record
    const Listed walk = listed(root / "Resources" / "Character Beetle.prp", "Beetle Walk");
    REQUIRE(walk.rows.size() == 3);
    CHECK(walk.rows[0].soundChunk == "[FIRE_BEETLE]SFX\\14");
    CHECK(walk.rows[0].soundName == "beetwalk01");
    // the numbers the table shows: volume 0.9 +- 0.07, 35 000 Hz +- 2 000, 1.5 .. 40
    const exporter::ActionEventRow& step = walk.rows[0];
    REQUIRE(step.volume);
    REQUIRE(step.volumeSpread);
    REQUIRE(step.frequency);
    REQUIRE(step.frequencySpread);
    REQUIRE(step.minDistance);
    REQUIRE(step.maxDistance);
    CHECK(*step.volume == Approx(0.9f));
    CHECK(*step.volumeSpread == Approx(0.07f));
    CHECK(*step.frequency == 35000);
    CHECK(*step.frequencySpread == 2000);
    CHECK(*step.minDistance == Approx(1.5f));
    CHECK(*step.maxDistance == Approx(40.0f));
    for (const exporter::ActionEventRow& row : walk.rows) {
        CHECK(row.sound.resolved);
        CHECK(row.sound.path.filename() == "Character Beetle.prp");
    }
    REQUIRE(walk.action.nextDelay);
    REQUIRE(walk.action.nextDelaySpread);
    REQUIRE(walk.action.maxSimultaneous);
    CHECK(*walk.action.nextDelay == Approx(0.1f));
    CHECK(*walk.action.nextDelaySpread == Approx(0.05f));
    CHECK(*walk.action.maxSimultaneous == 8);
    FixedDraws draws{{0.5, 0.5}};
    const std::vector<exporter::ActionStep> steps =
        exporter::playAllSteps(walk.action, exporter::playableRows(walk.rows), draws.generator());
    REQUIRE(steps.size() == 3);
    CHECK(steps[1].pause == Approx(0.1f));
    CHECK(steps[2].pause == Approx(0.1f));
}
