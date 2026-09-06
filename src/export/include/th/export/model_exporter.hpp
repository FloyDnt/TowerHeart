#pragma once

#include <th/export/exporter.hpp>
#include <th/export/gltf_writer.hpp>

#include <string_view>

namespace th::exporter {

/// Which clips a model document carries.
enum class ClipSelection
{
    None,
    Own, // the clips the model record names
    All  // those plus every shared clip the skeleton plays, matched by bone names
};

/// Spelled the way ExportOptions::animations takes it: none | own | all.
[[nodiscard]] const char* clipSelectionName(ClipSelection selection);
/// Reads the spelling back; false and `out` untouched on anything else.
[[nodiscard]] bool clipSelectionFromName(std::string_view name, ClipSelection& out);

/// Writes a model record as glTF 2.0: one node per mesh slot and one per bone
/// under a root named after the record, materials reduced to a base colour and
/// a normal map, the pictures as PNG beside the document or inside it. A slot
/// that blends its vertices over a bone palette becomes a skinned primitive
/// with a skin over that palette, a slot tied to one bone hangs under the node
/// of the bone, and the clips become animations. Whether the document is a
/// .gltf with its .bin or a single .glb comes from ExportOptions::modelFormat,
/// embedding from ExportOptions::embedTextures, the clips from
/// ExportOptions::animations.
class ModelExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "model"; }
    [[nodiscard]] bool accepts(AssetKind kind) const override;
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

/// Reads the model record `chunk` out of `pack` and turns it into everything a
/// glTF document needs: slots with their palettes or their bone, static ones
/// brought into game space, materials with their pictures loaded, the clips
/// `clips` asks for, warnings for what the records leave open. `context`
/// reaches the packs holding the records this one names. Shared with the
/// tests, which check the scene before it ever reaches a file.
[[nodiscard]] Result<GltfScene> buildGltfScene(const container::Pack& pack, const std::string& chunk,
                                               const ExportContext& context, std::vector<std::string>& warnings,
                                               ClipSelection clips = ClipSelection::Own);

} // namespace th::exporter
