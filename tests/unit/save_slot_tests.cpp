// The save slot of a profile: its meta table read off bytes made here, the
// refusals, and the six slots of a profile where TH_SAVE_PROFILE names the
// folder that holds them (read, never written; the cases skip without it).

#include "save_builders.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/save/slot.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>

using namespace th;
using namespace th::test;

namespace {

/// The folder of a profile of the game, or empty: the cases skip.
std::filesystem::path saveProfile()
{
    const char* folder = std::getenv("TH_SAVE_PROFILE");
    return folder != nullptr && *folder != 0 ? file::fromUtf8(folder) : std::filesystem::path();
}

} // namespace

TEST_CASE("a save slot gives its meta table by name and in its order", "[save]")
{
    const Bytes bytes = slotFile({{"Buy_Throne", 3}, {"TOWER@TO_MISTRESS1", 1}, {"Buy_Spikes", -1}});
    const Result<save::Slot> slot = save::readSlot(bytes);
    REQUIRE(slot);
    CHECK(slot->meta == std::vector<save::MetaValue>{{"Buy_Throne", 3}, {"TOWER@TO_MISTRESS1", 1}, {"Buy_Spikes", -1}});
    CHECK(slot->metaInts() ==
          std::map<std::string, i32>{{"Buy_Spikes", -1}, {"Buy_Throne", 3}, {"TOWER@TO_MISTRESS1", 1}});
    // an empty table reads as one
    const Result<save::Slot> empty = save::readSlot(slotFile({}));
    REQUIRE(empty);
    CHECK(empty->meta.empty());
}

TEST_CASE("a save slot that is broken is refused, not guessed at", "[save]")
{
    const Bytes good = slotFile({{"Buy_Throne", 3}});
    CHECK_FALSE(save::readSlot(ByteSpan(good).first(3)));
    // the length the file states and the length of the stream disagree
    Bytes longer = good;
    longer[0] = static_cast<u8>(longer[0] + 1);
    CHECK_FALSE(save::readSlot(longer));
    // a stream cut short
    CHECK_FALSE(save::readSlot(ByteSpan(good).first(good.size() - 6)));
    // the checksum of the stream broken
    Bytes checksum = good;
    checksum.back() = static_cast<u8>(checksum.back() ^ 0xFF);
    CHECK_FALSE(save::readSlot(checksum));
    // another magic: the list of the slots of a profile
    Bytes raw = slotRaw({{"Buy_Throne", 3}});
    raw[6] = 'I';
    Bytes info{static_cast<u8>(raw.size()), static_cast<u8>(raw.size() >> 8), 0, 0};
    const Bytes stream = storedZlib(raw);
    info.insert(info.end(), stream.begin(), stream.end());
    const Result<save::Slot> refused = save::readSlot(info);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.find("OSG") != std::string::npos);
}

TEST_CASE("the six slots of a profile keep the meta ints of the Tower", "[save][game]")
{
    const std::filesystem::path profile = saveProfile();
    if (profile.empty()) {
        SKIP("TH_SAVE_PROFILE is not set");
    }
    std::map<std::string, size_t> names;
    for (int n = 1; n <= 6; ++n) {
        const Result<save::Slot> slot = save::readSlotFile(profile / ("slot" + std::to_string(n) + ".osg.tzf"));
        INFO("slot " << n);
        REQUIRE(slot);
        names["slot" + std::to_string(n)] = slot->meta.size();
        const std::map<std::string, i32> ints = slot->metaInts();
        if (n == 1) {
            CHECK(ints.count("Buy_Throne") == 0); // the start of the game: five names
            continue;
        }
        // nothing of the Tower bought on any slot; the pillars at their first level
        for (const char* bought : {"Buy_Butress", "Buy_Spire", "Buy_FireBowl", "Buy_Walkway", "Buy_Throne",
                                   "Buy_Statue_Throne", "Buy_Statue_Walkway", "Buy_Spikes"}) {
            CHECK(ints.at(bought) == -1);
        }
        CHECK(ints.at("TOWER_MANA") == 1);
        CHECK(ints.at("TOWER_HEALTH") == 1);
        CHECK(ints.at("TOWER_COMMAND") == 1);
    }
    CHECK(names == std::map<std::string, size_t>{
                       {"slot1", 5}, {"slot2", 79}, {"slot3", 79}, {"slot4", 87}, {"slot5", 91}, {"slot6", 91}});
    // the layers of the Tower as meta ints: the first mistress on slot 5, the
    // second on slot 6, the crane found on both
    const std::map<std::string, i32> five = save::readSlotFile(profile / "slot5.osg.tzf")->metaInts();
    const std::map<std::string, i32> six = save::readSlotFile(profile / "slot6.osg.tzf")->metaInts();
    CHECK(five.at("TOWER@TO_MISTRESS1") == 1);
    CHECK(five.at("TOWER@TO_MISTRESS2") == -1);
    CHECK(six.at("TOWER@TO_MISTRESS1") == -1);
    CHECK(six.at("TOWER@TO_MISTRESS2") == 1);
    CHECK(five.at("TOWER@TO_CRANE") == 1);
}
