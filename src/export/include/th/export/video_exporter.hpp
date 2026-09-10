#pragma once

#include <th/export/exporter.hpp>

#include <string>

namespace th::exporter {

/// Writes the video files of the installation. Either as a numbered sequence
/// of PNG pictures next to a wave file of the sound track - which needs no
/// encoder at all and loses nothing - or, where this build carries the
/// encoders for it, as one MP4. Which of the two comes from
/// ExportOptions::videoFormat.
class VideoExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "video"; }
    [[nodiscard]] bool accepts(AssetKind kind) const override;
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

/// Name of the picture of one frame: the base name, an underscore and the
/// index padded with zeros to `digits`, so that the files sort in playing
/// order in any tool that sorts by name.
[[nodiscard]] std::string frameFileName(const std::string& baseName, u32 index, u32 digits);

/// How many digits the index of a frame takes in a file of `frameCount`
/// frames. Four at the least, so that the shortest clip of the game is named
/// the same way as the longest.
[[nodiscard]] u32 frameIndexDigits(u32 frameCount);

} // namespace th::exporter
