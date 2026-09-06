// The "Dialogue" browser of task 8.4: parsing the "<scene>@<line>@<take>.mp3"
// name and grouping the free dialogue files into Language/<LANG>/<scene>/ the
// way the installation lays them out. The synthetic cases need no files at
// all; the [game] ones are skipped unless TH_GAME_ROOT points at the game.

#include "dialogue_index.hpp"

#include <th/core/content_root.hpp>
#include <th/project/catalog.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::app;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

project::AssetEntry makeEntry(const std::string& file, u64 size)
{
    project::AssetEntry entry;
    entry.kind = AssetKind::Speech;
    entry.file = std::filesystem::path(file);
    entry.name = std::filesystem::path(file).filename().generic_string();
    entry.size = size;
    return entry;
}

} // namespace

// ------------------------------------------------------------- parseDialogueName

TEST_CASE("parseDialogueName splits the normal three field pattern", "[dialogue]")
{
    const DialogueName name = parseDialogueName("D1_AMBIENT@100@10.mp3");
    REQUIRE(name.matched);
    CHECK(name.scene == "D1_AMBIENT");
    CHECK(name.line == "100");
    CHECK(name.take == "10");
}

TEST_CASE("parseDialogueName is case insensitive on the extension only", "[dialogue]")
{
    const DialogueName name = parseDialogueName("D1_AMBIENT@100@10.MP3");
    REQUIRE(name.matched);
    CHECK(name.take == "10");
}

TEST_CASE("parseDialogueName leaves a name with no take unmatched", "[dialogue]")
{
    const DialogueName name = parseDialogueName("D1_AMBIENT@100.mp3");
    CHECK_FALSE(name.matched);
    CHECK(name.scene.empty());
    CHECK(name.line.empty());
    CHECK(name.take.empty());
}

TEST_CASE("parseDialogueName leaves garbage unmatched", "[dialogue]")
{
    CHECK_FALSE(parseDialogueName("readme.mp3").matched);  // no '@' at all
    CHECK_FALSE(parseDialogueName("a@b@c@d.mp3").matched); // one field too many
    CHECK_FALSE(parseDialogueName("@@.mp3").matched);      // three fields, all empty
    CHECK_FALSE(parseDialogueName("nope").matched);        // not even an .mp3
}

// -------------------------------------------------------------- buildDialogueTree

TEST_CASE("buildDialogueTree groups by the scene folder, not by the parsed name", "[dialogue]")
{
    // Tower_Titles on disk, TOWER_TITLES@... inside the file name: the two
    // disagree in case, and grouping must follow the folder.
    const std::vector<project::AssetEntry> entries{
        makeEntry("root/Language/ENGLISH/Tower_Titles/TOWER_TITLES@GREETING_1@JES.mp3", 111),
        makeEntry("root/Language/ENGLISH/D1_AMBIENT/D1_AMBIENT@100@10.mp3", 222),
        makeEntry("root/Language/ENGLISH/D1_AMBIENT/D1_AMBIENT@100@20.mp3", 333),
        makeEntry("root/Language/ENGLISH/D1_AMBIENT/garbage.mp3", 444),
    };
    std::vector<const project::AssetEntry*> pointers;
    for (const project::AssetEntry& e : entries) {
        pointers.push_back(&e);
    }
    const std::vector<std::filesystem::path> lightScripts{"Language/D1_AMBIENT.8ld"};

    const std::vector<DialogueLanguage> languages = buildDialogueTree(pointers, lightScripts);
    REQUIRE(languages.size() == 1);
    CHECK(languages[0].name == "ENGLISH");
    REQUIRE(languages[0].scenes.size() == 2);

    const DialogueScene& d1 = languages[0].scenes[0]; // sorted before "Tower_Titles"
    CHECK(d1.name == "D1_AMBIENT");
    CHECK(d1.hasLightingScript);
    REQUIRE(d1.lines.size() == 3);
    CHECK(d1.lines[0].name.line == "100");
    CHECK(d1.lines[0].name.take == "10");
    CHECK(d1.lines[1].name.take == "20");
    CHECK_FALSE(d1.lines[2].name.matched); // garbage.mp3 shown as-is, at the end
    CHECK(d1.lines[2].fileName == "garbage.mp3");

    const DialogueScene& titles = languages[0].scenes[1];
    CHECK(titles.name == "Tower_Titles");
    CHECK_FALSE(titles.hasLightingScript);
    REQUIRE(titles.lines.size() == 1);
    CHECK(titles.lines[0].name.scene == "TOWER_TITLES"); // parsed field, not the folder
    CHECK(titles.lines[0].name.take == "JES");
}

TEST_CASE("buildDialogueTree matches a companion whose name differs only in spaces", "[dialogue]")
{
    const project::AssetEntry entry =
        makeEntry("root/Language/ENGLISH/D4_SD4_TheArcaniumMine/D4_SD4_TheArcaniumMine@1@1.mp3", 10);
    const std::vector<const project::AssetEntry*> pointers{&entry};
    const std::vector<std::filesystem::path> lightScripts{"Language/D4_SD4_TheArcanium Mine.8ld"};

    const std::vector<DialogueLanguage> languages = buildDialogueTree(pointers, lightScripts);
    REQUIRE(languages.size() == 1);
    REQUIRE(languages[0].scenes.size() == 1);
    CHECK(languages[0].scenes[0].hasLightingScript);
}

TEST_CASE("buildDialogueTree leaves a scene without a companion unmarked", "[dialogue]")
{
    const project::AssetEntry entry = makeEntry("root/Language/ENGLISH/D1_MAIN/D1_MAIN@1@1.mp3", 10);
    const std::vector<const project::AssetEntry*> pointers{&entry};
    const std::vector<DialogueLanguage> languages = buildDialogueTree(pointers, {});
    REQUIRE(languages.size() == 1);
    REQUIRE(languages[0].scenes.size() == 1);
    CHECK_FALSE(languages[0].scenes[0].hasLightingScript);
}

// ---------------------------------------------------------------------- [game]

TEST_CASE("the installation holds exactly the surveyed free dialogue lines", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);

    const std::vector<const project::AssetEntry*> speech = catalog->byKind(AssetKind::Speech);
    CHECK(speech.size() == 1964);
    size_t english = 0;
    for (const project::AssetEntry* e : speech) {
        if (e->file.parent_path().parent_path().filename() == "ENGLISH") {
            ++english;
        }
    }
    CHECK(english == speech.size()); // only ENGLISH is installed
}

TEST_CASE("every free dialogue file name parses and the scene/companion counts hold", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);

    // Language/Apps/*.8ld (Config, Launcher) are not scenes.
    std::vector<std::filesystem::path> lightScripts;
    for (const ContentFile& cf : catalog->files()) {
        if (cf.kind == ContentKind::AmbientLight && cf.relative.parent_path().filename() == "Language") {
            lightScripts.push_back(cf.relative);
        }
    }

    const std::vector<DialogueLanguage> languages = buildDialogueTree(catalog->byKind(AssetKind::Speech), lightScripts);
    REQUIRE(languages.size() == 1);
    CHECK(languages[0].name == "ENGLISH");
    CHECK(languages[0].scenes.size() == 39);

    size_t totalLines = 0;
    size_t matched = 0;
    size_t withCompanion = 0;
    for (const DialogueScene& scene : languages[0].scenes) {
        totalLines += scene.lines.size();
        if (scene.hasLightingScript) {
            ++withCompanion;
        }
        for (const DialogueLine& line : scene.lines) {
            if (line.name.matched) {
                ++matched;
            } else {
                INFO(scene.name + "/" + line.fileName);
                FAIL("a free dialogue file name did not parse");
            }
        }
    }
    CHECK(totalLines == 1964);
    CHECK(matched == 1964);     // no exceptions in this installation
    CHECK(withCompanion == 39); // every scene has a Language/<scene>.8ld companion
}
