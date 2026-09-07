#pragma once

#include <th/export/exporter.hpp>

namespace th::exporter {

/// Writes the sounds of the installation: the records of the packs (sound
/// effects and the voice lines of the voice packs) and the loose dialogue
/// files. Either decoded to 16 bit PCM in a wave file - which is the only way
/// an IMA ADPCM record or an MP3 becomes something every tool reads, and which
/// keeps the loop points in a sampler chunk - or as the record stores it,
/// byte for byte. Which of the two comes from ExportOptions::audioFormat.
class SoundExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "sound"; }
    [[nodiscard]] bool accepts(AssetKind kind) const override;
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

} // namespace th::exporter
