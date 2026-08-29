#include <th/render/map_filter.hpp>

#include <glm/glm.hpp>

#include <limits>

namespace th::render {

namespace {

/// Fills one instance buffer with `transforms` and points the item at the box
/// around them. An empty list leaves the item switched off and its buffer
/// released: the renderer skips an item with no instances anyway, and a filter
/// that hides most of a map should not keep its memory.
Status fillBatch(DrawItem& item, const std::vector<glm::mat4>& transforms, const glm::vec3& localMin,
                 const glm::vec3& localMax)
{
    if (!item.instances) {
        return Error("the batch was never uploaded");
    }
    if (transforms.empty()) {
        item.instances->destroy();
        item.visible = false;
        return Status::success();
    }
    if (Status status = item.instances->upload(transforms); !status) {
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

bool MapFilter::shows(map::EntityFamily family, u32 group) const
{
    return showsFamily(family) && showsGroup(group);
}

Result<MapFilterCounts> applyMapFilter(MapScene& built, Scene& scene, const MapFilter& filter)
{
    MapFilterCounts counts;
    counts.entities = built.markers.stats.entities;
    counts.skipped = built.markers.stats.placeless;

    std::vector<glm::mat4> kept;
    for (MapModel& model : built.objects.models) {
        kept.clear();
        for (size_t i = 0; i < model.instances.size(); ++i) {
            const MapInstance& instance = model.instances[i];
            if (!filter.shows(instance.family, instance.group)) {
                continue;
            }
            if (instance.editorHelper && !filter.editorHelpers) {
                continue;
            }
            kept.push_back(model.transforms[i]);
        }
        counts.models += kept.size();
        for (MapModelPart& part : model.parts) {
            if (part.item < 0 || part.item >= static_cast<int>(scene.items.size())) {
                continue;
            }
            DrawItem& item = scene.items[static_cast<size_t>(part.item)];
            if (Status status = fillBatch(item, kept, part.boundsMin, part.boundsMax); !status) {
                return status.error();
            }
            counts.batches += kept.empty() ? 0 : 1;
        }
    }

    const glm::vec3 markerMin(-kMarkerRadius);
    const glm::vec3 markerMax(kMarkerRadius);
    for (MapMarkerBatch& batch : built.markers.batches) {
        kept.clear();
        for (size_t i = 0; i < batch.markers.size(); ++i) {
            const MapMarker& marker = batch.markers[i];
            if (!filter.shows(batch.family, marker.group)) {
                continue;
            }
            // a marker standing in for a stand-in only shows while the
            // stand-in itself does not
            if (marker.fromHelper && filter.editorHelpers) {
                continue;
            }
            kept.push_back(batch.transforms[i]);
        }
        counts.markers += kept.size();
        if (batch.item < 0 || batch.item >= static_cast<int>(scene.items.size())) {
            continue;
        }
        DrawItem& item = scene.items[static_cast<size_t>(batch.item)];
        if (Status status = fillBatch(item, kept, markerMin, markerMax); !status) {
            return status.error();
        }
        counts.batches += kept.empty() ? 0 : 1;
    }
    return counts;
}

} // namespace th::render
