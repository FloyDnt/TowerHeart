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

/// How a model that rides a skeleton reaches a document.
enum class SkinPose
{
    /// The vertices as the records store them with a skin over the bone
    /// palette, which is what a model document holds (10.4).
    Skinned,
    /// The palette applied once, so every slot is plain game space geometry
    /// and the document needs neither skeleton nor clips. What a map places:
    /// a character standing on a map stands in its rest pose.
    Rest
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
/// reaches the packs holding the records this one names. With
/// SkinPose::Rest every slot comes out in game space and the scene carries
/// neither skeleton nor clips, whatever `clips` says. `hasSkeleton`, when
/// given, is set to whether the record itself carries a skeleton - true even
/// under SkinPose::Rest, where the scene it comes back with carries none -
/// which is what a caller with no skin to give a skeleton (OBJ) tells its
/// warning from. Shared with the tests, which check the scene before it ever
/// reaches a file.
[[nodiscard]] Result<GltfScene> buildGltfScene(const container::Pack& pack, const std::string& chunk,
                                               const ExportContext& context, std::vector<std::string>& warnings,
                                               ClipSelection clips = ClipSelection::Own,
                                               SkinPose pose = SkinPose::Skinned, bool* hasSkeleton = nullptr);

/// Takes the slots whose mesh is a helper box (geometry::isHelperBox) out of
/// `scene` where another slot carries a mesh; a model of helper boxes alone
/// keeps them. How many it took out.
size_t leaveOutHelperBoxes(GltfScene& scene);

} // namespace th::exporter
