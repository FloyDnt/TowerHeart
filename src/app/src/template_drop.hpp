#pragma once

#include <th/core/types.hpp>

#include <glm/glm.hpp>

#include <optional>
#include <string>

// A template dragged out of the Assets panel onto the viewport of the open
// map: whether the window takes the drag at a point, and what the drop adds.
// Free of Qt, so the handlers of the window and the tests run the same code.
namespace th::app {

/// Why the window refuses a template drag at a point; None when it takes it.
enum class DropRefusal : u8
{
    None,
    NoTemplate,      // the data of the drag names no template
    NoMap,           // no map is open
    ViewportHidden,  // the viewport is not on screen
    OutsideViewport, // the point lies off the viewport
    NoGround,        // a drop alone: the pointer meets no ground there
};

[[nodiscard]] const char* dropRefusalText(DropRefusal refusal);

/// What a template drag over the window finds.
struct DropScene
{
    std::optional<u32> templateId; // of the data the drag carries
    bool mapOpen = false;
    bool viewportShown = false;
    /// The viewport in the logical pixels of the window: its top left corner
    /// and its size.
    glm::vec2 viewportCorner{0.0f};
    glm::vec2 viewportSize{0.0f};
};

/// A point of the window in device pixels (what the system and a posted
/// message count) in the logical pixels a drag event of Qt carries: divided
/// by the scale of the display.
[[nodiscard]] glm::vec2 logicalPoint(const glm::vec2& devicePoint, f32 scale);

/// The point of the viewport under `windowPoint` (logical pixels of the
/// window), from the top left corner of the viewport; none off it. The right
/// and the bottom edge lie off it, as they do for a rectangle of Qt.
[[nodiscard]] std::optional<glm::vec2> viewportPointOf(const DropScene& scene, const glm::vec2& windowPoint);

/// Whether the window takes the enter of a template drag. A drag of a row of
/// the Assets panel enters the window over that panel, and Qt hands the moves
/// and the drop of a drag only to the widget that took its enter: so the
/// enter is taken wherever it happens while the drag can still reach the
/// viewport (its data names a template, a map is open, the viewport is
/// shown), and the point decides at every move and at the drop.
[[nodiscard]] DropRefusal enterRefusal(const DropScene& scene);

/// Whether the window takes a move of a template drag at `windowPoint`: the
/// enter taken and the point on the viewport.
[[nodiscard]] DropRefusal dragRefusal(const DropScene& scene, const glm::vec2& windowPoint);

/// The entity a drop adds.
struct DropAdd
{
    u32 templateId = 0;
    glm::vec3 position{0.0f};
    std::string group;
};

struct DropDecision
{
    DropRefusal refusal = DropRefusal::None;
    DropAdd add; // when nothing refuses
};

/// The drop at `windowPoint`: the refusal of the drag there, else NoGround
/// when `ground` (where the pointer meets the ground at that point of the
/// viewport) is none, else an entity of the template standing there, in
/// `group` (the group of the selected entity), in BASE when that is empty.
[[nodiscard]] DropDecision dropDecision(const DropScene& scene, const glm::vec2& windowPoint,
                                        const std::optional<glm::vec3>& ground, const std::string& group);

} // namespace th::app
