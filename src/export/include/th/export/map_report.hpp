#pragma once

// The entity report of a map: the CSV and the JSON fields the map command of
// the command line tool prints and the map exporter writes beside its scene,
// so that the two answer the same numbers.

#include <th/container/pack.hpp>
#include <th/core/json.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>

namespace th::geometry {
class PackSource;
}

namespace th::exporter {

/// The state the structure pieces whose template lists states go out in, and
/// the one the entity report names their model in, where no stage gives a
/// piece a state of its own: the state a map opens in in the viewer.
inline constexpr int kExportedState = 0;

/// What the entity report reads: the map, the templates that resolve its
/// entities and the stage of the story its structure pieces go out at
/// (map::stageStates; null for none, every piece in kExportedState).
struct EntityReport
{
    const map::Map& map;
    const map::TemplateIndex& templates;
    const map::StageStates* stage = nullptr;
    /// The state of the structure pieces no stage sets (ExportOptions::mapStructureState).
    int structureState = kExportedState;
    /// The helper boxes are drawn and kept (ExportOptions::helperBoxes): the
    /// stand-in where a piece names it.
    bool helperBoxes = false;
    /// The models of helper boxes alone (helperBoxModels): without helperBoxes
    /// they are drawn and written for no entity. Null for none.
    const std::set<std::string>* leftOut = nullptr;

    /// The model an entity of `tpl` is drawn and exported with: map::drawnModel
    /// in the state the stage gives it, else in structureState (a destructible
    /// prop in none: the model of its template); with helperBoxes, the stand-in
    /// where the piece names it (map::standInModel); without, none for a model
    /// of `leftOut`.
    [[nodiscard]] std::string drawnModel(const map::Entity& entity, const map::ObjectTemplate& tpl) const;
};

/// Opens a pack of the installation: through a pack cache, or the context of
/// an export.
using PackOpen = std::function<Result<std::shared_ptr<const container::Pack>>(const std::filesystem::path&)>;

/// The models the entities of `report` are drawn with that hold helper boxes
/// alone (geometry::helperBoxesAlone), each read once from the pack that holds
/// it (map::modelPackFor), the meshes it names in other packs through `source`
/// (null: those of its own pack alone): what the view and an export leave out
/// while the helper boxes are hidden. The four the maps place: Forge
/// Walkplanes and Armory_Interface on the Tower, Dungeon Balustrade Walkplane
/// on Tower_Dungeon, FLOOR_ARENA on Tower_Spawnpit.
[[nodiscard]] std::set<std::string> helperBoxModels(const EntityReport& report, const PackOpen& open,
                                                    const geometry::PackSource* source);

/// Lower case, singular name of an entity family, in the style
/// asset_kind_name() uses for machine readable output.
[[nodiscard]] std::string familyName(map::EntityFamily family);

/// Scale a placed entity ends up at: map::instanceScale, or one when `tpl` is
/// null (an entity whose template no pack of the installation carries).
[[nodiscard]] f32 resolvedScale(const map::ObjectTemplate* tpl, const map::Entity& entity);

/// Heading in degrees of the entity's local +Z axis around world Y, read off
/// the quaternion with the same convention map::instanceMatrix builds it in
/// (7.3): a cheap way to scan rotations in a spreadsheet, not a claim about
/// which local axis the game treats as "forward".
[[nodiscard]] f32 yawDegrees(const Quat& rotation);

/// Counts the map command prints once a template index resolves the entities
/// of a map: entities carrying a template id that TemplateIndex actually finds,
/// alongside the layer counts of 7.7.
struct MapTemplateCounts
{
    size_t entities = 0;
    size_t resolved = 0;    // template id present and found in `templates`
    size_t families = 0;    // distinct entity families the map uses
    size_t groups = 0;      // map.groups.size()
    size_t spawnGroups = 0; // map.spawnGroups.size()
    size_t cameras = 0;     // map.cameras.size()
    size_t lights = 0;      // entities carrying a point light block
    size_t zones = 0;       // entities of the environment zone class
};

[[nodiscard]] MapTemplateCounts computeMapTemplateCounts(const map::Map& map, const map::TemplateIndex& templates);

/// The entity of `map` carrying `id`, searched across every group; null when
/// none does. O(entities), fine for the handful of spawner lookups a report
/// needs and not meant for a hot path.
[[nodiscard]] const map::Entity* findMapEntity(const map::Map& map, u32 id);

/// Adds templateName, modelChunk (the model the template names itself),
/// drawnModel (the one the entity is drawn and exported with,
/// EntityReport::drawnModel; empty for none), family and scale to one
/// entity's JSON, plus targetName when the entity is a spawner whose target
/// resolves to a named entity: most targets are logic entities (sides, squads, script agents)
/// named through field 60 rather than a template, so that name is tried
/// first, with the target's template name as a fallback. A pure function
/// over Map + TemplateIndex so the --json path and its test build the exact
/// same object.
void addResolvedEntityFields(json::Value& entityJson, const map::Entity& entity, const EntityReport& report);

/// One CSV field, quoted only when it holds the separator, a quote or a
/// newline; embedded quotes are doubled (RFC 4180).
[[nodiscard]] std::string csvField(const std::string& value);

/// The full CSV text (UTF-8, comma separated, header row) of every entity of
/// the map of `report`, resolved against its templates: id, template, templateName, family,
/// group, x, y, z, yaw, scale, script, modelChunk, targetId, drawnModel. The
/// last column came last so that a reader by position keeps the others.
[[nodiscard]] std::string buildEntityCsv(const EntityReport& report);

/// The calls of the scripts of `map` the way the map command prints them
/// with --json: the counts, the census per function (what every argument
/// position was found to name) and the arrows with both ends placed.
[[nodiscard]] json::Value scriptCallsJson(const map::Map& map, const map::MapScriptCalls& calls);

} // namespace th::exporter
