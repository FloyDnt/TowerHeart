#pragma once

#include <th/core/json.hpp>
#include <th/export/exporter.hpp>
#include <th/interface/layout.hpp>
#include <th/project/chunk_index.hpp>
#include <th/text/localisation.hpp>

#include <filesystem>
#include <string>

namespace th::exporter {

/// What a layout is written against: the pictures it may name, the string
/// tables its text keys point into and the chunk index of the installation
/// for the models, animations and effects of other packs. Every member may be
/// null; a reference that nothing resolves is written as it lies.
struct LayoutResolver
{
    const ui::PictureIndex* pictures = nullptr;
    const text::LocalizationIndex* strings = nullptr;
    const project::ChunkIndex* chunks = nullptr;
    std::filesystem::path gameRoot; // the chunk index hands out absolute paths; they are written relative to this
};

/// Where a reference of a control leads, in words: the record, the file or
/// the text it resolves to, or nothing.
struct ResolvedReference
{
    ui::ReferenceKind kind = ui::ReferenceKind::Unknown;
    bool resolved = false;
    std::string target; // "Interface.prp|[MAIN_TEXT]IMG\0", "Resources/Minion.prp", "Overlord.TTF"
    std::string text;   // the line of the string tables a text key names
    bool isKey = false; // the text is a key rather than a literal
};

[[nodiscard]] ResolvedReference resolveReference(const ui::Control& control, u32 fieldId,
                                                 const ui::Reference& reference, const LayoutResolver& resolver);

/// The JSON of a layout: the window, then every control with its walk from
/// the top list of the pack (ui::layoutWalk()), its place, its fields named
/// after the schema where the schema names them, its references with what
/// they resolve to and its children. The CLI and the exporter write the same
/// document.
[[nodiscard]] json::Value layoutJson(const ui::Layout& layout, const LayoutResolver& resolver);

/// Writes a window layout as a JSON tree of its controls.
class LayoutExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "layout"; }
    [[nodiscard]] bool accepts(AssetKind kind) const override { return kind == AssetKind::Layout; }
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

} // namespace th::exporter
