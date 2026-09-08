#pragma once

#include <th/core/json.hpp>
#include <th/export/exporter.hpp>

namespace th::exporter {

/// Writes the text of an installation: the string tables as a `.csv` and a
/// `.json` of the same shape (SCENE ID, TEXT ID and the five language
/// columns), the XML block of a pack as the pack stores it, and the quests as
/// one `quests.json` with every string of every record resolved.
///
/// None of that is a record of the catalog - a table is a field of a pack or
/// an enciphered file of its own, the quests are read out of the records of a
/// file whose asset is its byte code - so textAssets() lists them as assets of
/// the installation under keys of their own. Going through the plan that way
/// is what gives them a folder, a name free of collisions, a line in
/// report.json and a dry run, exactly like every other asset.
class TextExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "text"; }
    using IExporter::accepts;
    [[nodiscard]] bool accepts(AssetKind kind) const override { return kind == AssetKind::Text; }
    /// Of the `text` assets only the ones textAssets() names; the quest file
    /// and the language name file are not its business.
    [[nodiscard]] bool accepts(const AssetRef& asset) const override;
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

/// The text an installation carries, as assets of kind `text` this exporter
/// takes: one per string table (`<file>|text` for a Language file,
/// `<pack>|text:<item>` for a table inside a pack), one per XML block of a
/// pack (`<pack>|xml` for item 28, `<pack>|xml:<item>` for the extra blocks of
/// the system pack) and one for the quests (`<file>|text:quests`). Each name
/// is the file the block records itself under, which is what tells apart two
/// blocks of one pack that share a dictionary tag.
///
/// Reads the packs and the Language files through the context, which keeps the
/// tables for the run that follows.
[[nodiscard]] Result<std::vector<AssetRef>> textAssets(const ExportContext& context);

/// One string table as the exporter writes it: the columns `SCENE ID`,
/// `TEXT ID` and the five languages under the headers the game itself gives
/// them, then one line per row that carries both ids. RFC 4180 escaping (a
/// field with a comma, a quote or a line break is quoted, a quote inside it
/// doubled), CR LF line ends and a byte order mark, without which a
/// spreadsheet reads the accented text of the four translated columns in
/// whatever encoding the machine defaults to.
[[nodiscard]] std::string tableToCsv(const text::StringTable& table);

/// The same rows and the same columns as a JSON document, plus the tag and
/// the place the table was read from.
[[nodiscard]] json::Value tableToJson(const text::StringTable& table);

/// Chunk of the key that stands for the quests of the installation.
inline constexpr const char* kQuestsChunk = "text:quests";

/// Name the file of the quests goes out under.
inline constexpr const char* kQuestsName = "quests";

} // namespace th::exporter
