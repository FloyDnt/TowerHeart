#include "map_interaction.hpp"

#include "app_context.hpp"

#include <th/core/strings.hpp>
#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_select.hpp>

#include <QKeyEvent>
#include <QPainter>
#include <QString>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <utility>

namespace th::app {

/// The box a drag of the left button over empty ground draws: a child widget
/// above the GL surface, as the cutscene overlay is, that lets the mouse
/// through to the viewport.
class SelectionBoxOverlay : public QWidget
{
public:
    explicit SelectionBoxOverlay(QWidget* parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        hide();
    }

    void present(const QRectF& box)
    {
        m_box = box;
        setGeometry(parentWidget()->rect());
        show();
        raise();
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(QColor(255, 204, 51), 1.0, Qt::DashLine));
        painter.setBrush(QColor(255, 204, 51, 40));
        painter.drawRect(m_box.normalized());
    }

private:
    QRectF m_box;
};

namespace {

glm::vec2 pixelOf(const QPointF& local)
{
    return glm::vec2(static_cast<float>(local.x()), static_cast<float>(local.y()));
}

bool isNudgeKey(int key)
{
    return key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down ||
           key == Qt::Key_PageUp || key == Qt::Key_PageDown;
}

/// The way one press of a nudge key moves, before its step.
glm::vec3 nudgeAxisOf(int key, const glm::vec3& forward)
{
    switch (key) {
    case Qt::Key_Up: return render::nudgeAxis(render::NudgeKey::Up, forward);
    case Qt::Key_Down: return render::nudgeAxis(render::NudgeKey::Down, forward);
    case Qt::Key_Left: return render::nudgeAxis(render::NudgeKey::Left, forward);
    case Qt::Key_Right: return render::nudgeAxis(render::NudgeKey::Right, forward);
    case Qt::Key_PageUp: return glm::vec3(0.0f, 1.0f, 0.0f);
    case Qt::Key_PageDown: return glm::vec3(0.0f, -1.0f, 0.0f);
    default: return glm::vec3(0.0f);
    }
}

/// x, y or z: the world axis of a handle, for the status bar.
QLatin1String axisName(render::GizmoHandle handle)
{
    static const char* const kAxisNames[3] = {"x", "y", "z"};
    return QLatin1String(kAxisNames[std::clamp(render::gizmoAxisIndex(handle), 0, 2)]);
}

/// The name a turn in place is labelled with: the script name, the display
/// name, else the id.
std::string entityLabel(const map::Entity* entity)
{
    if (entity == nullptr) {
        return {};
    }
    if (!entity->scriptName.empty()) {
        return entity->scriptName;
    }
    if (!entity->displayName.empty()) {
        return entity->displayName;
    }
    return str::format("entity {}", entity->id);
}

} // namespace

MapInteraction::MapInteraction(AppContext& context, Host& host, QWidget& surface)
    : m_context(context), m_host(host), m_boxOverlay(new SelectionBoxOverlay(&surface))
{}

void MapInteraction::forget()
{
    // the old scene goes away, so nothing is placed back; the button still
    // held is let go of without a pick, as after Esc
    m_dragCancelled = m_entityDrag || m_gizmoDrag || m_box;
    m_entityDrag.reset();
    m_gizmoDrag.reset();
    m_nudge.reset();
    if (m_box) {
        m_box.reset();
        m_boxOverlay->hide();
    }
    m_preview.clear();
    m_sent.clear();
    m_group.clear();
}

void MapInteraction::forgetSentWhenIdle()
{
    if (!m_context.editBusy()) {
        m_sent.clear();
    }
}

void MapInteraction::showPreviewAgain()
{
    if (m_preview.empty()) {
        return;
    }
    std::vector<u32> ids;
    for (const auto& [id, place] : m_preview) {
        ids.push_back(id);
    }
    previewEntities(ids);
}

void MapInteraction::selectionChanged()
{
    const map::Entity* entity = m_context.mapEntity();
    if (entity == nullptr || entity->id != m_gizmoHoverEntity) {
        dropGizmoHover();
    }
}

void MapInteraction::dropGizmoHover()
{
    if (m_gizmoHover != render::GizmoHandle::None) {
        m_gizmoHover = render::GizmoHandle::None;
        m_host.showHandleCursor(false);
    }
}

void MapInteraction::fitOverlay(const QRect& rect)
{
    m_boxOverlay->setGeometry(rect);
}

std::optional<glm::vec3> MapInteraction::shownEntityPosition() const
{
    const map::Entity* entity = m_context.mapEntity();
    if (entity == nullptr || !entity->hasTransform) {
        return std::nullopt;
    }
    return shownPositionOf(*entity);
}

glm::vec3 MapInteraction::shownPositionOf(const map::Entity& entity) const
{
    if (const auto shown = m_preview.find(entity.id); shown != m_preview.end()) {
        return shown->second.position;
    }
    // a move sent and not applied yet: the file still has the place before it
    if (const auto sent = m_sent.find(entity.id); sent != m_sent.end() && m_context.editBusy()) {
        return sent->second.position;
    }
    return glm::vec3(entity.position.x, entity.position.y, entity.position.z);
}

Quat MapInteraction::shownRotationOf(const map::Entity& entity) const
{
    if (const auto shown = m_preview.find(entity.id); shown != m_preview.end()) {
        return shown->second.rotation;
    }
    // a turn sent and not applied yet: the file still has the rotation before it
    if (const auto sent = m_sent.find(entity.id); sent != m_sent.end() && m_context.editBusy()) {
        return sent->second.rotation;
    }
    return entity.rotation;
}

render::Ray MapInteraction::rayAt(const QPointF& local) const
{
    return render::pixelRay(m_host.viewProjection(), pixelOf(local), m_host.viewSize());
}

std::vector<MapInteraction::GroupMember> MapInteraction::selectionGroup(u32 lead) const
{
    std::vector<GroupMember> group;
    const auto add = [&](const map::Entity& entity) {
        if (!entity.hasTransform) {
            return;
        }
        const glm::vec3 position = shownPositionOf(entity);
        group.push_back(GroupMember{entity.id, position, position, shownRotationOf(entity),
                                    entity.family() == map::EntityFamily::Structure});
    };
    if (const map::Entity* first = m_context.mapEntityById(lead)) {
        add(*first);
    }
    for (const map::Entity* entity : m_context.mapSelectionEntities()) {
        if (entity->id != lead) {
            add(*entity);
        }
    }
    return group;
}

std::vector<u32> MapInteraction::groupIds() const
{
    std::vector<u32> ids;
    ids.reserve(m_group.size());
    for (const GroupMember& member : m_group) {
        ids.push_back(member.entity);
    }
    return ids;
}

bool MapInteraction::beginEntityDrag(const QPointF& local, bool vertical, u32 lead)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const map::Entity* current = m_context.mapEntity();
    const map::Entity* entity = lead != 0 ? m_context.mapEntityById(lead) : current;
    if (m_host.shownMap() == nullptr || !file || entity == nullptr || !entity->hasTransform) {
        return false;
    }
    const glm::vec3 position = shownPositionOf(*entity);
    const std::optional<render::EntityDrag> drag =
        render::beginEntityDrag(file->terrain, position, rayAt(local), m_host.viewCamera().forward(), vertical);
    if (!drag) {
        return false;
    }
    m_entityDrag = EntityDragState{entity->id, *drag, position, position, vertical};
    m_group = selectionGroup(entity->id);
    return true;
}

void MapInteraction::moveEntityDrag(const QPointF& local, Qt::KeyboardModifiers modifiers)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!m_entityDrag || !file) {
        return;
    }
    const bool vertical = modifiers.testFlag(Qt::ShiftModifier);
    const bool snap = modifiers.testFlag(Qt::ControlModifier);
    const render::Ray ray = rayAt(local);
    if (vertical != m_entityDrag->vertical) {
        // Shift pressed or let go: a new drag from where the entity is shown,
        // and the group goes on from where it is shown
        if (const std::optional<render::EntityDrag> again = render::beginEntityDrag(
                file->terrain, m_entityDrag->shown, ray, m_host.viewCamera().forward(), vertical)) {
            m_entityDrag->drag = *again;
            m_entityDrag->vertical = vertical;
            for (GroupMember& member : m_group) {
                const auto shown = m_preview.find(member.entity);
                member.base = shown != m_preview.end() ? shown->second.position : member.start;
            }
        }
        return;
    }
    if (const std::optional<glm::vec3> position = render::dragPosition(file->terrain, m_entityDrag->drag, ray, snap)) {
        m_entityDrag->shown = *position;
        showGroupMoved(*position - m_entityDrag->drag.start, !m_entityDrag->vertical, *position);
    }
}

void MapInteraction::endEntityDrag(bool commit)
{
    if (!m_entityDrag) {
        return;
    }
    m_entityDrag.reset();
    endGroupMove(commit);
}

void MapInteraction::showGroupMoved(const glm::vec3& delta, bool sideways, const glm::vec3& leadShown)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!file || m_group.empty()) {
        return;
    }
    for (size_t i = 0; i < m_group.size(); ++i) {
        const GroupMember& member = m_group[i];
        const glm::vec3 position =
            i == 0 ? leadShown : render::groupMovedPosition(file->terrain, member.base, delta, sideways);
        m_preview[member.entity] = ShownPlace{position, member.rotation};
    }
    previewEntities(groupIds());
}

bool MapInteraction::endGroupMove(bool commit)
{
    const std::vector<GroupMember> group = std::exchange(m_group, {});
    std::vector<u32> ids;
    std::vector<render::EntityMove> moves;
    for (const GroupMember& member : group) {
        ids.push_back(member.entity);
        const auto shown = m_preview.find(member.entity);
        if (shown == m_preview.end()) {
            continue;
        }
        const glm::vec3 position = shown->second.position;
        if (commit && position != member.start) {
            moves.push_back({member.entity, member.start, position});
            // shown there until the session has it
            m_sent[member.entity] = shown->second;
        }
        m_preview.erase(shown);
    }
    previewEntities(ids);
    if (moves.empty()) {
        return false;
    }
    m_context.moveMapEntities(moves);
    return true;
}

void MapInteraction::previewEntities(const std::vector<u32>& entityIds)
{
    render::MapScene* scene = m_host.shownMap();
    if (scene == nullptr) {
        return;
    }
    bool marker = false;
    for (const u32 id : entityIds) {
        const map::Entity* entity = m_context.mapEntityById(id);
        if (entity == nullptr) {
            continue;
        }
        map::Entity shown = *entity;
        const glm::vec3 position = shownPositionOf(*entity);
        shown.position = Vec3{position.x, position.y, position.z};
        shown.rotation = shownRotationOf(*entity);
        marker = render::placeMapEntity(*scene, shown).marker || marker;
    }
    m_host.entitiesPlaced(marker);
}

void MapInteraction::commitGroupTurn(bool inPlace)
{
    const std::vector<GroupMember> group = std::exchange(m_group, {});
    std::vector<u32> ids;
    std::vector<AppContext::EntityTurn> turns;
    for (const GroupMember& member : group) {
        ids.push_back(member.entity);
        const auto shown = m_preview.find(member.entity);
        if (shown == m_preview.end()) {
            continue;
        }
        AppContext::EntityTurn turn;
        turn.entity = member.entity;
        turn.rotation = shown->second.rotation;
        const glm::vec3 position = shown->second.position;
        if (position != member.start) {
            turn.position = Vec3{position.x, position.y, position.z};
        }
        turns.push_back(turn);
        m_sent[member.entity] = shown->second;
        m_preview.erase(shown);
    }
    previewEntities(ids);
    if (turns.empty()) {
        return;
    }
    std::string label = str::format("turn of {} entities", turns.size());
    if (turns.size() == 1 && inPlace) {
        label = str::format("turn of {} in place", entityLabel(m_context.mapEntityById(turns.front().entity)));
    }
    m_context.turnMapEntities(turns, label);
}

bool MapInteraction::selectByBox(const QPointF& a, const QPointF& b, bool add)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (m_host.shownMap() == nullptr || !file) {
        return false;
    }
    // every placed entity the filter shows, where it is shown
    const render::MapFilter& filter = m_host.shownFilter();
    std::vector<render::BoxCandidate> candidates;
    for (size_t g = 0; g < file->groups.size(); ++g) {
        for (const map::Entity& entity : file->groups[g].entities) {
            if (entity.hasTransform && filter.shows(entity.family(), static_cast<u32>(g)) &&
                filter.showsEntity(entity.id)) {
                candidates.push_back({entity.id, shownPositionOf(entity)});
            }
        }
    }
    const std::vector<u32> ids =
        render::entitiesInBox(candidates, m_host.viewProjection(), m_host.viewSize(), pixelOf(a), pixelOf(b));
    m_context.selectMapEntities(ids, add);
    return true;
}

void MapInteraction::setGizmoVisible(bool on)
{
    m_gizmoWanted = on;
    if (!on) {
        dropGizmoHover();
    }
}

std::optional<render::Gizmo> MapInteraction::currentGizmo() const
{
    // a flight hides it: the handles would sweep across the picture
    if (m_host.shownMap() == nullptr || !m_gizmoWanted || m_host.flying() || m_context.mapPick() == nullptr) {
        return std::nullopt;
    }
    const map::Entity* entity = m_context.mapEntity();
    const std::optional<glm::vec3> position = shownEntityPosition();
    if (entity == nullptr || !position) {
        return std::nullopt;
    }
    // at the middle of what the entity draws where its position lies far
    // from it (the pieces of the Tower), unless the view keeps it at the position
    glm::vec3 anchor = *position;
    const render::MapPick* pick = m_context.mapPick();
    if (!m_gizmoAtPosition && pick->model >= 0) {
        anchor = render::gizmoAnchor(*position, render::mapPickBounds(*m_host.shownMap(), *pick));
    }
    // the world axes: the request is a turn about a world axis, and a move
    // along one
    std::optional<render::Gizmo> gizmo =
        render::makeGizmo(anchor, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), m_host.viewProjection(), m_host.viewSize());
    if (gizmo) {
        // a record without field 21 takes one from a ring: the request puts
        // the field in where the records of the family store it
        gizmo->rings = entity->rotationPresent ||
                       lab::fieldInsertIndex(lab::entityFieldSequence(entity->flag[1]), {}, 21).has_value();
        // a structure piece turns by its quarter turns about y alone (field
        // 61), and a selection that holds one turns with it
        for (const map::Entity* selected : m_context.mapSelectionEntities()) {
            gizmo->uprightOnly = gizmo->uprightOnly || selected->family() == map::EntityFamily::Structure;
        }
    }
    return gizmo;
}

std::optional<glm::vec3> MapInteraction::groundPointAt(const QPointF& local) const
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (m_host.shownMap() == nullptr || !file) {
        return std::nullopt;
    }
    // the surface a drag of the selected entity runs over; with nothing
    // selected the terrain under the camera's target stands in for it
    glm::vec3 reference;
    if (const std::optional<glm::vec3> shown = shownEntityPosition()) {
        reference = *shown;
    } else {
        reference = m_host.viewCamera().target();
        reference.y = map::groundHeight(file->terrain, reference.x, reference.z);
    }
    const std::optional<render::EntityDrag> place =
        render::beginEntityDrag(file->terrain, reference, rayAt(local), m_host.viewCamera().forward(), false);
    if (!place) {
        return std::nullopt;
    }
    return place->grab;
}

void MapInteraction::takeMenuPlace(const QPointF& local)
{
    m_menuPlace.reset();
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (const std::optional<glm::vec3> position = shownEntityPosition(); position && file) {
        if (const std::optional<render::EntityDrag> place =
                render::beginEntityDrag(file->terrain, *position, rayAt(local), m_host.viewCamera().forward(), false)) {
            m_menuPlace = place->grab;
        }
    }
}

render::LineBatch MapInteraction::gizmoLines() const
{
    // the handle being dragged stays bright, whatever the pointer passes over
    render::GizmoHandle bright = m_gizmoHover;
    if (m_gizmoDrag) {
        bright = m_gizmoDrag->handle;
    } else if (m_entityDrag) {
        bright = render::GizmoHandle::Centre;
    }
    const std::optional<render::Gizmo> gizmo = currentGizmo();
    return gizmo ? render::gizmoLines(*gizmo, bright) : render::LineBatch{};
}

void MapInteraction::hoverGizmo(const QPointF& local)
{
    render::GizmoHandle handle = render::GizmoHandle::None;
    if (const std::optional<render::Gizmo> gizmo = currentGizmo()) {
        handle = render::pickGizmo(*gizmo, m_host.viewProjection(), pixelOf(local), m_host.viewSize());
    }
    if (handle == m_gizmoHover) {
        return;
    }
    m_gizmoHover = handle;
    const map::Entity* entity = m_context.mapEntity();
    m_gizmoHoverEntity = entity != nullptr ? entity->id : 0;
    m_host.showHandleCursor(handle != render::GizmoHandle::None);
    m_host.requestPaint();
}

std::optional<QPointF> MapInteraction::gizmoHandlePoint(render::GizmoHandle handle) const
{
    const std::optional<render::Gizmo> gizmo = currentGizmo();
    if (!gizmo) {
        return std::nullopt;
    }
    const std::optional<glm::vec2> pixel =
        render::gizmoHandlePixel(*gizmo, handle, m_host.viewProjection(), m_host.viewSize());
    if (!pixel) {
        return std::nullopt;
    }
    return QPointF(pixel->x, pixel->y);
}

bool MapInteraction::beginGizmoDrag(const QPointF& local, Qt::KeyboardModifiers modifiers)
{
    const std::optional<render::Gizmo> gizmo = currentGizmo();
    const map::Entity* entity = m_context.mapEntity();
    if (!gizmo || entity == nullptr) {
        return false;
    }
    const render::GizmoHandle handle =
        render::pickGizmo(*gizmo, m_host.viewProjection(), pixelOf(local), m_host.viewSize());
    if (handle == render::GizmoHandle::None) {
        return false;
    }
    if (handle == render::GizmoHandle::Centre) {
        // the drag of the entity itself, over the ground or upright with Shift
        return beginEntityDrag(local, modifiers.testFlag(Qt::ShiftModifier));
    }
    GizmoDragState state;
    state.entity = entity->id;
    state.handle = handle;
    state.position = gizmo->position;
    state.shown = gizmo->position;
    state.rotation = shownRotationOf(*entity);
    state.shownRotation = state.rotation;
    state.pivot = gizmo->position;
    if (const std::optional<glm::vec3> lead = shownEntityPosition()) {
        state.offset = gizmo->position - *lead;
        // a gizmo at the middle of the model turns the group about it
        state.inPlace = state.offset != glm::vec3(0.0f);
    }
    std::vector<GroupMember> group = selectionGroup(entity->id);
    for (const GroupMember& member : group) {
        state.structure = state.structure || member.structure;
    }
    if (!takeHandle(state, *gizmo, rayAt(local), modifiers)) {
        return false;
    }
    m_gizmoDrag = state;
    m_group = std::move(group);
    m_host.requestPaint();
    return true;
}

bool MapInteraction::takeHandle(GizmoDragState& state, const render::Gizmo& gizmo, const render::Ray& ray,
                                Qt::KeyboardModifiers modifiers) const
{
    const glm::vec3 axis = gizmo.axis(render::gizmoAxisIndex(state.handle));
    if (render::isMoveHandle(state.handle)) {
        const std::optional<render::AxisMove> move = render::beginAxisMove(gizmo.position, axis, ray);
        state.move = move.value_or(render::AxisMove{});
        return move.has_value();
    }
    const std::optional<render::RingTurn> turn = render::beginRingTurn(gizmo.position, axis, ray);
    if (!turn) {
        return false;
    }
    state.turn = *turn;
    // with Alt the group turns about the centre of the model of the current
    // entity, which then stays where it is: a turn in place
    const render::MapPick* pick = m_context.mapPick();
    if (modifiers.testFlag(Qt::AltModifier) && pick != nullptr && m_host.shownMap() != nullptr) {
        const geometry::Obb box = render::mapPickBounds(*m_host.shownMap(), *pick);
        state.pivot = glm::vec3(box.center.x, box.center.y, box.center.z);
        state.inPlace = true;
    }
    return true;
}

void MapInteraction::moveGizmoDrag(const QPointF& local, Qt::KeyboardModifiers modifiers)
{
    if (!m_gizmoDrag) {
        return;
    }
    const render::Ray ray = rayAt(local);
    const QString group = m_group.size() > 1 ? QStringLiteral(", %1 entities").arg(m_group.size()) : QString();
    if (render::isMoveHandle(m_gizmoDrag->handle)) {
        moveAlongArrow(ray, modifiers.testFlag(Qt::ControlModifier), group);
    } else {
        turnByRing(ray, modifiers, group);
    }
}

void MapInteraction::moveAlongArrow(const render::Ray& ray, bool snap, const QString& group)
{
    GizmoDragState& state = *m_gizmoDrag;
    const std::optional<glm::vec3> position = render::axisMovePosition(state.move, ray, snap);
    if (!position) {
        return; // the pointer left the plane: the entity stays where it was shown last
    }
    state.shown = *position;
    // an arrow along x or z carries the others over their own ground
    const int axisIndex = std::clamp(render::gizmoAxisIndex(state.handle), 0, 2);
    showGroupMoved(*position - state.position, axisIndex != 1, *position - state.offset);
    m_host.reportGizmoDrag(QStringLiteral("Move %1 along %2%3%4")
                               .arg(glm::dot(*position - state.position, state.move.axis), 0, 'f', 3)
                               .arg(axisName(state.handle))
                               .arg(snap ? QStringLiteral(", whole units") : QString())
                               .arg(group));
}

void MapInteraction::turnByRing(const render::Ray& ray, Qt::KeyboardModifiers modifiers, const QString& group)
{
    GizmoDragState& state = *m_gizmoDrag;
    const std::optional<float> raw = render::ringTurnAngle(state.turn, ray);
    if (!raw) {
        return;
    }
    state.angle = render::unwrapAngle(state.angle, *raw);
    const float step = render::rotationSnapDegrees(modifiers.testFlag(Qt::ControlModifier),
                                                   modifiers.testFlag(Qt::ShiftModifier), state.structure);
    const float angle = render::snapAngle(state.angle, step);
    // every entity of the group carried round the pivot and turned with it
    for (const GroupMember& member : m_group) {
        const render::TurnedPlace turned =
            render::turnedAbout(state.pivot, state.turn.axis, angle, member.start, member.rotation);
        m_preview[member.entity] = ShownPlace{turned.position, turned.rotation};
        if (member.entity == state.entity) {
            state.shown = turned.position;
            state.shownRotation = turned.rotation;
        }
    }
    previewEntities(groupIds());
    m_host.reportGizmoDrag(QStringLiteral("Turn %1 deg about %2%3%4%5")
                               .arg(glm::degrees(angle), 0, 'f', 1)
                               .arg(axisName(state.handle))
                               .arg(step > 0.0f ? QStringLiteral(", snap %1").arg(step) : QString())
                               .arg(state.inPlace ? QStringLiteral(", in place") : QString())
                               .arg(group));
}

bool MapInteraction::endGizmoDrag(bool commit)
{
    if (!m_gizmoDrag) {
        return false;
    }
    const GizmoDragState state = *m_gizmoDrag;
    m_gizmoDrag.reset();
    if (render::isMoveHandle(state.handle)) {
        return endGroupMove(commit && state.shown != state.position);
    }
    const auto same = [](const Quat& a, const Quat& b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; };
    if (commit && !same(state.shownRotation, state.rotation)) {
        commitGroupTurn(state.inPlace);
        return true;
    }
    return endGroupMove(false);
}

bool MapInteraction::turnSelectedEntityBy(int axis, float degrees)
{
    const std::optional<QPointF> grab = gizmoHandlePoint(render::rotateHandle(axis));
    if (!grab || m_gizmoDrag || m_entityDrag || m_nudge) {
        return false;
    }
    // the snap a hand would hold for this angle, so the request carries it exactly
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    if (std::fmod(degrees, 90.0f) == 0.0f) {
        modifiers = Qt::ShiftModifier;
    } else if (std::fmod(degrees, 15.0f) == 0.0f) {
        modifiers = Qt::ControlModifier;
    }
    if (!beginGizmoDrag(*grab, modifiers) || !m_gizmoDrag) {
        return false;
    }
    const render::RingTurn turn = m_gizmoDrag->turn;
    const glm::mat4 viewProj = m_host.viewProjection();
    const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(degrees) / 30.0f)));
    for (int k = 1; k <= steps; ++k) {
        const glm::quat round =
            glm::angleAxis(glm::radians(degrees * static_cast<float>(k) / static_cast<float>(steps)), turn.axis);
        const glm::vec3 pointer = turn.centre + round * (turn.grabPoint - turn.centre);
        const std::optional<glm::vec2> at = render::projectToPixel(viewProj, pointer, m_host.viewSize());
        if (!at) {
            endGizmoDrag(false);
            return false;
        }
        moveGizmoDrag(QPointF(at->x, at->y), modifiers);
    }
    return endGizmoDrag(true);
}

bool MapInteraction::moveSelectedEntityAlong(int axis, float units)
{
    const std::optional<QPointF> grab = gizmoHandlePoint(render::moveHandle(axis));
    if (!grab || m_gizmoDrag || m_entityDrag || m_nudge) {
        return false;
    }
    const Qt::KeyboardModifiers modifiers =
        std::round(units) == units ? Qt::KeyboardModifiers(Qt::ControlModifier) : Qt::KeyboardModifiers(Qt::NoModifier);
    if (!beginGizmoDrag(*grab, modifiers) || !m_gizmoDrag) {
        return false;
    }
    // the pointer goes where the point it took lands once moved
    const render::AxisMove move = m_gizmoDrag->move;
    const std::optional<glm::vec2> to =
        render::projectToPixel(m_host.viewProjection(), move.grab + move.axis * units, m_host.viewSize());
    if (!to) {
        endGizmoDrag(false);
        return false;
    }
    moveGizmoDrag(QPointF(to->x, to->y), modifiers);
    return endGizmoDrag(true);
}

bool MapInteraction::dragSelectedEntityBy(float dx, float dz, bool vertical)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const std::optional<glm::vec3> position = shownEntityPosition();
    if (!file || !position || m_entityDrag) {
        return false;
    }
    const glm::mat4 viewProj = m_host.viewProjection();
    const glm::vec2 size = m_host.viewSize();
    const std::optional<glm::vec2> from = render::projectToPixel(viewProj, *position, size);
    if (!from || !beginEntityDrag(QPointF(from->x, from->y), vertical)) {
        return false;
    }
    // the pointer goes where the ground point it took lands once moved
    const render::EntityDrag& drag = m_entityDrag->drag;
    glm::vec3 target = drag.grab;
    if (vertical) {
        target.y += dz;
    } else {
        target.x += dx;
        target.z += dz;
        if (drag.ground == render::DragGround::Terrain) {
            target.y = map::groundHeight(file->terrain, target.x, target.z);
        }
    }
    const std::optional<glm::vec2> to = render::projectToPixel(viewProj, target, size);
    if (!to) {
        endEntityDrag(false);
        return false;
    }
    moveEntityDrag(QPointF(to->x, to->y), vertical ? Qt::ShiftModifier : Qt::NoModifier);
    endEntityDrag(true);
    return true;
}

bool MapInteraction::nudgeSelectedEntity(const glm::vec3& delta)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const map::Entity* entity = m_context.mapEntity();
    if (!file || entity == nullptr || !entity->hasTransform || m_entityDrag || m_nudge || m_gizmoDrag) {
        return false;
    }
    m_group = selectionGroup(entity->id);
    for (const GroupMember& member : m_group) {
        const glm::vec3 position = render::nudgedPosition(file->terrain, member.start, delta);
        m_preview[member.entity] = ShownPlace{position, member.rotation};
    }
    endGroupMove(true);
    return true;
}

bool MapInteraction::nudgeKey(const QKeyEvent& event, bool down)
{
    if (!isNudgeKey(event.key())) {
        return false;
    }
    return down ? pressNudge(event) : releaseNudge(event.key());
}

bool MapInteraction::releaseNudge(int key)
{
    if (!m_nudge || m_nudge->held.erase(key) == 0) {
        return false;
    }
    if (!m_nudge->held.empty()) {
        return true;
    }
    // the last key of the chord let go: the presses are one request
    endNudge();
    return true;
}

bool MapInteraction::pressNudge(const QKeyEvent& event)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const map::Entity* entity = m_context.mapEntity();
    if (!file || entity == nullptr || m_entityDrag || m_gizmoDrag) {
        return false;
    }
    if (!m_nudge) {
        if (event.isAutoRepeat()) {
            return true; // a key held from before starts no nudge its release would end
        }
        const std::optional<glm::vec3> position = shownEntityPosition();
        if (!position) {
            return false;
        }
        m_nudge = NudgeState{entity->id, *position, glm::vec3(0.0f), *position, {}};
        m_group = selectionGroup(entity->id);
    }
    if (event.isAutoRepeat() || m_nudge->entity != entity->id) {
        return true; // a held key is one press, not a stream of them
    }
    const float step = event.modifiers().testFlag(Qt::ShiftModifier) ? 0.1f : 1.0f;
    const glm::vec3 axis = nudgeAxisOf(event.key(), m_host.viewCamera().forward());
    m_nudge->held.insert(event.key());
    m_nudge->delta += axis * step;
    // every entity of the selection by the same presses, each on its own ground
    for (const GroupMember& member : m_group) {
        const glm::vec3 position = render::nudgedPosition(file->terrain, member.start, m_nudge->delta);
        m_preview[member.entity] = ShownPlace{position, member.rotation};
        if (member.entity == m_nudge->entity) {
            m_nudge->shown = position;
        }
    }
    previewEntities(groupIds());
    return true;
}

void MapInteraction::endNudge()
{
    if (!m_nudge) {
        return;
    }
    const NudgeState state = *m_nudge;
    m_nudge.reset();
    endGroupMove(state.delta != glm::vec3(0.0f));
}

void MapInteraction::press(const QPointF& local, Qt::MouseButton button, Qt::KeyboardModifiers modifiers)
{
    m_dragCancelled = false;
    render::MapScene* scene = m_host.shownMap();
    // the left button on a handle of the gizmo, or on the selected entity of
    // a map, takes it for a move, a turn or a drag instead of turning the camera
    if (button != Qt::LeftButton || scene == nullptr || m_nudge || m_entityDrag || m_gizmoDrag) {
        return;
    }
    if (beginGizmoDrag(local, modifiers)) {
        return;
    }
    const render::MapPick* pick = render::mapPickOf(*scene, m_host.pickAt(local));
    const std::vector<u32>& selection = m_context.mapSelection();
    if (pick != nullptr && std::find(selection.begin(), selection.end(), pick->entityId) != selection.end()) {
        // any selected entity takes the selection along
        beginEntityDrag(local, modifiers.testFlag(Qt::ShiftModifier), pick->entityId);
    } else if (pick == nullptr && m_host.viewCamera().mode() == render::Camera::Mode::Fly) {
        // over empty ground a drag draws a box; Fly turns the camera with
        // the right button, so the left one is free for it
        m_box = BoxState{local, local, modifiers.testFlag(Qt::ControlModifier)};
    }
}

bool MapInteraction::dragTo(const QPointF& local, Qt::KeyboardModifiers modifiers, bool farFromPress, bool& dragged)
{
    if (m_box) {
        m_box->end = local;
        if (farFromPress) {
            dragged = true;
            m_boxOverlay->present(QRectF(m_box->start, m_box->end));
        }
        return true;
    }
    if (!m_entityDrag && !m_gizmoDrag && !m_dragCancelled) {
        return false;
    }
    if (farFromPress) {
        dragged = true;
    }
    if (m_entityDrag && dragged) {
        moveEntityDrag(local, modifiers);
    } else if (m_gizmoDrag && dragged) {
        moveGizmoDrag(local, modifiers);
    }
    return true;
}

bool MapInteraction::releaseLeft(const QPointF& local, bool dragged)
{
    if (m_box) {
        const BoxState box = *m_box;
        m_box.reset();
        m_boxOverlay->hide();
        if (dragged) {
            // the entities whose position the box holds, added with Ctrl
            selectByBox(box.start, local, box.add);
            return true;
        }
        // no drag: a click on the ground, which the pick of the viewport takes
    }
    if (m_gizmoDrag) {
        // one request for the place or the turn the button let go at; a click
        // on a handle without a move asks nothing and picks nothing
        m_dragCancelled = false;
        endGizmoDrag(dragged);
        return true;
    }
    if (!m_entityDrag && !m_dragCancelled) {
        return false;
    }
    const bool cancelled = std::exchange(m_dragCancelled, false);
    if (m_entityDrag && dragged) {
        endEntityDrag(true); // one request: the place the button let go at
        return true;
    }
    endEntityDrag(false); // a click on the selected entity, which the viewport picks again
    return cancelled;
}

bool MapInteraction::cancel()
{
    // the entities go back to where they were taken, and nothing is asked
    if (m_entityDrag) {
        endEntityDrag(false);
        m_dragCancelled = true;
    } else if (m_gizmoDrag) {
        endGizmoDrag(false);
        m_dragCancelled = true;
    } else if (m_nudge) {
        m_nudge.reset();
        endGroupMove(false);
    } else if (m_box) {
        m_box.reset();
        m_boxOverlay->hide();
        m_dragCancelled = true;
    } else {
        return false;
    }
    return true;
}

} // namespace th::app
