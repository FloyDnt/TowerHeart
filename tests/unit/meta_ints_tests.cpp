// The meta ints of a profile in a stage: the tests of a script decided by them
// (script::reachOf over compiled chunks), the ints of a command line, a script
// left out without them laid as a stage with them, the Tower with the ints
// given by hand and read from a slot, and thcli map and thcli export.

#include "cli_builders.hpp"
#include "save_builders.hpp"
#include "test_env.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/map/map.hpp>
#include <th/map/stage.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>
#include <th/script/reach.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using th::test::cli::dispatched;
using th::test::cli::Ran;

namespace {

/// A script that sets a banner by a string read at run time, the throne to
/// an int when it is 2 or more, a spike by an int and a flag, and a base.
constexpr std::string_view kBought = R"(x = GetCurrentBanner()
if x == "A" then
    SetState("BANNER", 1)
else
    SetState("BANNER", 2)
end
if GetMetaInt("Buy_Throne") >= 2 then
    SetState("THRONE", GetMetaInt("Buy_Throne"))
end
if GetMetaInt("Buy_Spikes") >= 5 and GetMetaBool("Spiked") then
    SetState("SPIKE", 1)
end
SetState("BASE", 0)
)";

script::LuaChunk compiled(std::string_view source)
{
    const script::Compiled bytes = script::compile(source);
    REQUIRE(bytes);
    Result<script::LuaChunk> chunk = script::parseChunk(*bytes);
    REQUIRE(chunk);
    return std::move(*chunk);
}

/// The reach of the SetState sites of the main function, the ints given.
std::vector<script::Reach> reachWith(const script::LuaChunk& chunk, const map::MetaInts& ints)
{
    const script::CallFlow flow = script::callFlow(chunk.main);
    std::vector<u32> pcs;
    for (const script::CallSite& call : flow.calls) {
        if (call.function == map::kSetState) {
            pcs.push_back(call.pc);
        }
    }
    const script::CallValue value = [&ints](const script::CallArgument& argument) {
        const auto given = argument.call == "GetMetaInt" ? ints.find(argument.key) : ints.end();
        std::optional<script::CallArgument> out;
        if (given != ints.end()) {
            out.emplace().kind = script::ArgKind::Number;
            out->number = given->second;
        }
        return out;
    };
    return script::reachOf(chunk.main, flow.branches, pcs, value);
}

using script::Reach;

} // namespace

TEST_CASE("the ints given decide the tests of a script, the rest stay open", "[script][stage]")
{
    const script::LuaChunk chunk = compiled(kBought);
    // the number of the throne is the call of the int, its first result
    const script::CallFlow flow = script::callFlow(chunk.main);
    const auto throne = std::find_if(flow.calls.begin(), flow.calls.end(), [](const script::CallSite& call) {
        return call.function == map::kSetState && !call.arguments.empty() && call.arguments[0].text == "THRONE";
    });
    REQUIRE(throne != flow.calls.end());
    REQUIRE(throne->arguments.size() >= 2);
    CHECK(throne->arguments[1].call == "GetMetaInt");
    CHECK(throne->arguments[1].key == "Buy_Throne");
    CHECK(flow.branches.size() >= 4); // the banner, the throne, the spikes and the flag

    // the sites: BANNER 1, BANNER 2, THRONE, SPIKE, BASE
    CHECK(reachWith(chunk, {}) ==
          std::vector<Reach>{Reach::Maybe, Reach::Maybe, Reach::Maybe, Reach::Maybe, Reach::Always});
    CHECK(reachWith(chunk, {{"Buy_Throne", 3}, {"Buy_Spikes", 1}}) ==
          std::vector<Reach>{Reach::Maybe, Reach::Maybe, Reach::Always, Reach::Never, Reach::Always});
    // the throne below 2: not set; the spikes past 5 still wait for the flag
    CHECK(reachWith(chunk, {{"Buy_Throne", -1}, {"Buy_Spikes", 5}}) ==
          std::vector<Reach>{Reach::Maybe, Reach::Maybe, Reach::Never, Reach::Maybe, Reach::Always});
}

TEST_CASE("the meta ints of a command line are names and whole numbers", "[map][stage]")
{
    const Result<map::MetaInts> ints = map::parseMetaInts(" Buy_Throne=3, Buy_Spikes = -1 ,,TOWER@TO_CRANE=1");
    REQUIRE(ints);
    CHECK(*ints == map::MetaInts{{"Buy_Spikes", -1}, {"Buy_Throne", 3}, {"TOWER@TO_CRANE", 1}});
    CHECK(map::metaIntsText(*ints) == "Buy_Spikes=-1, Buy_Throne=3, TOWER@TO_CRANE=1");
    CHECK(map::parseMetaInts("")->empty());
    for (const char* wrong :
         {"Buy_Throne", "Buy_Throne=", "=3", "Buy_Throne=three", "Buy_Throne=3.5", "Buy_Throne=99999999999"}) {
        INFO(wrong);
        const Result<map::MetaInts> refused = map::parseMetaInts(wrong);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message.find("name=number") != std::string::npos);
    }
    // a name given twice is refused, not taken at its last value
    const Result<map::MetaInts> twice = map::parseMetaInts("Buy_Throne=3, Buy_Spire=1, Buy_Throne=4");
    REQUIRE_FALSE(twice);
    CHECK(twice.error().message == "the meta int Buy_Throne is given twice");
}

namespace {

/// A map of one script compiled from `source` and an entity for each name.
map::Map scriptMap(std::string_view source, std::initializer_list<const char*> names)
{
    map::Map out;
    map::ScriptEntry script;
    script.name = "Built";
    const script::Compiled bytes = script::compile(source);
    REQUIRE(bytes);
    script.bytecode = *bytes;
    out.scripts.push_back(std::move(script));
    map::EntityGroup base;
    base.name = "BASE";
    u32 id = 100;
    for (const char* name : names) {
        map::Entity entity;
        entity.id = id++;
        entity.scriptName = name;
        entity.flag = {19, 80, 70, 0};
        base.entities.push_back(entity);
    }
    out.groups.push_back(std::move(base));
    return out;
}

/// The one script of `m` as the ints read it.
map::ScriptStates readWith(const map::Map& m, const map::MetaInts& ints)
{
    const std::vector<map::ScriptStates> states = map::scriptStates(m, ints);
    REQUIRE(states.size() == 1);
    return states.front();
}

} // namespace

TEST_CASE("a script left out for its ints is laid as a stage with them", "[map][stage]")
{
    const map::Map m = scriptMap(kBought, {"BANNER", "THRONE", "SPIKE", "BASE"});
    // without ints the banner takes two numbers: no stage
    REQUIRE(map::scriptStates(m).size() == 1);
    CHECK_FALSE(map::scriptStates(m).front().stage());
    CHECK(map::stageScripts(m).empty());
    CHECK_FALSE(map::stageStates(m, {"Built"}));

    const map::MetaInts ints{{"Buy_Throne", 3}};
    const std::vector<map::ScriptStates> laid = map::stageScripts(m, ints);
    REQUIRE(laid.size() == 1);
    CHECK(laid.front().byInts);
    CHECK(laid.front().ints == std::set<std::string>{"Buy_Spikes", "Buy_Throne", "Spiked"});
    CHECK(laid.front().pieces == std::map<std::string, std::set<int>>{{"BASE", {0}}, {"THRONE", {3}}});
    CHECK(laid.front().undecided == 3); // the two banners, the spike its int is not given for
    const Result<map::StageStates> stage = map::stageStates(m, {"Built"}, ints);
    REQUIRE(stage);
    CHECK(stage->stateOf(101, -1) == 3);
    CHECK(stage->stateOf(100, -1) == -1); // the banner stays open
    CHECK(stage->undecided.size() == 3);
    CHECK(stage->missingInts == std::vector<std::string>{"Buy_Spikes", "Spiked"});
    CHECK(stage->ints == ints);

    // an int below the guard: the throne is not set, the base alone
    const std::vector<map::ScriptStates> low = map::stageScripts(m, {{"Buy_Throne", -1}, {"Buy_Spikes", -1}});
    REQUIRE(low.size() == 1);
    CHECK(low.front().pieces == std::map<std::string, std::set<int>>{{"BASE", {0}}});
}

TEST_CASE("an int the script writes before it reads it is not the int given", "[script][stage]")
{
    // the throne is read after a write of its int, the spire before one
    const map::Map written = scriptMap(R"(SetMetaInt("Buy_Throne", 1)
if GetMetaInt("Buy_Throne") >= 2 then SetState("THRONE", 1) else SetState("THRONE", 2) end
if GetMetaInt("Buy_Spire") >= 2 then SetState("SPIRE", GetMetaInt("Buy_Spire")) else SetState("SPIRE", 0) end
SetMetaInt("Buy_Spire", 0)
)",
                                       {"THRONE", "SPIRE"});
    const map::ScriptStates read = readWith(written, {{"Buy_Throne", 3}, {"Buy_Spire", 2}});
    CHECK(read.byInts);
    CHECK(read.pieces == std::map<std::string, std::set<int>>{{"SPIRE", {2}}});
    CHECK(read.undecided == 2); // both throne sites

    // a write behind the read in a loop runs before it on the next round
    const map::Map looped = scriptMap(R"(repeat
    if GetMetaInt("Buy_Walk") >= 2 then SetState("WALK", 1) else SetState("WALK", 2) end
    SetMetaInt("Buy_Walk", 0)
until Done()
SetState("BASE", 0)
)",
                                      {"WALK", "BASE"});
    const map::ScriptStates loop = readWith(looped, {{"Buy_Walk", 3}});
    CHECK(loop.pieces == std::map<std::string, std::set<int>>{{"BASE", {0}}});
    CHECK(loop.undecided == 2);

    // a write whose name is read at run time may write any int
    const map::Map named = scriptMap(R"(SetMetaInt(GetName(), 0)
if GetMetaInt("Buy_Throne") >= 2 then SetState("THRONE", 1) else SetState("THRONE", 2) end
)",
                                     {"THRONE"});
    CHECK(readWith(named, {{"Buy_Throne", 3}}).pieces.empty());

    // a write of another int, or none: the int given decides
    const map::Map other = scriptMap(R"(SetMetaInt("Buy_Spire", 1)
if GetMetaInt("Buy_Throne") >= 2 then SetState("THRONE", 1) else SetState("THRONE", 2) end
)",
                                     {"THRONE"});
    CHECK(readWith(other, {{"Buy_Throne", 3}}).pieces == std::map<std::string, std::set<int>>{{"THRONE", {1}}});
}

TEST_CASE("a call whose function is not known at the call may write any int", "[script][stage]")
{
    // the banner makes the script no stage without ints; with Buy_Throne=1 a
    // run sets THRONE to 5, which the reading may not drop: undecided
    const std::string banner = "if Banner() then SetState(\"BASE\", 1) else SetState(\"BASE\", 2) end\n";
    const std::string throne =
        "if GetMetaInt(\"Buy_Throne\") >= 2 then SetState(\"THRONE\", GetMetaInt(\"Buy_Throne\")) end\n";
    const map::MetaInts ints{{"Buy_Throne", 1}, {"Buy_Spire", 4}};
    for (const char* write : {
             // a jump between the read of the function and the call: the value
             "SetMetaInt(\"Buy_Throne\", GetMetaInt(\"Buy_Spire\") > 1 and 5 or 6)\n",
             // the name chosen so
             "SetMetaInt(GetMetaInt(\"Buy_Spire\") > 1 and \"Buy_Throne\" or \"Buy_Other\", 5)\n",
             // the function chosen at run time, in a nested function called
             "local function w() (Pick() and SetMetaInt or Print)(\"Buy_Throne\", 5) end\nw()\n",
         }) {
        INFO(write);
        const map::Map m = scriptMap(banner + write + throne, {"BASE", "THRONE"});
        const map::ScriptStates read = readWith(m, ints);
        CHECK(read.byInts);
        CHECK(read.undecided == 3); // the two banners and the throne
        CHECK(read.pieces.empty());
    }
    // a global function the chunk does not make is taken to write nothing
    const map::Map plain = scriptMap(banner + "Print(\"x\")\n" + throne, {"BASE", "THRONE"});
    CHECK(readWith(plain, ints).undecided == 2);
}

TEST_CASE("a global the script gives anything but a function of its own may write any int", "[script][stage]")
{
    // with Buy_Throne=1 a run of each sets THRONE to 5 through the alias
    const std::string banner = "if Banner() then SetState(\"BASE\", 1) else SetState(\"BASE\", 2) end\n";
    const std::string throne =
        "if GetMetaInt(\"Buy_Throne\") >= 2 then SetState(\"THRONE\", GetMetaInt(\"Buy_Throne\")) end\n";
    const map::MetaInts ints{{"Buy_Throne", 1}};
    for (const char* write : {
             "Alias = SetMetaInt\nAlias(\"Buy_Throne\", 5)\n",
             "Alias = Pick() and SetMetaInt or Print\nAlias(\"Buy_Throne\", 5)\n",
             // given in a nested function, called in the main one
             "local function give() Alias = SetMetaInt end\ngive()\nAlias(\"Buy_Throne\", 5)\n",
         }) {
        INFO(write);
        const map::Map m = scriptMap(banner + write + throne, {"BASE", "THRONE"});
        const map::ScriptStates read = readWith(m, ints);
        CHECK(read.byInts);
        CHECK(read.undecided == 3); // the two banners and the throne
        CHECK(read.pieces.empty());
    }

    // a global the chunk gives a function of its own is read by its body: one
    // that writes the int hides it, one that writes nothing leaves it given
    const map::Map writes =
        scriptMap(banner + "function Give() SetMetaInt(\"Buy_Throne\", 5) end\nGive()\n" + throne, {"BASE", "THRONE"});
    CHECK(readWith(writes, ints).undecided == 3);
    const map::Map prints = scriptMap(banner + "function Say() Print(\"x\") end\nSay()\n" + throne, {"BASE", "THRONE"});
    const map::ScriptStates said = readWith(prints, ints);
    CHECK(said.undecided == 2); // the throne below 2 is not set
    CHECK(said.pieces.empty());
    const map::ScriptStates bought = readWith(prints, {{"Buy_Throne", 3}});
    CHECK(bought.pieces == std::map<std::string, std::set<int>>{{"THRONE", {3}}});

    // the globals the chunk gives otherwise, the function of its own aside
    const script::LuaChunk chunk = compiled("c = 0\nAlias = SetMetaInt\nfunction Say() end\nlocal f = function() end\n"
                                            "Kept = f\nlocal function g() Inner = c end\n");
    CHECK(script::rewrittenGlobals(chunk.main) == std::set<std::string>{"Alias", "Inner", "c"});
}

TEST_CASE("a reader the script gives a body or a value of its own is not the engine's", "[script][stage]")
{
    // a run reads 5 from both, so it sets THRONE and SPIRE to 5: neither the
    // test nor the number is the int given
    const std::string sites =
        "if GetMetaInt(\"Buy_Throne\") >= 2 then SetState(\"THRONE\", GetMetaInt(\"Buy_Throne\")) end\n"
        "if GetMetaInt(\"Buy_Spire\") >= 2 then SetState(\"SPIRE\", GetMetaInt(\"Buy_Spire\")) end\n";
    const map::MetaInts ints{{"Buy_Throne", 1}, {"Buy_Spire", 4}};
    for (const char* reader : {"function GetMetaInt(n) return 5 end\n", "GetMetaInt = function(n) return 5 end\n"}) {
        INFO(reader);
        const map::Map m = scriptMap(reader + sites, {"THRONE", "SPIRE"});
        const map::ScriptStates read = readWith(m, ints);
        CHECK(read.byInts);
        CHECK(read.pieces.empty()); // before: SPIRE set to 4, THRONE dropped
        CHECK(read.undecided == 2);
    }
    // the same for the flags: a run reads true where the int given is 0
    const map::Map flags = scriptMap("function GetMetaBool(n) return true end\n"
                                     "if Banner() then SetState(\"BASE\", 1) else SetState(\"BASE\", 2) end\n"
                                     "if GetMetaBool(\"Buy_R_PQ01\") then SetState(\"ROSE\", 0) end\n",
                                     {"BASE", "ROSE"});
    for (const i32 given : {0, 1}) {
        INFO(given);
        const map::ScriptStates read = readWith(flags, {{"Buy_R_PQ01", given}});
        CHECK(read.pieces.empty());
        CHECK(read.undecided == 3); // the banners and the rose
    }
    // the writes of globals, the functions of the chunk among them
    const script::LuaChunk chunk = compiled("function GetMetaInt(n) return 5 end\nc = 0\nlocal d = 1\n");
    CHECK(script::writtenGlobals(chunk.main) == std::set<std::string>{"GetMetaInt", "c"});
}

TEST_CASE("a piece that sites which all run set to two numbers takes the last", "[script][stage]")
{
    using Pieces = std::map<std::string, std::set<int>>;
    // the banner makes the script no stage without ints
    const std::string banner = "if Banner() then SetState(\"BASE\", 1) else SetState(\"BASE\", 2) end\n";
    const std::string pair = "if GetMetaBool(\"FA\") then SetState(\"WALK\", 1) end\n"
                             "if GetMetaBool(\"FB\") then SetState(\"WALK\", 2) end\n";
    const map::Map m = scriptMap(banner + pair, {"BASE", "WALK"});
    const map::ScriptStates both = readWith(m, {{"FA", 1}, {"FB", 1}});
    CHECK(both.pieces == Pieces{{"WALK", {2}}}); // before: {1, 2}, no stage
    CHECK(readWith(m, {{"FA", 1}, {"FB", 0}}).pieces == Pieces{{"WALK", {1}}});
    // a flag not given leaves its site undecided beside the one that runs
    const map::ScriptStates one = readWith(m, {{"FA", 1}});
    CHECK(one.pieces == Pieces{{"WALK", {1}}});
    CHECK(one.undecided == 3);
    // a site that may run or not beside two that run keeps both numbers: it chooses
    const map::Map maybe = scriptMap(banner + pair + "if Banner() then SetState(\"WALK\", 3) end\n", {"BASE", "WALK"});
    CHECK(readWith(maybe, {{"FA", 1}, {"FB", 1}}).pieces == Pieces{{"WALK", {1, 2}}});
    // a loop brings the earlier site after the later one
    const map::Map looped = scriptMap(banner + "repeat\n" + pair + "until Done()\n", {"BASE", "WALK"});
    CHECK(readWith(looped, {{"FA", 1}, {"FB", 1}}).pieces == Pieces{{"WALK", {1, 2}}});
    // a last site whose number is read at run time, or one whose piece is
    const map::Map late = scriptMap(banner + pair + "SetState(\"WALK\", Pick())\n", {"BASE", "WALK"});
    CHECK(readWith(late, {{"FA", 1}, {"FB", 1}}).pieces == Pieces{{"WALK", {1, 2}}});
    const map::Map named = scriptMap(banner + pair + "SetState(Pick(), 0)\n", {"BASE", "WALK"});
    CHECK(readWith(named, {{"FA", 1}, {"FB", 1}}).pieces == Pieces{{"WALK", {1, 2}}});
    // the stage lays the last number
    const Result<map::StageStates> stage = map::stageStates(m, {"Built"}, {{"FA", 1}, {"FB", 1}});
    REQUIRE(stage);
    CHECK(stage->stateOf(101, -1) == 2);
}

TEST_CASE("SetState taken as a value is a site read at run time", "[script][stage]")
{
    // two sites that run set THRONE to 1 and 3; a third through a value of
    // SetState sets 2 in a run, which the reading cannot name
    const std::string two = "if GetMetaBool(\"FA\") then SetState(\"THRONE\", 1) end\n"
                            "if GetMetaBool(\"FB\") then SetState(\"THRONE\", 3) end\n";
    const map::MetaInts ints{{"FA", 1}, {"FB", 1}};
    for (const char* third : {"Alias = SetState\nAlias(\"THRONE\", 2)\n", "local S = SetState\nS(\"THRONE\", 2)\n",
                              "pcall(SetState, \"THRONE\", 2)\n"}) {
        INFO(third);
        const map::Map m = scriptMap(two + third, {"THRONE"});
        const map::ScriptStates read = readWith(m, ints);
        CHECK(read.byInts);
        CHECK(read.pieces.at("THRONE").size() >= 2); // it chooses: no stage, as before item 2 of fixes-2g
        CHECK_FALSE(read.stage());
        CHECK(read.unfolded >= 1);
        // after one site: the call through a local is named (THRONE to 1 and
        // to 2: it chooses); through a global or pcall the piece is laid, with
        // the word of doubt beside it
        const map::Map one = scriptMap(std::string("SetState(\"THRONE\", 1)\n") + third, {"THRONE"});
        const Result<map::StageStates> stage = map::stageStates(one, {"Built"});
        if (std::string_view(third).starts_with("local")) {
            CHECK_FALSE(stage);
            continue;
        }
        REQUIRE(stage);
        CHECK(stage->stateOf(100, -1) == 1);
        const auto said = std::find_if(stage->unfolded.begin(), stage->unfolded.end(), [](const map::UnfoldedSite& s) {
            return s.call == "SetState taken as a value, which may set any piece (laid here: THRONE)";
        });
        CHECK(said != stage->unfolded.end());
    }
    // a chunk that only calls SetState takes it as no value
    const script::LuaChunk plain = compiled("SetState(\"A\", 1)\nif X() then SetState(\"B\", 2) end\n");
    CHECK(script::globalValueReads(plain.main, "SetState").empty());
    const script::LuaChunk valued = compiled("SetState(\"A\", 1)\nlocal t = {SetState}\nreturn SetState\n");
    CHECK(script::globalValueReads(valued.main, "SetState").size() == 2);
}

TEST_CASE("research: the scripts of the maps that take SetState as a value", "[research][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    size_t scripts = 0;
    size_t valued = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        REQUIRE(m);
        for (const map::ScriptEntry& entry : m->scripts) {
            const Result<script::LuaChunk> chunk =
                entry.bytecode.empty() ? Result<script::LuaChunk>(Error("none")) : script::parseChunk(entry.bytecode);
            if (!chunk) {
                continue;
            }
            ++scripts;
            if (!script::globalValueReads(chunk->main, "SetState").empty()) {
                ++valued;
                WARN(file::toUtf8(f.relative) << ": " << entry.name);
            }
        }
    }
    WARN("scripts of item 25 read: " << scripts << ", taking SetState as a value: " << valued);
    CHECK(valued == 0);
}

TEST_CASE("a SetMetaBool of a name writes the int of that name", "[script][stage]")
{
    // a slot keeps the flags in the table of the ints: GetMetaInt reads what
    // SetMetaBool wrote
    const map::Map m = scriptMap(R"(SetMetaBool("Buy_Throne", true)
if GetMetaInt("Buy_Throne") >= 2 then SetState("THRONE", 1) else SetState("THRONE", 2) end
)",
                                 {"THRONE"});
    const map::ScriptStates read = readWith(m, {{"Buy_Throne", 3}});
    CHECK(read.pieces.empty());
    CHECK(read.undecided == 2);
    // a flag of another name leaves the int given
    const map::Map other = scriptMap(R"(SetMetaBool("Buy_Spire", true)
if GetMetaInt("Buy_Throne") >= 2 then SetState("THRONE", 1) else SetState("THRONE", 2) end
)",
                                     {"THRONE"});
    CHECK(readWith(other, {{"Buy_Throne", 3}}).pieces == std::map<std::string, std::set<int>>{{"THRONE", {1}}});
}

TEST_CASE("a flag is decided where the ints given hold its name", "[script][stage]")
{
    // GetMetaBool reads the int of its name: 0 false, any other number true
    const map::Map m = scriptMap(R"(if Banner() then SetState("BASE", 1) else SetState("BASE", 2) end
if GetMetaBool("Buy_R_PQ01") then SetState("ROSE", 0) end
if not GetMetaBool("Buy_V_PQ01") then SetState("HALL", 1) end
if GetMetaBool("Buy_V_PQ02") == true then SetState("DRAPE", 0) end
)",
                                 {"BASE", "ROSE", "HALL", "DRAPE"});
    using Pieces = std::map<std::string, std::set<int>>;
    const map::ScriptStates bought = readWith(m, {{"Buy_R_PQ01", 1}, {"Buy_V_PQ01", 0}, {"Buy_V_PQ02", -1}});
    CHECK(bought.byInts);
    CHECK(bought.ints == std::set<std::string>{"Buy_R_PQ01", "Buy_V_PQ01", "Buy_V_PQ02"});
    CHECK(bought.pieces == Pieces{{"DRAPE", {0}}, {"HALL", {1}}, {"ROSE", {0}}});
    CHECK(bought.undecided == 2); // the banners
    const map::ScriptStates none = readWith(m, {{"Buy_R_PQ01", 0}, {"Buy_V_PQ01", 7}, {"Buy_V_PQ02", 0}});
    CHECK(none.pieces.empty());
    CHECK(none.undecided == 2);
    // a name not given stays not known
    const map::ScriptStates open = readWith(m, {{"Buy_R_PQ01", 1}});
    CHECK(open.pieces == Pieces{{"ROSE", {0}}});
    CHECK(open.undecided == 4);
    const map::ScriptStates other = readWith(m, {{"Buy_Throne", 3}});
    CHECK(other.pieces.empty());
    CHECK(other.undecided == 5);

    // a write of the name before the read hides it, as for an int
    for (const char* write : {"SetMetaBool(\"Buy_R_PQ01\", false)\n", "SetMetaInt(\"Buy_R_PQ01\", 0)\n"}) {
        INFO(write);
        const map::Map written =
            scriptMap(std::string(write) + "if Banner() then SetState(\"BASE\", 1) else SetState(\"BASE\", 2) end\n"
                                           "if GetMetaBool(\"Buy_R_PQ01\") then SetState(\"ROSE\", 0) end\n",
                      {"BASE", "ROSE"});
        const map::ScriptStates read = readWith(written, {{"Buy_R_PQ01", 1}});
        CHECK(read.pieces.empty());
        CHECK(read.undecided == 3);
    }
}

TEST_CASE("the instructions behind a CLOSURE carry its upvalues and write no register", "[script][stage]")
{
    // CLOSURE 2 0 is followed by MOVE 0 1, which names the upvalue b and is
    // never run: the door keeps its name
    const script::LuaChunk chunk = compiled(R"(local a = "DOOR"
local b = 2
local function f() return b end
SetState(a, 1)
)");
    const std::vector<script::CallSite> calls = script::callSites(chunk);
    REQUIRE(calls.size() == 1);
    REQUIRE(calls.front().arguments.size() == 2);
    CHECK(calls.front().arguments[0].kind == script::ArgKind::String);
    CHECK(calls.front().arguments[0].text == "DOOR");
    CHECK(script::callText(calls.front()) == R"(SetState("DOOR", 1))");
}

TEST_CASE("a generic loop tests before its body runs", "[script][stage]")
{
    // TFORPREP jumps to TFORLOOP, which may end the loop at once
    const script::LuaChunk chunk = compiled(R"(for k, v in pairs(t) do SetState("DOOR", 1) end
SetState("BASE", 0)
)");
    CHECK(reachWith(chunk, {}) == std::vector<Reach>{Reach::Maybe, Reach::Always});
}

TEST_CASE("the sites of a nested function are undecided with ints", "[script][stage]")
{
    const map::Map m = scriptMap(R"(local function open() SetState("GATE", 1) end
if GetMetaInt("Buy_Gate") >= 2 then SetState("DOOR", 1) else SetState("DOOR", 2) end
)",
                                 {"GATE", "DOOR"});
    const map::ScriptStates plain = readWith(m, {});
    CHECK(plain.sites == 3);
    CHECK_FALSE(plain.stage());
    const map::ScriptStates read = readWith(m, {{"Buy_Gate", 3}});
    CHECK(read.byInts);
    CHECK(read.sites == 3);
    CHECK(read.undecided == 1);
    CHECK(read.pieces == std::map<std::string, std::set<int>>{{"DOOR", {1}}});
}

namespace {

const map::Map& tower()
{
    static const map::Map loaded = [] {
        Result<map::Map> m = map::loadMap(gameRoot() / "Maps" / "Tower" / "Tower.omp");
        REQUIRE(m);
        return std::move(*m);
    }();
    return loaded;
}

constexpr std::string_view kBuyable = "CS Buyable - OnEnd CS";

const map::ScriptStates* named(const std::vector<map::ScriptStates>& scripts, std::string_view name)
{
    const auto found =
        std::find_if(scripts.begin(), scripts.end(), [name](const map::ScriptStates& s) { return s.name == name; });
    return found == scripts.end() ? nullptr : &*found;
}

} // namespace

TEST_CASE("the Tower lays the bought blocks by the ints given", "[map][stage][game]")
{
    gameRootOrSkip();
    const map::Map& m = tower();
    const std::vector<map::ScriptStates> plain = map::stageScripts(m);
    CHECK(named(plain, kBuyable) == nullptr);

    // the throne bought at 3: the script sets it alone and becomes a stage,
    // the 15 stage scripts stay as they are
    const std::vector<map::ScriptStates> throne = map::stageScripts(m, {{"Buy_Throne", 3}});
    REQUIRE(throne.size() == plain.size() + 1);
    const map::ScriptStates* buyable = named(throne, kBuyable);
    REQUIRE(buyable != nullptr);
    CHECK(buyable->byInts);
    CHECK(buyable->pieces == std::map<std::string, std::set<int>>{{"BLOCK_025", {3}}});
    CHECK(buyable->ints.size() == 24); // 8 ints and 16 flags
    for (const map::ScriptStates& script : plain) {
        const map::ScriptStates* again = named(throne, script.name);
        REQUIRE(again != nullptr);
        CHECK(again->pieces == script.pieces);
    }
    const Result<map::StageStates> stage =
        map::stageStates(m, {"_S03_Fixed", std::string(kBuyable)}, {{"Buy_Throne", 3}});
    REQUIRE(stage);
    CHECK(stage->stateOf(33'554'446, -1) == 3); // BLOCK_025, the throne
    CHECK(stage->missingInts.size() == 23);

    // every int at 2: the eleven blocks of the 2 <= int guards, the spikes
    // wait for 5; at 5 the twelve spikes and arches too
    map::MetaInts two;
    for (const char* name : {"Buy_Butress", "Buy_Spire", "Buy_FireBowl", "Buy_Walkway", "Buy_Throne",
                             "Buy_Statue_Throne", "Buy_Statue_Walkway", "Buy_Spikes"}) {
        two[name] = 2;
    }
    CHECK(named(map::stageScripts(m, two), kBuyable)->pieces.size() == 11);
    map::MetaInts five = two;
    five["Buy_Spikes"] = 5;
    CHECK(named(map::stageScripts(m, five), kBuyable)->pieces.size() == 23);

    // the ints of a slot where nothing was bought: the script sets nothing
    map::MetaInts none = two;
    for (auto& [name, value] : none) {
        value = -1;
    }
    CHECK(named(map::stageScripts(m, none), kBuyable) == nullptr);
    CHECK(named(map::scriptStates(m, none), kBuyable)->pieces.empty());

    // the flag of the botanical garden bought: its piece and the walk planes
    // of the mistress chamber; the other flags stay open
    const std::vector<map::ScriptStates> flagged = map::stageScripts(m, {{"Buy_R_PQ01", 1}});
    const map::ScriptStates* garden = named(flagged, kBuyable);
    REQUIRE(garden != nullptr);
    CHECK(garden->pieces == std::map<std::string, std::set<int>>{{"PQ_MISTRESS_CHAMBER_WP", {1}}, {"PQ_R1_01", {0}}});
    CHECK(named(map::scriptStates(m, {{"Buy_R_PQ01", 0}}), kBuyable)->pieces.empty());
}

TEST_CASE("the Tower with two flags that both set the walk planes lays the later", "[map][stage][game]")
{
    gameRootOrSkip();
    const map::Map& m = tower();
    // the garden (Buy_R_PQ01) sets the walk planes of the mistress chamber to
    // 1, the fifth room of the velvet quarters (Buy_V_PQ05) after it to 2
    const map::MetaInts ints{{"Buy_R_PQ01", 1}, {"Buy_V_PQ05", 1}};
    const std::vector<map::ScriptStates> laid = map::stageScripts(m, ints);
    const map::ScriptStates* both = named(laid, kBuyable);
    REQUIRE(both != nullptr);
    CHECK(both->pieces ==
          std::map<std::string, std::set<int>>{{"PQ_MISTRESS_CHAMBER_WP", {2}}, {"PQ_R1_01", {0}}, {"PQ_V5_01", {0}}});
    const Result<map::StageStates> stage = map::stageStates(m, {std::string(kBuyable)}, ints);
    REQUIRE(stage);
    CHECK(stage->undecided.size() == both->undecided);
}

TEST_CASE("thcli map and thcli export take the meta ints by hand or from a slot", "[cli][stage][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::string map = file::toUtf8(root / "Maps" / "Tower" / "Tower.omp");
    const std::filesystem::path scratch = scratchFolder("th_meta_ints");
    const std::filesystem::path slot = scratch / "slot1.osg.tzf";
    REQUIRE(file::writeAll(slot, slotFile({{"Buy_Throne", 4}, {"Buy_Spikes", -1}})));
    const std::string stage = "_S03_Fixed," + std::string(kBuyable);

    const Ran byHand = dispatched({"map", map, "--stage", stage, "--ints", "Buy_Throne=3", "--json"});
    REQUIRE(byHand.code == 0);
    Result<json::Value> hand = json::parse(byHand.out);
    REQUIRE(hand);
    CHECK(hand->get("metaInts").get("Buy_Throne").asInt() == 3);
    CHECK(hand->get("stage").get("ints").get("Buy_Throne").asInt() == 3);
    CHECK(hand->get("stage").get("missingInts").asArray().size() == 23);
    CHECK_FALSE(hand->get("stage").get("undecided").asArray().empty());

    // the slot, and a pair by hand over it
    const Ran fromSlot = dispatched({"map", map, "--stage", stage, "--save-slot", file::toUtf8(slot), "--json"});
    REQUIRE(fromSlot.code == 0);
    CHECK(json::parse(fromSlot.out)->get("stage").get("ints").get("Buy_Throne").asInt() == 4);
    const Ran over = dispatched(
        {"map", map, "--stage", stage, "--save-slot", file::toUtf8(slot), "--ints", "Buy_Throne=2", "--json"});
    REQUIRE(over.code == 0);
    CHECK(json::parse(over.out)->get("stage").get("ints").get("Buy_Throne").asInt() == 2);

    // without the ints the script is no stage and is refused by its name
    const Ran refused = dispatched({"map", map, "--stage", stage});
    CHECK(refused.code == 1);
    CHECK(refused.error.find(std::string(kBuyable)) != std::string::npos);
    // a slot that is no slot, and ints that are none
    REQUIRE(file::writeAll(scratch / "slot2.osg.tzf", Bytes{1, 2, 3, 4, 5}));
    CHECK(dispatched({"map", map, "--save-slot", file::toUtf8(scratch / "slot2.osg.tzf")}).code == 1);
    CHECK(dispatched({"map", map, "--ints", "Buy_Throne"}).code == 1);
}

TEST_CASE("thcli export refuses a structure state past the states and says what reads no ints", "[cli][stage][game]")
{
    const std::string game = file::toUtf8(gameRootOrSkip());
    const std::string out = file::toUtf8(scratchFolder("th_export_stage_options"));
    const std::vector<std::string> line{
        "export", game, "--out", out, "--kind", "texture", "--search", "Green_Beetle_Color", "--dry-run"};
    const auto with = [&line](std::initializer_list<std::string> more) {
        std::vector<std::string> out = line;
        out.insert(out.end(), more);
        return dispatched(out);
    };
    for (const char* past : {"8", "-1", "99"}) {
        INFO(past);
        const Ran refused = with({"--map-structure-state", past});
        CHECK(refused.code == 1);
        CHECK(refused.error.find("--map-structure-state takes a state from 0 to 7") != std::string::npos);
    }
    CHECK(with({"--map-structure-state", "7"}).code == 0);

    // the ints of no stage: the run goes on and says that nothing reads them
    const std::string note = "warning: --map-ints and --map-save-slot give the meta ints";
    const Ran unread = with({"--map-ints", "Buy_Throne=3", "--json"});
    CHECK(unread.code == 0);
    CHECK(unread.error.find(note) != std::string::npos);
    CHECK(json::parse(unread.out));
    CHECK(with({"--map-ints", "Buy_Throne=3", "--map-stage", "_S03_Fixed"}).error.find(note) == std::string::npos);
    CHECK(with({"--map-ints", "Buy_Throne=3,Buy_Throne=4", "--map-stage", "_S03_Fixed"}).code == 1);
}
