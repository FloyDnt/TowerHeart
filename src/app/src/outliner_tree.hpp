#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The open map as the outliner lists it: the object groups of the file with
// their entities in the order of the file, then the layers. Free of Qt, so the
// rows, the search, the selection rules and the set of hidden entities are
// tested without a window; the panel only shows what this builds.
namespace th::app {

/// What a row of the outliner stands for.
enum class OutlinerKind : u8
{
    Group,      // an object group of item 21; `index` is its place in map.groups
    Entity,     // an entity; `id` is its field 10
    Section,    // the head of a layer; `section` says which
    SpawnGroup, // a spawn group of item 100; `index` is its place in map.spawnGroups
    SpawnUnit,  // a unit of that group
    Camera,     // a camera of item 102; `id` is its field 10
    Cutscene,   // a cutscene or a rail of item 103; `index` is its place in map.cutscenes
    Body,       // a cutscene body of item 120; `index` is its place in map.cutsceneBodies
};

/// The layers listed after the groups, in this order.
enum class OutlinerSection : u8
{
    SpawnGroups,
    Cameras,
    Cutscenes,
    Bodies,
    Lights,
    Zones,
};

struct OutlinerRow
{
    OutlinerKind kind = OutlinerKind::Entity;
    OutlinerSection section = OutlinerSection::SpawnGroups; // Section rows
    std::string name;                                       // the first column
    std::string detail;                                     // the second: the template of an entity, a count
    u32 id = 0;
    u32 index = 0;
    map::EntityFamily family = map::EntityFamily::Logic; // Entity rows
    bool placed = false;                                 // Entity rows: the entity carries a position
    bool base = false;                                   // Group rows: BASE, which is always drawn
    /// The entities a spawn group puts its units at (its spawn points), the
    /// cameras a cutscene cuts between.
    std::vector<u32> members;
    std::vector<OutlinerRow> children;
    /// The name, the detail and the id in lower case: what the search reads.
    std::string haystack;
};

/// Where the row of an entity stands among the groups: rows[group].children[child].
struct OutlinerPlace
{
    u32 group = 0;
    u32 child = 0;
};

struct OutlinerTree
{
    /// The groups of the map first, `groupCount` of them, then the sections
    /// of the layers that hold anything.
    std::vector<OutlinerRow> rows;
    size_t groupCount = 0;
    size_t entityCount = 0;
    /// The place of the row of every entity under the groups, by id.
    std::unordered_map<u32, OutlinerPlace> places;

    [[nodiscard]] std::optional<OutlinerPlace> placeOf(u32 entityId) const;
    [[nodiscard]] const OutlinerRow* entityRow(u32 entityId) const;
};

/// The name of a template by its global id; empty for none.
using TemplateNames = std::function<std::string(u32 templateId)>;

/// What the outliner calls an entity: its script name, the name of a logic
/// entity (field 60), the name of its template, or "entity <id>".
[[nodiscard]] std::string outlinerEntityName(const map::Entity& entity, std::string_view templateName);

/// The row of one entity.
[[nodiscard]] OutlinerRow outlinerEntityRow(const map::Entity& entity, const TemplateNames& templateName);

/// The rows of `map`: every group with its entities, then the spawn groups
/// with their units, the cameras, the cutscenes and rails, the cutscene
/// bodies, the point lights and the zones (`zoneEntities`, the entities the
/// scene draws a zone for). A layer with nothing in it has no section.
[[nodiscard]] OutlinerTree buildOutlinerTree(const map::Map& map, const TemplateNames& templateName,
                                             std::span<const u32> zoneEntities);

/// The sections of the layers alone, as buildOutlinerTree() puts them after
/// the groups.
[[nodiscard]] std::vector<OutlinerRow> buildOutlinerSections(const map::Map& map, const TemplateNames& templateName,
                                                             std::span<const u32> zoneEntities);

/// What narrows the tree.
struct OutlinerQuery
{
    /// Searched for in names, template names and ids, case-insensitively.
    std::string text;
    /// Entity rows of these families are left out (the family switches of
    /// the Map panel).
    std::vector<map::EntityFamily> hiddenFamilies;
    /// Only the entities of `selection` (sorted) are left.
    bool selectedOnly = false;
    std::vector<u32> selection;

    [[nodiscard]] bool empty() const { return text.empty() && hiddenFamilies.empty() && !selectedOnly; }
};

/// A row the query left and the rows it left under it, by their places among
/// the children of the row above.
struct OutlinerViewNode
{
    u32 row = 0;
    std::vector<OutlinerViewNode> children;
};

/// The rows a query leaves. A group stays while one of its entities matches,
/// or with all of them when its own name does; an empty group stays while
/// nothing narrows the tree. A section stays while something under it does.
[[nodiscard]] std::vector<OutlinerViewNode> filterOutliner(const OutlinerTree& tree, const OutlinerQuery& query);

/// The view node of the top row `top` standing at `index` of the tree, or
/// nullopt when the query leaves it out: filterOutliner() for one top row.
[[nodiscard]] std::optional<OutlinerViewNode> filterOutlinerRow(const OutlinerRow& top, size_t index,
                                                                const OutlinerQuery& query);

/// Whether an entity row passes the families and the selection of `query`
/// (the text aside).
[[nodiscard]] bool outlinerEntityPasses(const OutlinerRow& row, const OutlinerQuery& query);

/// Whether the query leaves the entity row `row` under `parent` (a group or
/// a section): the families, the selection and the text, which the name of
/// the parent may match instead.
[[nodiscard]] bool outlinerKeepsEntity(const OutlinerRow& parent, const OutlinerRow& row, const OutlinerQuery& query);

/// The entities a click on `row` selects: an entity alone when it stands
/// somewhere; the placed entities of a group or of the lights and zones; the
/// spawn points of a spawn group. Nothing for the other rows.
[[nodiscard]] std::vector<u32> outlinerSelectionOf(const OutlinerRow& row);

/// What the status bar says when a click on `row` selects nothing: a spawn
/// group with no spawn point on the map, a group or a section with no entity
/// placed. Empty for every other row, and for one that selects something.
[[nodiscard]] std::string outlinerNothingText(const OutlinerRow& row);

/// The hidden set with `ids` hidden (`hide`) or shown again, sorted and each
/// once.
[[nodiscard]] std::vector<u32> withHidden(std::vector<u32> hidden, std::span<const u32> ids, bool hide);

/// Every entity of the tree hidden except `keep`: "Hide others".
[[nodiscard]] std::vector<u32> hiddenAllBut(const OutlinerTree& tree, std::span<const u32> keep);

/// The hidden set cut down to the entities the tree carries, so a set kept
/// for a map does not grow with the ids of entities taken out of it.
[[nodiscard]] std::vector<u32> hiddenOnTree(const std::vector<u32>& hidden, const OutlinerTree& tree);

/// The change one step of an edit made to one group: rows taken out and rows
/// added at the end, the way a copy and a new entity stand at the end of
/// their group in the file.
struct OutlinerGroupChange
{
    u32 group = 0;
    std::vector<u32> removed; // places among the children before the change, ascending
    std::vector<OutlinerRow> added;
};

/// The changes that bring the groups of `tree` up to `map`, or nullopt when
/// the groups themselves differ in number or names, or when an entity the
/// tree lists stands in a group other than its own: then the tree is built
/// again. Empty when nothing changed (a move).
[[nodiscard]] std::optional<std::vector<OutlinerGroupChange>>
outlinerGroupChanges(const OutlinerTree& tree, const map::Map& map, const TemplateNames& templateName);

/// Applies `changes` to the groups of `tree`: rows taken out and added, the
/// counts of the groups and the places of the entities brought up to date.
void applyOutlinerChanges(OutlinerTree& tree, std::span<const OutlinerGroupChange> changes);

} // namespace th::app
