// The icon set of 5.9: one svg per AssetKind (resources/icons/kinds) and one
// per named menu/toolbar/transport action (resources/icons/actions), listed
// in app.qrc. Qt is not part of these checks - a file is read as bytes and
// parsed by the same Qt-free XML reader the XML document uses (xml_format.hpp
// from 9.7), so the set is provable without building th_app.

#include "xml_format.hpp"

#include <th/core/asset.hpp>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

using namespace th;
using namespace th::app;

namespace {

std::filesystem::path resourcesDir()
{
    return std::filesystem::path(TH_APP_RESOURCES_DIR);
}

std::string readFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.is_open());
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

// Every AssetKind the catalog, the UI and the exporters share; asset.hpp is
// the one place that can add or remove a member, so a new one shows up here
// as a missing file rather than a silent gap in the tree or the browser.
constexpr std::array<AssetKind, 21> kKinds = {
    AssetKind::Model,   AssetKind::Mesh,   AssetKind::Animation, AssetKind::Texture,    AssetKind::Material,
    AssetKind::Shader,  AssetKind::Sound,  AssetKind::Voice,     AssetKind::Script,     AssetKind::Template,
    AssetKind::Effect,  AssetKind::Action, AssetKind::Editor,    AssetKind::Map,        AssetKind::Video,
    AssetKind::Speech,  AssetKind::Font,   AssetKind::Text,      AssetKind::Peripheral, AssetKind::Layout,
    AssetKind::Unknown,
};

// The menu, toolbar and transport actions of main_window/timeline_panel/
// sound_document/video_document that carry an icon.
constexpr std::array<const char*, 11> kActions = {
    "frame_scene", "show_grid", "reset_layout", "export", "export_text", "open_project",
    "play",        "pause",     "stop",         "loop",   "step",
};

/// A dark theme svg for a 16/24 px icon: parses clean, square 24x24 viewBox,
/// no reference outside the file, small enough that Qt never has to stream it.
void checkIcon(const std::filesystem::path& path)
{
    INFO(path.string());
    REQUIRE(std::filesystem::exists(path));
    CHECK(std::filesystem::file_size(path) < 4096);
    const std::string text = readFile(path);
    CHECK(formatXml(text).wellFormed);
    CHECK(text.find("<svg") != std::string::npos);
    CHECK(text.find("viewBox=\"0 0 24 24\"") != std::string::npos);
    CHECK(text.find("href") == std::string::npos);
}

/// The <file> entries of app.qrc, path relative to resources/ as RCC reads
/// them - a hand rolled scan rather than a general XML tree, since this is
/// the one place that needs it.
std::unordered_map<std::string, int> qrcFileCounts()
{
    const std::string qrc = readFile(resourcesDir() / "app.qrc");
    REQUIRE(formatXml(qrc).wellFormed);
    std::unordered_map<std::string, int> counts;
    size_t pos = 0;
    while ((pos = qrc.find("<file>", pos)) != std::string::npos) {
        const size_t start = pos + 6;
        const size_t end = qrc.find("</file>", start);
        REQUIRE(end != std::string::npos);
        ++counts[qrc.substr(start, end - start)];
        pos = end;
    }
    return counts;
}

} // namespace

TEST_CASE("every asset kind has a dark theme icon", "[app][icons]")
{
    for (const AssetKind kind : kKinds) {
        checkIcon(resourcesDir() / "icons" / "kinds" / (std::string(assetKindName(kind)) + ".svg"));
    }
}

TEST_CASE("every named action has a dark theme icon", "[app][icons]")
{
    for (const char* name : kActions) {
        checkIcon(resourcesDir() / "icons" / "actions" / (std::string(name) + ".svg"));
    }
}

TEST_CASE("app.qrc lists every icon exactly once", "[app][icons]")
{
    const std::unordered_map<std::string, int> counts = qrcFileCounts();
    for (const AssetKind kind : kKinds) {
        const std::string key = "icons/kinds/" + std::string(assetKindName(kind)) + ".svg";
        const auto it = counts.find(key);
        INFO(key);
        REQUIRE(it != counts.end());
        CHECK(it->second == 1);
    }
    for (const char* name : kActions) {
        const std::string key = "icons/actions/" + std::string(name) + ".svg";
        const auto it = counts.find(key);
        INFO(key);
        REQUIRE(it != counts.end());
        CHECK(it->second == 1);
    }
    // no entry of any kind repeated, kind/action or not (close.svg, float.svg,
    // app.svg, dark.qss included)
    for (const auto& [file, count] : counts) {
        INFO(file);
        CHECK(count == 1);
    }
}
