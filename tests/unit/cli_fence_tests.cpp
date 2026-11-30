// The folders hold where a file is opened: a line of thcli told its fence by
// the environment writes nothing outside the folder to write and reads nothing
// outside the folders to read, whatever value names the file (a default
// folder, a line of --set, a record of lab); and thcli serve tells it to the
// line of every call. The game is read only; every place written is a scratch
// folder.

#include "child_line.hpp"
#include "test_env.hpp"

#include <th/core/fence.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

using namespace th;

#if defined(_WIN32)

namespace {

constexpr const char* kPack = "Resources\\Character Beetle.prp";
constexpr const char* kMaterial = "[FIRE_BEETLE]MAT\\0";

/// thcli beside the tests; the case is skipped when it is not there.
std::filesystem::path thcliOrSkip()
{
    const Result<std::filesystem::path> own = cli::ownExecutable();
    REQUIRE(own);
    const std::filesystem::path thcli = own->parent_path() / "thcli.exe";
    if (!std::filesystem::exists(thcli)) {
        SKIP("no thcli.exe beside the tests");
    }
    return thcli;
}

/// The variables of the fence in the environment the children of this process
/// inherit, for the length of a case.
class FencedChildren
{
public:
    FencedChildren(const std::filesystem::path& read, const std::filesystem::path& write)
    {
        SetEnvironmentVariableW(L"TH_READ_FOLDERS", read.c_str());
        SetEnvironmentVariableW(L"TH_WRITE_FOLDER", write.c_str());
    }
    ~FencedChildren()
    {
        SetEnvironmentVariableW(L"TH_READ_FOLDERS", nullptr);
        SetEnvironmentVariableW(L"TH_WRITE_FOLDER", nullptr);
    }
    FencedChildren(const FencedChildren&) = delete;
    FencedChildren& operator=(const FencedChildren&) = delete;
};

/// A line of thcli run as a child in `folder`: its exit code and the message
/// of its error document.
std::pair<long long, std::string> fencedLine(const std::filesystem::path& thcli, std::vector<std::string> words,
                                             const std::filesystem::path& folder)
{
    words.push_back("--json");
    const std::atomic<bool> stop{false};
    cli::ChildLimits limits;
    limits.folder = folder;
    Result<cli::ChildRun> run = cli::runChild(thcli, words, limits, stop);
    REQUIRE(run);
    Result<json::Value> document = json::parse(run->out);
    INFO(run->out);
    REQUIRE(document);
    return {run->code, document->get("error").get("message").asString("")};
}

/// The replies of thcli serve to `requests`, run with `arguments` from the
/// folder `stand`, one line each.
std::vector<json::Value> servedReplies(const std::filesystem::path& thcli, const std::vector<std::wstring>& arguments,
                                       const std::vector<json::Value>& requests, const std::filesystem::path& stand)
{
    const std::filesystem::path talk = th::test::scratchFolder("th_fence_talk");
    {
        std::ofstream in(talk / "in.txt", std::ios::binary);
        for (const json::Value& request : requests) {
            in << json::stringify(request, false) << "\n";
        }
    }
    std::wstring command = L"\"cd /d \"" + stand.wstring() + L"\" && \"" + thcli.wstring() + L"\" serve";
    for (const std::wstring& argument : arguments) {
        command += L" \"" + argument + L"\"";
    }
    command += L" < \"" + (talk / "in.txt").wstring() + L"\" > \"" + (talk / "out.txt").wstring() + L"\" 2> \"" +
               (talk / "err.txt").wstring() + L"\"\"";
    CHECK(_wsystem(command.c_str()) == 0);
    std::ifstream out(talk / "out.txt", std::ios::binary);
    std::vector<json::Value> replies;
    for (std::string line; std::getline(out, line);) {
        Result<json::Value> reply = json::parse(line);
        INFO(line);
        REQUIRE(reply);
        replies.push_back(*reply);
    }
    return replies;
}

json::Value toolCall(int id, std::string_view tool, json::Value arguments)
{
    json::Value params = json::Value::object();
    params.set("name", tool);
    params.set("arguments", std::move(arguments));
    json::Value request = json::Value::object();
    request.set("jsonrpc", "2.0");
    request.set("id", id);
    request.set("method", "tools/call");
    request.set("params", std::move(params));
    return request;
}

json::Value initialize()
{
    Result<json::Value> request =
        json::parse(R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})");
    REQUIRE(request);
    return *request;
}

/// The reply with that id; a refusal of the server comes back before the calls
/// that wait in the queue.
json::Value replyTo(const std::vector<json::Value>& replies, int id)
{
    for (const json::Value& reply : replies) {
        if (reply.get("id").isNumber() && reply.get("id").asInt() == id) {
            return reply;
        }
    }
    FAIL("no reply to " << id);
    return {};
}

/// The error document in the text of the reply to a call.
json::Value errorOf(const json::Value& reply)
{
    CHECK(reply.get("result").get("isError").asBool());
    Result<json::Value> text = json::parse(reply.get("result").get("content").asArray().front().get("text").asString());
    REQUIRE(text);
    return text->get("error");
}

/// The scratch folders of a case: work, outside (a copy of a pack and a text
/// there), and stand (where the server stands).
struct Scratch
{
    std::filesystem::path work = th::test::scratchFolder("th_fence_work");
    std::filesystem::path outside = th::test::scratchFolder("th_fence_outside_cli");
    std::filesystem::path stand = th::test::scratchFolder("th_fence_stand");
};

} // namespace

TEST_CASE("a fenced line writes nothing outside its folder to write and reads nothing outside", "[cli][game]")
{
    const std::filesystem::path game = th::test::gameRootOrSkip();
    const std::filesystem::path thcli = thcliOrSkip();
    const Scratch scratch;
    REQUIRE(std::filesystem::copy_file(game / kPack, scratch.outside / "o.prp"));
    REQUIRE(file::writeAll(scratch.outside / "secret.txt", asBytes("a text outside")));
    const FencedChildren fence(game, scratch.work);
    // a write to a default place: the chunk as a file name in the current folder
    const auto [extracted, extractError] =
        fencedLine(thcli, {"extract", file::toUtf8(game / kPack), "[FIRE_BEETLE]TX\\1"}, scratch.stand);
    CHECK(extracted == 1);
    CHECK(extractError.find("TH_WRITE_FOLDER") != std::string::npos);
    CHECK(std::filesystem::is_empty(scratch.stand));
    // a read through a line of --set
    const auto [recipe, recipeError] =
        fencedLine(thcli,
                   {"mod", "recipe", file::toUtf8(game / kPack), "--game", file::toUtf8(game), "--set",
                    std::string("record=") + kMaterial + " 21 @" + file::toUtf8(scratch.outside / "secret.txt"),
                    "--out", file::toUtf8(scratch.work / "mod")},
                   scratch.work);
    CHECK(recipe == 1);
    CHECK(recipeError.find("TH_READ_FOLDERS") != std::string::npos);
    // a read through <file>|<chunk>, by the full path and by dots from the game root
    for (const std::string& record : {file::toUtf8(scratch.outside / "o.prp") + "|" + kMaterial,
                                      "..\\..\\..\\..\\..\\..\\..\\..\\" +
                                          file::toUtf8(scratch.outside.relative_path() / "o.prp") + "|" + kMaterial}) {
        INFO(record);
        const auto [tree, treeError] = fencedLine(thcli, {"lab", "tree", file::toUtf8(game), record}, scratch.work);
        CHECK(tree == 1);
        CHECK(treeError.find("TH_READ_FOLDERS") != std::string::npos);
    }
    CHECK(std::filesystem::is_empty(scratch.stand));
    CHECK(std::filesystem::is_empty(scratch.work));
}

TEST_CASE("thcli serve tells the line of every call its fence", "[cli][game]")
{
    const std::filesystem::path game = th::test::gameRootOrSkip();
    const std::filesystem::path thcli = thcliOrSkip();
    const Scratch scratch;
    REQUIRE(std::filesystem::copy_file(game / kPack, scratch.outside / "o.prp"));
    REQUIRE(file::writeAll(scratch.outside / "secret.txt", asBytes("a text outside")));
    json::Value extract = json::Value::object();
    extract.set("pack", "game:Resources/Character Beetle.prp");
    extract.set("chunk", "[FIRE_BEETLE]TX\\1");
    json::Value recipe = json::Value::object();
    recipe.set("file", "Resources/Character Beetle.prp");
    json::Value lines = json::Value::array();
    lines.push(std::string("record=") + kMaterial + " 21 @" + file::toUtf8(scratch.outside / "secret.txt"));
    recipe.set("set", std::move(lines));
    recipe.set("out", "work:mod");
    json::Value tree = json::Value::object();
    tree.set("record", file::toUtf8(scratch.outside / "o.prp") + "|" + kMaterial);
    // a copy one call writes, named by the next as work:
    json::Value rewrite = json::Value::object();
    rewrite.set("file", "game:Resources/Character Beetle.prp");
    rewrite.set("out", "work:w.prp");
    json::Value copy = json::Value::object();
    copy.set("record", std::string("work:w.prp|") + kMaterial);
    const std::vector<json::Value> replies =
        servedReplies(thcli, {game.wstring(), L"--work", scratch.work.wstring()},
                      {initialize(), toolCall(1, "extract_one", extract), toolCall(2, "mod_recipe", recipe),
                       toolCall(3, "lab_tree_record", tree), toolCall(4, "lab_rewrite", rewrite),
                       toolCall(5, "lab_tree_record", copy)},
                      scratch.stand);
    REQUIRE(replies.size() == 6);
    // out is required of a tool: no default place is written
    CHECK(errorOf(replyTo(replies, 1)).get("kind").asString() == "arguments");
    CHECK(errorOf(replyTo(replies, 1)).get("message").asString() == "the call needs out");
    const std::string read = errorOf(replyTo(replies, 2)).get("message").asString();
    CHECK(read.find("TH_READ_FOLDERS") != std::string::npos);
    CHECK(json::stringify(replyTo(replies, 2)).find("a text outside") == std::string::npos);
    CHECK(errorOf(replyTo(replies, 3)).get("kind").asString() == "path");
    CHECK_FALSE(replyTo(replies, 4).get("result").get("isError").asBool());
    CHECK_FALSE(replyTo(replies, 5).get("result").get("isError").asBool());
    CHECK(std::filesystem::is_empty(scratch.stand));
    CHECK(std::filesystem::exists(scratch.work / "w.prp"));
}

TEST_CASE("thcli serve starts the line of a call in its work folder", "[cli][game]")
{
    const std::filesystem::path game = th::test::gameRootOrSkip();
    const std::filesystem::path thcli = thcliOrSkip();
    const Scratch scratch;
    REQUIRE(file::writeAll(scratch.work / "name.txt", asBytes("Blue")));
    REQUIRE(file::writeAll(scratch.stand / "name.txt", asBytes("Green")));
    // a relative file of a line of --set is no path of the call: the line reads it below its own folder
    json::Value recipe = json::Value::object();
    recipe.set("file", "Resources/Character Beetle.prp");
    json::Value lines = json::Value::array();
    lines.push(std::string("record=") + kMaterial + " 21 @name.txt");
    recipe.set("set", std::move(lines));
    recipe.set("out", "work:mod");
    const std::vector<json::Value> replies =
        servedReplies(thcli, {game.wstring(), L"--work", scratch.work.wstring()},
                      {initialize(), toolCall(1, "mod_recipe", recipe)}, scratch.stand);
    REQUIRE(replies.size() == 2);
    const json::Value result = replyTo(replies, 1).get("result");
    INFO(json::stringify(result));
    CHECK_FALSE(result.get("isError").asBool());
    // the value the recipe keeps is the text of the file below the work folder
    const Result<Bytes> kept = file::readAll(scratch.work / "mod" / "Resources" / "Character Beetle.prp.recipe.json");
    REQUIRE(kept);
    const Result<json::Value> edits = json::parse(asText(*kept));
    REQUIRE(edits);
    REQUIRE(edits->get("edits").size() == 1);
    CHECK(edits->get("edits").asArray().front().get("value").asString() == "Blue");
}

#endif
