#pragma once

#include <th/export/exporter.hpp>

namespace th::exporter {

/// Writes the pictures of the installation as files an image tool opens:
/// PNG or TGA out of the decoded texels of one mip level, or DDS carrying the
/// stored mip chain unconverted, which is the only lossless way out for a
/// block compressed texture. A loose DDS asked for as DDS is copied byte for
/// byte. Which of the three, which level and whether the first row goes at the
/// bottom come from ExportOptions.
class ImageExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "image"; }
    [[nodiscard]] bool accepts(AssetKind kind) const override;
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

/// Suffix the file of one cube map face carries, faces counted the way DDS
/// stores them and glTF names them: +X, -X, +Y, -Y, +Z, -Z.
[[nodiscard]] const char* cubeFaceSuffix(u32 face);

} // namespace th::exporter
