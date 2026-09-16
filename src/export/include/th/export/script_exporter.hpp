#pragma once

#include <th/export/exporter.hpp>

namespace th::exporter {

/// Writes the Lua 5.0 byte code of the game as text: one `<name>.lua` per
/// chunk with the source the decompiler rebuilds from it, `<name>.stored.lua`
/// beside it wherever the record kept the source the editor compiled, and
/// `<name>.lst.txt` with the byte code listing when the options ask for it.
///
/// Chunks are not records of the catalog - they are fields of the assets that
/// carry them - so this exporter takes the assets they live in: a map (the
/// scripts of its objects, of the map itself and the bodies of its cutscenes),
/// an entity template of a pack, a campaign record of the system pack (kind
/// `script`, keyed by the field path that reaches it), a loose byte code file,
/// and the quest file, whose records keep a script apiece. An asset holding one
/// chunk lands on the name the plan gave it; one holding several fills a folder
/// of that name, where a chunk is named after the field it sits in.
///
/// Two chunks of the installation are refused by the decompiler (byte code
/// edited by hand in one, a broken string in the other). Those go out as a
/// listing under a comment naming the reason - a warning of the run, not a
/// failure.
class ScriptExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "script"; }
    using IExporter::accepts;
    [[nodiscard]] bool accepts(AssetKind kind) const override;
    /// Of the `text` assets only the quest file, whose records carry byte
    /// code; the tables and the language name file carry none.
    [[nodiscard]] bool accepts(const AssetRef& asset) const override;
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

/// Extension of a chunk that came out as source, of the source the record
/// stored, and of a byte code listing.
inline constexpr const char* kScriptExtension = "lua";
inline constexpr const char* kStoredScriptExtension = "stored.lua";
inline constexpr const char* kScriptListingExtension = "lst.txt";

} // namespace th::exporter
