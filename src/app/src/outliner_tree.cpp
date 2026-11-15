#include "outliner_tree.hpp"

#include <th/core/strings.hpp>

#include <algorithm>
#include <unordered_set>

namespace th::app {

namespace {

std::string countOf(size_t count, std::string_view one, std::string_view many)
{
    return str::format("{} {}", str::groupDigits(count), count == 1 ? one : many);
}

/// The detail is searched where it is a template name: the counts of a group
/// or a spawn group would match every row of their kind.
void fillHaystack(OutlinerRow& row)
{
    row.haystack = str::toLower(row.name);
    const bool templateDetail = row.kind == OutlinerKind::Entity || row.kind == OutlinerKind::SpawnUnit;
    if (templateDetail && !row.detail.empty()) {
        row.haystack += '\n';
        row.haystack += str::toLower(row.detail);
    }
    if (row.id != 0) {
        row.haystack += '\n';
        row.haystack += std::to_string(row.id);
    }
}

OutlinerRow plainRow(OutlinerKind kind, std::string name, std::string detail, u32 id, u32 index)
{
    OutlinerRow row;
    row.kind = kind;
    row.name = std::move(name);
    row.detail = std::move(detail);
    row.id = id;
    row.index = index;
    fillHaystack(row);
    return row;
}

OutlinerRow sectionRow(OutlinerSection section, std::string_view title, std::vector<OutlinerRow> children)
{
    OutlinerRow row;
    row.kind = OutlinerKind::Section;
    row.section = section;
    row.name = std::string(title);
    row.detail = str::groupDigits(children.size());
    row.children = std::move(children);
    // a section is found by what it holds, not by its own title: no haystack
    return row;
}

std::string groupDetail(size_t count)
{
    return countOf(count, "entity", "entities");
}

bool contains(std::string_view haystack, std::string_view needle)
{
    return needle.empty() || haystack.find(needle) != std::string_view::npos;
}

} // namespace

std::optional<OutlinerPlace> OutlinerTree::placeOf(u32 entityId) const
{
    const auto found = places.find(entityId);
    if (found == places.end()) {
        return std::nullopt;
    }
    return found->second;
}

const OutlinerRow* OutlinerTree::entityRow(u32 entityId) const
{
    const std::optional<OutlinerPlace> place = placeOf(entityId);
    if (!place || place->group >= groupCount || place->group >= rows.size()) {
        return nullptr;
    }
    const std::vector<OutlinerRow>& children = rows[place->group].children;
    return place->child < children.size() ? &children[place->child] : nullptr;
}

std::string outlinerEntityName(const map::Entity& entity, std::string_view templateName)
{
    if (!entity.scriptName.empty()) {
        return entity.scriptName;
    }
    if (!entity.displayName.empty()) {
        return entity.displayName;
    }
    if (!templateName.empty()) {
        return std::string(templateName);
    }
    return str::format("entity {}", entity.id);
}

OutlinerRow outlinerEntityRow(const map::Entity& entity, const TemplateNames& templateName)
{
    const std::string templ =
        entity.templateId != 0xFFFFFFFFu && templateName ? templateName(entity.templateId) : std::string();
    OutlinerRow row;
    row.kind = OutlinerKind::Entity;
    row.name = outlinerEntityName(entity, templ);
    row.detail = templ;
    row.id = entity.id;
    row.family = entity.family();
    row.placed = entity.hasTransform;
    fillHaystack(row);
    return row;
}

std::vector<OutlinerRow> buildOutlinerSections(const map::Map& map, const TemplateNames& templateName,
                                               std::span<const u32> zoneEntities)
{
    std::vector<OutlinerRow> sections;

    std::vector<OutlinerRow> spawns;
    for (size_t s = 0; s < map.spawnGroups.size(); ++s) {
        const map::SpawnGroup& group = map.spawnGroups[s];
        OutlinerRow row = plainRow(OutlinerKind::SpawnGroup, group.name,
                                   str::format("{}, {}", countOf(group.units.size(), "unit", "units"),
                                               countOf(group.points.size(), "point", "points")),
                                   group.id, static_cast<u32>(s));
        for (const map::SpawnPoint& point : group.points) {
            row.members.push_back(point.entityId);
        }
        for (size_t u = 0; u < group.units.size(); ++u) {
            const map::SpawnUnit& unit = group.units[u];
            const std::string templ =
                unit.templateId != 0xFFFFFFFFu && templateName ? templateName(unit.templateId) : std::string();
            row.children.push_back(plainRow(OutlinerKind::SpawnUnit, unit.name, templ, 0, static_cast<u32>(u)));
        }
        spawns.push_back(std::move(row));
    }
    if (!spawns.empty()) {
        sections.push_back(sectionRow(OutlinerSection::SpawnGroups, "Spawn groups", std::move(spawns)));
    }

    std::vector<OutlinerRow> cameras;
    for (size_t c = 0; c < map.cameras.size(); ++c) {
        const map::MapCamera& camera = map.cameras[c];
        cameras.push_back(plainRow(OutlinerKind::Camera, camera.name,
                                   camera.hasTransform ? std::string() : std::string("no position"), camera.id,
                                   static_cast<u32>(c)));
    }
    if (!cameras.empty()) {
        sections.push_back(sectionRow(OutlinerSection::Cameras, "Cutscene cameras", std::move(cameras)));
    }

    std::vector<OutlinerRow> cutscenes;
    for (size_t c = 0; c < map.cutscenes.size(); ++c) {
        const map::Cutscene& cutscene = map.cutscenes[c];
        OutlinerRow row = plainRow(
            OutlinerKind::Cutscene, cutscene.name,
            str::format("{}, {}", cutscene.rail ? "rail" : "cutscene", countOf(cutscene.shots.size(), "step", "steps")),
            cutscene.id, static_cast<u32>(c));
        for (const map::CutsceneShot& shot : cutscene.shots) {
            for (const u32 camera : {shot.fromCamera, shot.toCamera}) {
                if (camera != 0 && std::find(row.members.begin(), row.members.end(), camera) == row.members.end()) {
                    row.members.push_back(camera);
                }
            }
        }
        cutscenes.push_back(std::move(row));
    }
    if (!cutscenes.empty()) {
        sections.push_back(sectionRow(OutlinerSection::Cutscenes, "Cutscenes and rails", std::move(cutscenes)));
    }

    std::vector<OutlinerRow> bodies;
    for (size_t b = 0; b < map.cutsceneBodies.size(); ++b) {
        const map::CutsceneBody& body = map.cutsceneBodies[b];
        bodies.push_back(plainRow(OutlinerKind::Body, body.name, countOf(body.tracks.size(), "track", "tracks"),
                                  body.id, static_cast<u32>(b)));
    }
    if (!bodies.empty()) {
        sections.push_back(sectionRow(OutlinerSection::Bodies, "Cutscene bodies", std::move(bodies)));
    }

    std::vector<OutlinerRow> lights;
    std::vector<OutlinerRow> zones;
    const std::unordered_set<u32> zoneIds(zoneEntities.begin(), zoneEntities.end());
    for (const map::EntityGroup& group : map.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.hasLight && entity.hasTransform) {
                lights.push_back(outlinerEntityRow(entity, templateName));
            }
            if (zoneIds.contains(entity.id)) {
                zones.push_back(outlinerEntityRow(entity, templateName));
            }
        }
    }
    if (!lights.empty()) {
        sections.push_back(sectionRow(OutlinerSection::Lights, "Point lights", std::move(lights)));
    }
    if (!zones.empty()) {
        sections.push_back(sectionRow(OutlinerSection::Zones, "Environment zones", std::move(zones)));
    }
    return sections;
}

OutlinerTree buildOutlinerTree(const map::Map& map, const TemplateNames& templateName,
                               std::span<const u32> zoneEntities)
{
    OutlinerTree tree;
    tree.rows.reserve(map.groups.size() + 6);
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        OutlinerRow row =
            plainRow(OutlinerKind::Group, group.name, groupDetail(group.entities.size()), 0, static_cast<u32>(g));
        row.base = group.isBase();
        row.children.reserve(group.entities.size());
        for (size_t e = 0; e < group.entities.size(); ++e) {
            const map::Entity& entity = group.entities[e];
            row.children.push_back(outlinerEntityRow(entity, templateName));
            tree.places.emplace(entity.id, OutlinerPlace{static_cast<u32>(g), static_cast<u32>(e)});
        }
        tree.entityCount += group.entities.size();
        tree.rows.push_back(std::move(row));
    }
    tree.groupCount = tree.rows.size();
    for (OutlinerRow& section : buildOutlinerSections(map, templateName, zoneEntities)) {
        tree.rows.push_back(std::move(section));
    }
    return tree;
}

bool outlinerEntityPasses(const OutlinerRow& row, const OutlinerQuery& query)
{
    if (std::find(query.hiddenFamilies.begin(), query.hiddenFamilies.end(), row.family) != query.hiddenFamilies.end()) {
        return false;
    }
    return !query.selectedOnly || std::binary_search(query.selection.begin(), query.selection.end(), row.id);
}

namespace {

/// A group or a spawn group found by its own name brings everything under it
/// that the other conditions let through; a section is no match by itself.
bool parentMatches(const OutlinerRow& parent, std::string_view needle)
{
    return parent.kind != OutlinerKind::Section && !needle.empty() && contains(parent.haystack, needle);
}

bool keepsEntity(bool parentMatched, const OutlinerRow& row, std::string_view needle, const OutlinerQuery& query)
{
    return outlinerEntityPasses(row, query) && (parentMatched || contains(row.haystack, needle));
}

std::optional<OutlinerViewNode> filterTop(const OutlinerRow& top, size_t index, std::string_view needle,
                                          const OutlinerQuery& query)
{
    OutlinerViewNode node{static_cast<u32>(index), {}};
    const bool topMatches = parentMatches(top, needle);
    for (size_t c = 0; c < top.children.size(); ++c) {
        const OutlinerRow& child = top.children[c];
        OutlinerViewNode childNode{static_cast<u32>(c), {}};
        if (child.kind == OutlinerKind::Entity) {
            if (keepsEntity(topMatches, child, needle, query)) {
                node.children.push_back(std::move(childNode));
            }
            continue;
        }
        // the layers hold no entity selection of their own
        if (query.selectedOnly) {
            continue;
        }
        const bool childMatches = contains(child.haystack, needle);
        for (size_t g = 0; g < child.children.size(); ++g) {
            if (childMatches || contains(child.children[g].haystack, needle)) {
                childNode.children.push_back({static_cast<u32>(g), {}});
            }
        }
        if (childMatches || !childNode.children.empty()) {
            node.children.push_back(std::move(childNode));
        }
    }
    const bool emptyGroup = top.kind == OutlinerKind::Group && top.children.empty();
    if (node.children.empty() && !(emptyGroup && query.empty())) {
        return std::nullopt;
    }
    return node;
}

} // namespace

std::optional<OutlinerViewNode> filterOutlinerRow(const OutlinerRow& top, size_t index, const OutlinerQuery& query)
{
    return filterTop(top, index, str::toLower(query.text), query);
}

bool outlinerKeepsEntity(const OutlinerRow& parent, const OutlinerRow& row, const OutlinerQuery& query)
{
    const std::string needle = str::toLower(query.text);
    return keepsEntity(parentMatches(parent, needle), row, needle, query);
}

std::vector<OutlinerViewNode> filterOutliner(const OutlinerTree& tree, const OutlinerQuery& query)
{
    const std::string needle = str::toLower(query.text);
    std::vector<OutlinerViewNode> view;
    view.reserve(tree.rows.size());
    for (size_t r = 0; r < tree.rows.size(); ++r) {
        if (std::optional<OutlinerViewNode> node = filterTop(tree.rows[r], r, needle, query)) {
            view.push_back(std::move(*node));
        }
    }
    return view;
}

std::string outlinerNothingText(const OutlinerRow& row)
{
    if (!outlinerSelectionOf(row).empty()) {
        return {};
    }
    switch (row.kind) {
    case OutlinerKind::SpawnGroup: return "spawn group " + row.name + " has no spawn point on this map";
    case OutlinerKind::Group:
    case OutlinerKind::Section: return row.name + " holds no entity placed on this map";
    default: return {};
    }
}

std::vector<u32> outlinerSelectionOf(const OutlinerRow& row)
{
    std::vector<u32> ids;
    switch (row.kind) {
    case OutlinerKind::Entity:
        if (row.placed) {
            ids.push_back(row.id);
        }
        break;
    case OutlinerKind::Group:
    case OutlinerKind::Section:
        for (const OutlinerRow& child : row.children) {
            if (child.kind == OutlinerKind::Entity && child.placed) {
                ids.push_back(child.id);
            }
        }
        break;
    case OutlinerKind::SpawnGroup: ids = row.members; break;
    case OutlinerKind::SpawnUnit:
    case OutlinerKind::Camera:
    case OutlinerKind::Cutscene:
    case OutlinerKind::Body: break;
    }
    return ids;
}

std::vector<u32> withHidden(std::vector<u32> hidden, std::span<const u32> ids, bool hide)
{
    if (hide) {
        hidden.insert(hidden.end(), ids.begin(), ids.end());
        std::sort(hidden.begin(), hidden.end());
        hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
        return hidden;
    }
    std::vector<u32> shown(ids.begin(), ids.end());
    std::sort(shown.begin(), shown.end());
    std::erase_if(hidden, [&shown](u32 id) { return std::binary_search(shown.begin(), shown.end(), id); });
    return hidden;
}

std::vector<u32> hiddenAllBut(const OutlinerTree& tree, std::span<const u32> keep)
{
    std::vector<u32> kept(keep.begin(), keep.end());
    std::sort(kept.begin(), kept.end());
    std::vector<u32> hidden;
    hidden.reserve(tree.places.size());
    for (const auto& [id, place] : tree.places) {
        if (!std::binary_search(kept.begin(), kept.end(), id)) {
            hidden.push_back(id);
        }
    }
    std::sort(hidden.begin(), hidden.end());
    return hidden;
}

std::vector<u32> hiddenOnTree(const std::vector<u32>& hidden, const OutlinerTree& tree)
{
    std::vector<u32> kept;
    for (const u32 id : hidden) {
        if (tree.places.contains(id)) {
            kept.push_back(id);
        }
    }
    return kept;
}

std::optional<std::vector<OutlinerGroupChange>> outlinerGroupChanges(const OutlinerTree& tree, const map::Map& map,
                                                                     const TemplateNames& templateName)
{
    if (map.groups.size() != tree.groupCount) {
        return std::nullopt;
    }
    std::vector<OutlinerGroupChange> changes;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        const OutlinerRow& row = tree.rows[g];
        if (row.name != group.name) {
            return std::nullopt;
        }
        std::unordered_set<u32> inFile;
        inFile.reserve(group.entities.size());
        for (const map::Entity& entity : group.entities) {
            inFile.insert(entity.id);
        }
        OutlinerGroupChange change;
        change.group = static_cast<u32>(g);
        for (size_t c = 0; c < row.children.size(); ++c) {
            if (!inFile.contains(row.children[c].id)) {
                change.removed.push_back(static_cast<u32>(c));
            }
        }
        for (const map::Entity& entity : group.entities) {
            const std::optional<OutlinerPlace> place = tree.placeOf(entity.id);
            if (!place) {
                change.added.push_back(outlinerEntityRow(entity, templateName));
            } else if (place->group != g) {
                return std::nullopt;
            }
        }
        if (!change.removed.empty() || !change.added.empty()) {
            changes.push_back(std::move(change));
        }
    }
    return changes;
}

void applyOutlinerChanges(OutlinerTree& tree, std::span<const OutlinerGroupChange> changes)
{
    for (const OutlinerGroupChange& change : changes) {
        if (change.group >= tree.groupCount) {
            continue;
        }
        OutlinerRow& group = tree.rows[change.group];
        // from the back, so the places still to go stay where they were
        for (auto place = change.removed.rbegin(); place != change.removed.rend(); ++place) {
            if (*place < group.children.size()) {
                tree.places.erase(group.children[*place].id);
                group.children.erase(group.children.begin() + *place);
                --tree.entityCount;
            }
        }
        for (const OutlinerRow& row : change.added) {
            group.children.push_back(row);
            ++tree.entityCount;
        }
        group.detail = groupDetail(group.children.size());
        fillHaystack(group);
        for (size_t c = 0; c < group.children.size(); ++c) {
            tree.places[group.children[c].id] = OutlinerPlace{change.group, static_cast<u32>(c)};
        }
    }
}

} // namespace th::app
