// The command line of textures-2 on the files of the game: a texture added
// and a slot of a material pointed at it, a cube map given six faces, an
// interface picture replaced and a texture of another shape, each written to
// a copy in the scratch folder and read back.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/image/png.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using th::test::cli::dispatched;
using th::test::cli::Ran;

namespace {

/// A checker of two colours in squares of four texels.
Bytes checkerPng(u32 side)
{
    Bytes rgba(static_cast<size_t>(side) * side * 4);
    for (u32 t = 0; t < side * side; ++t) {
        const bool first = ((t % side) / 4 + (t / side) / 4) % 2 == 0;
        rgba[t * 4] = 255;
        rgba[t * 4 + 1] = first ? 0 : 255;
        rgba[t * 4 + 2] = first ? 255 : 0;
        rgba[t * 4 + 3] = 255;
    }
    Result<Bytes> png = image::encodePng(side, side, rgba);
    REQUIRE(png);
    return std::move(*png);
}

json::Value documentOf(const Ran& ran)
{
    INFO(ran.error);
    REQUIRE(ran.code == 0);
    Result<json::Value> doc = json::parse(ran.out);
    REQUIRE(doc);
    return std::move(*doc);
}

} // namespace

TEST_CASE("thcli texture adds a texture and thcli material points a slot at it", "[cli][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const std::filesystem::path out = th::test::scratchFolder("th_cli_texture_forms");
    REQUIRE(file::writeAll(out / "checker.png", checkerPng(64)));
    const std::string pack = file::toUtf8(root / "Resources" / "Overlord - Armor - 01.prp");
    const json::Value added = documentOf(dispatched({"texture", pack, "[OVERLORD_MINION]TX\\19", "--add", "Checker.dds",
                                                     "--picture", file::toUtf8(out / "checker.png"), "--picture-size",
                                                     "--out", file::toUtf8(out / "added.prp"), "--json"}));
    CHECK(added.get("added").get("chunk").asString() == "[OVERLORD_MINION]TX\\30");
    CHECK(added.get("readBack").get("width").asNumber() == 64);
    CHECK(added.get("readBack").get("mips").asNumber() == 7);
    const json::Value slot = documentOf(
        dispatched({"material", file::toUtf8(out / "added.prp"), "[OVERLORD_MINION]MAT\\10", "--slot", "colour",
                    "--texture", "[OVERLORD_MINION]TX\\30", "--out", file::toUtf8(out / "slot.prp"), "--json"}));
    CHECK(slot.get("newValue").asString() == "[OVERLORD_MINION]TX\\30 Checker.dds");
    const json::Value shown =
        documentOf(dispatched({"material", file::toUtf8(out / "slot.prp"), "[OVERLORD_MINION]MAT\\10", "--json"}));
    CHECK(shown.get("slots").asArray().front().get("chunk").asString() == "[OVERLORD_MINION]TX\\30");
    CHECK(shown.get("slots").asArray().front().get("inPack").asBool());
    const Ran elsewhere =
        dispatched({"material", pack, "[OVERLORD_MINION]MAT\\10", "--slot", "30", "--texture",
                    "Resources/Env Elf.prp|[ELF]TX\\3", "--out", file::toUtf8(out / "elsewhere.prp")});
    CHECK(elsewhere.code == 1);
    CHECK(elsewhere.error.find("System Content1") != std::string::npos);
    const Ran lost =
        dispatched({"texture", pack, "[OVERLORD_MINION]TX\\19", "--picture", file::toUtf8(out / "checker.png"),
                    "--turn-normal", "--out", file::toUtf8(out / "lost.prp")});
    CHECK(lost.code == 1);
    CHECK(lost.error.find("holds an alpha") == std::string::npos);
    CHECK(lost.error.find("does not hold") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(out / "lost.prp"));
    std::filesystem::remove_all(out);
}

TEST_CASE("thcli texture gives a cube map six faces and an interface picture a picture", "[cli][game]")
{
    const std::filesystem::path root = th::test::gameRootOrSkip();
    const std::filesystem::path out = th::test::scratchFolder("th_cli_texture_faces");
    REQUIRE(file::writeAll(out / "checker.png", checkerPng(64)));
    std::vector<std::string> words{"texture", file::toUtf8(root / "Resources" / "System Content1.prp"),
                                   "[REFLECTIONMAPS]TX\\3"};
    for (int i = 0; i < 6; ++i) {
        words.insert(words.end(), {"--cube-face", file::toUtf8(out / "checker.png")});
    }
    words.insert(words.end(), {"--out", file::toUtf8(out / "cube.prp"), "--json"});
    const json::Value cube = documentOf(dispatched(words));
    CHECK(cube.get("readBack").get("faces").asNumber() == 6);
    CHECK(cube.get("readBack").get("width").asNumber() == 32);
    const json::Value icon = documentOf(
        dispatched({"texture", file::toUtf8(root / "Resources" / "Interface.prp"), "[ICON_MINION]IMG\\4", "--picture",
                    file::toUtf8(out / "checker.png"), "--out", file::toUtf8(out / "icon.prp"), "--json"}));
    CHECK(icon.get("readBack").get("width").asNumber() == 90);
    CHECK(icon.get("newValue").asString().find("written as BGRA") != std::string::npos);
    const Ran shaped =
        dispatched({"texture", file::toUtf8(root / "Resources" / "Interface.prp"), "[ICON_MINION]IMG\\4", "--picture",
                    file::toUtf8(out / "checker.png"), "--picture-size", "--out", file::toUtf8(out / "shaped.prp")});
    CHECK(shaped.code == 1); // an interface picture keeps its size and format: a form is refused
    CHECK(shaped.error.find("keeps its size and its format") != std::string::npos);
    std::filesystem::remove_all(out);
}
