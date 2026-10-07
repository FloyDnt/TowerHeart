// The kinds of the content files that are assets of their own: which loose
// file of an installation is what, decided from the scan alone, and the
// completeness of the catalog against the real installation - no record class
// is left unknown, and the loose files the research has settled carry their
// kind.

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/project/catalog.hpp>
#include <th/text/localisation.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// The scan of one relative path, the way ContentRoot::scan() would classify
/// it; the kind of the content file follows from the extension and the name.
ContentFile scanned(const char* relative)
{
    ContentFile file;
    file.relative = file::fromUtf8(relative);
    file.path = std::filesystem::path("D:/game") / file.relative;
    file.kind = ContentRoot::classify(file.relative);
    return file;
}

} // namespace

TEST_CASE("a loose file gets its kind from the scan, its folder and its name", "[catalog]")
{
    // the media and the maps, one kind per content kind
    CHECK(project::classifyContentFile(scanned("Maps/Tower/Tower.omp")) == AssetKind::Map);
    CHECK(project::classifyContentFile(scanned("Video/Attract.bik")) == AssetKind::Video);
    CHECK(project::classifyContentFile(scanned("Language/ENGLISH/D1_MAIN/GNARL_1.mp3")) == AssetKind::Speech);
    CHECK(project::classifyContentFile(scanned("Language/ENGLISH/Overlord.TTF")) == AssetKind::Font);
    CHECK(project::classifyContentFile(scanned("Overlord_Start.dds")) == AssetKind::Texture);
    CHECK(project::classifyContentFile(scanned("Language.dat")) == AssetKind::Text);
    CHECK(project::classifyContentFile(scanned("Resources/System_Quests.spf")) == AssetKind::Text);

    // the bare preset beside a map is an environment preset record without
    // the record around it, the kind the preset records of the packs carry
    CHECK(project::classifyContentFile(scanned("Maps/domain_03/Sub 01 - Blue Cave/Env_Bluecave.env")) ==
          AssetKind::Editor);

    // the enciphered files: the two folders the localization index reads hold
    // the subtitle tables of the scenes, every other one a peripheral lighting
    // script under the same cipher
    CHECK(project::classifyContentFile(scanned("Language/D1_MAIN.8ld")) == AssetKind::Text);
    CHECK(project::classifyContentFile(scanned("Language/D1_SD4_Castle Spree.8ld")) == AssetKind::Text);
    CHECK(project::classifyContentFile(scanned("Language/Apps/Config.8ld")) == AssetKind::Text);
    CHECK(project::classifyContentFile(scanned("amBXData/Effects/Explosion.8ld")) == AssetKind::Peripheral);
    CHECK(project::classifyContentFile(scanned("amBXData/Video/Attract.bik.8ld")) == AssetKind::Peripheral);
    CHECK(project::classifyContentFile(scanned("amBXData/LoadScreen.8ld")) == AssetKind::Peripheral);
    // a file deeper under Language/ is one the index does not read
    CHECK(project::classifyContentFile(scanned("Language/ENGLISH/Extra.8ld")) == AssetKind::Peripheral);

    // the light set and colour files are packs under other names, the texture
    // set tables a mangled copy of a table of the system pack: none of them is
    // data the game reads, and neither are the retail marker, the ini files
    // and the installer script
    CHECK(project::classifyContentFile(scanned("lightset1.dta")) == AssetKind::Unknown);
    CHECK(project::classifyContentFile(scanned("lightset6.dta")) == AssetKind::Unknown);
    CHECK(project::classifyContentFile(scanned("diffuse3.clr")) == AssetKind::Unknown);
    CHECK(project::classifyContentFile(scanned("Retail.dta")) == AssetKind::Unknown);
    CHECK(project::classifyContentFile(scanned("textureset1.map")) == AssetKind::Unknown);
    CHECK(project::classifyContentFile(scanned("lang.ini")) == AssetKind::Unknown);
    CHECK(project::classifyContentFile(scanned("Expansion/SplitScreenPack/packdata.ini")) == AssetKind::Unknown);
    CHECK(project::classifyContentFile(scanned("installscript.vdf")) == AssetKind::Unknown);

    // the case of the folder does not decide
    CHECK(project::classifyContentFile(scanned("LANGUAGE/Tower_Titles.8ld")) == AssetKind::Text);
    CHECK(project::classifyContentFile(scanned("AMBXDATA/LoadScreen.8LD")) == AssetKind::Peripheral);
}

TEST_CASE("every record class of the installation is known and the loose files carry their kinds", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);

    // every class of the main asset lists of the 192 packs is one the catalog
    // names: the histogram of the unknown ones is empty
    CHECK(catalog->unknownClassHistogram().empty());

    const std::map<AssetKind, size_t> histogram = catalog->kindHistogram();
    const auto count = [&histogram](AssetKind kind) {
        const auto it = histogram.find(kind);
        return it == histogram.end() ? size_t{0} : it->second;
    };
    // the 68 lighting scripts of the peripheral system
    CHECK(count(AssetKind::Peripheral) == 68);
    // the language marker of six installations, the quest file and the 42
    // enciphered subtitle tables
    CHECK(count(AssetKind::Text) == 49);
    // the six light sets and six colour files (packs under other names), the
    // six texture set tables, Retail.dta, two ini files and the installer
    // script: files the game does not read
    CHECK(count(AssetKind::Unknown) == 22);

    std::map<std::string, size_t> peripheral;
    std::map<std::string, size_t> text;
    std::map<std::string, size_t> unknown;
    size_t looseEditor = 0;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (!asset.chunk.empty()) {
            CHECK(asset.kind != AssetKind::Peripheral); // a record is never a peripheral file
            continue;
        }
        const std::string extension = file::extension(asset.file);
        switch (asset.kind) {
        case AssetKind::Peripheral: ++peripheral[extension]; break;
        case AssetKind::Text: ++text[extension]; break;
        case AssetKind::Unknown: ++unknown[extension]; break;
        case AssetKind::Editor:
            ++looseEditor;
            CHECK(asset.name == "Env_Bluecave.env");
            break;
        default: break;
        }
    }
    CHECK(peripheral == std::map<std::string, size_t>{{"8ld", 68}});
    CHECK(text == std::map<std::string, size_t>{{"dat", 6}, {"spf", 1}, {"8ld", 42}});
    CHECK(unknown == std::map<std::string, size_t>{{"map", 6}, {"dta", 7}, {"clr", 6}, {"ini", 2}, {"vdf", 1}});
    CHECK(looseEditor == 1);
}

TEST_CASE("the text files of the catalog are the enciphered tables the localization index reads", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    Result<text::LocalizationIndex> index = text::LocalizationIndex::build(root, std::nullopt);
    REQUIRE(index);

    // the tables that come out of a file rather than out of a pack item
    std::set<std::string> read;
    for (const text::StringTable& table : index->tables()) {
        if (table.item == 0) {
            read.insert(file::toUtf8(table.path));
        }
    }
    std::set<std::string> catalogued;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.chunk.empty() && asset.kind == AssetKind::Text && file::extension(asset.file) == "8ld") {
            catalogued.insert(file::toUtf8(asset.file));
        }
    }
    // the same 42 files on both sides: the kind claims nothing the index does
    // not read, and the index reads nothing the catalog files under another kind
    CHECK(read.size() == 42);
    CHECK(catalogued == read);
}
