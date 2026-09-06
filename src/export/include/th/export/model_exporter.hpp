#pragma once

#include <th/export/exporter.hpp>
#include <th/export/gltf_writer.hpp>

namespace th::exporter {

/// Writes a model record as glTF 2.0: one node per mesh slot under a root
/// named after the record, materials reduced to a base colour and a normal
/// map, and the pictures as PNG beside the document or inside it. Whether the
/// document is a .gltf with its .bin or a single .glb comes from
/// ExportOptions::modelFormat, embedding from ExportOptions::embedTextures.
///
/// Slots that ride a bone palette are written in their rest pose and carry no
/// skin: joints and clips belong to the next task, and the report says so per
/// model rather than leaving a viewer to guess why nothing moves.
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
/// glTF document needs: slots posed and brought into game space, materials
/// with their pictures loaded, warnings for what the records leave open.
/// `context` reaches the packs holding the records this one names. Shared with
/// the tests, which check the scene before it ever reaches a file.
[[nodiscard]] Result<GltfScene> buildGltfScene(const container::Pack& pack, const std::string& chunk,
                                               const ExportContext& context, std::vector<std::string>& warnings);

} // namespace th::exporter
