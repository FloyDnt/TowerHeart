#pragma once

#include <th/core/asset.hpp>
#include <th/core/job_system.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace th::exporter {

using th::AssetKind;
using th::AssetRef;

struct ExportOptions
{
    std::filesystem::path outputDir;
    bool overwrite = true;
    bool flipTextures = false;  // first row at the bottom
    bool embedTextures = false; // glTF: textures inside the .glb
    bool includeAnimations = true;
    std::string textureFormat = "png"; // png | dds | tga
    std::string modelFormat = "gltf";  // gltf | glb | obj
    std::string audioFormat = "wav";   // wav | ogg
    std::string videoFormat = "mp4";   // mp4 | png-sequence
};

struct ExportReport
{
    std::vector<std::filesystem::path> written;
    std::vector<std::string> warnings;
};

/// One exporter per output family. Exporters are registered at start-up and
/// looked up by the asset kind they accept.
class IExporter
{
public:
    virtual ~IExporter() = default;
    [[nodiscard]] virtual std::string name() const = 0;
    [[nodiscard]] virtual bool accepts(AssetKind kind) const = 0;
    [[nodiscard]] virtual Result<ExportReport> run(const AssetRef& asset, const ExportOptions& options,
                                                   const ProgressCallback& progress, const CancelToken& cancel) = 0;
};

class ExporterRegistry
{
public:
    void add(std::unique_ptr<IExporter> exporter);
    [[nodiscard]] std::vector<IExporter*> exportersFor(AssetKind kind) const;
    [[nodiscard]] const std::vector<std::unique_ptr<IExporter>>& all() const { return m_exporters; }

private:
    std::vector<std::unique_ptr<IExporter>> m_exporters;
};

} // namespace th::exporter
