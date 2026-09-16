// The effect records of the namespace items: an effect made of particle
// types, every type made of events, the particle map the sprites are cut
// from, and the links a template keeps to an effect. The synthetic cases
// build records by hand; the [game] case reads every effect of the
// installation and pins what the survey of 11.6 found.

#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/effect/effect.hpp>
#include <th/image/loader.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

Bytes vec3Bytes(f32 x, f32 y, f32 z)
{
    ByteWriter w;
    w.f32v(x);
    w.f32v(y);
    w.f32v(z);
    return w.take();
}

/// The wrapped list of the effect system: {10 next id, 1 -> records}, or the
/// empty form 01 01 00 00 when there are no records and no counter.
Bytes wrappedWithCounter(i32 nextId, const std::vector<Bytes>& records)
{
    ListBuilder outer;
    outer.add(10, i32Bytes(nextId));
    if (records.empty()) {
        outer.add(1, u8Bytes(0));
    } else {
        ListBuilder inner;
        for (size_t i = 0; i < records.size(); ++i) {
            inner.add(static_cast<u32>(i), ByteSpan(records[i]));
        }
        outer.addList(1, inner);
    }
    return outer.build();
}

Bytes eventRecord(i32 id, std::string_view name, i32 target, f32 start, std::string_view sound)
{
    ListBuilder fields;
    fields.add(1, i32Bytes(id));
    fields.add(2, name);
    fields.add(23, f32Bytes(start));
    fields.add(50, i32Bytes(target));
    fields.add(54, i32Bytes(3));
    if (sound.empty()) {
        fields.add(70, u8Bytes(0));
    } else {
        ListBuilder link;
        link.add(21, sound);
        fields.addList(70, link);
    }
    return recordBytes(effect::recordClass::kEvent, fields);
}

Bytes emitterRecord(i32 id, std::string_view name, i32 imageMin, i32 imageMax, i32 colourMin, i32 colourMax,
                    const std::vector<Bytes>& events, i32 nextEventId)
{
    ListBuilder fields;
    fields.add(1, i32Bytes(id));
    fields.add(2, name);
    fields.add(21, vec3Bytes(0.0f, 2.0f, 0.0f));
    fields.add(23, f32Bytes(-1.0f));
    fields.add(29, f32Bytes(0.5f));
    fields.add(30, f32Bytes(1.5f));
    fields.add(32, i32Bytes(5));
    if (events.empty() && nextEventId == 0) {
        fields.add(50, Bytes{1, 1, 0, 0});
    } else {
        fields.add(50, ByteSpan(wrappedWithCounter(nextEventId, events)));
    }
    fields.add(52, i32Bytes(imageMin));
    fields.add(55, i32Bytes(14));
    fields.add(58, i32Bytes(colourMin));
    fields.add(59, i32Bytes(imageMax));
    fields.add(69, i32Bytes(colourMax));
    fields.add(70, f32Bytes(100.0f));
    return recordBytes(effect::recordClass::kEmitter, fields);
}

Bytes effectRecord(std::string_view chunk, std::string_view name, u32 globalId, const std::vector<Bytes>& emitters,
                   i32 nextEmitterId)
{
    ListBuilder payload;
    payload.add(30, ByteSpan(wrappedWithCounter(nextEmitterId, emitters)));
    ListBuilder fields;
    fields.add(20, chunk);
    fields.add(21, name);
    fields.add(22, i32Bytes(static_cast<i32>(globalId)));
    fields.add(23, u8Bytes(1));
    fields.add(19, i32Bytes(-1));
    fields.addList(1, payload);
    return recordBytes(effect::recordClass::kEffect, fields);
}

/// An AssetRecord over bytes that hold one record, the way the pack hands
/// them out.
container::AssetRecord assetRecordOf(const Bytes& bytes)
{
    const std::optional<container::Record> record = container::parseRecord(ByteSpan(bytes), Span{0, bytes.size()});
    REQUIRE(record);
    container::AssetRecord out;
    out.record = *record;
    out.span = Span{0, bytes.size()};
    if (const container::Entry* chunk = record->list.find(20)) {
        out.chunk = container::readLengthString(ByteSpan(bytes), *chunk);
    }
    if (const container::Entry* name = record->list.find(21)) {
        out.name = container::readLengthString(ByteSpan(bytes), *name);
    }
    return out;
}

Bytes particleMapBytes(std::string_view magic, const std::vector<std::array<f32, 4>>& cells)
{
    ByteWriter w;
    w.bytes(magic.data(), magic.size());
    w.u8v(0);
    for (const std::array<f32, 4>& cell : cells) {
        for (const f32 value : cell) {
            w.f32v(value);
        }
    }
    return w.take();
}

} // namespace

TEST_CASE("an effect record parses into its particle types and their events", "[effect]")
{
    // two types: the starter spawns two sparks a tenth of a second in and
    // plays a sound at once; the sparks type has no events at all
    const Bytes sparks = emitterRecord(2, "Sparks", 35, 35, 0xFFFFFF, 0x2545C2, {}, 0);
    const Bytes starter =
        emitterRecord(1, "Starter", -1, -1, 0xFFFFFF, 0xFFFFFF,
                      {eventRecord(1, "Spawn Sparks", 2, 0.1f, ""), eventRecord(2, "Bang", -1, 0.0f, "SoulAbsorb")}, 3);
    const Bytes record = effectRecord("[15]3\\8", "Burn_Tree_1", 154, {starter, sparks}, 3);
    const container::AssetRecord asset = assetRecordOf(record);
    REQUIRE(effect::recordClass::isEffect(asset.record.flag));

    const Result<effect::Effect> parsed = effect::parseEffect(ByteSpan(record), asset);
    REQUIRE(parsed);
    CHECK(parsed->chunk == "[15]3\\8");
    CHECK(parsed->name == "Burn_Tree_1");
    CHECK(parsed->globalId == 154);
    CHECK(parsed->flag == 1);
    CHECK(parsed->nextEmitterId == 3);
    REQUIRE(parsed->emitters.size() == 2);
    CHECK(parsed->eventCount() == 2);

    const effect::Emitter& first = parsed->emitters[0];
    CHECK(first.id == 1);
    CHECK(first.name == "Starter");
    CHECK(first.imageMin() == -1);
    CHECK(first.nextEventId == 3);
    REQUIRE(first.events.size() == 2);
    CHECK(first.events[0].id == 1);
    CHECK(first.events[0].name == "Spawn Sparks");
    REQUIRE(first.events[0].targetEmitter);
    CHECK(*first.events[0].targetEmitter == 2);
    CHECK(parsed->emitter(*first.events[0].targetEmitter)->name == "Sparks");
    CHECK(first.events[0].soundName.empty());
    CHECK_FALSE(first.events[1].targetEmitter);
    CHECK(first.events[1].soundName == "SoulAbsorb");
    REQUIRE(first.events[0].field(23) != nullptr);
    CHECK(first.events[0].field(23)->kind == effect::Field::Kind::Number);
    CHECK(first.events[0].field(23)->asFloat == Approx(0.1f));

    const effect::Emitter& second = parsed->emitters[1];
    CHECK(second.id == 2);
    CHECK(second.imageMin() == 35);
    CHECK(second.imageMax() == 35);
    CHECK(second.events.empty());
    CHECK(second.nextEventId == 0);
    REQUIRE(second.colorMax());
    // red sits in the low byte
    CHECK(second.colorMax()->r == 0xC2);
    CHECK(second.colorMax()->g == 0x45);
    CHECK(second.colorMax()->b == 0x25);
    REQUIRE(second.field(21) != nullptr);
    CHECK(second.field(21)->kind == effect::Field::Kind::Vec3);
    CHECK(second.field(21)->vec3.y == Approx(2.0f));
    CHECK(second.field(50)->kind == effect::Field::Kind::List); // the empty wrapped form
    CHECK(second.field(2)->kind == effect::Field::Kind::Text);
    CHECK(parsed->emitter(7) == nullptr);
}

TEST_CASE("an effect without particle types and a broken one are told apart", "[effect]")
{
    const Bytes empty = effectRecord("[15]3\\9", "Nothing", 155, {}, 1);
    const Result<effect::Effect> parsed = effect::parseEffect(ByteSpan(empty), assetRecordOf(empty));
    REQUIRE(parsed);
    CHECK(parsed->emitters.empty());
    CHECK(parsed->nextEmitterId == 1);

    // a record of another class is refused before anything is read
    ListBuilder fields;
    fields.add(20, std::string_view("[15]3\\10"));
    fields.add(21, std::string_view("Not an effect"));
    const Bytes other = recordBytes({4, 0, 115, 0}, fields);
    CHECK_FALSE(effect::parseEffect(ByteSpan(other), assetRecordOf(other)));

    // a payload whose list of types holds a record of the wrong class
    const Bytes stray = effectRecord("[15]3\\11", "Stray", 156, {eventRecord(1, "Event1", -1, 0.0f, "")}, 2);
    const Result<effect::Effect> refused = effect::parseEffect(ByteSpan(stray), assetRecordOf(stray));
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("(8,0,115,0)") != std::string::npos);
}

TEST_CASE("a particle map is a magic and sixteen bytes per cell", "[effect]")
{
    const Bytes table =
        particleMapBytes("CPT_", {{0.001f, 0.9995f, 0.0615f, 0.969f}, {0.0635f, 0.9995f, 0.124f, 0.969f}});
    const Result<effect::ParticleMap> map = effect::parseParticleMap(ByteSpan(table));
    REQUIRE(map);
    CHECK(map->magic == "CPT_");
    REQUIRE(map->cells.size() == 2);
    CHECK(map->cells[1].left == Approx(0.0635f));
    CHECK(map->cells[1].bottom == Approx(0.9995f));
    CHECK(map->cells[1].right == Approx(0.124f));
    CHECK(map->cells[1].top == Approx(0.969f));

    Bytes odd = table;
    odd.pop_back();
    CHECK_FALSE(effect::parseParticleMap(ByteSpan(odd)));
    CHECK_FALSE(effect::parseParticleMap(ByteSpan(Bytes{1, 2, 3})));
}

TEST_CASE("the links of a template name an effect by global id and name", "[effect]")
{
    // one effect link with a bone and an offset and one sound link, the way a
    // character keeps them in field 117
    ListBuilder ref;
    ref.add(19, i32Bytes(154));
    ref.add(20, std::string_view("Burn_Tree_1"));
    ListBuilder target;
    target.addList(20, ref);
    target.add(21, vec3Bytes(0.1f, 0.0f, 0.0f));
    target.add(22, i32Bytes(1));
    ListBuilder link;
    link.add(21, f32Bytes(-1.0f));
    link.add(22, std::string_view("L_Elbow"));
    link.add(25, i32Bytes(2));
    link.addList(40, target);
    link.add(41, i32Bytes(0));

    ListBuilder soundRef;
    soundRef.add(19, i32Bytes(77));
    soundRef.add(20, std::string_view("flesh"));
    ListBuilder soundTarget;
    soundTarget.addList(20, soundRef);
    ListBuilder sound;
    sound.add(22, std::string_view("flesh"));
    sound.add(25, i32Bytes(2));
    sound.addList(40, soundTarget);

    ListBuilder fields;
    fields.add(20, std::string_view("[3729]0\\0"));
    fields.add(21, std::string_view("Fire Beetle"));
    fields.add(22, i32Bytes(99));
    fields.add(33, f32Bytes(200.0f)); // a plain number: not a link list
    fields.addList(117, wrappedRecords({recordBytes(effect::recordClass::kEffectLink, link),
                                        recordBytes(effect::recordClass::kSoundLink, sound)}));
    const Bytes record = recordBytes({3, 64, 70, 0}, fields);

    const std::vector<effect::EffectLink> links = effect::effectLinksOf(ByteSpan(record), assetRecordOf(record));
    REQUIRE(links.size() == 2);
    CHECK(links[0].hostField == 117);
    CHECK_FALSE(links[0].sound);
    CHECK(links[0].globalId == 154);
    CHECK(links[0].name == "Burn_Tree_1");
    CHECK(links[0].bone == "L_Elbow");
    CHECK(links[0].offset.x == Approx(0.1f));
    CHECK(links[1].sound);
    CHECK(links[1].globalId == 77);
    CHECK(links[1].name == "flesh");
    CHECK(links[1].bone == "flesh");
}

TEST_CASE("every effect of the installation parses and the survey numbers hold", "[effect][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const ContentRoot content(root);
    REQUIRE(content.valid());

    size_t effects = 0;
    size_t files = 0;
    size_t emitters = 0;
    size_t events = 0;
    size_t empty = 0;
    size_t uniqueIds = 0;
    size_t nextAboveMax = 0;
    size_t nextIsMaxPlusOne = 0;
    size_t targets = 0;
    size_t targetsResolved = 0;
    size_t imagesInRange = 0;
    std::map<i32, size_t> imagesOutside;
    size_t coloursWithoutTopByte = 0;
    size_t colours = 0;
    size_t nameAgain = 0;
    size_t nameAgainEqual = 0;
    size_t soundLinks = 0;
    size_t effectLinks = 0;
    size_t soundLinksOfTemplates = 0;
    std::set<u32> linkedIds;
    std::set<u32> effectIds;
    std::map<std::string, size_t> namespaceNumbers;

    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);
        const effect::EffectLoader loader(*pack);
        if (!loader.effects().empty()) {
            ++files;
        }
        for (const container::AssetRecord& record : loader.effects()) {
            INFO(record.chunk);
            Result<effect::Effect> parsed = loader.load(record);
            REQUIRE(parsed);
            ++effects;
            effectIds.insert(parsed->globalId);
            CHECK(parsed->flag == 1);
            namespaceNumbers[record.chunk.substr(0, record.chunk.find(']') + 1)] += 1;
            if (parsed->emitters.empty()) {
                ++empty;
                continue;
            }
            std::set<i32> ids;
            i32 maxId = 0;
            for (const effect::Emitter& emitter : parsed->emitters) {
                ++emitters;
                ids.insert(emitter.id);
                maxId = std::max(maxId, emitter.id);
                if (const effect::Field* again = emitter.field(effect::emitterField::kNameAgain)) {
                    ++nameAgain;
                    nameAgainEqual += again->kind == effect::Field::Kind::Text && again->text == emitter.name ? 1 : 0;
                }
                for (const std::optional<i32> image : {emitter.imageMin(), emitter.imageMax()}) {
                    if (!image || *image < 0) {
                        continue;
                    }
                    if (*image <= 94) {
                        ++imagesInRange;
                    } else {
                        ++imagesOutside[*image];
                    }
                }
                for (const u32 field : {effect::emitterField::kColorMin, effect::emitterField::kColorMax}) {
                    if (const effect::Field* colour = emitter.field(field);
                        colour && colour->kind == effect::Field::Kind::Number) {
                        ++colours;
                        coloursWithoutTopByte += (static_cast<u32>(colour->asInt) & 0xFF000000u) == 0 ? 1 : 0;
                    }
                }
                for (const effect::Event& event : emitter.events) {
                    ++events;
                    if (event.targetEmitter) {
                        ++targets;
                        targetsResolved += parsed->emitter(*event.targetEmitter) != nullptr ? 1 : 0;
                    }
                    soundLinks += event.soundName.empty() ? 0 : 1;
                }
            }
            uniqueIds += ids.size() == parsed->emitters.size() ? 1 : 0;
            nextAboveMax += parsed->nextEmitterId > maxId ? 1 : 0;
            nextIsMaxPlusOne += parsed->nextEmitterId == maxId + 1 ? 1 : 0;
        }
        // the templates of the same pack: what they link to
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
                        ++soundLinksOfTemplates;
                    } else {
                        ++effectLinks;
                        linkedIds.insert(link.globalId);
                    }
                }
            }
        }
    }

    CHECK(effects == 2576);
    CHECK(files == 78);
    CHECK(emitters == 14799);
    CHECK(events == 12404);
    CHECK(empty == 182);
    CHECK(uniqueIds == 2388);
    CHECK(nextAboveMax == 2394);
    CHECK(nextIsMaxPlusOne == 2076);
    CHECK(targets == 11737);
    CHECK(targetsResolved == 11023);
    CHECK(nameAgain == 5243);
    CHECK(nameAgainEqual == 5243);
    // every image index but six is a cell of the 95 cell particle map
    CHECK(imagesInRange == 18064);
    CHECK(imagesOutside == std::map<i32, size_t>{{100, 5}, {1000, 1}});
    CHECK(colours == 27791);
    // one effect, kept in three packs, carries two colours with a top byte of 0xaa
    CHECK(colours - coloursWithoutTopByte == 6);
    CHECK(soundLinks == 4);
    // the system pack keeps its effects in namespace 15
    CHECK(namespaceNumbers["[15]"] == 596);
    // the templates: 11 652 effect links and 3 074 sound links over the packs
    CHECK(effectLinks == 11652);
    CHECK(soundLinksOfTemplates == 3074);
    size_t linkedKnown = 0;
    for (const u32 id : linkedIds) {
        linkedKnown += effectIds.count(id);
    }
    // 489 distinct effects are linked, 486 of them records of the installation
    CHECK(linkedIds.size() == 489);
    CHECK(linkedKnown == 486);

    // the particle map of the system pack and its atlas
    Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    Result<effect::ParticleMap> map = effect::loadParticleMap(*system);
    REQUIRE(map);
    CHECK(map->magic == "CPT_");
    REQUIRE(map->cells.size() == 95);
    for (const effect::AtlasCell& cell : map->cells) {
        CHECK(cell.left < cell.right);
        CHECK(cell.top < cell.bottom);
        CHECK(cell.left >= 0.0f);
        CHECK(cell.right <= 1.0f);
    }
    // the first cell is a small one at the bottom left, the last a quarter of the sheet at the top right
    CHECK(map->cells[0].left == Approx(0.5f / 512.0f));
    CHECK(map->cells[0].bottom == Approx(1.0f - 0.5f / 1024.0f));
    CHECK(map->cells[0].right - map->cells[0].left == Approx(1.0f / 16.0f - 1.0f / 512.0f).margin(1e-4));
    CHECK(map->cells[94].right - map->cells[94].left == Approx(0.5f - 1.0f / 512.0f).margin(1e-4));
    Result<effect::ParticleMap> console = effect::loadParticleMap(*system, effect::kParticleMapConsoleItem);
    REQUIRE(console);
    CHECK(console->magic == "CPTX");
    CHECK(console->cells.size() == 88);

    Result<container::Pack> content1 = container::Pack::open(root / "Resources" / "System Content1.prp");
    REQUIRE(content1);
    const container::AssetRecord* atlas = content1->findRecord(std::string(effect::kParticleMapTexture));
    REQUIRE(atlas != nullptr);
    CHECK(atlas->name == "particle_sheet15 copy.dds");
    Result<image::Image> picture = image::TextureLoader(*content1).load(atlas->chunk);
    REQUIRE(picture);
    CHECK(picture->width == 512);
    CHECK(picture->height == 1024);
}
