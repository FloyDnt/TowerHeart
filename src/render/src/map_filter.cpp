#include <th/render/map_calls.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_zones.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <limits>
#include <unordered_map>

namespace th::render {

namespace {

/// Fills one instance buffer with `transforms` and the pick ids beside them,
/// and points the item at the box around them. An empty list leaves the item
/// switched off and its buffer released: the renderer skips an item with no
/// instances anyway, and a filter that hides most of a map should not keep its
/// memory.
Status fillBatch(DrawItem& item, const std::vector<glm::mat4>& transforms, const std::vector<u32>& ids,
                 const glm::vec3& localMin, const glm::vec3& localMax)
{
    if (!item.instances) {
        return Error("the batch was never uploaded");
    }
    if (transforms.empty()) {
        item.instances->destroy();
        item.visible = false;
        return Status::success();
    }
    if (Status status = item.instances->upload(transforms, ids); !status) {
        return status;
    }
    item.visible = true;
    item.hasBounds = true;
    item.boundsMin = glm::vec3(std::numeric_limits<float>::max());
    item.boundsMax = glm::vec3(std::numeric_limits<float>::lowest());
    for (const glm::mat4& transform : transforms) {
        glm::vec3 lo(0.0f);
        glm::vec3 hi(0.0f);
        transformBounds(transform, localMin, localMax, lo, hi);
        item.boundsMin = glm::min(item.boundsMin, lo);
        item.boundsMax = glm::max(item.boundsMax, hi);
    }
    return Status::success();
}

} // namespace

void MapFilter::resizeGroups(size_t count)
{
    groups.assign(count, true);
}

bool MapFilter::showsFamily(map::EntityFamily family) const
{
    const size_t index = familyIndex(family);
    // a family byte the format has never shown is not something to hide
    return index < kFamilyCount ? families[index] : true;
}

bool MapFilter::showsGroup(u32 group) const
{
    return groups.empty() || group >= groups.size() || groups[group];
}

bool MapFilter::showsEntity(u32 entityId) const
{
    return entityId == 0 || hiddenEntities.empty() ||
           !std::binary_search(hiddenEntities.begin(), hiddenEntities.end(), entityId);
}

bool MapFilter::showsKind(MarkerKind kind) const
{
    switch (kind) {
    case MarkerKind::SpawnPoint: return spawnGroups;
    case MarkerKind::CutsceneCamera: return cameras;
    case MarkerKind::PointLight: return lights;
    case MarkerKind::Family: break;
    }
    return true;
}

bool MapFilter::shows(map::EntityFamily family, u32 group) const
{
    return showsFamily(family) && showsGroup(group);
}

ShownSelection shownSelection(const map::Map& map, const MapFilter& filter, std::span<const u32> ids, u32 current)
{
    ShownSelection out;
    if (ids.empty()) {
        return out;
    }
    // a group row of the Outliner selects thousands at once: one walk over
    // the file, the ids looked up by hash
    std::unordered_map<u32, bool> shown;
    shown.reserve(ids.size());
    for (const u32 id : ids) {
        shown.emplace(id, false);
    }
    for (size_t g = 0; g < map.groups.size(); ++g) {
        for (const map::Entity& entity : map.groups[g].entities) {
            if (const auto found = shown.find(entity.id); found != shown.end()) {
                found->second = filter.shows(entity.family(), static_cast<u32>(g)) && filter.showsEntity(entity.id);
            }
        }
    }
    out.ids.reserve(ids.size());
    for (const u32 id : ids) {
        if (shown.at(id)) {
            out.ids.push_back(id);
        }
    }
    const bool kept = current != 0 && std::find(out.ids.begin(), out.ids.end(), current) != out.ids.end();
    out.current = kept ? current : out.ids.empty() ? 0 : out.ids.front();
    return out;
}

SelectionClick selectionClick(const map::Map& map, const MapFilter& filter, u32 entityId)
{
    if (entityId == 0) {
        return SelectionClick::Clear;
    }
    const u32 one[] = {entityId};
    return shownSelection(map, filter, one).ids.empty() ? SelectionClick::Leave : SelectionClick::Replace;
}

Result<MapCullCounts> cullMapInstances(MapScene& built, Scene& scene, const MapFilter& filter, const Frustum& frustum,
                                       const glm::vec3& eye, bool lod)
{
    MapCullCounts counts;
    std::vector<glm::mat4> kept;
    std::vector<u32> keptIds;
    for (MapModel& model : built.objects.models) {
        kept.clear();
        keptIds.clear();
        glm::vec3 lo(std::numeric_limits<float>::max());
        glm::vec3 hi(std::numeric_limits<float>::lowest());
        for (size_t i = 0; i < model.instances.size(); ++i) {
            const MapInstance& instance = model.instances[i];
            if (!filter.shows(instance.family, instance.group) || (instance.editorHelper && !filter.editorHelpers) ||
                !filter.showsEntity(instance.entityId)) {
                ++counts.filtered;
                continue;
            }
            if (lod && instance.viewDistance > 0.0f) {
                const glm::vec3 place(model.transforms[i][3]);
                const glm::vec3 gap = place - eye;
                if (glm::dot(gap, gap) > instance.viewDistance * instance.viewDistance) {
                    ++counts.beyondView;
                    continue;
                }
            }
            if (!intersects(frustum, model.instanceMin[i], model.instanceMax[i])) {
                ++counts.outOfView;
                continue;
            }
            kept.push_back(model.transforms[i]);
            if (model.pickBase != 0) {
                keptIds.push_back(model.pickBase + static_cast<u32>(i));
            }
            lo = glm::min(lo, model.instanceMin[i]);
            hi = glm::max(hi, model.instanceMax[i]);
        }
        counts.kept += kept.size();
        bool uploaded = false;
        for (MapModelPart& part : model.parts) {
            if (part.item < 0 || part.item >= static_cast<int>(scene.items.size())) {
                continue;
            }
            DrawItem& item = scene.items[static_cast<size_t>(part.item)];
            if (!item.instances) {
                return Error("the batch was never uploaded");
            }
            if (kept.empty()) {
                item.instances->destroy();
                item.visible = false;
                continue;
            }
            // the parts share one buffer, so the matrices go up once and the
            // box of the kept copies serves every part of the model
            if (!uploaded) {
                if (Status status = item.instances->upload(kept, keptIds); !status) {
                    return status.error();
                }
                uploaded = true;
            }
            item.visible = true;
            item.hasBounds = true;
            item.boundsMin = lo;
            item.boundsMax = hi;
            ++counts.batches;
        }
    }
    return counts;
}

Result<MapFilterCounts> applyMapFilter(MapScene& built, Scene& scene, const MapFilter& filter)
{
    MapFilterCounts counts;
    counts.entities = built.markers.stats.entities;
    counts.skipped = built.markers.stats.placeless;
    counts.links = shownLinks(built.links, filter);
    counts.calls = shownCalls(built.calls, filter);
    counts.zones = shownZones(built.zones, filter);

    // the terrain is lit by the lights of the shown groups, and by none while
    // the layer is off
    scene.pointLights.clear();
    for (const MapPointLight& light : built.lights) {
        if (filter.lights && filter.showsGroup(light.group) && filter.showsEntity(light.entityId)) {
            scene.pointLights.push_back(light.light);
        }
    }

    std::vector<glm::mat4> kept;
    std::vector<u32> keptIds;
    // an instance keeps the id it was numbered with, so a hidden neighbour
    // never shifts what the one beside it answers
    const auto keep = [&kept, &keptIds](const glm::mat4& transform, u32 base, size_t index) {
        kept.push_back(transform);
        if (base != 0) {
            keptIds.push_back(base + static_cast<u32>(index));
        }
    };

    for (MapModel& model : built.objects.models) {
        kept.clear();
        keptIds.clear();
        for (size_t i = 0; i < model.instances.size(); ++i) {
            const MapInstance& instance = model.instances[i];
            if (!filter.shows(instance.family, instance.group)) {
                continue;
            }
            if (instance.editorHelper && !filter.editorHelpers) {
                continue;
            }
            if (!filter.showsEntity(instance.entityId)) {
                continue;
            }
            keep(model.transforms[i], model.pickBase, i);
        }
        counts.models += kept.size();
        for (MapModelPart& part : model.parts) {
            if (part.item < 0 || part.item >= static_cast<int>(scene.items.size())) {
                continue;
            }
            DrawItem& item = scene.items[static_cast<size_t>(part.item)];
            if (Status status = fillBatch(item, kept, keptIds, part.boundsMin, part.boundsMax); !status) {
                return status.error();
            }
            counts.batches += kept.empty() ? 0 : 1;
        }
    }

    for (MapMarkerBatch& batch : built.markers.batches) {
        kept.clear();
        keptIds.clear();
        const bool family = batch.kind == MarkerKind::Family;
        // a camera belongs to no object group of the file; every other marker
        // stands for an entity and follows the group switches
        const bool grouped = batch.kind != MarkerKind::CutsceneCamera;
        for (size_t i = 0; i < batch.markers.size() && filter.showsKind(batch.kind); ++i) {
            const MapMarker& marker = batch.markers[i];
            if (grouped && (!filter.showsGroup(marker.group) || !filter.showsEntity(marker.entityId))) {
                continue;
            }
            if (family && !filter.showsFamily(batch.family)) {
                continue;
            }
            // a marker standing in for a stand-in only shows while the
            // stand-in itself does not
            if (family && marker.fromHelper && filter.editorHelpers) {
                continue;
            }
            // the camera the viewport stands in draws no marker: the eye is
            // inside it
            if (batch.kind == MarkerKind::CutsceneCamera && filter.hiddenCamera >= 0 &&
                marker.layer == static_cast<u32>(filter.hiddenCamera)) {
                continue;
            }
            keep(batch.transforms[i], batch.pickBase, i);
        }
        switch (batch.kind) {
        case MarkerKind::Family: counts.markers += kept.size(); break;
        case MarkerKind::SpawnPoint: counts.spawnPoints += kept.size(); break;
        case MarkerKind::CutsceneCamera: counts.cameras += kept.size(); break;
        case MarkerKind::PointLight: counts.lights += kept.size(); break;
        }
        if (batch.item < 0 || batch.item >= static_cast<int>(scene.items.size())) {
            continue;
        }
        DrawItem& item = scene.items[static_cast<size_t>(batch.item)];
        if (Status status = fillBatch(item, kept, keptIds, batch.localMin, batch.localMax); !status) {
            return status.error();
        }
        counts.batches += kept.empty() ? 0 : 1;
    }
    return counts;
}

} // namespace th::render
