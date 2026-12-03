// Every form of thcli that writes, run on the installation into scratch
// folders: with --json its document names each file it wrote with the size the
// file has on disk, and the same line without --json writes the same bytes and
// prints its text.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/image/png.hpp>
#include <th/video/video.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace th;
using th::test::cli::argsOf;
using th::test::cli::captured;
using th::test::cli::dispatched;
using th::test::cli::everyForm;
using th::test::cli::Ran;

namespace {

/// A line of one writing form, `{game}` and `{scratch}` standing for the
/// installation and the folder the line writes into.
struct WritingLine
{
    std::string_view form;
    std::vector<std::string_view> words;
};

constexpr std::string_view kBeetle = "{game}/Resources/Character Beetle.prp";
constexpr std::string_view kTower = "{game}/Maps/Tower/Tower.omp";
constexpr std::string_view kSystem = "{game}/Resources/System.psp";
constexpr std::string_view kObj10 = "Resources/Character Beetle.prp|[FIRE_BEETLE]OBJ\\10";
constexpr std::string_view kFern = "33554679";

const std::vector<WritingLine> kLines{
    {"extract.one", {"extract", kBeetle, "[FIRE_BEETLE]OBJ\\10", "{scratch}/obj10.bin"}},
    {"extract.all", {"extract", kBeetle, "--all", "{scratch}/all"}},
    {"texture.tga", {"texture", kBeetle, "[FIRE_BEETLE]TX\\1", "{scratch}/tx1.tga", "--mip", "2"}},
    {"texture.picture",
     {"texture", kBeetle, "[FIRE_BEETLE]TX\\0", "--picture", "{scratch}/brick.png", "--out", "{scratch}/picture.prp"}},
    {"texture.from",
     {"texture", kBeetle, "[FIRE_BEETLE]TX\\0", "--from", "{game}/Resources/Character Beetle.prp|[FIRE_BEETLE]TX\\2",
      "--out", "{scratch}/from.prp"}},
    {"texture.faces",
     {"texture", "{game}/Resources/System Content1.prp", "[REFLECTIONMAPS]TX\\3", "--cube-face", "{scratch}/brick.png",
      "--cube-face", "{scratch}/brick.png", "--cube-face", "{scratch}/brick.png", "--cube-face", "{scratch}/brick.png",
      "--cube-face", "{scratch}/brick.png", "--cube-face", "{scratch}/brick.png", "--out", "{scratch}/cube.prp"}},
    {"texture.add",
     {"texture", kBeetle, "[FIRE_BEETLE]TX\\0", "--add", "Brick.dds", "--picture", "{scratch}/brick.png", "--out",
      "{scratch}/added.prp"}},
    {"material.slot",
     {"material", kBeetle, "[FIRE_BEETLE]MAT\\0", "--slot", "colour", "--texture", "[FIRE_BEETLE]TX\\2", "--out",
      "{scratch}/slot.prp"}},
    {"video.frame", {"video", "{game}/Video/Ending_C10.bik", "--frame", "5", "{scratch}/frame5.tga"}},
    {"map.csv", {"map", kTower, "--csv", "{scratch}/tower.csv", "--root", "{game}"}},
    {"export",
     {"export", "{game}", "--out", "{scratch}/export", "--kind", "texture", "--search", "Green_Beetle_Color", "--cache",
      "{scratch}/cache"}},
    {"lab.rewrite", {"lab", "rewrite", kTower, "--out", "{scratch}/rewrite.omp"}},
    {"lab.set.record",
     {"lab", "set", "{game}", kObj10, "--field", "21", "--value", "Red_Beetle", "--out", "{scratch}/record.prp"}},
    {"lab.set.entity",
     {"lab", "set", "{game}", "Maps/Tower/Tower.omp", "--entity", kFern, "--field", "position", "--value", "1 2 3",
      "--out", "{scratch}/entity.omp"}},
    {"lab.set.walk",
     {"lab", "set", kSystem, "--walk", "70/92/#7/44", "--value", "1234", "--out", "{scratch}/walk.psp"}},
    {"lab.set.text",
     {"lab", "set", "{game}/Language/D1_MAIN.8ld", "--text", "D1_MAIN@100@10", "--language", "english", "--value",
      "Probe", "--out", "{scratch}/D1_MAIN.8ld"}},
    {"lab.copy.entity",
     {"lab", "copy", "{game}", "Maps/Tower/Tower.omp", "--entity", kFern, "--position", "300,168,230", "--out",
      "{scratch}/copy.omp"}},
    {"lab.copy.record", {"lab", "copy", "{game}", kObj10, "--out", "{scratch}/copy.prp"}},
    {"lab.remove.entity",
     {"lab", "remove", "{game}", "Maps/Tower/Tower.omp", "--entity", kFern, "--out", "{scratch}/remove.omp"}},
    {"lab.remove.record", {"lab", "remove", "{game}", kObj10, "--out", "{scratch}/remove.prp"}},
    {"lab.add",
     {"lab", "add", "{game}", "Maps/Tower/Tower.omp", "--template", "432013338", "--position", "300,168,230", "--out",
      "{scratch}/add.omp"}},
    {"script.set", {"script", kTower, "1", "--source-file", "{scratch}/gate.lua", "--out", "{scratch}/script.omp"}},
    {"mod.recipe",
     {"mod", "recipe", "Resources/System.psp", "--game", "{game}", "--set", "walk=70/92/#7/44 1234", "--out",
      "{scratch}/mod"}},
    {"mod.apply",
     {"mod", "apply", "{scratch}/mod/Resources/System.psp.recipe.json", "--game", "{game}", "--out", "{scratch}/mod2"}},
};

std::string expanded(std::string_view word, const std::filesystem::path& game, const std::filesystem::path& scratch)
{
    std::string out(word);
    for (const auto& [mark, path] :
         {std::pair{std::string("{game}"), game}, std::pair{std::string("{scratch}"), scratch}}) {
        if (const size_t at = out.find(mark); at != std::string::npos) {
            out.replace(at, mark.size(), file::toUtf8(path));
        }
    }
    return out;
}

std::vector<std::string> lineOf(const WritingLine& writing, const std::filesystem::path& game,
                                const std::filesystem::path& scratch)
{
    std::vector<std::string> line;
    for (const std::string_view word : writing.words) {
        line.push_back(expanded(word, game, scratch));
    }
    return line;
}

/// Each file the document names is there with the size it gives; a folder is
/// there with its report. The paths of the files below `scratch`.
std::vector<std::filesystem::path> checkWritten(const json::Value& document, const std::filesystem::path& scratch)
{
    std::vector<std::filesystem::path> files;
    const json::Value::Array& written = document.get("written").asArray();
    CHECK_FALSE(written.empty());
    for (const json::Value& item : written) {
        if (item.has("folder")) {
            CHECK(std::filesystem::is_directory(file::fromUtf8(item.get("folder").asString())));
            CHECK(std::filesystem::is_regular_file(file::fromUtf8(item.get("report").asString())));
            continue;
        }
        const std::filesystem::path path = file::fromUtf8(item.get("file").asString());
        INFO(item.get("file").asString());
        REQUIRE(std::filesystem::is_regular_file(path));
        CHECK(static_cast<long long>(std::filesystem::file_size(path)) == item.get("bytes").asInt(-1));
        files.push_back(path.lexically_relative(scratch));
    }
    return files;
}

/// A small PNG of four colours.
Bytes brickPng()
{
    const Bytes rgba{200, 40, 40, 255, 250, 220, 40, 255, 40, 200, 40, 255, 40, 40, 200, 255};
    Result<Bytes> png = image::encodePng(2, 2, rgba);
    REQUIRE(png);
    return std::move(*png);
}

Bytes bytesOf(const std::filesystem::path& path)
{
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data);
    return std::move(*data);
}

} // namespace

TEST_CASE("every form that writes names with --json each file it wrote, and writes the same without", "[cli][game]")
{
    const std::filesystem::path game = th::test::gameRootOrSkip();
    const std::filesystem::path asJson = th::test::scratchFolder("th_cli_write_json");
    const std::filesystem::path asText = th::test::scratchFolder("th_cli_write_text");
    // the source script.set reads, the picture texture.picture reads
    for (const std::filesystem::path& folder : {asJson, asText}) {
        REQUIRE(file::writeAll(folder / "gate.lua", asBytes("OpenGate(\"GATE_01\")\n")));
        REQUIRE(file::writeAll(folder / "brick.png", brickPng()));
    }
    // a form whose decoder this binary was built without is left out, and the case says which
    std::set<std::string_view> notHeld;
    if (!video::videoSupportAvailable()) {
        notHeld.insert("video.frame");
        WARN("left out, this binary decodes no video: video.frame");
    }
    std::set<std::string_view> covered;
    for (const WritingLine& writing : kLines) {
        if (notHeld.contains(writing.form)) {
            continue;
        }
        INFO(writing.form);
        std::vector<std::string> line = lineOf(writing, game, asJson);
        cli::Args fitted = argsOf(line);
        REQUIRE(cli::checkCall(fitted) == -1);
        CHECK(fitted.forms == std::vector<std::string_view>{writing.form});
        line.push_back("--json");
        const Ran json = dispatched(line);
        INFO(json.error);
        REQUIRE(json.code == 0);
        Result<json::Value> document = json::parse(json.out);
        REQUIRE(document);
        const std::vector<std::filesystem::path> files = checkWritten(*document, asJson);

        const Ran text = dispatched(lineOf(writing, game, asText));
        REQUIRE(text.code == 0);
        CHECK_FALSE(text.out.empty());
        CHECK_FALSE(static_cast<bool>(json::parse(text.out)));
        for (const std::filesystem::path& relative : files) {
            INFO(file::toUtf8(relative));
            CHECK(bytesOf(asText / relative) == bytesOf(asJson / relative));
        }
        covered.insert(writing.form);
    }
    std::set<std::string_view> writing;
    for (const th::test::cli::NamedForm& named : everyForm()) {
        // the server with a work folder writes through the lines of its calls, which are covered here
        if (named.form->writes && named.form->id != "serve.work" && !notHeld.contains(named.form->id)) {
            writing.insert(named.form->id);
        }
    }
    CHECK(covered == writing);
    std::filesystem::remove_all(asJson);
    std::filesystem::remove_all(asText);
}

TEST_CASE("an export with an asset it cannot write ends with 1 and its report beside error", "[cli][game]")
{
    const std::filesystem::path game = th::test::gameRootOrSkip();
    const std::filesystem::path out = th::test::scratchFolder("th_cli_write_blocked");
    // a folder stands at the path the picture of one of the two assets goes to
    std::filesystem::create_directories(out / "[FIRE_BEETLE]TX_9.png");
    std::vector<std::string> line{"export",
                                  file::toUtf8(game),
                                  "--out",
                                  file::toUtf8(out),
                                  "--kind",
                                  "texture",
                                  "--search",
                                  "Green_Beetle_Color",
                                  "--layout",
                                  "flat",
                                  "--texture-format",
                                  "png"};
    const std::string message = "1 of 2 assets could not be exported; the report names them";
    const Ran text = dispatched(line);
    CHECK(text.code == 1);
    CHECK(text.error.find("error: " + message + "\n") != std::string::npos);
    line.push_back("--json");
    const Ran asJson = dispatched(line);
    CHECK(asJson.code == 1);
    CHECK(asJson.error.find("error: " + message + "\n") != std::string::npos);
    Result<json::Value> document = json::parse(asJson.out);
    REQUIRE(document);
    CHECK(document->asObject().front().first == "error");
    CHECK(document->get("error").get("kind").asString() == "failed");
    CHECK(document->get("error").get("message").asString() == message);
    CHECK(document->get("totals").get("failed").asInt() == 1);
    CHECK(document->get("written").asArray().size() == 1);
    std::filesystem::remove_all(out);
}

TEST_CASE("the reading forms of lab take a script key and the writing ones refuse it with the walk", "[cli][game]")
{
    const std::string game = file::toUtf8(th::test::gameRootOrSkip());
    const std::filesystem::path out = th::test::scratchFolder("th_cli_script_key");
    const std::string key = "Resources/System.psp|script:70/92/1/0";
    const Ran tree = dispatched({"lab", "tree", game, key, "--depth", "1"});
    CHECK(tree.code == 0);
    CHECK(tree.out.find("(191,0,70,0)") != std::string::npos);
    const std::vector<std::vector<std::string>> writing{
        {"lab", "set", game, key, "--field", "2", "--value", "x", "--out", file::toUtf8(out / "set.psp")},
        {"lab", "copy", game, key, "--out", file::toUtf8(out / "copy.psp")},
        {"lab", "remove", game, key, "--out", file::toUtf8(out / "remove.psp")},
    };
    for (const std::vector<std::string>& line : writing) {
        INFO(line[1]);
        const Ran refused = dispatched(line);
        CHECK(refused.code == 1);
        CHECK(refused.error.find("script:70/92/1/0 names a script record of the pack") != std::string::npos);
        CHECK(refused.error.find("lab set <file> --walk 70/92/1/0/<field>:<type>") != std::string::npos);
        CHECK(refused.error.find("--walk 70/92/#<id>/<field>") != std::string::npos);
    }
    // both forms the refusal names go through
    for (const char* walk : {"70/92/1/0/2:string", "70/92/#1/2"}) {
        INFO(walk);
        const std::filesystem::path copy = out / "form.psp";
        const Ran set = dispatched({"lab", "set", game + "/Resources/System.psp", "--walk", walk, "--value", "x",
                                    "--out", file::toUtf8(copy)});
        INFO(set.error);
        CHECK(set.code == 0);
        std::filesystem::remove(copy);
    }
    CHECK(std::filesystem::is_empty(out)); // nothing written
}

TEST_CASE("script.set refuses a source that does not compile, or a quest script, and writes nothing", "[cli][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const std::filesystem::path out = th::test::scratchFolder("th_cli_script_set");
    const std::filesystem::path source = out / "broken.lua";
    REQUIRE(file::writeAll(source, asBytes("OpenGate(\"GATE_01\")\r\nx = = 2\r\n")));
    const std::string map = file::toUtf8(root / "Maps/Tower/Tower.omp");
    const Ran broken = dispatched({"script", map, "1", "--source-file", file::toUtf8(source), "--out",
                                   file::toUtf8(out / "broken.omp"), "--json"});
    CHECK(broken.code == 1);
    Result<json::Value> document = json::parse(broken.out);
    REQUIRE(document);
    CHECK(document->get("error").get("message").asString().starts_with("line 2: "));

    REQUIRE(file::writeAll(source, asBytes("x = 1")));
    const std::string system = file::toUtf8(root / "Resources/System.psp");
    const Ran quest = dispatched({"script", system, "70/99/11/1/4", "--source-file", file::toUtf8(source), "--out",
                                  file::toUtf8(out / "quest.psp")});
    CHECK(quest.code == 1);
    CHECK(quest.error.find("which copy the game reads is not known") != std::string::npos);
    CHECK(std::filesystem::directory_iterator(out)->path().filename() == "broken.lua"); // nothing but the source
}

TEST_CASE("script lists the chunks of the tower, reads one by its walk and writes a condition into a copy",
          "[cli][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const std::filesystem::path out = th::test::scratchFolder("th_cli_script_walk");
    const std::string map = file::toUtf8(root / "Maps/Tower/Tower.omp");
    const Ran listed = dispatched({"script", map, "--json"});
    REQUIRE(listed.code == 0);
    Result<json::Value> listing = json::parse(listed.out);
    REQUIRE(listing);
    CHECK(listing->get("byKind").get("map chunk").asInt() == 6);
    CHECK(listing->get("byKind").get("entity condition").asInt() == 85);
    std::string condition;
    for (const json::Value& chunk : listing->get("chunks").asArray()) {
        if (chunk.get("name").asString() == "JESTER_MINION / line 4") {
            condition = chunk.get("selector").asString();
            CHECK(chunk.get("bytecodeBytes").asInt() == 0);
            CHECK(chunk.get("lines").asInt() == 1);
        }
    }
    REQUIRE_FALSE(condition.empty());

    const Ran read = dispatched({"script", map, condition, "--json"});
    REQUIRE(read.code == 0);
    Result<json::Value> one = json::parse(read.out);
    REQUIRE(one);
    const json::Value& script = one->get("scripts").asArray().at(0);
    CHECK(script.get("kind").asString() == "entity condition");
    CHECK(script.get("sourceOnly").asBool());
    CHECK(script.get("source").asString() == "return GetQuestCompleted(\"TOWER_WIZARD2\")");

    const std::filesystem::path source = out / "condition.lua";
    REQUIRE(file::writeAll(source, asBytes("return GetQuestCompleted(\"D1_KAHN\")\r\n")));
    const Ran written = dispatched({"script", map, condition, "--source-file", file::toUtf8(source), "--out",
                                    file::toUtf8(out / "condition.omp"), "--json"});
    REQUIRE(written.code == 0);
    Result<json::Value> set = json::parse(written.out);
    REQUIRE(set);
    CHECK(set->get("place").asString() == "entity condition");
    CHECK(set->get("readBack").get("lines").asInt() == 1);
    CHECK(set->get("readBack").get("bytecodeBytes").asInt() == 0);
    const Ran again = dispatched({"script", file::toUtf8(out / "condition.omp"), condition});
    REQUIRE(again.code == 0);
    CHECK(again.out.find("return GetQuestCompleted(\"D1_KAHN\")") != std::string::npos);
    // a number names a record of item 25 alone: no chunk of the bytes stands in for it
    const Ran number = dispatched({"script", map, "9999"});
    CHECK(number.code == 1);
}

TEST_CASE("script.set refuses an --out inside the installation its map lies in", "[cli][game]")
{
    // a made-up installation holding a copy of the Tower: no test names a path
    // below the real game root as a place to write
    const std::filesystem::path game = th::test::gameRootOrSkip();
    const std::filesystem::path root = th::test::scratchInstallation("th_cli_script_inside");
    const std::filesystem::path map = root / "Maps" / "Tower" / "Tower.omp";
    std::filesystem::create_directories(map.parent_path());
    std::filesystem::copy_file(game / "Maps" / "Tower" / "Tower.omp", map);
    const std::filesystem::path source = root / "gate.lua";
    REQUIRE(file::writeAll(source, asBytes("x = 1")));
    const std::filesystem::path copy = root / "Maps" / "Tower" / "copy.omp";
    const Ran inside = dispatched(
        {"script", file::toUtf8(map), "1", "--source-file", file::toUtf8(source), "--out", file::toUtf8(copy)});
    CHECK(inside.code == 1);
    CHECK(inside.error.find("--out lies inside the game folder") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(copy));
    const Ran itself = dispatched(
        {"script", file::toUtf8(map), "1", "--source-file", file::toUtf8(source), "--out", file::toUtf8(map)});
    CHECK(itself.code == 1);
}

TEST_CASE("texture.picture refuses a cube map one picture and a file that is no picture", "[cli][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const std::filesystem::path out = th::test::scratchFolder("th_cli_texture_refused");
    REQUIRE(file::writeAll(out / "brick.png", brickPng()));
    REQUIRE(file::writeAll(out / "junk.png", asBytes("no picture")));
    const auto refused = [&](const std::string& pack, const std::string& chunk, const char* picture) {
        const Ran ran = dispatched({"texture", file::toUtf8(root / "Resources" / pack), chunk, "--picture",
                                    file::toUtf8(out / picture), "--out", file::toUtf8(out / "copy.prp")});
        CHECK(ran.code == 1);
        return ran.error;
    };
    CHECK(refused("System Content1.prp", "[REFLECTIONMAPS]TX\\1", "brick.png").find("is no cube map") !=
          std::string::npos);
    CHECK(refused("Character Beetle.prp", "[FIRE_BEETLE]TX\\0", "junk.png").find("junk.png") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(out / "copy.prp"));
}

TEST_CASE("texture.picture refuses an --out inside the installation its pack lies in", "[cli][game]")
{
    const std::filesystem::path game = th::test::gameRootOrSkip();
    const std::filesystem::path root = th::test::scratchInstallation("th_cli_texture_inside");
    const std::filesystem::path pack = root / "Resources" / "Character Beetle.prp";
    std::filesystem::copy_file(game / "Resources" / "Character Beetle.prp", pack);
    REQUIRE(file::writeAll(root / "brick.png", brickPng()));
    const std::filesystem::path copy = root / "Resources" / "copy.prp";
    const Ran inside = dispatched({"texture", file::toUtf8(pack), "[FIRE_BEETLE]TX\\0", "--picture",
                                   file::toUtf8(root / "brick.png"), "--out", file::toUtf8(copy)});
    CHECK(inside.code == 1);
    CHECK(inside.error.find("--out lies inside the game folder") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(copy));
}

TEST_CASE("a script source that starts with a byte order mark is read without it, and a refused line is named",
          "[cli][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const std::filesystem::path out = th::test::scratchFolder("th_cli_script_mark");
    // the mark Windows PowerShell 5.1 writes in front of a file of -Encoding utf8
    const std::filesystem::path marked = out / "marked.lua";
    REQUIRE(file::writeAll(marked, asBytes("\xEF\xBB\xBFOpenGate(\"GATE_01\")\r\n")));
    const std::string map = file::toUtf8(root / "Maps/Tower/Tower.omp");
    const Ran set = dispatched(
        {"script", map, "1", "--source-file", file::toUtf8(marked), "--out", file::toUtf8(out / "copy.omp")});
    INFO(set.error);
    CHECK(set.code == 0);
    const Ran recipe = dispatched({"mod", "recipe", "Maps/Tower/Tower.omp", "--game", file::toUtf8(root), "--set",
                                   "script=1 @" + file::toUtf8(marked), "--out", file::toUtf8(out / "mod")});
    INFO(recipe.error);
    CHECK(recipe.code == 0);

    const std::filesystem::path broken = out / "broken.lua";
    REQUIRE(file::writeAll(broken, asBytes("x = = 2\r\n")));
    const Ran refused = dispatched({"mod", "recipe", "Maps/Tower/Tower.omp", "--game", file::toUtf8(root), "--set",
                                    "script=1 @" + file::toUtf8(broken), "--out", file::toUtf8(out / "refused")});
    CHECK(refused.code == 1);
    CHECK(refused.error.find("--set 1 (script=1): line 1: ") != std::string::npos);
}
