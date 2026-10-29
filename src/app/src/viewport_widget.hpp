#pragma once

#include <th/render/camera.hpp>
#include <th/render/map_drag.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_gizmo.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>

#include <QElapsedTimer>
#include <QOpenGLWidget>
#include <QPoint>
#include <QPointF>

#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <vector>

class QColor;
class QString;
class QTimer;
class QKeyEvent;
class QFocusEvent;

namespace th::app {

class AppContext;
class CutsceneOverlay;

/// The 3D viewport: owns the OpenGL context, the renderer and the camera.
/// Scene content is supplied by the main window. It also owns the frame timer
/// of the playback: the clock lives in the context, the paint loop here.
///
/// A model and a map are two documents over one widget rather than two
/// widgets: a second QOpenGLWidget would mean a second context, and with it a
/// second renderer and a second copy of every texture. So the viewport holds
/// at most one of the two at a time - setModel() and setMap() each drop what
/// the other put in the scene - and the parts that only a model has (the pose,
/// the skeleton and bounds overlays, the bone names) simply do nothing while a
/// map is open.
class ViewportWidget : public QOpenGLWidget
{
    Q_OBJECT
public:
    explicit ViewportWidget(AppContext& context, QWidget* parent = nullptr);
    ~ViewportWidget() override;

    /// Wall time between two ticks of the frame timer is capped at this, so a
    /// window that was dragged or hidden resumes instead of jumping ahead.
    static constexpr u64 kMaxFrameStepUs = 100000;

    /// Base fly speed a freshly opened map starts at, in world units per
    /// second: fast enough to cross a 500 unit map in under a minute, slow
    /// enough that the first press of W does not fling the camera past it.
    static constexpr float kDefaultFlySpeed = 15.0f;

    /// Skeleton overlay: nothing, the rest pose the skeleton stores, or the
    /// pose the player holds, which follows the clip while it runs.
    enum class SkeletonOverlay
    {
        Off,
        Rest,
        Current
    };

    [[nodiscard]] render::Scene& scene() { return m_scene; }
    [[nodiscard]] render::Camera& camera() { return m_camera; }
    [[nodiscard]] render::Renderer& renderer() { return m_renderer; }

    /// Shows that model, releasing the GPU objects of the one before. Null
    /// empties the viewport. The upload waits for the first paint when the
    /// context is not up yet.
    void setModel(std::shared_ptr<render::ModelScene> model);
    [[nodiscard]] const std::shared_ptr<render::ModelScene>& model() const { return m_model; }

    /// Shows that map, releasing the GPU objects of whatever was open before.
    /// Null empties the viewport. The upload waits for the first paint when
    /// the context is not up yet.
    void setMap(std::shared_ptr<render::MapScene> map);
    /// The same map read again (after an edit of it): the new scene goes up in
    /// place of the old one, the camera and the group switches stay.
    void replaceMap(std::shared_ptr<render::MapScene> map);
    [[nodiscard]] const std::shared_ptr<render::MapScene>& map() const { return m_map; }

    /// Switches families, editor stand-ins and object groups of the open map
    /// on and off; the batches are filled again with what is left and
    /// mapCountsChanged() reports what that is. Remembered while no map is
    /// open, so a switch survives the next document. The camera the viewport
    /// stands in is not part of what the panel decides and is carried over.
    void setMapFilter(const render::MapFilter& filter);
    [[nodiscard]] const render::MapFilter& mapFilter() const { return m_mapFilter; }

    /// Lights the open map with one of its environment variants (a place in
    /// MapScene::environments): light, fog and background move, the geometry
    /// stays. Out of range or no map, nothing happens.
    void setMapEnvironment(size_t index);

    /// Copies the visibility of the parts and the highlighted one onto the
    /// items the model was uploaded into.
    void syncParts(int selectedPart);

    /// Overlays of the viewer. They are line batches beside the draw items, so
    /// the pick pass, which draws items alone, never answers with one of them.
    void setSkeletonOverlay(SkeletonOverlay mode);
    [[nodiscard]] SkeletonOverlay skeletonOverlay() const { return m_skeletonOverlay; }
    /// The oriented box the model record carries.
    void setBoundsOverlay(bool on);
    [[nodiscard]] bool boundsOverlay() const { return m_boundsOverlay; }
    /// The leaves of the triangle hierarchy of every part, where the part is
    /// drawn.
    void setBvhOverlay(bool on);
    [[nodiscard]] bool bvhOverlay() const { return m_bvhOverlay; }
    /// The volumes of field 50 of the mesh records, as the records store them.
    void setBoxesOverlay(bool on);
    [[nodiscard]] bool boxesOverlay() const { return m_boxesOverlay; }

    /// Reference grid switch of the View menu. A map hides the grid whatever
    /// this says; the wish is remembered and applies again to the next model.
    void setGridVisible(bool on);
    [[nodiscard]] bool gridVisible() const { return m_gridWanted; }

    /// Base fly speed in world units per second, held to the range the mouse
    /// wheel steps through. The settings dialog and the wheel set the same
    /// number.
    void setFlySpeed(float unitsPerSecond);
    [[nodiscard]] float flySpeed() const { return m_flySpeed; }

    /// Clear colour of the viewport. Remembered like the grid switch, because
    /// opening a document puts the scene's lighting back to its defaults; a
    /// map with an environment preset still lights and colours itself.
    void setBackground(const glm::vec4& color);
    [[nodiscard]] const glm::vec4& background() const { return m_backgroundWanted; }

    void frameScene();
    /// Frames the selected entity of the open map, with room around it; false
    /// when nothing is selected.
    bool frameSelectedEntity();
    /// Points the camera at one of the axis presets, framing the same box
    /// frameScene() would.
    void applyCameraPreset(render::Camera::Preset preset);

    /// Stands the camera where the camera of item 102 with that id stands,
    /// looking the way it looks: Fly mode, the position of the record and its
    /// forward vector. The up vector of the record is not applied - this
    /// camera has no roll, and every camera of the game stands near enough
    /// upright for that to show the same shot. The marker of that camera is
    /// left out while the viewport stands in it, because the eye is inside it.
    void standInCamera(u32 cameraId, const Vec3& position, const Vec3& forward);

    /// Frames the cameras of the picked cutscene body among the markers; an
    /// empty list takes the frames down again and brings back the marker of
    /// whichever camera the viewport was standing in.
    void showCutsceneCameras(const std::vector<u32>& cameraIds);

    /// Lays the colour of a cutscene fade (`cover` 0..1 of it) and the line
    /// being spoken over the picture; a cover of zero and no line take the
    /// overlay down.
    void setCutsceneOverlay(float cover, const QColor& color, const QString& line);

    /// The scene of the open map changed in place (AppContext::mapPatched):
    /// the buffers are filled again from it, and a drag under way shows its
    /// entity where the pointer has it once more.
    void refreshMapScene();

    /// Drags the current entity of the selection of the open map by (dx, dz)
    /// units over the ground through the code a drag with the mouse runs:
    /// taken where it is shown, the pointer moved to where the ground point it
    /// was taken at lands once moved, let go; the other selected entities move
    /// with it. With `vertical` the height alone changes by dz (a drag with
    /// Shift). False when nothing is selected or the pointer meets no ground
    /// there.
    bool dragSelectedEntityBy(float dx, float dz, bool vertical = false);
    /// Moves the selection by `delta` the way the arrow keys do: one request
    /// (one batch for several), an entity on the terrain kept on the ground
    /// when it moves sideways only.
    bool nudgeSelectedEntity(const glm::vec3& delta);
    /// Where the current entity of the open map is shown: the place of the
    /// last move asked for while the session has not applied it yet, else the
    /// position of the file. None when nothing placed is selected.
    [[nodiscard]] std::optional<glm::vec3> shownEntityPosition() const;
    /// Where `entity` is shown and how it is turned: what a drag, a nudge or
    /// a turn under way shows, else the last move or turn sent while the
    /// session has not applied it yet, else the file.
    [[nodiscard]] glm::vec3 shownPositionOf(const map::Entity& entity) const;
    [[nodiscard]] Quat shownRotationOf(const map::Entity& entity) const;
    /// Selects every placed entity of the open map the filter shows whose
    /// position projects inside the box between the corners `a` and `b`
    /// (logical pixels of the viewport): those alone, or those added to the
    /// selection with `add`. What a drag of the left button over empty ground
    /// draws in Fly mode, and --box. False when no map is open.
    bool selectByBox(const QPointF& a, const QPointF& b, bool add);

    /// The handles of the gizmo on the selected entity of a map (View >
    /// Gizmo): arrows that move it along one world axis, rings that turn it
    /// about one, the centre square that drags it over the ground.
    void setGizmoVisible(bool on);
    [[nodiscard]] bool gizmoVisible() const { return m_gizmoWanted; }
    /// Turns the selected entity by `degrees` about world axis `axis` (0 to 2
    /// for x, y, z) through the code a drag of its ring runs: the ring taken
    /// where the gizmo offers it, the pointer carried round the centre in
    /// steps of at most thirty degrees, let go. A multiple of 90 degrees goes
    /// with Shift held and one of 15 with Ctrl, so the snap lands on the
    /// angle asked for. False when no request was sent: nothing turnable is
    /// selected, the ring cannot be taken from this view, or the snap left
    /// the entity as it was.
    bool turnSelectedEntityBy(int axis, float degrees);
    /// Moves the selected entity by `units` along world axis `axis` through
    /// the code a drag of its arrow runs; whole units go with Ctrl held.
    bool moveSelectedEntityAlong(int axis, float units);
    /// A point of the viewport, in logical pixels, where the pointer takes
    /// that handle of the gizmo of the selected entity; none when the gizmo is
    /// hidden or the handle cannot be taken from this view.
    [[nodiscard]] std::optional<QPointF> gizmoHandlePoint(render::GizmoHandle handle) const;
    /// What a mouse move to `local` does to the gizmo: the handle under it is
    /// drawn bright.
    void hoverGizmo(const QPointF& local);
    [[nodiscard]] render::GizmoHandle hoveredGizmoHandle() const { return m_gizmoHover; }
    /// The point of the ground under the pointer where the context menu was
    /// asked for, by the rule a drag of the selected entity runs over (the
    /// terrain, or the plane at its height); none when the pointer met none.
    [[nodiscard]] const std::optional<glm::vec3>& menuPlace() const { return m_menuPlace; }
    /// The point of the ground under `local` (logical pixels) by the rule a
    /// drag of the selected entity runs over: the terrain, or the plane at the
    /// height of the selected entity on an interior map; with nothing selected
    /// the terrain under the camera's target decides. None when the pointer
    /// meets no ground, or no map is open.
    [[nodiscard]] std::optional<glm::vec3> groundPointAt(const QPointF& local);
    /// The centre of the view on the ground, or the camera's target brought
    /// down to the terrain when the centre meets none: where Edit > Add
    /// entity... starts its position.
    [[nodiscard]] glm::vec3 viewCentreOnGround();

    /// Switches Orbit and Fly directly (the Camera menu's checkbox and its
    /// F5 shortcut); a no-op, with no signal, when the camera is there already.
    void setCameraMode(render::Camera::Mode mode);
    [[nodiscard]] render::Camera::Mode cameraMode() const { return m_camera.mode(); }

signals:
    /// A click without a drag: what is under the pointer (zero for nothing or
    /// the ground) and the keys held, Ctrl and Shift taking part in the
    /// selection of a map.
    void picked(unsigned pickId, Qt::KeyboardModifiers modifiers);
    void rendererReady(const QString& gpu, const QString& version);
    void statsChanged(unsigned drawCalls, quint64 triangles, unsigned culled);
    /// What the filter of the open map leaves on screen: instances of a real
    /// model, markers of every kind, and the batches they need.
    void mapCountsChanged(const th::render::MapFilterCounts& counts);
    /// Frames per second the viewport actually paints, measured over the last
    /// window; zero once it stops repainting.
    void frameRateChanged(double fps);
    /// Wall time between consecutive paints, averaged over the last second of
    /// continuous painting, with the longest single frame beside it. `passes`
    /// names the GPU time per pass in debug builds and stays empty in release.
    /// Emitted once per window; the reading keeps until the next one, so the
    /// status bar still shows the numbers after the flight that produced them.
    void frameTimingChanged(double averageMs, double maxMs, const QString& passes);
    /// The camera switched Orbit and Fly, whether from opening a document, the
    /// menu, or the F5 shortcut; the Camera menu's checkbox follows this.
    void cameraModeChanged(render::Camera::Mode mode);
    /// The mouse wheel picked a new base fly speed; the status bar names it
    /// for a moment the way a DCC viewport's own overlay would.
    void flySpeedChanged(double unitsPerSecond);
    /// A right click without a drag landed on an entity of the open map, which
    /// is now selected; the window opens its context menu at `global`.
    void entityMenuAsked(const QPoint& global);
    /// A handle of the gizmo is being dragged: what it does to the entity so
    /// far ("Turn 45.0 deg about y, snap 15"), for the status bar.
    void gizmoDragged(const QString& text);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    /// Uploads the document that was just set, now or at the first paint.
    void showContent();
    /// Fills the batches of the open map with what the filter lets through and
    /// reports the counts. Needs a current context.
    void applyMapFilter();
    /// Needs a current context: it drops the GPU objects of the document
    /// before and creates the ones of the document now.
    void uploadContent();
    /// The next slice of the models of the open map, called from paintGL()
    /// while m_mapUploadLeft says some are waiting.
    void continueMapUpload();
    void frameCamera();
    /// The box frameCamera() and applyCameraPreset() frame: the open model or
    /// map, or the scene's line batches (a bare grid), or a default when there
    /// is nothing at all.
    void framingBounds(glm::vec3& lo, glm::vec3& hi) const;
    /// Puts the camera where a freshly opened document wants it: Orbit framed
    /// on the box for a model, Fly at the file's own camera for a map (Fly
    /// with a box frame instead when the file carries no usable direction).
    /// Called once per document, unlike frameCamera(), which the F key and a
    /// deferred upload also call on a document already open.
    void applyDocumentCamera();
    /// One WASD/Q/E/Shift key of the fly input, true if the event named one of
    /// them (and m_flyInput was updated to `down`). The keys are matched by
    /// what Qt read and by the native virtual key, so a non-Latin keyboard
    /// layout still flies on the same caps.
    bool setFlyKey(const QKeyEvent& event, bool down);
    /// The fly movement of one frame timer tick.
    void stepFly(u64 dtUs);
    /// Any WASD/Q/E key of m_flyInput is down; Shift alone does not count,
    /// since it only scales a movement that is already happening.
    [[nodiscard]] bool flying() const;
    /// Copies the bone palettes of the pose onto the draw items and repaints.
    void applyPose();
    /// The copy alone, for the paths that repaint anyway.
    void copyPose();
    /// Runs the frame timer only while the clock does: a paused player must
    /// not keep the process busy.
    void syncFrameTimer();
    void onFrameTick();
    /// Rebuilds both overlay batches and the grid step from the open model.
    void rebuildOverlays();
    /// The skeleton batch alone, for the frames of a running clip.
    void refreshSkeleton();
    /// The frames around the entities selected on the open map, the current
    /// one brighter and with its links, taken down again when nothing is
    /// selected. Instanced batches carry no per copy switch, so the selection
    /// is a box beside the map rather than a tint or an outline on the copy
    /// itself.
    void refreshSelection();
    /// The lines of the links layer of a map, built again whenever the filter
    /// moves: a hidden group takes its links down with it.
    void refreshLinks();
    /// The arrows of the script calls layer, rebuilt with the links.
    void refreshCalls();
    /// The rings of the environment zones, rebuilt with the links.
    void refreshZones();
    /// The frames around the cameras of the picked cutscene body.
    void refreshCutsceneCameras();
    /// Leaves the marker of that camera out of the map filter (zero: none),
    /// and fills the marker batches again when it changes.
    void hideCameraMarker(u32 cameraId);
    /// The pose the overlay draws and the bone names are read off.
    [[nodiscard]] const std::vector<Mat4>& overlayWorlds() const;
    /// Names the joint under the cursor, or takes the tip down.
    void showBoneName(const QPointF& local, const QPoint& global);

    /// The pick id under a point of the widget, in logical pixels.
    [[nodiscard]] unsigned pickAt(const QPointF& local);
    /// The view-projection matrix of the frame and the widget size it was
    /// made for, in logical pixels.
    [[nodiscard]] glm::mat4 viewProjection() const;
    [[nodiscard]] glm::vec2 viewSize() const;
    /// Takes the selected entity `lead` (0: the current one) at `local` for a
    /// drag, the rest of the selection with it; false when it is not placed
    /// or the pointer meets no surface to drag it over.
    bool beginEntityDrag(const QPointF& local, bool vertical, u32 lead = 0);
    /// The pointer of the drag at `local`: the entity is shown where it puts
    /// it. Shift turns the drag vertical, Ctrl snaps the move to whole units.
    void moveEntityDrag(const QPointF& local, Qt::KeyboardModifiers modifiers);
    /// Ends the drag: one move request when the entity left its place and
    /// `commit` says so, else the entity shown where it was taken.
    void endEntityDrag(bool commit);
    /// Shows the entities where shownPositionOf() and shownRotationOf() put
    /// them (no request): their instances, markers, zones and links move; the
    /// selection frames follow.
    void previewEntities(const std::vector<u32>& entityIds);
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
    /// The ids of the group of the move or turn under way.
    [[nodiscard]] std::vector<u32> groupIds() const;
    /// The gizmo of the selected entity for the frame the camera sees now;
    /// none while it is switched off, nothing placed is selected, or the
    /// camera flies.
    [[nodiscard]] std::optional<render::Gizmo> currentGizmo() const;
    /// The lines of the gizmo, built again for every frame, since its handles
    /// keep their size on screen whatever the camera does.
    void refreshGizmo();
    /// Takes the handle of the gizmo under `local`: an arrow or a ring starts
    /// a move or a turn, the centre square the drag over the ground. False
    /// when no handle is there or it cannot be taken (the press goes on to
    /// the entity and the camera).
    bool beginGizmoDrag(const QPointF& local, Qt::KeyboardModifiers modifiers);
    /// The pointer of the move or turn at `local`. Ctrl snaps a move to whole
    /// units and a turn to 15 degrees, Shift a turn to 90; a structure piece
    /// turns by 90 without either.
    void moveGizmoDrag(const QPointF& local, Qt::KeyboardModifiers modifiers);
    /// Ends the move or turn: one request when the entity changed and
    /// `commit` says so (true), else the entity shown as it was (false).
    bool endGizmoDrag(bool commit);
    /// Sends the turn a ring ended in for the group, its positions and
    /// rotations, and remembers them until the session has them.
    void commitGroupTurn(bool inPlace);
    /// The arrow and page keys of a nudge; true when the event was one.
    bool nudgeKey(const QKeyEvent& event, bool down);

    AppContext& m_context;
    render::Renderer m_renderer;
    std::shared_ptr<render::ModelScene> m_model;
    std::shared_ptr<render::MapScene> m_map;
    render::MapFilter m_mapFilter;
    bool m_uploadPending = false;
    /// The upload that is pending leaves the camera where it is (replaceMap()).
    bool m_keepView = false;
    /// The models of the open map go up a slice per paint; these say where
    /// the upload stands and, for the log, how long it took.
    render::MapObjectUploader m_mapUploader;
    size_t m_mapUploadLeft = 0;
    unsigned m_mapUploadSlices = 0;
    QElapsedTimer m_mapUploadClock;
    render::Scene m_scene;
    render::Camera m_camera;
    QPoint m_lastMouse;
    /// Where the button went down: a drag of an entity starts once the pointer
    /// has left this spot, however slowly it moves.
    QPoint m_pressMouse;
    Qt::MouseButtons m_buttons;
    bool m_dragged = false;
    /// Held WASD/Q/E/Shift keys of Fly mode; sampled by the frame timer, which
    /// runs while any movement key of it is down (see syncFrameTimer()).
    render::FlyInput m_flyInput;
    /// Base fly speed in world units per second, before the Shift boost;
    /// stepped by the mouse wheel while Fly is active.
    float m_flySpeed = kDefaultFlySpeed;
    QTimer* m_frameTimer = nullptr;
    QElapsedTimer m_frameClock;
    QElapsedTimer m_rateClock;
    unsigned m_paintedFrames = 0;
    /// Wall clock between paints; a gap longer than kFrameGapMs means the
    /// viewport stood still and says nothing about a frame.
    QElapsedTimer m_paintClock;
    double m_timingSumMs = 0.0;
    double m_timingMaxMs = 0.0;
    unsigned m_timingFrames = 0;
    /// The camera and filter the instance buffers of the open map were last
    /// culled for; a paint with the same pair reuses what the buffers hold.
    glm::mat4 m_culledViewProj{0.0f};
    bool m_cullDirty = true;
    SkeletonOverlay m_skeletonOverlay = SkeletonOverlay::Off;
    bool m_boundsOverlay = false;
    bool m_bvhOverlay = false;
    bool m_boxesOverlay = false;
    bool m_gridWanted = true;
    glm::vec4 m_backgroundWanted{render::Scene{}.background};
    /// Place of the skeleton batch in Scene::lines, -1 while there is none;
    /// a playback frame rewrites that one entry.
    int m_skeletonLine = -1;
    /// Place of the selection frame of a map in Scene::lines, -1 while there
    /// is none; a new selection rewrites that one entry.
    int m_selectionLine = -1;
    /// Place of the links layer of a map in Scene::lines, -1 while there is
    /// none; a filter change rewrites that one entry.
    int m_linksLine = -1;
    /// The same for the arrows of the script calls layer.
    int m_callsLine = -1;
    /// The same for the rings of the environment zones.
    int m_zonesLine = -1;
    /// Place of the frames around the cameras of a picked cutscene body, -1
    /// while there is none; another pick rewrites that one entry.
    int m_cutsceneLine = -1;
    /// Cameras of item 102 those frames stand around.
    std::vector<u32> m_cutsceneCameras;
    /// The fade and the subtitle of a playing cutscene, over the picture.
    CutsceneOverlay* m_cutsceneOverlay = nullptr;
    /// The camera of item 102 the viewport is standing in, 0 for none.
    u32 m_standingCamera = 0;
    /// Bone the tool tip is showing, -1 when none is.
    int m_hoverBone = -1;

    /// The drag of an entity of the open map under way: which entity, how it
    /// was taken, where it stood and where it is shown now.
    struct EntityDragState
    {
        u32 entity = 0;
        render::EntityDrag drag;
        glm::vec3 original{0.0f};
        glm::vec3 shown{0.0f};
        bool vertical = false;
    };
    std::optional<EntityDragState> m_entityDrag;
    /// The selection a drag, a nudge or a gizmo moves or turns, its lead
    /// first; empty while none is under way.
    std::vector<GroupMember> m_group;
    /// What the viewport shows of an entity ahead of the file.
    struct ShownPlace
    {
        glm::vec3 position{0.0f};
        Quat rotation;
    };
    /// The entities a move or turn under way shows elsewhere, by id.
    std::unordered_map<u32, ShownPlace> m_preview;
    /// The places and turns last sent, shown until the session has them.
    std::unordered_map<u32, ShownPlace> m_sent;
    /// A box drawn over empty ground with the left button: where the press
    /// was and where the pointer is, in logical pixels, and whether Ctrl adds.
    struct BoxState
    {
        QPointF start;
        QPointF end;
        bool add = false;
    };
    std::optional<BoxState> m_box;
    QWidget* m_boxOverlay = nullptr;
    /// Esc ended the drag; the release of the button that follows is no click.
    bool m_dragCancelled = false;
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
    std::optional<NudgeState> m_nudge;
    std::optional<glm::vec3> m_menuPlace;

    /// View > Gizmo.
    bool m_gizmoWanted = true;
    /// The handle under the pointer, drawn bright, and the entity whose
    /// gizmo it is.
    render::GizmoHandle m_gizmoHover = render::GizmoHandle::None;
    u32 m_gizmoHoverEntity = 0;
    /// Place of the gizmo in Scene::lines, -1 while there is none; every
    /// paint rewrites that one entry.
    int m_gizmoLine = -1;
    /// The move along an arrow or the turn by a ring under way: which entity
    /// and handle, how it was taken, where it stood and how it was turned
    /// then, and what is shown now.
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
        /// centre of its model with Alt (a turn in place).
        glm::vec3 pivot{0.0f};
        bool inPlace = false;
    };
    std::optional<GizmoDragState> m_gizmoDrag;
};

} // namespace th::app
