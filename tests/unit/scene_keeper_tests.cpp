// The keeper of the scenes of tabs out of sight: the budget, the order of the
// scenes that go, the record that leaves a scene stale, the order of the frees.

#include "scene_keeper.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace th;
using namespace th::app;

namespace {

constexpr u64 kMb = 1024 * 1024;

/// Notes in `log` when a side of a scene is freed, "<name> card" or
/// "<name> process".
class LoggedDocument : public KeptDocument
{
public:
    LoggedDocument(std::vector<std::string>& log, std::string name) : m_log(log), m_name(std::move(name)) {}
    ~LoggedDocument() override { m_log.push_back(m_name + " process"); }

private:
    std::vector<std::string>& m_log;
    std::string m_name;
};

class LoggedVideo : public KeptVideo
{
public:
    LoggedVideo(std::vector<std::string>& log, std::string name) : m_log(log), m_name(std::move(name)) {}
    ~LoggedVideo() override { m_log.push_back(m_name + " card"); }

private:
    std::vector<std::string>& m_log;
    std::string m_name;
};

/// A file as installed: a size and a time that stand.
project::SourceStamp installed(const std::string& path)
{
    return project::SourceStamp{path, {}, 10, 1};
}

/// What a read would be built from now when nothing moved: the record itself.
KeptSources same(const KeptSources& kept)
{
    return kept;
}

/// What a scene of a test weighs, in megabytes.
struct Weight
{
    u64 cpuMb = 0;
    u64 videoMb = 0;
};

/// A keeper holding the scenes named, the first out of sight longest; the
/// scene of a name is the address of its place in `scenes`.
struct Keeper
{
    std::vector<std::string> log;
    std::vector<int> scenes = std::vector<int>(8);
    SceneKeeper keeper;

    const void* sceneOf(size_t index) const { return &scenes[index]; }

    /// Frees every scene that went, as the events after this one do.
    void release()
    {
        while (keeper.releaseOne()) {
        }
    }

    void keep(size_t index, const std::string& name, Weight weight, KeptSources sources = {})
    {
        if (sources.file.empty()) {
            sources.file = name + ".omp";
        }
        if (sources.document.path.empty()) {
            sources.document = installed(sources.file);
        }
        keeper.keep(KeptOffer{name, sources, sceneOf(index), weight.cpuMb * kMb},
                    std::make_unique<LoggedDocument>(log, name));
        keeper.keepVideo(sceneOf(index), std::make_unique<LoggedVideo>(log, name), weight.videoMb * kMb);
    }
};

std::vector<std::string> keysOf(const SceneKeeper& keeper)
{
    std::vector<std::string> keys;
    for (const KeptSummary& kept : keeper.summary()) {
        keys.push_back(kept.key);
    }
    return keys;
}

} // namespace

TEST_CASE("the budget ends the scene out of sight longest first", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 300 * kMb});
    k.keep(0, "Tower", {200, 130});
    k.keep(1, "HalflingMain", {200, 120});
    CHECK(keysOf(k.keeper) == std::vector<std::string>{"Tower", "HalflingMain"});
    CHECK(k.keeper.videoBytes() == 250 * kMb);
    CHECK(k.log.empty());

    // the card passes its budget: the Tower, out of sight longest, goes whole
    k.keep(2, "PaladinMain", {200, 125});
    CHECK(keysOf(k.keeper) == std::vector<std::string>{"HalflingMain", "PaladinMain"});
    CHECK(k.log.empty());
    CHECK(k.keeper.leaving() == 1);
    k.release();
    CHECK(k.log == std::vector<std::string>{"Tower card", "Tower process"});

    // the process passes its budget the same way; a scene holds there its CPU
    // side and the copy the driver keeps of its video side
    CHECK(k.keeper.processBytes() == (200 + 168 + 200 + 175) * kMb);
    k.keeper.setBudget(KeptBudget{400 * kMb, 300 * kMb});
    CHECK(keysOf(k.keeper) == std::vector<std::string>{"PaladinMain"});
    CHECK(k.keeper.processBytes() == 375 * kMb);
}

TEST_CASE("a scene that alone passes the budget is not kept, and a budget of zero keeps nothing", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{500 * kMb, 100 * kMb});
    k.keep(0, "Tower", {600, 50});
    CHECK_FALSE(k.keeper.holds("Tower"));
    k.keep(1, "HalflingMain", {200, 120});
    CHECK_FALSE(k.keeper.holds("HalflingMain"));
    k.release();
    CHECK(k.log ==
          std::vector<std::string>{"Tower process", "Tower card", "HalflingMain card", "HalflingMain process"});

    k.keeper.setBudget(KeptBudget{500 * kMb, 0});
    k.keep(2, "PaladinMain", {1, 1});
    CHECK(k.keeper.count() == 0);
}

TEST_CASE("only the keys of tabs are kept, and a video side no document waits for is let go", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    k.keeper.setWanted([](const std::string& key) { return key != "closed"; });
    k.keep(0, "closed", {10, 10});
    CHECK(k.keeper.count() == 0);
    CHECK(k.log == std::vector<std::string>{"closed process", "closed card"});

    k.log.clear();
    CHECK_FALSE(k.keeper.keepVideo(k.sceneOf(3), std::make_unique<LoggedVideo>(k.log, "stray"), kMb));
    CHECK(k.log == std::vector<std::string>{"stray card"});
}

TEST_CASE("a kept scene comes back once, its video side to the scene it belongs to", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    KeptSources sources;
    sources.file = "Maps/Tower/Tower.omp";
    sources.document = installed(sources.file);
    sources.packs = {installed("Env Tower.prp")};
    sources.shape = "state 1";
    k.keep(0, "Tower", {200, 130}, sources);
    CHECK_FALSE(k.keeper.waitsForVideo(k.sceneOf(0)));

    std::unique_ptr<KeptDocument> document = k.keeper.take("Tower", same);
    REQUIRE(document);
    CHECK(k.keeper.count() == 0);
    CHECK(k.keeper.takeVideo(k.sceneOf(1)) == nullptr); // another scene asks
    std::unique_ptr<KeptVideo> video = k.keeper.takeVideo(k.sceneOf(0));
    CHECK(video);
    CHECK(k.keeper.takeVideo(k.sceneOf(0)) == nullptr); // once
    CHECK(k.keeper.take("Tower", same) == nullptr);
    CHECK(k.log.empty());
}

TEST_CASE("a kept scene whose record no longer stands is dropped, never handed back", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    const auto session = std::make_shared<const Bytes>(Bytes{1, 2, 3});
    const auto shown = std::make_shared<const Bytes>(Bytes{4});
    KeptSources sources;
    sources.file = "Maps/Tower/Tower.omp";
    sources.document = project::bytesStamp("Tower.omp", session);
    sources.packs = {installed("Env Tower.prp"), project::SourceStamp{"Env Shared.prp", shown, 0, 0}};
    sources.shape = "state 0";
    k.keep(0, "Tower", {200, 130}, sources);
    KeptSources now = sources;

    SECTION("a step of the session made new bytes")
    {
        now.document = project::bytesStamp("Tower.omp", std::make_shared<const Bytes>(*session));
    }
    SECTION("the session went: the file reads as installed")
    {
        now.document = installed("Tower.omp");
    }
    SECTION("a pack as installed was written again")
    {
        now.packs[0].mtime = 2;
    }
    SECTION("the pack of a session shows other pictures")
    {
        now.packs[1].shown = std::make_shared<const Bytes>(Bytes{4});
    }
    SECTION("the session of a pack went")
    {
        now.packs[1] = installed("Env Shared.prp");
    }
    SECTION("the helper boxes or the state shape the build otherwise")
    {
        now.shape = "state 0, helper boxes";
    }
    CHECK(k.keeper.take("Tower", [&now](const KeptSources&) { return now; }) == nullptr);
    CHECK(k.keeper.count() == 0);
    k.release();
    CHECK(k.log == std::vector<std::string>{"Tower card", "Tower process"});
}

TEST_CASE("dropFile ends the scenes of a file and those that drew a picture of it", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    KeptSources tower;
    tower.file = "Maps/Tower/Tower.omp";
    tower.packFiles = {"Resources/Env Tower.prp"};
    KeptSources halfling;
    halfling.file = "Maps/domain_01/Main Domain/HalflingMain.omp";
    halfling.packFiles = {"Resources/Env Halfling.prp", "Resources/Env Tower.prp"};
    KeptSources beetle;
    beetle.file = "Resources/Character Beetle.prp";
    k.keep(0, "Tower", {100, 100}, tower);
    k.keep(1, "HalflingMain", {100, 100}, halfling);
    k.keep(2, "Green_Beetle", {1, 1}, beetle);

    CHECK(k.keeper.dropFile("Resources/Env Elf.prp") == 0);
    CHECK(k.keeper.dropFile("Maps/Tower/Tower.omp") == 1);
    CHECK(keysOf(k.keeper) == std::vector<std::string>{"HalflingMain", "Green_Beetle"});
    CHECK(k.keeper.dropFile("Resources/Env Tower.prp") == 1);
    CHECK(k.keeper.dropFile("Resources/Character Beetle.prp") == 1);
    CHECK(k.keeper.count() == 0);
}

TEST_CASE("drop and clear end kept scenes, the card first, and a side never taken goes with the next take", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    k.keep(0, "Tower", {100, 100});
    k.keep(1, "HalflingMain", {100, 100});
    CHECK(k.keeper.drop("Tower"));
    CHECK_FALSE(k.keeper.drop("Tower"));
    k.keeper.clear();
    CHECK(k.keeper.count() == 0);
    CHECK(k.log ==
          std::vector<std::string>{"Tower card", "Tower process", "HalflingMain card", "HalflingMain process"});

    // a video side handed over and never taken goes with the next take
    k.log.clear();
    k.keep(2, "PaladinMain", {100, 100});
    const std::unique_ptr<KeptDocument> paladin = k.keeper.take("PaladinMain", same);
    REQUIRE(paladin);
    CHECK(k.log.empty());
    CHECK(k.keeper.take("Tower", same) == nullptr);
    CHECK(k.log == std::vector<std::string>{"PaladinMain card"});
}

TEST_CASE("dropFile of the file of a scene ends it and no other, as often as it is kept again", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    k.keep(0, "Tower", {100, 100});
    k.keep(1, "HalflingMain", {100, 100});
    for (int round = 0; round < 3; ++round) {
        INFO(round);
        k.keep(0, "Tower", {100, 100});
        CHECK(k.keeper.dropFile("Tower.omp") == 1);
        CHECK(keysOf(k.keeper) == std::vector<std::string>{"HalflingMain"});
    }
}

TEST_CASE("a scene kept from the bytes of a session is not handed back once no session stands", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    KeptSources edited;
    edited.file = "Tower.omp";
    edited.document = project::bytesStamp("Tower.omp", std::make_shared<const Bytes>(Bytes{7}));
    k.keep(0, "Tower", {100, 100}, edited);
    CHECK(k.keeper.dropFile("Tower.omp") == 1);
    k.keep(0, "Tower", {100, 100}, edited);
    CHECK(k.keeper.take("Tower", [](const KeptSources& kept) {
        KeptSources now = kept;
        now.document = installed("Tower.omp");
        return now;
    }) == nullptr);
    CHECK(k.keeper.count() == 0);
}

TEST_CASE("dropFile of a pack a scene drew a picture of ends it", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    KeptSources beetle;
    beetle.file = "Resources/Character Beetle.prp";
    beetle.packFiles = {"Resources/Character Beetle.prp", "Resources/Env Shared.prp"};
    k.keep(0, "Green_Beetle", {1, 1}, beetle);
    CHECK(k.keeper.dropFile("Resources/Env Shared.prp") == 1);
    CHECK(k.keeper.count() == 0);
}

TEST_CASE("a scene kept under another shape is not handed back, and clear ends every scene", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    KeptSources hidden;
    hidden.shape = "helper boxes hidden";
    k.keep(0, "Tower", {100, 100}, hidden);
    k.keep(1, "Green_Beetle", {1, 1});
    CHECK(k.keeper.take("Tower", [](const KeptSources& kept) {
        KeptSources now = kept;
        now.shape = "helper boxes shown";
        return now;
    }) == nullptr);
    k.keeper.clear();
    CHECK(k.keeper.count() == 0);
}

TEST_CASE("scenes dropped all at once are freed one at a time", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    k.keep(0, "Tower", {100, 100});
    k.keep(1, "HalflingMain", {100, 100});
    k.keep(2, "PaladinMain", {100, 100});
    k.keeper.dropAllLater();
    CHECK(k.keeper.count() == 0);
    CHECK_FALSE(k.keeper.holds("Tower"));
    CHECK(k.keeper.take("Tower", same) == nullptr);
    CHECK(k.log.empty());
    // a side a call, the card first
    CHECK(k.keeper.releaseOne());
    CHECK(k.log.size() == 1);
    CHECK(k.keeper.releaseOne());
    CHECK(k.log.size() == 2);
    for (int side = 0; side < 3; ++side) {
        CHECK(k.keeper.releaseOne());
    }
    CHECK_FALSE(k.keeper.releaseOne());
    CHECK(k.log.size() == 6);
    CHECK_FALSE(k.keeper.releaseOne());
}

TEST_CASE("a scene whose key is no tab any more goes, the others stay", "[keep]")
{
    Keeper k;
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    std::vector<std::string> tabs{"Tower", "Green_Beetle", "Red_Beetle"};
    k.keeper.setWanted(
        [&tabs](const std::string& key) { return std::find(tabs.begin(), tabs.end(), key) != tabs.end(); });
    k.keep(0, "Tower", {100, 100});
    k.keep(1, "Green_Beetle", {1, 1});
    CHECK(k.keeper.dropUnwanted() == 0);
    // the preview tab of the beetle taken over by another model: its key is no tab
    tabs = {"Tower", "Red_Beetle"};
    CHECK(k.keeper.dropUnwanted() == 1);
    CHECK(keysOf(k.keeper) == std::vector<std::string>{"Tower"});
    k.release();
    CHECK(k.log == std::vector<std::string>{"Green_Beetle card", "Green_Beetle process"});
}

TEST_CASE("scenes that go together are freed one a call, the first that went first", "[keep]")
{
    Keeper k;
    size_t asked = 0;
    k.keeper.setRelease([&asked]() { ++asked; });
    k.keeper.setBudget(KeptBudget{1000 * kMb, 1000 * kMb});
    KeptSources drew;
    drew.packFiles = {"Resources/Env Shared.prp"};
    k.keep(0, "Tower", {100, 100}, drew);
    k.keep(1, "HalflingMain", {100, 100}, drew);
    k.keep(2, "PaladinMain", {100, 100}, drew);
    // a step in a pack every kept map drew: all three go, none is freed yet
    CHECK(k.keeper.dropFile("Resources/Env Shared.prp") == 3);
    CHECK(k.keeper.count() == 0);
    CHECK(k.log.empty());
    CHECK(asked == 1);
    // a side a call, the card first; dropFile walks the scenes from the one in
    // sight last
    CHECK(k.keeper.releaseOne());
    CHECK(k.log == std::vector<std::string>{"PaladinMain card"});
    CHECK(k.keeper.releaseOne());
    CHECK(k.log == std::vector<std::string>{"PaladinMain card", "PaladinMain process"});
    for (int side = 0; side < 3; ++side) {
        CHECK(k.keeper.releaseOne());
    }
    CHECK_FALSE(k.keeper.releaseOne());
    CHECK(k.log.size() == 6);

    // a budget lowered to zero: the same
    k.keep(0, "Tower", {100, 100});
    k.keep(1, "HalflingMain", {100, 100});
    k.keeper.setBudget(KeptBudget{});
    CHECK(k.keeper.count() == 0);
    CHECK(k.keeper.leaving() == 2);
    CHECK(asked == 2);
    CHECK(k.log.size() == 6);
    k.release();
    CHECK(k.log.size() == 10);
}
