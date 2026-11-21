#pragma once

#include <th/core/types.hpp>
#include <th/render/camera.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/scene.hpp>

#include <QPointF>
#include <QRect>

#include <optional>
#include <set>
#include <unordered_map>
#include <vector>

class QKeyEvent;
class QString;
class QWidget;

namespace th::map {
struct Entity;
}

namespace th::app {

class AppContext;
class SelectionBoxOverlay;

/// What the user does to the entities of the open map in the viewport: the
/// drag over the ground, the box selection, the gizmo (its hover, the move
/// along an arrow, the turn by a ring with its snap and the Alt turn in place),
/// the nudge of the arrow keys, and what is shown of an entity ahead of the
/// file while the session has not applied a move or a turn yet. It sends the
/// requests to the context; the viewport hands it the points, the keys and
/// the modifiers of its events and draws what it asks for through the Host.
class MapInteraction
{
public:
    /// What the interaction needs of the widget it lives in.
    class Host
    {
    public:
        virtual ~Host() = default;
        /// The scene of the open map; null while none is open.
        [[nodiscard]] virtual render::MapScene* shownMap() const = 0;
        [[nodiscard]] virtual const render::MapFilter& shownFilter() const = 0;
        [[nodiscard]] virtual const render::Camera& viewCamera() const = 0;
        /// The view-projection matrix of the frame and the widget size it was
        /// made for, in logical pixels.
        [[nodiscard]] virtual glm::mat4 viewProjection() const = 0;
        [[nodiscard]] virtual glm::vec2 viewSize() const = 0;
        /// A fly key is held: the gizmo hides.
        [[nodiscard]] virtual bool flying() const = 0;
        /// The pick id under a point of the widget, in logical pixels.
        [[nodiscard]] virtual unsigned pickAt(const QPointF& local) = 0;
        /// Entities were placed where they are shown in the scene; `marker`
        /// says a marker among them needs its batch filled again.
        virtual void entitiesPlaced(bool marker) = 0;
        /// The pointer went onto a handle of the gizmo or off it.
        virtual void showHandleCursor(bool onHandle) = 0;
        virtual void requestPaint() = 0;
        /// What a drag of a handle does so far, for the status bar.
        virtual void reportGizmoDrag(const QString& text) = 0;
    };

    /// `surface` is the widget the box of a selection is drawn over.
    MapInteraction(AppContext& context, Host& host, QWidget& surface);

    // --- the map and its session ---
    /// A new map: what was shown ahead of the file belongs to the one before,
    /// and a drag, a turn, a nudge or a box under way is dropped as Esc drops
    /// it, with nothing sent.
    void forget();
    /// The places sent are the file's once no step is on its way.
    void forgetSentWhenIdle();
    /// The step that just landed may be one behind what the pointer shows:
    /// the entities of the move under way are placed again.
    void showPreviewAgain();
    /// The selection changed: a handle under the pointer belonged to the
    /// gizmo of the entity before, unless the same one is selected again.
    void selectionChanged();
    void fitOverlay(const QRect& rect);

    // --- where an entity is shown ---
    [[nodiscard]] std::optional<glm::vec3> shownEntityPosition() const;
    [[nodiscard]] glm::vec3 shownPositionOf(const map::Entity& entity) const;
    [[nodiscard]] Quat shownRotationOf(const map::Entity& entity) const;
    [[nodiscard]] std::optional<glm::vec3> groundPointAt(const QPointF& local) const;
    [[nodiscard]] const std::optional<glm::vec3>& menuPlace() const { return m_menuPlace; }
    /// Where the context menu of the entity under `local` was asked for.
    void takeMenuPlace(const QPointF& local);

    // --- what the automation and the window call ---
    bool dragSelectedEntityBy(float dx, float dz, bool vertical);
    bool nudgeSelectedEntity(const glm::vec3& delta);
    bool selectByBox(const QPointF& a, const QPointF& b, bool add);
    bool turnSelectedEntityBy(int axis, float degrees);
    bool moveSelectedEntityAlong(int axis, float units);

    // --- the gizmo ---
    void setGizmoVisible(bool on);
    [[nodiscard]] bool gizmoVisible() const { return m_gizmoWanted; }
    /// The gizmo of an entity whose position lies far outside the box of what
    /// it draws stands at the middle of that box (render::gizmoAnchor); on,
    /// this puts it at the position of every entity (View > Gizmo at the
    /// position).
    void setGizmoAtPosition(bool on) { m_gizmoAtPosition = on; }
    [[nodiscard]] bool gizmoAtPosition() const { return m_gizmoAtPosition; }
    [[nodiscard]] std::optional<QPointF> gizmoHandlePoint(render::GizmoHandle handle) const;
    void hoverGizmo(const QPointF& local);
    /// The lines of the gizmo for the frame the camera sees now, the handle
    /// under the pointer or being dragged bright.
    [[nodiscard]] render::LineBatch gizmoLines() const;

    // --- the events of the widget ---
    /// A press of a button at `local`: the left one on a handle or on a
    /// selected entity takes it, over empty ground in Fly it starts a box.
    void press(const QPointF& local, Qt::MouseButton button, Qt::KeyboardModifiers modifiers);
    /// A move with a button held: true when it belonged to a box, a drag or a
    /// turn (or one Esc ended); `farFromPress` sets `dragged`.
    bool dragTo(const QPointF& local, Qt::KeyboardModifiers modifiers, bool farFromPress, bool& dragged);
    /// The left button let go: true when that ended a box, a drag or a turn,
    /// and the release asks nothing more.
    bool releaseLeft(const QPointF& local, bool dragged);
    /// Esc: the move, turn, nudge or box under way ends where it began; false
    /// when none was.
    bool cancel();
    /// The arrow and page keys of a nudge; true when the event was one.
    bool nudgeKey(const QKeyEvent& event, bool down);
    /// The keys of a nudge were let go elsewhere: it ends with what it had.
    void endNudge();

private:
    /// One entity of the selection moved or turned with the lead of a drag, a
    /// nudge or a gizmo: where it stood and how it was turned when the move
    /// began (`start`), and where the stretch under way began (`base`, which
    /// a drag changing between upright and over the ground moves on).
    struct GroupMember
    {
        u32 entity = 0;
        glm::vec3 start{0.0f};
        glm::vec3 base{0.0f};
        Quat rotation;
        bool structure = false;
    };
    /// What the viewport shows of an entity ahead of the file.
    struct ShownPlace
    {
        glm::vec3 position{0.0f};
        Quat rotation;
    };
    /// The drag of an entity: which entity, how it was taken, where it stood
    /// and where it is shown now.
    struct EntityDragState
    {
        u32 entity = 0;
        render::EntityDrag drag;
        glm::vec3 original{0.0f};
        glm::vec3 shown{0.0f};
        bool vertical = false;
    };
    /// A box drawn over empty ground with the left button: where the press
    /// was and where the pointer is, in logical pixels, and whether Ctrl adds.
    struct BoxState
    {
        QPointF start;
        QPointF end;
        bool add = false;
    };
    /// The nudge under way: the keys held, the entity, where it stood and the
    /// sum of the presses so far; one request once the last key is let go.
    struct NudgeState
    {
        u32 entity = 0;
        glm::vec3 original{0.0f};
        glm::vec3 delta{0.0f};
        glm::vec3 shown{0.0f};
        std::set<int> held;
    };
    /// The move along an arrow or the turn by a ring: which entity and handle,
    /// how it was taken, where it stood and how it was turned then, and what
    /// is shown now.
    struct GizmoDragState
    {
        u32 entity = 0;
        render::GizmoHandle handle = render::GizmoHandle::None;
        render::AxisMove move;
        render::RingTurn turn;
        glm::vec3 position{0.0f};
        Quat rotation;
        glm::vec3 shown{0.0f};
        Quat shownRotation;
        /// The angle the pointer went round so far, before the snap.
        float angle = 0.0f;
        /// A structure piece in the group: the turn snaps to 90 degrees.
        bool structure = false;
        /// The point the group turns about: the position of the lead, or the
        /// centre of its model where the gizmo stands there or with Alt (a turn
        /// in place, which writes the turn and the position as one step).
        glm::vec3 pivot{0.0f};
        bool inPlace = false;
        /// Where the gizmo stands against the position of the lead: an arrow
        /// moves the lead by the travel of the gizmo.
        glm::vec3 offset{0.0f};
    };

    [[nodiscard]] render::Ray rayAt(const QPointF& local) const;
    /// The arrow or the ring of `state.handle` taken where `ray` meets it: the
    /// move along the axis, or the turn about it (about the middle of the
    /// model with Alt); false when the pointer meets no plane to read it on.
    [[nodiscard]] bool takeHandle(GizmoDragState& state, const render::Gizmo& gizmo, const render::Ray& ray,
                                  Qt::KeyboardModifiers modifiers) const;
    /// Takes the selected entity `lead` (0: the current one) at `local` for a
    /// drag, the rest of the selection with it; false when it is not placed
    /// or the pointer meets no surface to drag it over.
    bool beginEntityDrag(const QPointF& local, bool vertical, u32 lead = 0);
    /// Shift turns the drag vertical, Ctrl snaps the move to whole units.
    void moveEntityDrag(const QPointF& local, Qt::KeyboardModifiers modifiers);
    void endEntityDrag(bool commit);
    /// Shows the entities where shownPositionOf() and shownRotationOf() put
    /// them (no request).
    void previewEntities(const std::vector<u32>& entityIds);
    /// The placed entities of the selection, `lead` first, as shown now.
    [[nodiscard]] std::vector<GroupMember> selectionGroup(u32 lead) const;
    /// Shows the group moved by `delta` of its lead (from the bases), each
    /// entity on its own ground when `sideways`; the lead at `leadShown`.
    void showGroupMoved(const glm::vec3& delta, bool sideways, const glm::vec3& leadShown);
    /// Sends the move the group was shown at as one request (one batch for
    /// several) and remembers it until the session has it; true when anything
    /// moved. Without `commit`, or with nothing moved, the group is shown
    /// where it stood.
    bool endGroupMove(bool commit);
    [[nodiscard]] std::vector<u32> groupIds() const;
    /// None while the gizmo is switched off, nothing placed is selected, or
    /// the camera flies.
    [[nodiscard]] std::optional<render::Gizmo> currentGizmo() const;
    /// Takes the handle under `local`: an arrow or a ring starts a move or a
    /// turn, the centre square the drag over the ground.
    bool beginGizmoDrag(const QPointF& local, Qt::KeyboardModifiers modifiers);
    /// Ctrl snaps a move to whole units and a turn to 15 degrees, Shift a
    /// turn to 90; a structure piece turns by 90 without either.
    void moveGizmoDrag(const QPointF& local, Qt::KeyboardModifiers modifiers);
    void moveAlongArrow(const render::Ray& ray, bool snap, const QString& group);
    void turnByRing(const render::Ray& ray, Qt::KeyboardModifiers modifiers, const QString& group);
    bool endGizmoDrag(bool commit);
    /// Sends the turn a ring ended in for the group and remembers it until the
    /// session has it.
    void commitGroupTurn(bool inPlace);
    bool pressNudge(const QKeyEvent& event);
    bool releaseNudge(int key);
    /// No handle under the pointer any more, and the hand cursor goes with it.
    void dropGizmoHover();

    AppContext& m_context;
    Host& m_host;
    SelectionBoxOverlay* m_boxOverlay = nullptr;

    std::optional<EntityDragState> m_entityDrag;
    /// The selection a drag, a nudge or a gizmo moves or turns, its lead
    /// first; empty while none is under way.
    std::vector<GroupMember> m_group;
    /// The entities a move or turn under way shows elsewhere, by id.
    std::unordered_map<u32, ShownPlace> m_preview;
    /// The places and turns last sent, shown until the session has them.
    std::unordered_map<u32, ShownPlace> m_sent;
    std::optional<BoxState> m_box;
    /// Esc ended the drag; the release of the button that follows is no click.
    bool m_dragCancelled = false;
    std::optional<NudgeState> m_nudge;
    std::optional<glm::vec3> m_menuPlace;

    /// View > Gizmo.
    bool m_gizmoWanted = true;
    bool m_gizmoAtPosition = false;
    /// The handle under the pointer, drawn bright, and the entity whose
    /// gizmo it is.
    render::GizmoHandle m_gizmoHover = render::GizmoHandle::None;
    u32 m_gizmoHoverEntity = 0;
    std::optional<GizmoDragState> m_gizmoDrag;
};

} // namespace th::app
