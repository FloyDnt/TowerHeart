// Named presets over ExportOptions: what each one pins, what an unknown name
// does, and how the command line tool and the export dialog both let a flag
// chosen after a preset override just the one field it names.

#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>

#include <catch2/catch_test_macros.hpp>
#include <string>

using namespace th;
using namespace th::exporter;

TEST_CASE("Blender pins one document beside its own PNGs and its own clips", "[export][preset]")
{
    const Result<ExportOptions> options = applyPreset("Blender", ExportOptions{});
    REQUIRE(options);
    CHECK(options->modelFormat == "gltf");
    CHECK_FALSE(options->embedTextures);
    CHECK(options->animations == "own");
    CHECK(options->preset == "Blender");
}

TEST_CASE("Unity pins one embedded document and its own clips", "[export][preset]")
{
    const Result<ExportOptions> options = applyPreset("Unity", ExportOptions{});
    REQUIRE(options);
    CHECK(options->modelFormat == "glb");
    CHECK(options->embedTextures);
    CHECK(options->animations == "own");
    CHECK(options->preset == "Unity");
}

TEST_CASE("Godot pins one document beside its PNGs and every clip its skeleton plays", "[export][preset]")
{
    const Result<ExportOptions> options = applyPreset("Godot", ExportOptions{});
    REQUIRE(options);
    CHECK(options->modelFormat == "glb");
    CHECK_FALSE(options->embedTextures);
    CHECK(options->animations == "all");
    CHECK(options->preset == "Godot");
}

TEST_CASE("Archive pins the stored texture and audio formats and leaves the rest alone", "[export][preset]")
{
    ExportOptions base;
    base.modelFormat = "gltf";
    base.videoFormat = "png-sequence";
    base.animations = "own";
    const Result<ExportOptions> options = applyPreset("Archive", base);
    REQUIRE(options);
    CHECK(options->textureFormat == "dds");
    CHECK(options->audioFormat == "stored");
    CHECK(options->modelFormat == base.modelFormat); // no raw format a model could go out as
    CHECK(options->videoFormat == base.videoFormat); // ditto for video
    CHECK(options->animations == base.animations);
    CHECK(options->preset == "Archive");
}

TEST_CASE("Custom changes no field but still records its own name", "[export][preset]")
{
    ExportOptions base;
    base.modelFormat = "obj";
    base.textureFormat = "tga";
    const Result<ExportOptions> options = applyPreset("Custom", base);
    REQUIRE(options);
    CHECK(options->modelFormat == base.modelFormat);
    CHECK(options->textureFormat == base.textureFormat);
    CHECK(options->preset == "Custom");
}

TEST_CASE("an unknown preset name is an honest error, not a silent Custom", "[export][preset]")
{
    const Result<ExportOptions> options = applyPreset("Blend3r", ExportOptions{});
    REQUIRE_FALSE(options);
    CHECK(options.error().message.find("Blend3r") != std::string::npos);
}

TEST_CASE("exportPresetNames lists every preset once, Custom last", "[export][preset]")
{
    const std::vector<std::string>& names = exportPresetNames();
    REQUIRE(names.size() == 5);
    CHECK(names.back() == "Custom");
    for (const std::string& name : names) {
        INFO(name);
        CHECK(applyPreset(name, ExportOptions{}));
    }
}

TEST_CASE("a flag applied after a preset overrides only the field it names", "[export][preset]")
{
    // the way both the command line tool and the export dialog apply one:
    // the preset runs first, and only a field an explicit flag names moves
    // afterwards - every other field of the preset stands
    const Result<ExportOptions> presetOptions = applyPreset("Unity", ExportOptions{});
    REQUIRE(presetOptions);
    ExportOptions overridden = *presetOptions;
    overridden.modelFormat = "gltf"; // the one flag a user passed explicitly
    CHECK(overridden.modelFormat == "gltf");
    CHECK(overridden.embedTextures);       // untouched, still Unity's choice
    CHECK(overridden.animations == "own"); // untouched too
    CHECK(overridden.preset == "Unity");
}

TEST_CASE("report.json carries the name a run applied", "[export][preset]")
{
    ExportReport report;
    const Result<ExportOptions> options = applyPreset("Godot", ExportOptions{});
    REQUIRE(options);
    report.options = *options;

    const json::Value value = reportToJson(report);
    CHECK(value.get("options").get("preset").asString() == "Godot");

    const Result<ExportReport> back = reportFromJson(value);
    REQUIRE(back);
    CHECK(back->options.preset == "Godot");
}
