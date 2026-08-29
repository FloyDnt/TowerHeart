#pragma once

#include <th/core/json.hpp>
#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/map/template_index.hpp>

#include <string>

namespace th::cli {

/// Same sentinel as map::Entity::templateId "none"; named here so the CLI
/// does not have to pull in th_render for render::kNoTemplateId.
inline constexpr u32 kNoTemplateId = 0xFFFFFFFFu;

/// Lower case, singular name of an entity family, in the style
/// asset_kind_name() uses for machine readable output.
[[nodiscard]] std::string familyName(map::EntityFamily family);

/// Scale a placed entity ends up at: the seed byte rolled over the template's
/// range, or the plain size when the entity carries no seed or `tpl` is null.
/// The same formula render::instanceScale uses (7.3), duplicated here so the
/// command line tool stays free of th_render and its OpenGL dependency.
[[nodiscard]] f32 resolvedScale(const map::ObjectTemplate* tpl, const map::Entity& entity);

/// Heading in degrees of the entity's local +Z axis around world Y, read off
/// the quaternion with the same column-vector convention
/// render::instanceTransform builds it in (7.3): a cheap way to scan
/// rotations in a spreadsheet, not a claim about which local axis the game
/// treats as "forward".
[[nodiscard]] f32 yawDegrees(const Quat& rotation);

/// Counts thcli map prints once a template index resolves the entities of a
/// map: entities carrying a template id that TemplateIndex actually finds,
/// alongside the layer counts of 7.7.
struct MapTemplateCounts
{
    size_t entities = 0;
    size_t resolved = 0;    // template id present and found in `templates`
    size_t families = 0;    // distinct entity families the map uses
    size_t groups = 0;      // map.groups.size()
    size_t spawnGroups = 0; // map.spawnGroups.size()
    size_t cameras = 0;     // map.cameras.size()
};

[[nodiscard]] MapTemplateCounts computeMapTemplateCounts(const map::Map& map, const map::TemplateIndex& templates);

/// The entity of `map` carrying `id`, searched across every group; null when
/// none does. O(entities), fine for the handful of spawner lookups a report
/// needs and not meant for a hot path.
[[nodiscard]] const map::Entity* findMapEntity(const map::Map& map, u32 id);

/// Adds templateName, modelChunk, family and scale to one entity's JSON, plus
/// targetName when the entity is a spawner whose target resolves to a named
/// entity: most targets are logic entities (sides, squads, script agents)
/// named through field 60 rather than a template, so that name is tried
/// first, with the target's template name as a fallback. A pure function
/// over Map + TemplateIndex so the --json path and its test build the exact
/// same object.
void addResolvedEntityFields(json::Value& entityJson, const map::Entity& entity, const map::Map& map,
                             const map::TemplateIndex& templates);

/// One CSV field, quoted only when it holds the separator, a quote or a
/// newline; embedded quotes are doubled (RFC 4180).
[[nodiscard]] std::string csvField(const std::string& value);

/// The full CSV text (UTF-8, comma separated, header row) of every entity of
/// `map`, resolved against `templates`: id, template, templateName, family,
/// group, x, y, z, yaw, scale, script, modelChunk, targetId.
[[nodiscard]] std::string buildEntityCsv(const map::Map& map, const map::TemplateIndex& templates);

} // namespace th::cli
