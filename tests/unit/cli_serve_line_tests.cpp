// The line a call of a tool runs: the properties turned into the words of the
// command line by its rules, the line fitting the form of the tool, and the
// paths resolved and held to the folders of the server, on a scratch
// installation.

#include "cli_builders.hpp"
#include "serve_line.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
// clang-format off
#include <windows.h>
#include <winioctl.h>
// clang-format on
#endif

using namespace th;
using th::test::cli::argsOf;
using th::test::cli::captured;

namespace {

/// A scratch installation, a work folder and a folder to read beside it.
struct Folders
{
    cli::ServeFolders folders;
    std::filesystem::path outside;
};

Folders scratchFolders(const std::string& name)
{
    const std::filesystem::path game = th::test::scratchInstallation("th_serve_" + name + "_game");
    const std::filesystem::path work = th::test::scratchFolder("th_serve_" + name + "_work");
    const std::filesystem::path read = th::test::scratchFolder("th_serve_" + name + "_read");
    const std::filesystem::path outside = th::test::scratchFolder("th_serve_" + name + "_outside");
    Result<cli::ServeFolders> folders = cli::serveFolders(game, work, {read});
    REQUIRE(folders);
    return {*folders, outside};
}

const cli::Tool& toolNamed(const std::vector<cli::Tool>& tools, std::string_view name)
{
    const auto found =
        std::find_if(tools.begin(), tools.end(), [name](const cli::Tool& tool) { return tool.name == name; });
    REQUIRE(found != tools.end());
    return *found;
}

json::Value objectOf(std::string_view text)
{
    Result<json::Value> value = json::parse(text);
    REQUIRE(value);
    return *value;
}

/// The line of a call that has to be taken; it fits the form of its tool.
std::vector<std::string> lineOf(const cli::Tool& tool, std::string_view arguments, const cli::ServeFolders& folders)
{
    Result<std::vector<std::string>> line = cli::lineOfCall(tool, objectOf(arguments), folders);
    INFO(tool.name << " " << arguments << ": " << (line ? std::string() : line.error().message));
    REQUIRE(line);
    cli::Args args = argsOf(*line);
    int refused = -1;
    const std::string error = captured(stderr, "serve_line_check.txt", [&] { refused = cli::checkCall(args); });
    INFO(error);
    CHECK(refused == -1);
    CHECK(args.forms == std::vector<std::string_view>{tool.form->id});
    return *line;
}

/// The refusal of a call, which has to be one of that fault.
std::string refused(const cli::Tool& tool, std::string_view arguments, const cli::ServeFolders& folders,
                    cli::CallFault fault)
{
    Result<std::vector<std::string>> line = cli::lineOfCall(tool, objectOf(arguments), folders);
    INFO(tool.name << " " << arguments);
    REQUIRE_FALSE(line);
    CHECK(line.error().code == static_cast<int>(fault));
    return line.error().message;
}

/// A path as the line spells it: UTF-8, the separators of the system.
std::string pathText(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

#if defined(_WIN32)
/// A junction at `link` (a new folder) that leads to the folder `target`: a
/// mount point, which needs no privilege. Its reparse data: the tag, the
/// length of what follows, then the offsets and lengths of the substitute and
/// the print name in bytes, and both names, each closed by a NUL.
bool makeJunction(const std::filesystem::path& link, const std::filesystem::path& target)
{
    if (!CreateDirectoryW(link.c_str(), nullptr)) {
        return false;
    }
    const std::wstring substitute = L"\\??\\" + target.wstring();
    const std::wstring print = target.wstring();
    const auto bytes = [](const std::wstring& text) { return static_cast<WORD>(text.size() * sizeof(wchar_t)); };
    std::vector<std::uint8_t> data(16 + bytes(substitute) + bytes(print) + 2 * sizeof(wchar_t));
    const auto put = [&data](size_t at, WORD value) { std::memcpy(data.data() + at, &value, sizeof value); };
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    std::memcpy(data.data(), &tag, sizeof tag);
    put(4, static_cast<WORD>(data.size() - 8));
    put(8, 0);
    put(10, bytes(substitute));
    put(12, static_cast<WORD>(bytes(substitute) + sizeof(wchar_t)));
    put(14, bytes(print));
    std::memcpy(data.data() + 16, substitute.c_str(), bytes(substitute) + sizeof(wchar_t));
    std::memcpy(data.data() + 16 + bytes(substitute) + sizeof(wchar_t), print.c_str(), bytes(print) + sizeof(wchar_t));
    const HANDLE handle = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD returned = 0;
    const BOOL set = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, data.data(), static_cast<DWORD>(data.size()),
                                     nullptr, 0, &returned, nullptr);
    CloseHandle(handle);
    return set != FALSE;
}
#endif

/// The text in upper case, ASCII letters alone.
std::string upper(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
    return text;
}

} // namespace

TEST_CASE("a call becomes the words of a line that fits the form of its tool", "[cli]")
{
    const Folders scratch = scratchFolders("words");
    const cli::ServeFolders& folders = scratch.folders;
    const std::vector<cli::Tool> tools = cli::toolsFor(folders);
    const std::string root = pathText(folders.gameRoot);

    // a value that starts with dashes goes behind =; a path read below the game root, one written below the work
    CHECK(lineOf(toolNamed(tools, "lab_set_walk"),
                 R"({"file": "game:Resources/a.prp", "walk": "21/1", "value": "--x", "out": "copy.prp"})", folders) ==
          std::vector<std::string>{"lab", "set", pathText(folders.gameRoot / "Resources" / "a.prp"), "--walk=21/1",
                                   "--value=--x", "--out=" + pathText(*folders.work / "copy.prp"), "--json"});
    const cli::Args walk =
        argsOf(lineOf(toolNamed(tools, "lab_set_walk"),
                      R"({"file": "Resources/a.prp", "walk": "1", "value": "--x", "out": "c"})", folders));
    CHECK(walk.get("value") == "--x");

    // the game root given by the server: an argument, an option a form needs, a switch, a file or root left out
    CHECK(lineOf(toolNamed(tools, "scan"), "{}", folders) == std::vector<std::string>{"scan", root, "--json"});
    CHECK(lineOf(toolNamed(tools, "effect"), R"({"root": true})", folders) ==
          std::vector<std::string>{"effect", root, "--root=" + root, "--json"});
    CHECK(lineOf(toolNamed(tools, "effect"), R"({"root": false, "name_chunk": "FX"})", folders) ==
          std::vector<std::string>{"effect", root, "FX", "--json"});
    const std::vector<std::string> csv =
        lineOf(toolNamed(tools, "map_csv"), R"({"file_omp": "Maps/a.omp", "csv": "a.csv"})", folders);
    CHECK(std::find(csv.begin(), csv.end(), "--root=" + root) != csv.end());

    // a flag that is false is left out; a cache below the work folder
    CHECK(lineOf(toolNamed(tools, "catalog"), R"({"unknown": false, "expansion": true, "cache": true})", folders) ==
          std::vector<std::string>{"catalog", root, "--expansion", "--cache=" + pathText(*folders.work / "cache"),
                                   "--json"});

    // a repeatable option once for each item
    const cli::Args faces = argsOf(lineOf(
        toolNamed(tools, "texture_faces"),
        R"({"pack": "Resources/a.prp", "chunk": "T", "cube-face": ["f1.png", "work:f2.png"], "out": "x"})", folders));
    CHECK(faces.getAll("cube-face") ==
          std::vector<std::string>{pathText(folders.gameRoot / "f1.png"), pathText(*folders.work / "f2.png")});

    // an argument that starts with a dash goes behind --
    const std::vector<std::string> body =
        lineOf(toolNamed(tools, "cutscene"), R"({"file_omp": "a.omp", "body": "-x"})", folders);
    CHECK(body == std::vector<std::string>{"cutscene", "--json", "--", pathText(folders.gameRoot / "a.omp"), "-x"});
    CHECK(argsOf(body).positional == std::vector<std::string>{pathText(folders.gameRoot / "a.omp"), "-x"});

    // a choice as given: the command line reads it, case aside
    CHECK(argsOf(lineOf(toolNamed(tools, "quests"), R"({"lang": "English"})", folders)).get("lang") == "English");
    // a number as an integer or a string the command line reads; the option that shares a name with an argument
    CHECK(
        argsOf(lineOf(toolNamed(tools, "dump"), R"({"file": "a", "offset": 16, "end": "0x20"})", folders)).get("end") ==
        "0x20");
    CHECK(
        argsOf(lineOf(toolNamed(tools, "texture_add"),
                      R"({"pack": "a.prp", "chunk": "T", "add": "N", "chunk_option": "U", "from": "b|c", "out": "o"})",
                      folders))
            .get("chunk") == "U");
}

TEST_CASE("the file of <file>|<chunk> is a path read, resolved and held like any other", "[cli]")
{
    const Folders scratch = scratchFolders("records");
    const cli::ServeFolders& folders = scratch.folders;
    const std::vector<cli::Tool> tools = cli::toolsFor(folders);
    const std::string chunk = "|[FIRE_BEETLE]MAT\\0";
    const auto recordOf = [&](std::string_view arguments) {
        return argsOf(lineOf(toolNamed(tools, "lab_tree_record"), arguments, folders)).positional.back();
    };
    CHECK(recordOf(R"({"record": "work:w.prp|[FIRE_BEETLE]MAT\\0"})") == pathText(*folders.work / "w.prp") + chunk);
    CHECK(recordOf(R"({"record": "game:Resources/a.prp|[FIRE_BEETLE]MAT\\0"})") ==
          pathText(folders.gameRoot / "Resources" / "a.prp") + chunk);
    CHECK(recordOf(R"({"record": "Resources/a.prp|[FIRE_BEETLE]MAT\\0"})") ==
          pathText(folders.gameRoot / "Resources" / "a.prp") + chunk);
    // a chunk alone, where the form takes one, goes as it is
    CHECK(argsOf(lineOf(toolNamed(tools, "material_slot"),
                        R"({"pack": "a.prp", "chunk": "M", "slot": "44", "texture": "[A]TX\\1", "out": "o.prp"})",
                        folders))
              .get("texture") == "[A]TX\\1");
    // outside the folders by the full path and by dots from the game root; both keys of lab diff
    json::Value outside = json::Value::object();
    outside.set("record", pathText(scratch.outside / "o.prp") + chunk);
    CHECK(cli::lineOfCall(toolNamed(tools, "lab_tree_record"), outside, folders).error().code ==
          static_cast<int>(cli::CallFault::Path));
    refused(toolNamed(tools, "lab_hex_record"), R"({"record": "..\\..\\..\\x\\o.prp|C"})", folders,
            cli::CallFault::Path);
    refused(toolNamed(tools, "lab_diff"), R"({"key_A": "Resources/a.prp|C", "key_B": "work:..\\..\\o.prp|C"})", folders,
            cli::CallFault::Path);
    refused(toolNamed(tools, "texture_from"),
            R"({"pack": "a.prp", "chunk": "T", "from": "Q:\\o.prp|C", "out": "o.prp"})", folders, cli::CallFault::Path);
}

TEST_CASE("a call the line cannot carry is refused for its arguments", "[cli]")
{
    const Folders scratch = scratchFolders("arguments");
    const cli::ServeFolders& folders = scratch.folders;
    const std::vector<cli::Tool> tools = cli::toolsFor(folders);
    using cli::CallFault;
    CHECK(refused(toolNamed(tools, "scan"), R"({"bogus": 1})", folders, CallFault::Arguments) ==
          "the tool has no property bogus; it takes list");
    CHECK(refused(toolNamed(tools, "dump"), "{}", folders, CallFault::Arguments) == "the call needs file");
    refused(toolNamed(tools, "dump"), R"({"file": "a", "offset": 1.5})", folders, CallFault::Arguments);
    refused(toolNamed(tools, "dump"), R"({"file": "a", "offset": "ten"})", folders, CallFault::Arguments);
    refused(toolNamed(tools, "dump"), R"({"file": 3})", folders, CallFault::Arguments);
    refused(toolNamed(tools, "quests_links"), R"({"links": false})", folders, CallFault::Arguments);
    refused(toolNamed(tools, "catalog"), R"({"unknown": "yes"})", folders, CallFault::Arguments);
    refused(toolNamed(tools, "texture_faces"), R"({"pack": "a", "chunk": "T", "cube-face": [], "out": "x"})", folders,
            CallFault::Arguments);
    refused(toolNamed(tools, "lab_get"), R"({"file": "a", "walk": "a\u0000b"})", folders, CallFault::Arguments);

    // an optional argument left out in front of one given
    constexpr cli::Argument kTwo[] = {{.name = "first", .required = false, .meaning = "one"},
                                      {.name = "second", .required = false, .meaning = "two"}};
    const cli::Form form{
        .id = "made.up", .usage = "thcli made [<first>] [<second>]", .description = "a form", .arguments = kTwo};
    const cli::Tool madeUp{"made_up", {"made"}, &form};
    CHECK(refused(madeUp, R"({"second": "x"})", folders, CallFault::Arguments) ==
          "second is given and first in front of it is not");

    // without a work folder a cache is refused for its folder
    Result<cli::ServeFolders> bare = cli::serveFolders(folders.gameRoot, std::nullopt, {});
    REQUIRE(bare);
    refused(toolNamed(cli::toolsFor(*bare), "catalog"), R"({"cache": true})", *bare, CallFault::Path);
}

TEST_CASE("a path of a call is held to the folders of the server", "[cli]")
{
    const Folders scratch = scratchFolders("paths");
    const cli::ServeFolders& folders = scratch.folders;
    const auto readable = [&](std::string_view value) { return cli::resolvedPath(value, cli::Access::Read, folders); };
    const auto writable = [&](std::string_view value) { return cli::resolvedPath(value, cli::Access::Write, folders); };

    CHECK(*readable("Resources/a.prp") == folders.gameRoot / "Resources" / "a.prp");
    CHECK(*readable("work:a.prp") == *folders.work / "a.prp");
    CHECK(*writable("a.prp") == *folders.work / "a.prp");
    CHECK(readable(pathText(folders.reads.front() / "slot.sav")));
    CHECK(readable(pathText(folders.gameRoot / "Maps" / ".." / "Resources")));

    // a path that differs in case is the same path
    CHECK(readable(upper(pathText(folders.gameRoot)) + "/RESOURCES/a.prp"));
    CHECK(writable(upper(pathText(*folders.work)) + "/A.prp"));

    for (const std::string& value : std::vector<std::string>{"work:../th_serve_paths_outside/x", "../../x", "game:..",
                                                             pathText(scratch.outside / "x"), "game:Resources/x.prp",
                                                             pathText(folders.gameRoot / "x")}) {
        INFO(value);
        const Result<std::filesystem::path> path = writable(value);
        REQUIRE_FALSE(path);
        CHECK(path.error().code == static_cast<int>(cli::CallFault::Path));
    }
    // another drive; a drive or its root without the rest; the device namespace, device and stream names
    const std::string drive = folders.gameRoot.root_name().string() == "Q:" ? "R:" : "Q:";
    for (const std::string& value : std::vector<std::string>{
             drive + "\\file.prp", "", "C:file.prp", "\\file.prp", "\\\\.\\PhysicalDrive0",
             "\\\\?\\" + folders.gameRoot.string() + "\\x", "NUL", "work:con.txt", "game:Resources/aux",
             "work:sub/COM1.log", "work:lpt9 ", "work:a.txt:stream", "work:a*b", pathText(scratch.outside / "x")}) {
        INFO(value);
        const Result<std::filesystem::path> path = readable(value);
        REQUIRE_FALSE(path);
        CHECK(path.error().code == static_cast<int>(cli::CallFault::Path));
    }
}

TEST_CASE("a path read that the work folder alone holds is taken there, and the folder of a file written is made",
          "[cli]")
{
    const Folders scratch = scratchFolders("work_paths");
    const cli::ServeFolders& folders = scratch.folders;
    const std::filesystem::path built = *folders.work / "mod" / "Maps" / "Built.omp";
    std::filesystem::create_directories(built.parent_path());
    REQUIRE(file::writeAll(built, asBytes("OMP")));
    REQUIRE(file::writeAll(folders.gameRoot / "Maps" / "Both.omp", asBytes("OMP")));
    std::filesystem::create_directories(*folders.work / "Maps");
    REQUIRE(file::writeAll(*folders.work / "Maps" / "Both.omp", asBytes("OMP")));
    const auto readable = [&](std::string_view value) { return cli::resolvedPath(value, cli::Access::Read, folders); };
    CHECK(*readable("mod/Maps/Built.omp") == built);
    // the game root goes first where both hold the file, and where neither does
    CHECK(*readable("Maps/Both.omp") == folders.gameRoot / "Maps" / "Both.omp");
    CHECK(*readable("Maps/None.omp") == folders.gameRoot / "Maps" / "None.omp");

    // map_csv of the built map by its path below the work folder, the CSV into a folder not there yet
    const std::vector<cli::Tool> tools = cli::toolsFor(folders);
    const std::filesystem::path csv = *folders.work / "tables" / "deep" / "Built.csv";
    CHECK_FALSE(std::filesystem::exists(csv.parent_path()));
    CHECK(lineOf(toolNamed(tools, "map_csv"), R"({"file_omp": "mod/Maps/Built.omp", "csv": "tables/deep/Built.csv"})",
                 folders) == std::vector<std::string>{"map", pathText(built), "--csv=" + pathText(csv),
                                                      "--root=" + pathText(folders.gameRoot), "--json"});
    CHECK(std::filesystem::is_directory(csv.parent_path()));
}

TEST_CASE("a link below the work folder that leads out of it is followed and refused", "[cli]")
{
    const Folders scratch = scratchFolders("link");
    const std::filesystem::path link = *scratch.folders.work / "out";
    std::error_code error;
    std::filesystem::create_directory_symlink(scratch.outside, link, error);
#if defined(_WIN32)
    // a link of a folder needs a privilege; a junction does not
    const bool junction = error && makeJunction(link, scratch.outside);
#else
    const bool junction = false;
#endif
    if (error && !junction) {
        SKIP("no link can be made here: " + error.message());
    }
    INFO((junction ? "a junction" : "a link of a folder"));
    const Result<std::filesystem::path> written =
        cli::resolvedPath("work:out/x.prp", cli::Access::Write, scratch.folders);
    REQUIRE_FALSE(written);
    CHECK(written.error().code == static_cast<int>(cli::CallFault::Path));
    const Result<std::filesystem::path> read = cli::resolvedPath("work:out/x.prp", cli::Access::Read, scratch.folders);
    CHECK_FALSE(read);
    std::filesystem::remove(link, error);
}

TEST_CASE("the folders of a server: an installation, a work folder apart from it", "[cli]")
{
    const std::filesystem::path game = th::test::scratchInstallation("th_serve_folders_game");
    const std::filesystem::path plain = th::test::scratchFolder("th_serve_folders_plain");
    std::filesystem::create_directories(game / "Maps" / "work");
    CHECK_FALSE(cli::serveFolders(plain, std::nullopt, {}));
    CHECK_FALSE(cli::serveFolders(game, game / "Maps" / "work", {}));
    std::filesystem::create_directories(plain / "inner" / "Resources");
    CHECK_FALSE(cli::serveFolders(plain / "inner", plain, {}));
    CHECK_FALSE(cli::serveFolders(game, plain / "missing", {}));
    CHECK_FALSE(cli::serveFolders(game, plain, {plain / "missing"}));
    Result<cli::ServeFolders> folders = cli::serveFolders(game, plain, {game / "Maps"});
    REQUIRE(folders);
    CHECK(file::samePath(folders->gameRoot, game));
    CHECK(file::samePath(*folders->work, plain));
}

TEST_CASE("a folder whose path holds a semicolon cannot be told to a line and is refused", "[cli]")
{
    const std::filesystem::path game = th::test::scratchInstallation("th_serve_folders_semi_game");
    const std::filesystem::path plain = th::test::scratchFolder("th_serve_folders_semi_plain");
    const std::filesystem::path semi = th::test::scratchInstallation("th_serve_folders_semi;colon");
    REQUIRE(cli::serveFolders(game, plain, {}));
    for (const Result<cli::ServeFolders>& refused :
         {cli::serveFolders(semi, plain, {}), cli::serveFolders(game, semi, {}), cli::serveFolders(game, plain, {semi}),
          cli::serveFolders(game, std::nullopt, {semi})}) {
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message.find("holds ;") != std::string::npos);
    }
}
