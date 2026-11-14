#include "template_drop.hpp"

#include <th/map/map.hpp>

namespace th::app {

const char* dropRefusalText(DropRefusal refusal)
{
    switch (refusal) {
    case DropRefusal::None: return "taken";
    case DropRefusal::NoTemplate: return "the data names no template";
    case DropRefusal::NoMap: return "no map is open";
    case DropRefusal::ViewportHidden: return "the viewport is not shown";
    case DropRefusal::OutsideViewport: return "the point lies off the viewport";
    case DropRefusal::NoGround: return "the pointer meets no ground there";
    }
    return "?";
}

glm::vec2 logicalPoint(const glm::vec2& devicePoint, f32 scale)
{
    return scale > 0.0f ? devicePoint / scale : devicePoint;
}

std::optional<glm::vec2> viewportPointOf(const DropScene& scene, const glm::vec2& windowPoint)
{
    const glm::vec2 local = windowPoint - scene.viewportCorner;
    if (local.x < 0.0f || local.y < 0.0f || local.x >= scene.viewportSize.x || local.y >= scene.viewportSize.y) {
        return std::nullopt;
    }
    return local;
}

DropRefusal enterRefusal(const DropScene& scene)
{
    if (!scene.templateId) {
        return DropRefusal::NoTemplate;
    }
    if (!scene.mapOpen) {
        return DropRefusal::NoMap;
    }
    return scene.viewportShown ? DropRefusal::None : DropRefusal::ViewportHidden;
}

DropRefusal dragRefusal(const DropScene& scene, const glm::vec2& windowPoint)
{
    if (const DropRefusal entered = enterRefusal(scene); entered != DropRefusal::None) {
        return entered;
    }
    return viewportPointOf(scene, windowPoint) ? DropRefusal::None : DropRefusal::OutsideViewport;
}

DropDecision dropDecision(const DropScene& scene, const glm::vec2& windowPoint, const std::optional<glm::vec3>& ground,
                          const std::string& group)
{
    DropDecision decision;
    decision.refusal = dragRefusal(scene, windowPoint);
    if (decision.refusal != DropRefusal::None) {
        return decision;
    }
    if (!ground) {
        decision.refusal = DropRefusal::NoGround;
        return decision;
    }
    decision.add.templateId = *scene.templateId;
    decision.add.position = *ground;
    decision.add.group = group.empty() ? std::string(map::kBaseGroupName) : group;
    return decision;
}

} // namespace th::app
