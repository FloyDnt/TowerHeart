// A script of a map or of a pack changed through its edit session: the
// request names the script as `thcli script` does and carries the source,
// which is compiled and written as one step; the refusals leave the session
// as it was, and undo, redo and the replay of a recipe give the same bytes.

#include "edit_builders.hpp"
#include "map_builders.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/lab/edit_line.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/script_edit.hpp>
#include <th/map/map.hpp>
#include <th/script/compile.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

constexpr const char* kMap = "Maps/Test/Scripts.omp";
constexpr const char* kPack = "Resources/Script Pack.prp";

constexpr const char* kGateSource = "SetMetaBool(\"D1_SUB1_C_GATE\", true)\nOpenGate(\"GATE_01\")";
constexpr const char* kOtherSource = "local who = GetTargetAlias()\nKill(who)";

Bytes u32Of(u32 value)
{
    ByteWriter w;
    w.u32v(value);
    return w.take();
}

/// A block {20 name, 21 lines, 22 size, 23 byte code} of `source`; no name
/// when `name` is empty.
RuleList blockOf(std::string_view name, std::string_view source)
{
    const script::Compiled code = script::compile(source);
    REQUIRE(code);
    Result<Bytes> lines = lab::sourceLinesBytes(lab::sourceLines(source));
    REQUIRE(lines);
    RuleList block;
    if (!name.empty()) {
        block.add(20, nulString(name));
    }
    block.add(21, *lines);
    block.add(22, u32Of(static_cast<u32>(code->size())));
    block.add(23, *code);
    return block;
}

/// A script record (149,0,0,4) of item 25 of a map.
Bytes scriptRecord(u32 id, std::string_view name, std::string_view source)
{
    RuleList fields;
    fields.add(10, u32Of(id));
    fields.addList(30, blockOf(name, source));
    return recordOf({149, 0, 0, 4}, fields);
}

Bytes scriptMap()
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21, maps::groupsBlock({{"BASE", {maps::entityRecord(70, 11, Vec3{10.0f, 1.0f, 20.0f}, 0)}}}));
    maps::addStartCamera(main);
    main.add(25, maps::wrapped({scriptRecord(1, "c_open_gate", kGateSource), scriptRecord(2, "kill_who", kOtherSource),
                                scriptRecord(3, "kill_who", kOtherSource)}));
    return maps::mapFileOf(main);
}

/// A pack with one template that keeps its script in field 39.
Bytes scriptPack()
{
    RuleList fields;
    fields.add(20, nulString("[15]0\\0"));
    fields.add(21, nulString("Gate Lever"));
    fields.add(22, u32Of(0x00400000u));
    fields.addList(39, blockOf("", kGateSource));
    RuleList records;
    records.add(0, recordOf({55, 32, 70, 0}, fields));
    RuleList wrapper;
    wrapper.addList(1, records);
    RuleList ns;
    ns.add(20, nulString("15"));
    ns.addList(21, wrapper);
    RuleList top;
    top.add(19, u32Of(1));
    top.add(20, u32Of(1));
    top.add(22, nulString("Script Pack"));
    top.addList(23, ns);
    return packBytes(top, "Script Pack");
}

lab::EditRequest scriptRequest(std::string name, std::string source)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Script;
    request.script = std::move(name);
    request.value.text = std::move(source);
    return request;
}

Bytes bytesOf(const lab::EditSession& session)
{
    return Bytes(session.bytes().begin(), session.bytes().end());
}

/// The chunk and the stored source the file holds for `name`.
struct ReadBack
{
    Bytes code;
    std::optional<std::string> stored;
};

ReadBack readBack(const lab::EditSession& session, std::string_view name)
{
    Result<lab::FileScript> found = lab::findScript(session.file(), name);
    REQUIRE(found);
    const ByteSpan code = session.bytes().subspan(static_cast<size_t>(found->bytecode.offset),
                                                  static_cast<size_t>(found->bytecode.size()));
    return ReadBack{Bytes(code.begin(), code.end()), found->stored};
}

} // namespace

TEST_CASE("a script request compiles the source and writes the chunk, its size and its lines", "[script][edit]")
{
    lab::EditSession session = sessionOf(scriptMap(), kMap);
    const std::string source = std::string(kGateSource) + "\nSetMetaInt(\"TH_COUNT\", 3)";
    Result<lab::SessionEdit> edit = session.apply(scriptRequest("C_OPEN_GATE", source));
    REQUIRE(edit);
    CHECK(edit->label() == "script C_OPEN_GATE");
    CHECK(edit->className == "map record");
    const ReadBack after = readBack(session, "c_open_gate");
    const script::Compiled expected = script::compile(source);
    REQUIRE(expected);
    CHECK(after.code == *expected);
    CHECK(after.stored == std::optional<std::string>(source));
    REQUIRE(edit->result.recomputed.size() == 2);
    CHECK(edit->result.recomputed[1] == "30/21 2 -> 3 lines");

    // the map reader sees the new chunk and the other scripts as they were
    Result<map::Map> parsed = map::parseMap(session.bytes(), kMap);
    REQUIRE(parsed);
    REQUIRE(parsed->scripts.size() == 3);
    CHECK(parsed->scripts[0].bytecode == *expected);
    CHECK(parsed->scripts[0].source == source);
    CHECK(parsed->scripts[1].source == kOtherSource);
}

TEST_CASE("a script request names the script by number and a record of a pack by chunk or name", "[script][edit]")
{
    lab::EditSession map = sessionOf(scriptMap(), kMap);
    REQUIRE(map.apply(scriptRequest("1", "Kill(\"A\")")));
    CHECK(readBack(map, "1").stored == std::optional<std::string>("Kill(\"A\")"));

    lab::EditSession pack = sessionOf(scriptPack(), kPack);
    REQUIRE(pack.apply(scriptRequest("gate lever", "OpenGate(\"GATE_02\")")));
    CHECK(pack.edits().back().className == "template");
    REQUIRE(pack.apply(scriptRequest("[15]0\\0", "OpenGate(\"GATE_03\")")));
    const ReadBack after = readBack(pack, "[15]0\\0");
    const script::Compiled expected = script::compile("OpenGate(\"GATE_03\")");
    REQUIRE(expected);
    CHECK(after.code == *expected);
    CHECK(after.stored == std::optional<std::string>("OpenGate(\"GATE_03\")"));
    // the payload size of the pack follows the top list
    u32 payload = 0;
    std::memcpy(&payload, pack.bytes().data() + 12, 4);
    CHECK(payload == pack.bytes().size() - 192);
}

TEST_CASE("a script request is refused with its line and leaves the session as it was", "[script][edit]")
{
    lab::EditSession session = sessionOf(scriptMap(), kMap);
    const Bytes before = bytesOf(session);
    struct Refusal
    {
        lab::EditRequest request;
        std::string says;
    };
    const Refusal refusals[] = {
        {scriptRequest("c_open_gate", "x = 1\ny = = 2"), "line 2: "},
        {scriptRequest("c_open_gate", "x = 1\nShow(\"\xE2\x86\x90\")"), "line 2: the character U+2190"},
        {scriptRequest("no_such_script", "x = 1"), "no script of the map answers to no_such_script"},
        {scriptRequest("kill_who", "x = 1"), "2 records answer to kill_who"},
        {scriptRequest("7", "x = 1"), "no script of the map answers to 7"},
    };
    for (const Refusal& refusal : refusals) {
        INFO(refusal.request.script << ": " << refusal.request.value.text);
        Result<lab::SessionEdit> edit = session.apply(refusal.request);
        REQUIRE_FALSE(edit);
        CHECK(edit.error().message.find(refusal.says) != std::string::npos);
        CHECK(bytesOf(session) == before);
        CHECK_FALSE(session.canUndo());
    }
    // a record of a pack that holds two chunks is named with #<n>
    RuleList fields;
    fields.add(20, nulString("[15]0\\0"));
    fields.addList(115, RuleList().addList(13, blockOf("", "a = 1")).addList(14, blockOf("", "b = 2")));
    RuleList records;
    records.add(0, recordOf({40, 64, 70, 0}, fields));
    RuleList ns;
    ns.add(20, nulString("15"));
    ns.addList(21, RuleList().addList(1, records));
    RuleList top;
    top.add(20, u32Of(1));
    top.addList(23, ns);
    lab::EditSession pack = sessionOf(packBytes(top, "Two Chunks"), kPack);
    Result<lab::SessionEdit> both = pack.apply(scriptRequest("[15]0\\0", "c = 3"));
    REQUIRE_FALSE(both);
    CHECK(both.error().message.find("holds 2 chunks: name one with #0 to #1") != std::string::npos);
    REQUIRE(pack.apply(scriptRequest("[15]0\\0#1", "c = 3")));
    CHECK(readBack(pack, "[15]0\\0#0").stored == std::optional<std::string>("a = 1"));
    CHECK(readBack(pack, "[15]0\\0#1").stored == std::optional<std::string>("c = 3"));
}

TEST_CASE("a script of a place that is not written is refused by name", "[script][edit]")
{
    CHECK(lab::scriptPlaceRefusal(lab::ScriptPlace::MapRecord) == std::nullopt);
    CHECK(lab::scriptPlaceRefusal(lab::ScriptPlace::Template) == std::nullopt);
    CHECK(lab::scriptPlaceRefusal(lab::ScriptPlace::Buyable) == std::nullopt);
    CHECK(lab::scriptPlaceRefusal(lab::ScriptPlace::DebugCommand) == std::nullopt);
    const std::optional<std::string> quests = lab::scriptPlaceRefusal(lab::ScriptPlace::QuestCopy);
    REQUIRE(quests);
    CHECK(quests->find("which copy the game reads is not known") != std::string::npos);
    // the quest file is a bare list: no script of it is named
    RuleList quest;
    quest.add(48, blockOf("", "x = 1").build());
    RuleList file;
    file.add(10, u32Of(99));
    file.addList(1, RuleList().add(0, recordOf({92, 0, 70, 0}, quest)));
    lab::EditSession quests2 = sessionOf(file.build(), "Resources/System_Quests.spf");
    Result<lab::SessionEdit> refused = quests2.apply(scriptRequest("0", "x = 2"));
    REQUIRE_FALSE(refused);
}

TEST_CASE("undo, redo and the replay of a recipe give the bytes of a script request", "[script][edit]")
{
    const std::filesystem::path root = scratchFolder("th_script_edit");
    gameWith(root, kMap, scriptMap());
    lab::EditSession session = sessionOf(scriptMap(), kMap);
    const Bytes original = bytesOf(session);
    REQUIRE(session.apply(scriptRequest("c_open_gate", "OpenGate(\"GATE_09\")\r\nKill(\"B\")")));
    REQUIRE(session.apply(scriptRequest("1", "Kill(\"C\")")));
    const Bytes edited = bytesOf(session);
    CHECK(readBack(session, "c_open_gate").stored == std::optional<std::string>("OpenGate(\"GATE_09\")\nKill(\"B\")"));

    REQUIRE(session.undo());
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == original);
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    CHECK(bytesOf(session) == edited);

    Result<json::Value> recipe = lab::recipeOf(session);
    REQUIRE(recipe);
    CHECK(recipe->get("edits").asArray().front().get("script").asString() == "c_open_gate");
    Result<lab::EditSession> replayed = lab::applyRecipe(*recipe, {root});
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == edited);

    // the edit line takes the source from a file, Windows-1252 or UTF-8
    const std::filesystem::path source = root / "gate.lua";
    REQUIRE(file::writeAll(source, Bytes{'S', 'h', 'o', 'w', '(', '"', 0x92, '"', ')'}));
    Result<lab::EditRequest> line = lab::parseEditRequest("script=c_open_gate @" + file::toUtf8(source));
    REQUIRE(line);
    CHECK(line->kind == lab::EditRequest::Kind::Script);
    CHECK(line->value.text == "Show(\"\xE2\x80\x99\")");
    REQUIRE(session.apply(*line));
    const script::Compiled expected = script::compile("Show(\"\xE2\x80\x99\")");
    REQUIRE(expected);
    CHECK(readBack(session, "c_open_gate").code == *expected);

    // a byte order mark in front of the file is no part of the source
    REQUIRE(file::writeAll(source, asBytes("\xEF\xBB\xBFShow(\"\xE2\x80\x99\")")));
    Result<lab::EditRequest> marked = lab::parseEditRequest("script=c_open_gate @" + file::toUtf8(source));
    REQUIRE(marked);
    CHECK(marked->value.text == "Show(\"\xE2\x80\x99\")");
    CHECK(lab::lineHead(*marked) == "script=c_open_gate");
}

TEST_CASE("a script of SlaveCamp and of System.psp written and taken back", "[script][edit][game]")
{
    const std::filesystem::path root = test::gameRootOrSkip();
    for (const char* relative : {"Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp", "Resources/System.psp"}) {
        Result<Bytes> data = file::readAll(root / file::fromUtf8(relative));
        REQUIRE(data);
        lab::EditSession session = sessionOf(*data, relative);
        const bool map = session.file().kind == container::FileKind::MapFile;
        const std::string name = map ? "c_open_gate" : "70/92/1/0#1";
        const std::string source = "GotoCutSceneEvent(\"TH_SCRIPT_EDIT\")";
        INFO(relative << " " << name);
        Result<lab::SessionEdit> edit = session.apply(scriptRequest(name, source));
        REQUIRE(edit);
        const ReadBack after = readBack(session, name);
        CHECK(after.code == *script::compile(source));
        CHECK(after.stored == std::optional<std::string>(source));
        REQUIRE(session.undo());
        CHECK(bytesOf(session) == *data);
        if (map) {
            continue;
        }
        // the copy of the quest file in the campaign item is refused by name
        const std::vector<lab::FileScript> scripts = lab::scriptsOf(session.file());
        const auto quest = std::find_if(scripts.begin(), scripts.end(), [](const lab::FileScript& s) {
            return s.place == lab::ScriptPlace::QuestCopy;
        });
        REQUIRE(quest != scripts.end());
        Result<lab::SessionEdit> refused = session.apply(scriptRequest(quest->name, source));
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message.find("is a script of a quest copy") != std::string::npos);
    }
}

namespace {

/// The script map with a script of the map itself, item 36, and a spawner
/// GUARD whose line 1 waits for a condition.
Bytes walkMap()
{
    ListBuilder main;
    main.add(20, maps::terrainBlock());
    main.add(21,
             maps::groupsBlock({{"BASE",
                                 {maps::entityRecord(70, 11, Vec3{10.0f, 1.0f, 20.0f}, 0),
                                  maps::spawnerRecord(0x02000010u, "GUARD",
                                                      {{"T@1@10", ""}, {"T@1@20", "return GetGlobalBool(\"A\")"}})}}}));
    maps::addStartCamera(main);
    main.add(25, maps::wrapped({scriptRecord(1, "c_open_gate", kGateSource)}));
    main.add(36, blockOf("", kOtherSource).build());
    return maps::mapFileOf(main);
}

constexpr const char* kItem36 = "scripts36";
constexpr const char* kGuardLine = "21/20/#'BASE'/32/#'GUARD'/49/#@1/20/25";

} // namespace

TEST_CASE("a script request names a chunk of the map itself and a condition by the walk to their block",
          "[script][edit]")
{
    lab::EditSession session = sessionOf(walkMap(), kMap);
    const std::vector<lab::FileScript> listed = lab::scriptsOf(session.file());
    REQUIRE(listed.size() == 3);
    CHECK(listed[1].name == "item 36");
    CHECK(listed[1].selector == kItem36);
    CHECK(listed[2].name == "GUARD / line 1");
    CHECK(listed[2].selector == kGuardLine);
    CHECK(listed[2].entity == 0x02000010u);

    Result<lab::SessionEdit> chunk = session.apply(scriptRequest(kItem36, "Kill(\"B\")\nKill(\"C\")"));
    REQUIRE(chunk);
    CHECK(chunk->label() == "script item 36");
    CHECK(chunk->className == "map chunk");
    REQUIRE(chunk->result.recomputed.size() == 2);
    CHECK(chunk->result.recomputed[0].rfind("36/22 ", 0) == 0);
    CHECK(chunk->result.recomputed[1] == "36/21 2 -> 2 lines");
    CHECK(readBack(session, kItem36).code == *script::compile("Kill(\"B\")\nKill(\"C\")"));

    Result<lab::SessionEdit> condition =
        session.apply(scriptRequest(kGuardLine, "if GetGlobalBool(\"B\") then\n  return true\nend\nreturn false"));
    REQUIRE(condition);
    CHECK(condition->label() == "script GUARD / line 1");
    CHECK(condition->className == "entity condition");
    CHECK(condition->result.oldValue == "1 lines of source");
    CHECK(condition->result.newValue == "4 lines of source");
    CHECK(condition->result.recomputed.empty());
    Result<map::Map> parsed = map::parseMap(session.bytes(), kMap);
    REQUIRE(parsed);
    CHECK(parsed->groups[0].entities[1].lines[1].condition ==
          "if GetGlobalBool(\"B\") then\n  return true\nend\nreturn false");
    CHECK(parsed->groups[0].entities[1].lines[0].condition.empty());

    // a condition that is no Lua is refused and leaves the session as it was
    const Bytes before = bytesOf(session);
    Result<lab::SessionEdit> broken = session.apply(scriptRequest(kGuardLine, "return = true"));
    REQUIRE_FALSE(broken);
    CHECK(broken.error().message.rfind("line 1: ", 0) == 0);
    CHECK(bytesOf(session) == before);
}

TEST_CASE("undo, redo, the recipe and the edit line take a script named by a walk", "[script][edit]")
{
    const std::filesystem::path root = scratchFolder("th_script_walk_edit");
    gameWith(root, kMap, walkMap());
    lab::EditSession session = sessionOf(walkMap(), kMap);
    const Bytes original = bytesOf(session);
    REQUIRE(session.apply(scriptRequest(kItem36, "Kill(\"D\")")));
    // a walk with a quoted name holding a space stays one word of the line
    Result<lab::EditRequest> line =
        lab::parseEditRequest(std::string("script=") + kGuardLine + " return GetGlobalBool(\"C D\")");
    REQUIRE(line);
    CHECK(line->script == kGuardLine);
    CHECK(line->value.text == "return GetGlobalBool(\"C D\")");
    REQUIRE(session.apply(*line));
    const Bytes edited = bytesOf(session);
    REQUIRE(session.undo());
    REQUIRE(session.undo());
    CHECK(bytesOf(session) == original);
    REQUIRE(session.redo());
    REQUIRE(session.redo());
    CHECK(bytesOf(session) == edited);

    Result<json::Value> recipe = lab::recipeOf(session);
    REQUIRE(recipe);
    CHECK(recipe->get("edits").asArray().at(0).get("script").asString() == kItem36);
    CHECK(recipe->get("edits").asArray().at(1).get("script").asString() == kGuardLine);
    Result<lab::EditSession> replayed = lab::applyRecipe(*recipe, {root});
    REQUIRE(replayed);
    CHECK(bytesOf(*replayed) == edited);
}
