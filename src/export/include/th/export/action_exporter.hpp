#pragma once

#include <th/core/json.hpp>
#include <th/effect/effect.hpp>
#include <th/export/exporter.hpp>
#include <th/project/chunk_index.hpp>

#include <filesystem>
#include <string>

namespace th::exporter {

/// What the sounds of an action are looked up against: the pack the action
/// lies in, whose main list holds most of the sound records, and the chunk
/// index of the installation for the rest. Either may be null; a sound nothing
/// finds is written as the chunk and name the event stores.
struct ActionResolver
{
    const container::Pack* pack = nullptr;
    const project::ChunkIndex* chunks = nullptr;
    std::filesystem::path gameRoot; // the chunk index hands out absolute paths; they are written relative to this
};

/// Where the sound chunk of an event leads: the file that holds the record
/// and the name the record itself carries.
struct ResolvedSound
{
    bool resolved = false;
    std::string file;           // "Resources/Character Beetle.prp", relative to the game root when one is known
    std::string name;           // the name of the sound record, when the record is at hand
    std::filesystem::path path; // the same file as it was found, absolute when the pack or the index is
};

[[nodiscard]] ResolvedSound resolveSound(const std::string& chunk, const ActionResolver& resolver);

/// The JSON of a sound action: its ids and limits, then every event with its
/// sound, what the sound resolves to, and the fields named after the schema
/// where the schema names them. The CLI and the exporter write the same
/// document.
[[nodiscard]] json::Value actionJson(const effect::Action& action, const ActionResolver& resolver);

/// The JSON of item 71 of the system pack: the seven target priority sets.
[[nodiscard]] json::Value targetPrioritiesJson(const effect::TargetPriorities& priorities);

/// The JSON of item 78 of the system pack: every slot with what its global id
/// names among the actions and effects of the pack, when the loaders are given.
[[nodiscard]] json::Value actionSlotsJson(const effect::ActionSlots& slots, const effect::ActionLoader* actions,
                                          const effect::EffectLoader* effects);

/// Writes a sound action as a JSON document of its events.
class ActionExporter : public IExporter
{
public:
    [[nodiscard]] std::string name() const override { return "action"; }
    [[nodiscard]] bool accepts(AssetKind kind) const override { return kind == AssetKind::Action; }
    [[nodiscard]] Result<ExportOutput> run(const AssetRef& asset, const ExportTarget& target,
                                           const ExportOptions& options, const ExportContext& context,
                                           const ProgressCallback& progress, const CancelToken& cancel) override;
};

} // namespace th::exporter
