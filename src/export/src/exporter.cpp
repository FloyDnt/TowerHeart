#include <th/export/exporter.hpp>

namespace th::exporter {

void ExporterRegistry::add(std::unique_ptr<IExporter> exporter)
{
    m_exporters.push_back(std::move(exporter));
}

std::vector<IExporter*> ExporterRegistry::exportersFor(AssetKind kind) const
{
    std::vector<IExporter*> out;
    for (const auto& e : m_exporters) {
        if (e->accepts(kind)) {
            out.push_back(e.get());
        }
    }
    return out;
}

} // namespace th::exporter
