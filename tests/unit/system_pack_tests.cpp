// The top items of the packs the schema names from the property tables of the
// executable: item 19 of every pack, the libraries of item 27, and in the
// system pack the minion settings of item 60, the four detail presets 61 to
// 64, the camera of 65 and the corruption titles of 70/84. Every case reads the
// installation and is skipped unless TH_GAME_ROOT is set.

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/project/catalog.hpp>
#include <th/script/lua50.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

container::List listOf(ByteSpan bytes, const container::Entry* entry)
{
    REQUIRE(entry != nullptr);
    std::optional<container::List> list = container::parseList(bytes, *entry);
    REQUIRE(list);
    return *list;
}

f32 floatOf(ByteSpan bytes, const container::Entry* entry)
{
    REQUIRE(entry != nullptr);
    REQUIRE(entry->size() == 4);
    const u32 raw = container::readU32(bytes, *entry);
    f32 value = 0;
    std::memcpy(&value, &raw, sizeof value);
    return value;
}

/// The highest index among the global ids of the namespace records a pack
/// created itself: global id = (pack id << 22) | index.
u32 highestOwnIndex(const container::Pack& pack)
{
    u32 highest = 0;
    for (const container::Entry& item : pack.topList().entries) {
        for (const container::AssetRecord& record : pack.recordsOf(item.id)) {
            const container::Entry* global = record.record.list.find(22);
            if (global == nullptr || global->size() != 4) {
                continue;
            }
            const u32 id = container::readU32(pack.bytes(), *global);
            if ((id >> 22) == pack.header().packId) {
                highest = std::max(highest, id & 0x3FFFFFu);
            }
        }
    }
    return highest;
}

/// Item 27, or 21 of the index packs: an i32 count, then that many strings.
std::vector<std::string> stringList(ByteSpan bytes, const container::Entry& item)
{
    std::vector<std::string> out;
    const i32 count = container::readI32(bytes, item);
    u64 at = item.offset() + 4;
    for (i32 i = 0; i < count; ++i) {
        const container::Entry one{0, Span{at, item.data.end}};
        const u32 length = container::readU32(bytes, one);
        out.push_back(container::readLengthString(bytes, one));
        at += 4 + length;
    }
    CHECK(at == item.data.end);
    return out;
}

std::string upper(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
    return text;
}

} // namespace

TEST_CASE("item 19 of a pack is the next index of the global ids it hands out", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // 141 packs have it one above their highest own index; Character Beetle and
    // the system pack are two of them
    for (const auto& [file, next] : std::map<std::string, i32>{{"Character Beetle.prp", 70}, {"System.psp", 2077}}) {
        INFO(file);
        Result<container::Pack> pack = container::Pack::open(root / "Resources" / file);
        REQUIRE(pack);
        const container::Entry* item = pack->topList().find(19);
        REQUIRE(item != nullptr);
        CHECK(container::readI32(pack->bytes(), *item) == next);
        CHECK(highestOwnIndex(*pack) + 1 == static_cast<u32>(next));
    }
}

TEST_CASE("the libraries of item 27 name the namespaces of records in other packs", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    // the namespace of a chunk, [FIREOBJ]OBJ\0, by the pack that holds it
    std::map<std::string, std::set<std::string>> owners;
    for (const project::AssetEntry& entry : catalog->assets()) {
        if (str::startsWith(entry.chunk, "[")) {
            const size_t close = entry.chunk.find(']');
            if (close != std::string::npos) {
                owners[upper(entry.chunk.substr(1, close - 1))].insert(file::toUtf8(entry.file.filename()));
            }
        }
    }

    Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    const container::Entry* item = system->topList().find(27);
    REQUIRE(item != nullptr);
    const std::vector<std::string> libraries = stringList(system->bytes(), *item);
    REQUIRE(libraries.size() == 34);
    std::vector<std::string> nowhere;
    size_t elsewhere = 0;
    for (const std::string& library : libraries) {
        INFO(library);
        std::string stem = library.substr(library.rfind('\\') + 1);
        stem = upper(stem.substr(0, stem.rfind('.')));
        const auto found = owners.find(stem);
        if (found == owners.end()) {
            nowhere.push_back(stem);
            continue;
        }
        CHECK(found->second.count("System.psp") == 0);
        ++elsewhere;
    }
    CHECK(elsewhere == 33);
    // the library of the expansion that is not installed
    CHECK(nowhere == std::vector<std::string>{"OVERLORD_ABYSS"});
}

TEST_CASE("item 60 of the system pack holds the nine morale levels and the morale numbers", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    const ByteSpan bytes = system->bytes();
    const container::List minions = listOf(bytes, system->topList().find(60));

    // Morale Level 1 to 9: required points, move and attack speed bonus in
    // per cent, damage bonus; every column grows with the level
    std::vector<i32> points;
    std::vector<u8> move;
    std::vector<u8> attack;
    for (u32 id = 35; id <= 43; ++id) {
        const container::List level = listOf(bytes, minions.find(id));
        points.push_back(container::readI32(bytes, *level.find(20)));
        move.push_back(bytes[level.find(21)->offset()]);
        attack.push_back(bytes[level.find(22)->offset()]);
    }
    CHECK(points == std::vector<i32>{10, 20, 40, 70, 110, 150, 200, 250, 300});
    CHECK(move == std::vector<u8>{10, 15, 20, 25, 30, 35, 40, 45, 50});
    CHECK(attack == std::vector<u8>{20, 30, 40, 50, 60, 70, 80, 90, 100});
    // Max Morale Points sits above the last level
    CHECK(container::readI32(bytes, *minions.find(44)) == 400);
    CHECK(floatOf(bytes, minions.find(45)) == 3.0f);

    // the target priority sets of the objects: {10 next id, 1 -> 34 records}
    const container::List priorities = listOf(bytes, minions.find(51));
    CHECK(container::readI32(bytes, *priorities.find(10)) == 141);
    CHECK(listOf(bytes, priorities.find(1)).size() == 34);

    // fifteen stealth levels as empty blocks, 70 to 79 and 81 to 85, and the
    // guard time of 3 seconds between them
    for (u32 id = 70; id <= 85; ++id) {
        INFO(id);
        REQUIRE(minions.find(id) != nullptr);
        CHECK(minions.find(id)->size() == (id == 80 ? 4u : 1u));
    }
    CHECK(floatOf(bytes, minions.find(80)) == 3.0f);
}

TEST_CASE("items 61 to 64 of the system pack are four detail presets from the least to the most", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    const ByteSpan bytes = system->bytes();
    std::vector<container::List> presets;
    for (u32 id = 61; id <= 64; ++id) {
        presets.push_back(listOf(bytes, system->topList().find(id)));
    }
    // the lowest switches every effect off, the second two of them, the upper
    // two write none: what they leave out stays on
    const auto offFlags = [&](const container::List& preset) {
        size_t off = 0;
        for (u32 id = 34; id <= 39; ++id) {
            if (const container::Entry* flag = preset.find(id); flag != nullptr && bytes[flag->offset()] == 0) {
                ++off;
            }
        }
        return off;
    };
    CHECK(offFlags(presets[0]) == 6);
    CHECK(offFlags(presets[1]) == 2);
    CHECK(offFlags(presets[2]) == 0);
    CHECK(offFlags(presets[3]) == 0);
    // debris and particle detail: 0.3, 0.6, then the default
    CHECK(floatOf(bytes, presets[0].find(41)) == 0.3f);
    CHECK(floatOf(bytes, presets[0].find(42)) == 0.3f);
    CHECK(floatOf(bytes, presets[1].find(41)) == 0.6f);
    CHECK(presets[2].find(41) == nullptr);
    // the shadow flag is on from the second preset up
    CHECK(presets[0].find(25) == nullptr);
    for (size_t i = 1; i < 4; ++i) {
        REQUIRE(presets[i].find(25) != nullptr);
        CHECK(bytes[presets[i].find(25)->offset()] == 1);
    }
}

TEST_CASE("item 65 of the system pack is the camera with three shakes of the same numbers", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    const ByteSpan bytes = system->bytes();
    const container::List camera = listOf(bytes, system->topList().find(65));
    CHECK(floatOf(bytes, camera.find(46)) == 60.0f);
    for (u32 id = 47; id <= 49; ++id) {
        INFO(id);
        const container::List shake = listOf(bytes, camera.find(id));
        CHECK(bytes[shake.find(20)->offset()] == 2); // iterations, 1 to 5
        CHECK(floatOf(bytes, shake.find(21)) == 40.0f);
        CHECK(floatOf(bytes, shake.find(22)) == 60.0f);
        CHECK(floatOf(bytes, shake.find(23)) == 0.15f);
        CHECK(floatOf(bytes, shake.find(24)) == 0.3f);
        CHECK(floatOf(bytes, shake.find(25)) == 0.5f);
        CHECK(shake.find(26)->size() == 12); // the direction, x y z
    }
}

TEST_CASE("every corruption title the quest scripts activate is a record of item 70/84", "[container][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> system = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(system);
    const ByteSpan bytes = system->bytes();
    const container::List campaign = listOf(bytes, system->topList().find(70));
    const container::List wrapper = listOf(bytes, campaign.find(84));
    CHECK(container::readI32(bytes, *wrapper.find(10)) == 127);
    std::map<std::string, i32> points;
    for (const container::Entry& entry : listOf(bytes, wrapper.find(1)).entries) {
        const std::optional<container::Record> record = container::parseRecord(bytes, entry);
        REQUIRE(record);
        CHECK(record->flagText() == "(133,0,70,0)");
        const container::Entry* name = record->list.find(2);
        const container::Entry* value = record->list.find(42);
        REQUIRE(name != nullptr);
        REQUIRE(value != nullptr);
        points[container::readLengthString(bytes, *name)] = container::readI32(bytes, *value);
    }
    REQUIRE(points.size() == 35);
    for (const auto& [name, value] : points) {
        INFO(name);
        // a redeeming title takes corruption away, every other one adds some
        CHECK((value < 0) == str::endsWith(name, "_GOOD"));
    }

    Result<Bytes> data = file::readAll(root / "Resources" / "System_Quests.spf");
    REQUIRE(data);
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(*data);
    REQUIRE(quests);
    std::set<std::string> activated;
    for (const quest::Quest& item : *quests) {
        const quest::Field* field = item.field(48);
        if (field == nullptr || field->kind != quest::ValueKind::Script) {
            continue;
        }
        Result<script::LuaChunk> chunk =
            script::parseChunk(ByteSpan(*data).subspan(field->data.offset, field->data.size()));
        REQUIRE(chunk);
        for (const script::LuaConstant& constant : chunk->main.constants) {
            if (constant.type == script::LuaType::String && points.count(constant.string) != 0) {
                activated.insert(constant.string);
            }
        }
    }
    // six choices both ways, two more titles of the story and the twelve deeds
    CHECK(activated.size() == 26);
}
