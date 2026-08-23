#include <th/export/gltf_writer.hpp>

namespace th::exporter {

Result<std::vector<std::filesystem::path>> writeGltf(const GltfScene& scene, const std::filesystem::path& outputPath,
                                                     const GltfOptions& options)
{
    (void)scene;
    (void)options;
    return Error("the glTF writer is not implemented yet: " + outputPath.string() + " (see the plan: Phase 9)");
}

} // namespace th::exporter
