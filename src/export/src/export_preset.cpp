#include <th/export/export_preset.hpp>

namespace th::exporter {

namespace {

constexpr const char* kBlender = "Blender";
constexpr const char* kUnity = "Unity";
constexpr const char* kGodot = "Godot";
constexpr const char* kArchive = "Archive";
constexpr const char* kCustom = "Custom";

} // namespace

const std::vector<std::string>& exportPresetNames()
{
    static const std::vector<std::string> names = {kBlender, kUnity, kGodot, kArchive, kCustom};
    return names;
}

Result<ExportOptions> applyPreset(std::string_view name, ExportOptions options)
{
    if (name == kBlender) {
        // a document beside its own PNGs, the layout Blender's importer reads
        options.modelFormat = "gltf";
        options.embedTextures = false;
        options.animations = "own";
    } else if (name == kUnity) {
        options.modelFormat = "glb";
        options.embedTextures = true;
        options.animations = "own";
    } else if (name == kGodot) {
        options.modelFormat = "glb";
        options.embedTextures = false;
        options.animations = "all";
    } else if (name == kArchive) {
        // the closest each format comes to "as it lies": DDS is the pixel
        // format a texture record already carries, "stored" leaves an SFX
        // payload byte for byte. A model has no such format at all - a
        // RawExporter dump duplicates neither a mesh's palette nor a
        // material's maps, which is why 10.3 stopped taking models - and
        // video's own stored form is Bink, which no option here writes back
        // out, so neither field is touched
        options.textureFormat = "dds";
        options.audioFormat = "stored";
    } else if (name != kCustom) {
        return Error("unknown export preset: " + std::string(name));
    }
    options.preset = name;
    return options;
}

} // namespace th::exporter
