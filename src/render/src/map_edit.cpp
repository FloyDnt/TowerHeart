#include <th/map/stage.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_markers.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <optional>
#include <unordered_map>
#include <utility>

namespace th::render {
namespace {

glm::vec3 toGlm(const Vec3& v)
{
    return glm::vec3(v.x, v.y, v.z);
}

/// Where every entity of a map stands in its groups, by id.
struct EntityPlace
{
    u32 group = 0;
    u32 entity = 0;
    const map::Entity* record = nullptr;
};

std::unordered_map<u32, EntityPlace> placesOf(const map::Map& map)
{
    std::unordered_map<u32, EntityPlace> places;
    places.reserve(map.entityCount());
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const std::vector<map::Entity>& entities = map.groups[g].entities;
        for (size_t e = 0; e < entities.size(); ++e) {
            places.emplace(entities[e].id, EntityPlace{static_cast<u32>(g), static_cast<u32>(e), &entities[e]});
        }
    }
    return places;
}

void placeInstance(MapModel& model, size_t index, const map::Entity& entity)
{
    model.transforms[index] = instanceTransform(entity, model.instances[index].scale);
    transformBounds(model.transforms[index], model.drawnMin, model.drawnMax, model.instanceMin[index],
                    model.instanceMax[index]);
}

/// The ends of the links and of the arrows of the calls at the entity, where it stands.
void placeLineEnds(MapScene& built, const map::Entity& entity)
{
    const glm::vec3 position = toGlm(entity.position);
    for (MapLink& link : built.links.links) {
        if (link.fromId == entity.id) {
            link.from = position;
        }
        if (link.toId == entity.id) {
            link.to = position;
        }
    }
    for (map::ScriptArrow& arrow : built.calls.arrows) {
        if (arrow.fromId == entity.id) {
            arrow.from = entity.position;
        }
        if (arrow.toId == entity.id) {
            arrow.to = entity.position;
        }
    }
}

/// The two marker batches stand for the same thing: one family, or one layer.
bool sameBatch(const MapMarkerBatch& a, const MapMarkerBatch& b)
{
    return a.kind == b.kind && (a.kind != MarkerKind::Family || a.family == b.family);
}

/// Every instance, zone and undrawn place of the entity `sourceId` copied for
/// `entity`, placed where it stands.
void addCopies(MapObjects& objects, std::vector<MapZone>& zones, const map::Entity& entity, u32 sourceId)
{
    size_t added = 0;
    for (MapModel& model : objects.models) {
        const size_t count = model.instances.size();
        for (size_t i = 0; i < count; ++i) {
            if (model.instances[i].entityId != sourceId) {
                continue;
            }
            MapInstance instance = model.instances[i];
            instance.entityId = entity.id;
            model.instances.push_back(instance);
            model.transforms.emplace_back(1.0f);
            model.instanceMin.emplace_back(0.0f);
            model.instanceMax.emplace_back(0.0f);
            placeInstance(model, model.instances.size() - 1, entity);
            ++added;
        }
    }
    // a copy of a piece its state shows nothing for shows nothing either
    const size_t undrawn = objects.undrawn.size();
    for (size_t i = 0; i < undrawn; ++i) {
        if (objects.undrawn[i].entityId == sourceId) {
            MapUndrawnPiece piece = objects.undrawn[i];
            piece.entityId = entity.id;
            piece.transform = instanceTransform(entity, 1.0f);
            objects.undrawn.push_back(piece);
        }
    }
    const size_t zoneCount = zones.size();
    for (size_t i = 0; i < zoneCount; ++i) {
        if (zones[i].zone.entityId == sourceId) {
            MapZone zone = zones[i];
            zone.zone.entityId = entity.id;
            zone.zone.position = entity.position;
            zone.zone.scriptName = entity.scriptName;
            zones.push_back(std::move(zone));
        }
    }
    ++objects.stats.entities;
    objects.stats.placed += added;
}

/// The instances, the undrawn place and the zone of `entityId` taken out.
void removeEntity(MapObjects& objects, std::vector<MapZone>& zones, u32 entityId)
{
    size_t removed = 0;
    for (MapModel& model : objects.models) {
        for (size_t i = model.instances.size(); i-- > 0;) {
            if (model.instances[i].entityId != entityId) {
                continue;
            }
            const auto at = static_cast<std::ptrdiff_t>(i);
            model.instances.erase(model.instances.begin() + at);
            model.transforms.erase(model.transforms.begin() + at);
            model.instanceMin.erase(model.instanceMin.begin() + at);
            model.instanceMax.erase(model.instanceMax.begin() + at);
            ++removed;
        }
    }
    std::erase_if(objects.undrawn, [entityId](const MapUndrawnPiece& piece) { return piece.entityId == entityId; });
    std::erase_if(zones, [entityId](const MapZone& zone) { return zone.zone.entityId == entityId; });
    objects.stats.entities -= objects.stats.entities > 0 ? 1 : 0;
    objects.stats.placed -= std::min(objects.stats.placed, removed);
}

/// What the scene before an edit shows a piece of the file after it as: the
/// state of the entity its instances came from (a copy's original), none for
/// a destructible prop no stage set, which draws the model of its template.
class ShownBefore
{
public:
    ShownBefore(const MapObjects& before, const map::Map& map, std::span<const MapEntityUpdate> updates)
        : m_before(before), m_places(placesOf(map))
    {
        for (const MapEntityUpdate& update : updates) {
            if (update.change == MapEntityChange::Added) {
                m_copiedFrom[update.entityId] = update.sourceId;
            }
        }
    }

    /// The entity of the file after the edit; null for one it lacks.
    [[nodiscard]] const map::Entity* record(u32 entityId) const
    {
        const auto found = m_places.find(entityId);
        return found != m_places.end() ? found->second.record : nullptr;
    }

    /// The state the scene before the edit draws `entity` in.
    [[nodiscard]] std::optional<int> shown(const map::Entity& entity) const
    {
        u32 drawnAs = entity.id;
        for (auto source = m_copiedFrom.find(drawnAs); source != m_copiedFrom.end();
             source = m_copiedFrom.find(drawnAs)) {
            drawnAs = source->second;
        }
        if (const map::PieceState* piece = m_before.stage.find(drawnAs)) {
            return piece->state;
        }
        if (entity.family() == map::EntityFamily::DestructibleProp) {
            return std::nullopt;
        }
        return m_before.state;
    }

private:
    const MapObjects& m_before;
    std::unordered_map<u32, EntityPlace> m_places;
    std::unordered_map<u32, u32> m_copiedFrom;
};

/// The stage the scene shows read again off the file after the edit, when
/// every piece the scene keeps is drawn as that stage shows it: a copy is
/// drawn as its original, so a copy that left the script name behind, or a
/// new entity whose instances came from another of its template, may need the
/// model of another state, or a prop the model of its template, which only a
/// build reads. Nothing when one does, or when the stage is refused.
std::optional<map::StageStates> stageAfter(const MapObjects& before, const MapObjects& after, const map::Map& map,
                                           std::span<const MapEntityUpdate> updates)
{
    if (before.stage.scripts.empty()) {
        return before.stage;
    }
    Result<map::StageStates> stage = map::stageStates(map, before.stage.scripts, before.stage.ints);
    if (!stage) {
        return std::nullopt;
    }
    const ShownBefore shown(before, map, updates);
    const auto same = [&](u32 entityId) {
        const map::Entity* record = shown.record(entityId);
        return record != nullptr && shown.shown(*record) == stage->shownState(*record, after.state);
    };
    for (const MapModel& model : after.models) {
        for (const MapInstance& instance : model.instances) {
            if (!same(instance.entityId)) {
                return std::nullopt;
            }
        }
    }
    for (const MapUndrawnPiece& piece : after.undrawn) {
        if (!same(piece.entityId)) {
            return std::nullopt;
        }
    }
    return std::move(*stage);
}

/// The group and entity indices of every instance, undrawn place and zone read
/// off the file after the edit; false when one names an entity it lacks.
bool readPlaces(MapObjects& objects, std::vector<MapZone>& zones, const std::unordered_map<u32, EntityPlace>& places)
{
    const auto take = [&places](u32 entityId, u32& group, u32& entity) {
        const auto place = places.find(entityId);
        if (place == places.end()) {
            return false;
        }
        group = place->second.group;
        entity = place->second.entity;
        return true;
    };
    for (MapModel& model : objects.models) {
        for (MapInstance& instance : model.instances) {
            if (!take(instance.entityId, instance.group, instance.entity)) {
                return false;
            }
        }
    }
    for (MapUndrawnPiece& piece : objects.undrawn) {
        if (!take(piece.entityId, piece.group, piece.entity)) {
            return false;
        }
    }
    for (MapZone& zone : zones) {
        if (!take(zone.zone.entityId, zone.zone.group, zone.zone.entity)) {
            return false;
        }
    }
    return true;
}

/// The markers after the edit, which follow from the file and the instances,
/// given the items the batches of `before` were uploaded into; false when one
/// of them is a batch the scene never had, which would need an upload. A
/// batch left with nothing stays, empty, so the filter clears its buffer.
bool keepMarkerItems(MapMarkers& markers, MapMarkers& before)
{
    std::vector<bool> kept(before.batches.size(), false);
    for (MapMarkerBatch& batch : markers.batches) {
        bool matched = false;
        for (size_t i = 0; i < before.batches.size(); ++i) {
            if (!kept[i] && sameBatch(batch, before.batches[i])) {
                batch.item = before.batches[i].item;
                kept[i] = true;
                matched = true;
                break;
            }
        }
        if (!matched && !batch.markers.empty()) {
            return false;
        }
    }
    for (size_t i = 0; i < before.batches.size(); ++i) {
        if (!kept[i]) {
            MapMarkerBatch empty = std::move(before.batches[i]);
            empty.transforms.clear();
            empty.markers.clear();
            markers.batches.push_back(std::move(empty));
        }
    }
    return true;
}

} // namespace

std::vector<MapPointLight> buildMapLights(const map::Map& map)
{
    std::vector<MapPointLight> lights;
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const map::EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            const map::Entity& entity = group.entities[e];
            if (!entity.hasLight || !entity.hasTransform) {
                continue;
            }
            MapPointLight light;
            light.light = pointLightLook(entity);
            light.entityId = entity.id;
            light.group = static_cast<u32>(g);
            light.entity = static_cast<u32>(e);
            lights.push_back(light);
        }
    }
    return lights;
}

PlacedCopies placeMapEntity(MapScene& built, const map::Entity& entity)
{
    PlacedCopies placed;
    for (MapModel& model : built.objects.models) {
        for (size_t i = 0; i < model.instances.size(); ++i) {
            if (model.instances[i].entityId == entity.id) {
                placeInstance(model, i, entity);
                placed.instance = true;
            }
        }
    }
    for (MapUndrawnPiece& piece : built.objects.undrawn) {
        if (piece.entityId == entity.id) {
            piece.transform = instanceTransform(entity, 1.0f);
        }
    }
    const glm::vec3 position = toGlm(entity.position);
    for (MapMarkerBatch& batch : built.markers.batches) {
        if (batch.kind == MarkerKind::CutsceneCamera) {
            continue; // a camera is no entity
        }
        // a light marker floats where the light shines from, every other one
        // stands where the entity does
        const glm::vec3 at = batch.kind == MarkerKind::PointLight ? toGlm(entity.lightPosition()) : position;
        for (size_t i = 0; i < batch.markers.size(); ++i) {
            if (batch.markers[i].entityId == entity.id) {
                batch.transforms[i] = glm::translate(glm::mat4(1.0f), at);
                placed.marker = true;
            }
        }
    }
    for (MapPointLight& light : built.lights) {
        if (light.entityId == entity.id && entity.hasLight) {
            light.light = pointLightLook(entity);
        }
    }
    for (MapZone& zone : built.zones) {
        if (zone.zone.entityId == entity.id) {
            zone.zone.position = entity.position;
        }
    }
    placeLineEnds(built, entity);
    return placed;
}

bool updateMapScene(MapScene& built, const map::Map& map, MapEntityChange change, u32 entityId, u32 sourceId)
{
    const MapEntityUpdate update{change, entityId, sourceId};
    return updateMapScene(built, map, std::span<const MapEntityUpdate>(&update, 1));
}

bool updateMapScene(MapScene& built, const map::Map& map, std::span<const MapEntityUpdate> updates)
{
    const std::unordered_map<u32, EntityPlace> places = placesOf(map);
    for (const MapEntityUpdate& update : updates) {
        if ((update.change == MapEntityChange::Removed) != (places.find(update.entityId) == places.end())) {
            return false; // the file and the change disagree: a moved or added entity is gone, a removed one is there
        }
    }
    // the work is done on copies, so a refusal halfway leaves the scene whole
    MapObjects objects = built.objects;
    std::vector<MapZone> zones = built.zones;
    std::vector<const map::Entity*> moved;
    for (const MapEntityUpdate& update : updates) {
        const auto found = places.find(update.entityId);
        switch (update.change) {
        case MapEntityChange::Moved: moved.push_back(found->second.record); break; // placed below, on the scene itself
        case MapEntityChange::Added: addCopies(objects, zones, *found->second.record, update.sourceId); break;
        case MapEntityChange::Removed: removeEntity(objects, zones, update.entityId); break;
        }
    }
    // the places of the entities after the edit, read off the file
    if (!readPlaces(objects, zones, places)) {
        return false;
    }
    std::optional<map::StageStates> stage = stageAfter(built.objects, objects, map, updates);
    if (!stage) {
        return false;
    }
    objects.stage = std::move(*stage);

    MapMarkers markers = buildMapMarkers(map, objects);
    if (!keepMarkerItems(markers, built.markers)) {
        return false;
    }

    built.objects = std::move(objects);
    built.zones = std::move(zones);
    built.markers = std::move(markers);
    built.links = buildMapLinks(map);
    built.lights = buildMapLights(map);
    for (const map::Entity* entity : moved) {
        placeMapEntity(built, *entity);
    }
    numberMapPicks(built);
    return true;
}

} // namespace th::render
