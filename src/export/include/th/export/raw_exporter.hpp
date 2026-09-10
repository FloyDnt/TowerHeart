#pragma once

#include <th/export/exporter.hpp>

namespace th::exporter {

/// Writes an asset exactly as the installation stores it: the bytes of the
/// record inside its pack, or the whole file for an asset that is one. Nothing
/// is decoded, so this is the fallback for the kinds no format exporter takes
/// yet, and the reference the format exporters are checked against.
class RawExporter : public IExporter
{
public:
    /// Extension of a record dump. The bytes are a record of a pack, not a
    /// file of any format, so they get a neutral one; a loose asset keeps the
    /// extension it already has.
    static constexpr const char* kRecordExtension = "bin";

    [[nodiscard]] std::string name() const override { return "raw"; }
    [[nodiscard]] bool accepts(AssetKind kind) const override;
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

} // namespace th::exporter
