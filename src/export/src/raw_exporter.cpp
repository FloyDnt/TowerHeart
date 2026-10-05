#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/export/export_job.hpp>
#include <th/export/raw_exporter.hpp>

namespace th::exporter {

bool RawExporter::accepts(AssetKind kind) const
{
    switch (kind) {
    // every class a resource pack record can carry that no format exporter
    // takes yet, plus whatever the catalog could not classify; pictures,
    // models, sounds, video, window layouts and sound actions belong to the
    // exporters that write them as files instead of dumps. A mesh and a material stay here: on its own a
    // mesh has neither the bone palette nor the material that only a model
    // record names, and a material is nothing a scene format can hold without
    // geometry, so the record itself is the honest answer for both
    case AssetKind::Mesh:
    case AssetKind::Animation:
    case AssetKind::Material:
    case AssetKind::Shader:
    case AssetKind::Template:
    case AssetKind::Effect:
    case AssetKind::Editor:
    case AssetKind::Peripheral:
    // a font is a TrueType file of the installation: copied as it lies
    case AssetKind::Font:
    case AssetKind::Unknown: return true;
    default: return false;
    }
}

Result<ExportOutput> RawExporter::run(const AssetRef& asset, const ExportTarget& target, const ExportOptions& options,
                                      const ExportContext& context, const ProgressCallback& progress,
                                      const CancelToken& cancel)
{
    const std::filesystem::path source = context.resolve(asset);
    ExportOutput output;

    if (asset.chunk.empty()) {
        // a loose file: copied as it lies, under the extension it already has
        progress({0.2f, "reading the file"});
        Result<Bytes> data = file::readAll(source);
        if (!data) {
            return data.error();
        }
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }
        const std::filesystem::path out = target.file(file::extension(source));
        if (!options.overwrite && std::filesystem::exists(out)) {
            output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
            return output;
        }
        if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
            return status.error();
        }
        progress({0.8f, "writing"});
        if (const Status status = file::writeAll(out, ByteSpan(*data)); !status) {
            return status.error();
        }
        output.written.push_back(out);
        output.bytes = data->size();
        return output;
    }

    progress({0.2f, "reading the pack"});
    const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(source);
    if (!pack) {
        return pack.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }
    // the catalog indexes the records of the namespaces (templates, effects,
    // actions, editor objects) as well as those of the main asset list, and
    // records the span of each; only the main list has a lookup by chunk, so
    // the span of the catalog entry is what a namespace record is cut by
    ByteSpan bytes;
    const project::AssetEntry* entry = context.catalog != nullptr ? context.catalog->find(asset) : nullptr;
    if (entry != nullptr && entry->size > 0 && entry->offset + entry->size <= (*pack)->bytes().size()) {
        bytes = (*pack)->bytes().subspan(static_cast<size_t>(entry->offset), static_cast<size_t>(entry->size));
    } else if (const container::AssetRecord* record = (*pack)->findRecord(asset.chunk); record != nullptr) {
        bytes = (*pack)->recordBytes(*record);
    } else {
        return Error("no record " + asset.chunk + " in " + file::toUtf8(source));
    }
    const std::filesystem::path out = target.file(kRecordExtension);
    if (!options.overwrite && std::filesystem::exists(out)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
        return output;
    }
    if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
        return status.error();
    }
    progress({0.8f, "writing"});
    if (const Status status = file::writeAll(out, bytes); !status) {
        return status.error();
    }
    output.written.push_back(out);
    output.bytes = bytes.size();
    return output;
}

} // namespace th::exporter
