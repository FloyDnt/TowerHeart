#include "viewport_widget.hpp"

#include "app_context.hpp"
#include "cutscene_overlay.hpp"
#include "key_layout.hpp"

#include <th/core/log.hpp>
#include <th/core/strings.hpp>
#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/render/map_calls.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_select.hpp>
#include <th/render/map_zones.hpp>

#include <QElapsedTimer>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QPainter>
#include <QTimer>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace th::app {
namespace {

/// Frame timer interval: the clock is read from the wall, so this only sets
/// how often the pose is resampled, not how fast a clip runs.
constexpr int kFrameIntervalMs = 16;

/// How often the painted frame rate is reported.
constexpr qint64 kRateWindowMs = 500;

/// How much continuous painting goes into one frame time reading.
constexpr double kTimingWindowMs = 1000.0;

/// A pause between two paints longer than this is the viewport standing
/// still, not a frame that took this long.
constexpr double kFrameGapMs = 500.0;

/// Wall time one paint spends uploading the models of a map; the rest wait
/// for the next paint. Half a display frame, so the interface keeps moving
/// while the largest maps come up over a dozen frames.
constexpr double kUploadBudgetMs = 8.0;

/// Overlay colours. Warm bones read against the cool default background and
/// against the diffuse maps of the game, which are mostly earth and stone; the
/// box of the record stays green so the two never blend into one drawing.
const glm::vec4 kBoneColor(1.0f, 0.45f, 0.15f, 1.0f);
const glm::vec4 kJointColor(1.0f, 0.78f, 0.35f, 1.0f);
const glm::vec4 kBoundsColor(0.25f, 0.9f, 0.45f, 1.0f);
// the leaves of the triangle hierarchy, and the volumes of field 50
const glm::vec4 kBvhColor(0.35f, 0.7f, 1.0f, 1.0f);
const glm::vec4 kVolumeColor(1.0f, 0.45f, 0.25f, 1.0f);

/// Frame around the entity selected on a map. The same warm yellow the
/// renderer borders a selected item with, so one selection reads the same
/// whichever document is open.
const glm::vec4 kSelectionColor(1.0f, 0.8f, 0.2f, 1.0f);
/// The frames of the other selected entities: the same hue, darker, so the
/// current one stands out among them.
const glm::vec4 kGroupColor(0.75f, 0.5f, 0.1f, 1.0f);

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

/// Arm of a joint cross as a share of the model box diagonal, so a beetle and
/// a statue get crosses of the same apparent size in a framed viewport.
constexpr float kJointSize = 0.012f;

/// How near the cursor a joint has to project for its bone to be named.
constexpr float kBoneHoverRadius = 8.0f;

/// Longest side of a box, the size the grid step follows.
float longestSide(const glm::vec3& min, const glm::vec3& max)
{
    const glm::vec3 span = max - min;
    return std::max({span.x, span.y, span.z});
}

} // namespace

// the settings carry the same two numbers and write them back through
// setFlySpeed(), so the spellings have to agree
static_assert(ViewportWidget::kDefaultFlySpeed == kFlySpeedDefault,
              "the default fly speed of the settings is the speed a fresh map starts at");
static_assert(kFlySpeedMin == render::kFlySpeedMin && kFlySpeedMax == render::kFlySpeedMax,
              "the fly speed range of the settings is the range the mouse wheel steps through");

ViewportWidget::ViewportWidget(AppContext& context, QWidget* parent) : QOpenGLWidget(parent), m_context(context)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);

    m_frameTimer = new QTimer(this);
    m_frameTimer->setInterval(kFrameIntervalMs);
    connect(m_frameTimer, &QTimer::timeout, this, &ViewportWidget::onFrameTick);

    m_cutsceneOverlay = new CutsceneOverlay(this);
    m_boxOverlay = new SelectionBoxOverlay(this);

    connect(&m_context, &AppContext::playbackTimeChanged, this, &ViewportWidget::applyPose);
    connect(&m_context, &AppContext::animationSelected, this, [this](int) { applyPose(); });
    connect(&m_context, &AppContext::playbackChanged, this, &ViewportWidget::syncFrameTimer);
    connect(&m_context, &AppContext::mapEntitySelected, this, [this](unsigned) {
        // a handle under the pointer belonged to the gizmo of the entity
        // before; the same entity selected again keeps it
        const map::Entity* entity = m_context.mapEntity();
        if (entity == nullptr || entity->id != m_gizmoHoverEntity) {
            m_gizmoHover = render::GizmoHandle::None;
        }
        refreshSelection();
        update();
    });
}

ViewportWidget::~ViewportWidget()
{
    m_frameTimer->stop();
    makeCurrent();
    m_scene.clear();
    m_model.reset();
    m_map.reset();
    m_renderer.shutdown();
    doneCurrent();
}

void ViewportWidget::initializeGL()
{
    QOpenGLContext* ctx = context();
    Status status = m_renderer.initialize(
        [ctx](const char* name) -> void* { return reinterpret_cast<void*>(ctx->getProcAddress(QByteArray(name))); });
    if (!status) {
        log::error("viewport", "{}", status.error().message);
        return;
    }
    emit rendererReady(QString::fromStdString(m_renderer.gpuName()), QString::fromStdString(m_renderer.glVersion()));
}

void ViewportWidget::setModel(std::shared_ptr<render::ModelScene> model)
{
    m_model = std::move(model);
    if (m_model) {
        m_map.reset();
    }
    showContent();
}

void ViewportWidget::setMap(std::shared_ptr<render::MapScene> map)
{
    m_map = std::move(map);
    if (m_map) {
        m_model.reset();
    }
    // the groups belong to the file that was just opened, so the group
    // switches start over with every map and the panel fills them in again;
    // the family and stand-in switches belong to the user and stay
    m_mapFilter.groups.clear();
    m_keepView = false;
    // what was shown ahead of the file belongs to the map before
    m_preview.clear();
    m_sent.clear();
    m_group.clear();
    showContent();
}

void ViewportWidget::replaceMap(std::shared_ptr<render::MapScene> map)
{
    if (!map) {
        setMap(nullptr);
        return;
    }
    m_map = std::move(map);
    m_model.reset();
    // the same file read again: its groups are the ones the switches name,
    // and the camera stays where the user put it
    m_keepView = true;
    if (!m_context.editBusy()) {
        m_sent.clear();
    }
    showContent();
}

void ViewportWidget::setMapFilter(const render::MapFilter& filter)
{
    const int hidden = m_mapFilter.hiddenCamera;
    m_mapFilter = filter;
    m_mapFilter.hiddenCamera = hidden;
    if (!m_map || !m_renderer.ready()) {
        return;
    }
    makeCurrent();
    applyMapFilter();
    doneCurrent();
    update();
}

void ViewportWidget::setMapEnvironment(size_t index)
{
    if (!m_map || index >= m_map->environments.size()) {
        return;
    }
    m_map->environment = m_map->environments[index].look;
    if (m_map->environment.ready) {
        // lights, fog, background, sky and the material of the water quads;
        // nothing of it touches the GPU buffers
        render::applyEnvironmentLook(m_map->environment, *m_map, m_scene);
        update();
    }
}

void ViewportWidget::applyMapFilter()
{
    if (!m_map) {
        return;
    }
    const Result<render::MapFilterCounts> counts = render::applyMapFilter(*m_map, m_scene, m_mapFilter);
    if (!counts) {
        log::error("viewport", "{}", counts.error().message);
        return;
    }
    // the filter refilled the buffers with everything it shows; the next
    // paint cuts them down to its own frame again
    m_cullDirty = true;
    refreshLinks();
    refreshCalls();
    refreshZones();
    emit mapCountsChanged(*counts);
}

void ViewportWidget::showContent()
{
    m_uploadPending = true;
    m_cullDirty = true;
    // frame times of the document before say nothing about this one
    m_timingSumMs = 0.0;
    m_timingMaxMs = 0.0;
    m_timingFrames = 0;
    m_paintClock.invalidate();
    emit frameTimingChanged(0.0, 0.0, QString());
    if (!m_renderer.ready()) {
        update(); // the first paint has the context and does the upload
        return;
    }
    makeCurrent();
    uploadContent();
    if (!std::exchange(m_keepView, false)) {
        applyDocumentCamera();
    }
    doneCurrent();
    update();
}

void ViewportWidget::uploadContent()
{
    m_uploadPending = false;
    m_scene.items.clear(); // the GPU objects of the document before go here
    // the map before may have set its environment; a model (or a map whose
    // preset did not resolve) gets the default lighting back and the
    // background the settings ask for
    m_scene.light = render::Light{};
    m_scene.fog = render::Fog{};
    m_scene.background = m_backgroundWanted;
    rebuildOverlays();
    m_mapUploader.reset();
    m_mapUploadLeft = 0;
    m_mapUploadSlices = 0;
    if (m_map) {
        // the upload runs on the UI thread with the context current, so its
        // length is a freeze of the interface and goes to the log; the models
        // go up a slice per paint (see continueMapUpload()), the terrain and
        // the first slice with this one
        QElapsedTimer clock;
        clock.start();
        m_mapUploadClock.start();
        if (Status status = render::uploadMapScene(*m_map, m_scene); !status) {
            log::error("viewport", "{}", status.error().message);
        }
        const qint64 terrainMs = clock.restart();
        const Result<size_t> left = m_mapUploader.uploadSome(m_map->objects, m_scene, kUploadBudgetMs);
        if (!left) {
            log::error("viewport", "{}", left.error().message);
        }
        m_mapUploadLeft = left ? *left : 0;
        m_mapUploadSlices = 1;
        const qint64 objectsMs = clock.restart();
        if (Status status = render::uploadMapMarkers(m_map->markers, m_scene); !status) {
            log::error("viewport", "{}", status.error().message);
        }
        const qint64 markersMs = clock.restart();
        // the marker batches come up empty and the model batches hold
        // everything, so the filter has to run before the first frame
        applyMapFilter();
        log::info("viewport",
                  "map uploaded in {} ms: terrain {}, objects {} ({} of {} models), markers {}, filter {} ({} items)",
                  terrainMs + objectsMs + markersMs + clock.elapsed(), terrainMs, objectsMs, m_mapUploader.uploaded(),
                  m_map->objects.models.size(), markersMs, clock.elapsed(), m_scene.items.size());
        if (m_mapUploadLeft > 0) {
            update();
        }
        return;
    }
    if (!m_model) {
        return;
    }
    if (Status status = render::uploadModelScene(*m_model, m_scene); !status) {
        log::error("viewport", "{}", status.error().message);
    }
    copyPose(); // a model uploaded while a clip is running goes up in its pose
}

void ViewportWidget::continueMapUpload()
{
    const Result<size_t> left = m_mapUploader.uploadSome(m_map->objects, m_scene, kUploadBudgetMs);
    if (!left) {
        log::error("viewport", "{}", left.error().message);
    }
    m_mapUploadLeft = left ? *left : 0;
    ++m_mapUploadSlices;
    m_cullDirty = true; // the new batches have to be culled for this frame
    if (m_mapUploadLeft > 0) {
        update();
        return;
    }
    // the filter once more over the whole map: the counts of the status line
    // were taken while most batches were still missing
    applyMapFilter();
    log::info("viewport", "map objects uploaded: {} models in {} slices, {} ms after the first",
              m_mapUploader.uploaded(), m_mapUploadSlices, m_mapUploadClock.elapsed());
}

void ViewportWidget::applyPose()
{
    copyPose();
    if (m_skeletonOverlay == SkeletonOverlay::Current) {
        refreshSkeleton(); // the bones follow the palettes they were sampled with
    }
    update();
}

void ViewportWidget::copyPose()
{
    if (!m_model) {
        return;
    }
    const render::AnimationPlayer& player = m_context.player();
    for (size_t i = 0; i < m_model->parts.size(); ++i) {
        const render::ModelPart& part = m_model->parts[i];
        if (part.item < 0 || part.item >= static_cast<int>(m_scene.items.size())) {
            continue;
        }
        const std::vector<glm::mat4>& palette = player.palette(i);
        if (!palette.empty()) {
            m_scene.items[static_cast<size_t>(part.item)].skinMatrices = palette;
        }
    }
}

void ViewportWidget::setSkeletonOverlay(SkeletonOverlay mode)
{
    if (m_skeletonOverlay == mode) {
        return;
    }
    m_skeletonOverlay = mode;
    rebuildOverlays();
    update();
}

void ViewportWidget::setBoundsOverlay(bool on)
{
    if (m_boundsOverlay == on) {
        return;
    }
    m_boundsOverlay = on;
    rebuildOverlays();
    update();
}

void ViewportWidget::setBvhOverlay(bool on)
{
    if (m_bvhOverlay == on) {
        return;
    }
    m_bvhOverlay = on;
    rebuildOverlays();
    update();
}

void ViewportWidget::setBoxesOverlay(bool on)
{
    if (m_boxesOverlay == on) {
        return;
    }
    m_boxesOverlay = on;
    rebuildOverlays();
    update();
}

void ViewportWidget::setGridVisible(bool on)
{
    m_gridWanted = on;
    m_scene.showGrid = on && !m_map;
    update();
}

void ViewportWidget::setFlySpeed(float unitsPerSecond)
{
    // no notches: the wheel's step function is also the clamp of its range
    m_flySpeed = render::flySpeedStep(unitsPerSecond, 0);
}

void ViewportWidget::setBackground(const glm::vec4& color)
{
    m_backgroundWanted = color;
    m_scene.background = color;
    update();
}

void ViewportWidget::rebuildOverlays()
{
    m_scene.lines.clear();
    m_skeletonLine = -1;
    m_selectionLine = -1;
    m_linksLine = -1;
    m_callsLine = -1;
    m_zonesLine = -1;
    m_cutsceneLine = -1;
    m_gizmoLine = -1;
    // the landscape is the floor of a map, and a reference grid the size of a
    // model would sit inside it saying nothing
    m_scene.showGrid = !m_map && m_gridWanted;
    if (!m_model) {
        m_scene.gridSize = render::kGridCellsPerSide * render::gridStep(0.0f);
        refreshLinks();
        refreshCalls();
        refreshZones();
        refreshCutsceneCameras();
        refreshSelection();
        return;
    }
    // the grid keeps its line count, so the step it is drawn with also sets
    // how far it reaches
    m_scene.gridSize =
        render::kGridCellsPerSide * render::gridStep(longestSide(m_model->boundsMin, m_model->boundsMax));
    if (m_skeletonOverlay != SkeletonOverlay::Off && m_model->skeleton() != nullptr) {
        m_skeletonLine = static_cast<int>(m_scene.lines.size());
        m_scene.lines.emplace_back();
        refreshSkeleton();
    }
    if (m_boundsOverlay) {
        // the box of the record never moves with the pose, so it is built once
        m_scene.lines.push_back(render::makeObb(m_model->model.bounds, kBoundsColor));
    }
    if (m_bvhOverlay || m_boxesOverlay) {
        for (const render::ModelPart& part : m_model->parts) {
            if (!part.mesh || !part.drawable) {
                continue;
            }
            if (m_bvhOverlay && !part.mesh->bvh.empty()) {
                // the leaves sit in the space of the vertices, so they ride
                // what places the part: its one bone matrix on a part hung on
                // a bone, the change out of skin space on a skinned part (its
                // rest pose is exactly that change, and the one tree of the
                // file is the tree of the rest pose), the draw transform else
                render::LineBatch leaves;
                for (const geometry::BvhNode& node : part.mesh->bvh.nodes) {
                    if (!node.leaf()) {
                        continue;
                    }
                    const render::LineBatch box = render::makeObb(node.box, kBvhColor);
                    leaves.points.insert(leaves.points.end(), box.points.begin(), box.points.end());
                    leaves.colors.insert(leaves.colors.end(), box.colors.begin(), box.colors.end());
                }
                if (part.skinMatrices.size() == 1 && part.mesh->inverseBind.empty()) {
                    leaves.transform = part.skinMatrices.front();
                } else if (!part.mesh->inverseBind.empty()) {
                    leaves.transform = render::spaceToGame(part.mesh->space);
                } else {
                    leaves.transform = part.transform;
                }
                m_scene.lines.push_back(std::move(leaves));
            }
            if (m_boxesOverlay && !part.mesh->boxes.empty()) {
                // the volumes of field 50 are not bounds of the geometry, so
                // they are drawn as the record stores them, in the space of
                // the model
                render::LineBatch volumes;
                for (const geometry::Obb& box : part.mesh->boxes) {
                    const render::LineBatch lines = render::makeObb(box, kVolumeColor);
                    volumes.points.insert(volumes.points.end(), lines.points.begin(), lines.points.end());
                    volumes.colors.insert(volumes.colors.end(), lines.colors.begin(), lines.colors.end());
                }
                m_scene.lines.push_back(std::move(volumes));
            }
        }
    }
}

void ViewportWidget::refreshSkeleton()
{
    if (m_skeletonLine < 0 || !m_model) {
        return;
    }
    const geometry::Skeleton* skeleton = m_model->skeleton();
    if (skeleton == nullptr) {
        return;
    }
    const float arm = glm::length(m_model->boundsMax - m_model->boundsMin) * kJointSize;
    m_scene.lines[static_cast<size_t>(m_skeletonLine)] =
        render::makeSkeleton(*skeleton, overlayWorlds(), arm, kBoneColor, kJointColor);
}

void ViewportWidget::refreshSelection()
{
    if (!m_map) {
        return;
    }
    render::LineBatch batch;
    const render::MapPick* current = m_context.mapPick();
    // the other selected entities first, in the darker colour, so the frame
    // of the current one is drawn over them; the first copy of each entity on
    // screen by hash, as a group of the Outliner selects thousands at once
    const std::vector<u32>& selection = m_context.mapSelection();
    std::unordered_map<u32, size_t> firstPick;
    if (selection.size() > 1) {
        firstPick.reserve(m_map->picks.size());
        for (size_t i = 0; i < m_map->picks.size(); ++i) {
            firstPick.try_emplace(m_map->picks[i].entityId, i);
        }
    }
    for (const u32 id : selection) {
        if (current != nullptr && current->entityId == id) {
            continue;
        }
        if (const auto found = firstPick.find(id); found != firstPick.end()) {
            const render::LineBatch frame =
                render::makeObb(render::mapPickBounds(*m_map, m_map->picks[found->second]), kGroupColor);
            batch.points.insert(batch.points.end(), frame.points.begin(), frame.points.end());
            batch.colors.insert(batch.colors.end(), frame.colors.begin(), frame.colors.end());
        }
    }
    if (current != nullptr) {
        const render::LineBatch frame = render::makeObb(render::mapPickBounds(*m_map, *current), kSelectionColor);
        batch.points.insert(batch.points.end(), frame.points.begin(), frame.points.end());
        batch.colors.insert(batch.colors.end(), frame.colors.begin(), frame.colors.end());
        // and what the entity is linked with: its target or next waypoint,
        // whatever names it, and the other points of its spawn group
        if (const map::Entity* entity = m_context.mapEntity(); entity != nullptr) {
            if (const std::shared_ptr<const map::Map>& file = m_context.mapFile(); file) {
                const render::LineBatch linked = render::selectionLinks(*file, m_map->links, *entity, kSelectionColor);
                batch.points.insert(batch.points.end(), linked.points.begin(), linked.points.end());
                batch.colors.insert(batch.colors.end(), linked.colors.begin(), linked.colors.end());
                // and the arrows of the script calls that start or end on it
                const render::LineBatch called = render::selectionCalls(m_map->calls, *entity, kSelectionColor);
                batch.points.insert(batch.points.end(), called.points.begin(), called.points.end());
                batch.colors.insert(batch.colors.end(), called.colors.begin(), called.colors.end());
                // and the rings of its environment zone, when it is one
                const render::LineBatch zoned = render::selectionZone(m_map->zones, entity->id, kSelectionColor);
                batch.points.insert(batch.points.end(), zoned.points.begin(), zoned.points.end());
                batch.colors.insert(batch.colors.end(), zoned.colors.begin(), zoned.colors.end());
            }
        }
    }
    // a frame around a hut standing among other huts has to be readable
    // through them, the way the skeleton overlay is read through its mesh
    batch.depthTest = false;
    if (m_selectionLine < 0) {
        m_selectionLine = static_cast<int>(m_scene.lines.size());
        m_scene.lines.emplace_back();
    }
    // an empty batch draws nothing, which is what no selection looks like
    m_scene.lines[static_cast<size_t>(m_selectionLine)] = std::move(batch);
}

void ViewportWidget::standInCamera(u32 cameraId, const Vec3& position, const Vec3& forward)
{
    setCameraMode(render::Camera::Mode::Fly);
    m_camera.setPosition(glm::vec3(position.x, position.y, position.z));
    const glm::vec3 direction(forward.x, forward.y, forward.z);
    if (glm::length(direction) > 1e-4f) {
        m_camera.setLookDirection(direction);
    }
    hideCameraMarker(cameraId);
    m_cullDirty = true;
    update();
}

void ViewportWidget::setCutsceneOverlay(float cover, const QColor& color, const QString& line)
{
    m_cutsceneOverlay->setGeometry(rect());
    m_cutsceneOverlay->present(cover, color, line);
}

void ViewportWidget::showCutsceneCameras(const std::vector<u32>& cameraIds)
{
    m_cutsceneCameras = cameraIds;
    // a pick that is not a camera event puts the marker of the camera the
    // viewport stood in back; standInCamera() hides the new one right after
    hideCameraMarker(0);
    refreshCutsceneCameras();
    update();
}

void ViewportWidget::hideCameraMarker(u32 cameraId)
{
    if (m_standingCamera == cameraId) {
        return;
    }
    m_standingCamera = cameraId;
    // the filter knows a marker by its place in the cameras of the file, the
    // number MapMarker::layer carries
    m_mapFilter.hiddenCamera = -1;
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (file && cameraId != 0) {
        for (size_t i = 0; i < file->cameras.size(); ++i) {
            if (file->cameras[i].id == cameraId) {
                m_mapFilter.hiddenCamera = static_cast<int>(i);
                break;
            }
        }
    }
    refreshCutsceneCameras();
    if (!m_map || !m_renderer.ready()) {
        return;
    }
    makeCurrent();
    applyMapFilter();
    doneCurrent();
}

void ViewportWidget::refreshCutsceneCameras()
{
    if (!m_map) {
        return;
    }
    if (m_cutsceneLine < 0) {
        m_cutsceneLine = static_cast<int>(m_scene.lines.size());
        m_scene.lines.emplace_back();
    }
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    // the frame of the camera the viewport stands in would sit around the eye
    std::vector<u32> shown;
    shown.reserve(m_cutsceneCameras.size());
    for (const u32 id : m_cutsceneCameras) {
        if (id != m_standingCamera) {
            shown.push_back(id);
        }
    }
    m_scene.lines[static_cast<size_t>(m_cutsceneLine)] =
        file ? render::cutsceneCameraLines(*file, shown, kSelectionColor) : render::LineBatch{};
}

void ViewportWidget::refreshLinks()
{
    if (!m_map) {
        return;
    }
    if (m_linksLine < 0) {
        m_linksLine = static_cast<int>(m_scene.lines.size());
        m_scene.lines.emplace_back();
    }
    m_scene.lines[static_cast<size_t>(m_linksLine)] = render::linkLines(m_map->links, m_mapFilter);
}

void ViewportWidget::refreshCalls()
{
    if (!m_map) {
        return;
    }
    if (m_callsLine < 0) {
        m_callsLine = static_cast<int>(m_scene.lines.size());
        m_scene.lines.emplace_back();
    }
    m_scene.lines[static_cast<size_t>(m_callsLine)] = render::callLines(m_map->calls, m_mapFilter);
}

void ViewportWidget::refreshZones()
{
    if (!m_map) {
        return;
    }
    if (m_zonesLine < 0) {
        m_zonesLine = static_cast<int>(m_scene.lines.size());
        m_scene.lines.emplace_back();
    }
    m_scene.lines[static_cast<size_t>(m_zonesLine)] = render::zoneLines(m_map->zones, m_mapFilter);
}

void ViewportWidget::refreshMapScene()
{
    if (!m_map) {
        return;
    }
    if (m_renderer.ready()) {
        makeCurrent();
        applyMapFilter();
        doneCurrent();
    }
    m_cullDirty = true;
    // the places sent are the file's once no step is on its way
    if (!m_context.editBusy()) {
        m_sent.clear();
    }
    refreshSelection();
    // the step that just landed may be one behind what the pointer shows
    if (!m_preview.empty()) {
        std::vector<u32> ids;
        for (const auto& [id, place] : m_preview) {
            ids.push_back(id);
        }
        previewEntities(ids);
    }
    update();
}

std::optional<glm::vec3> ViewportWidget::shownEntityPosition() const
{
    const map::Entity* entity = m_context.mapEntity();
    if (entity == nullptr || !entity->hasTransform) {
        return std::nullopt;
    }
    return shownPositionOf(*entity);
}

glm::vec3 ViewportWidget::shownPositionOf(const map::Entity& entity) const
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

Quat ViewportWidget::shownRotationOf(const map::Entity& entity) const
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

unsigned ViewportWidget::pickAt(const QPointF& local)
{
    if (!m_renderer.ready()) {
        return 0;
    }
    makeCurrent();
    const qreal dpr = devicePixelRatioF();
    const unsigned id =
        m_renderer.pick(m_scene, m_camera, static_cast<u32>(width() * dpr), static_cast<u32>(height() * dpr),
                        static_cast<u32>(local.x() * dpr), static_cast<u32>(local.y() * dpr));
    doneCurrent();
    return id;
}

glm::vec2 ViewportWidget::viewSize() const
{
    return glm::vec2(static_cast<float>(std::max(width(), 1)), static_cast<float>(std::max(height(), 1)));
}

glm::mat4 ViewportWidget::viewProjection() const
{
    const glm::vec2 size = viewSize();
    return m_camera.projection(size.x / size.y) * m_camera.view();
}

std::vector<ViewportWidget::GroupMember> ViewportWidget::selectionGroup(u32 lead) const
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

std::vector<u32> ViewportWidget::groupIds() const
{
    std::vector<u32> ids;
    ids.reserve(m_group.size());
    for (const GroupMember& member : m_group) {
        ids.push_back(member.entity);
    }
    return ids;
}

bool ViewportWidget::beginEntityDrag(const QPointF& local, bool vertical, u32 lead)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const map::Entity* current = m_context.mapEntity();
    const map::Entity* entity = lead != 0 ? m_context.mapEntityById(lead) : current;
    if (!m_map || !file || entity == nullptr || !entity->hasTransform) {
        return false;
    }
    const glm::vec3 position = shownPositionOf(*entity);
    const render::Ray ray = render::pixelRay(
        viewProjection(), glm::vec2(static_cast<float>(local.x()), static_cast<float>(local.y())), viewSize());
    const std::optional<render::EntityDrag> drag =
        render::beginEntityDrag(file->terrain, position, ray, m_camera.forward(), vertical);
    if (!drag) {
        return false;
    }
    m_entityDrag = EntityDragState{entity->id, *drag, position, position, vertical};
    m_group = selectionGroup(entity->id);
    return true;
}

void ViewportWidget::moveEntityDrag(const QPointF& local, Qt::KeyboardModifiers modifiers)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!m_entityDrag || !file) {
        return;
    }
    const bool vertical = modifiers.testFlag(Qt::ShiftModifier);
    const bool snap = modifiers.testFlag(Qt::ControlModifier);
    const render::Ray ray = render::pixelRay(
        viewProjection(), glm::vec2(static_cast<float>(local.x()), static_cast<float>(local.y())), viewSize());
    if (vertical != m_entityDrag->vertical) {
        // Shift pressed or let go: a new drag from where the entity is shown,
        // and the group goes on from where it is shown
        if (const std::optional<render::EntityDrag> again =
                render::beginEntityDrag(file->terrain, m_entityDrag->shown, ray, m_camera.forward(), vertical)) {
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

void ViewportWidget::endEntityDrag(bool commit)
{
    if (!m_entityDrag) {
        return;
    }
    m_entityDrag.reset();
    endGroupMove(commit);
}

void ViewportWidget::showGroupMoved(const glm::vec3& delta, bool sideways, const glm::vec3& leadShown)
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

bool ViewportWidget::endGroupMove(bool commit)
{
    const std::vector<GroupMember> group = std::exchange(m_group, {});
    std::vector<u32> ids;
    std::vector<std::pair<u32, Vec3>> moves;
    for (const GroupMember& member : group) {
        ids.push_back(member.entity);
        const auto shown = m_preview.find(member.entity);
        if (shown == m_preview.end()) {
            continue;
        }
        const glm::vec3 position = shown->second.position;
        if (commit && position != member.start) {
            moves.emplace_back(member.entity, Vec3{position.x, position.y, position.z});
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

void ViewportWidget::previewEntities(const std::vector<u32>& entityIds)
{
    if (!m_map) {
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
        marker = render::placeMapEntity(*m_map, shown).marker || marker;
    }
    // the instances go up with the next cull; a marker needs its batch
    // filled again, which brings the lines along
    m_cullDirty = true;
    if (marker && m_renderer.ready()) {
        makeCurrent();
        applyMapFilter();
        doneCurrent();
    } else {
        refreshLinks();
        refreshCalls();
        refreshZones();
    }
    refreshSelection();
    update();
}

void ViewportWidget::commitGroupTurn(bool inPlace)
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
        const map::Entity* entity = m_context.mapEntityById(turns.front().entity);
        const std::string name = entity == nullptr              ? std::string()
                                 : !entity->scriptName.empty()  ? entity->scriptName
                                 : !entity->displayName.empty() ? entity->displayName
                                                                : str::format("entity {}", entity->id);
        label = str::format("turn of {} in place", name);
    }
    m_context.turnMapEntities(turns, label);
}

bool ViewportWidget::selectByBox(const QPointF& a, const QPointF& b, bool add)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!m_map || !file) {
        return false;
    }
    // every placed entity the filter shows, where it is shown
    std::vector<render::BoxCandidate> candidates;
    for (size_t g = 0; g < file->groups.size(); ++g) {
        for (const map::Entity& entity : file->groups[g].entities) {
            if (entity.hasTransform && m_mapFilter.shows(entity.family(), static_cast<u32>(g)) &&
                m_mapFilter.showsEntity(entity.id)) {
                candidates.push_back({entity.id, shownPositionOf(entity)});
            }
        }
    }
    const std::vector<u32> ids = render::entitiesInBox(candidates, viewProjection(), viewSize(),
                                                       glm::vec2(static_cast<float>(a.x()), static_cast<float>(a.y())),
                                                       glm::vec2(static_cast<float>(b.x()), static_cast<float>(b.y())));
    m_context.selectMapEntities(ids, add);
    return true;
}

void ViewportWidget::setGizmoVisible(bool on)
{
    m_gizmoWanted = on;
    if (!on) {
        m_gizmoHover = render::GizmoHandle::None;
    }
    update();
}

std::optional<render::Gizmo> ViewportWidget::currentGizmo() const
{
    // a flight hides it: the handles would sweep across the picture
    if (!m_map || !m_gizmoWanted || flying() || m_context.mapPick() == nullptr) {
        return std::nullopt;
    }
    const map::Entity* entity = m_context.mapEntity();
    const std::optional<glm::vec3> position = shownEntityPosition();
    if (entity == nullptr || !position) {
        return std::nullopt;
    }
    // the world axes: the request is a turn about a world axis, and a move
    // along one
    std::optional<render::Gizmo> gizmo =
        render::makeGizmo(*position, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), viewProjection(), viewSize());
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

std::optional<glm::vec3> ViewportWidget::groundPointAt(const QPointF& local)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!m_map || !file) {
        return std::nullopt;
    }
    // the surface a drag of the selected entity runs over; with nothing
    // selected the terrain under the camera's target stands in for it
    glm::vec3 reference;
    if (const std::optional<glm::vec3> shown = shownEntityPosition()) {
        reference = *shown;
    } else {
        reference = m_camera.target();
        reference.y = map::groundHeight(file->terrain, reference.x, reference.z);
    }
    const render::Ray ray = render::pixelRay(
        viewProjection(), glm::vec2(static_cast<float>(local.x()), static_cast<float>(local.y())), viewSize());
    const std::optional<render::EntityDrag> place =
        render::beginEntityDrag(file->terrain, reference, ray, m_camera.forward(), false);
    if (!place) {
        return std::nullopt;
    }
    return place->grab;
}

glm::vec3 ViewportWidget::viewCentreOnGround()
{
    if (const std::optional<glm::vec3> ground = groundPointAt(QPointF(width() / 2.0, height() / 2.0))) {
        return *ground;
    }
    glm::vec3 at = m_camera.target();
    if (const std::shared_ptr<const map::Map>& file = m_context.mapFile()) {
        at.y = map::groundHeight(file->terrain, at.x, at.z);
    }
    return at;
}

void ViewportWidget::refreshGizmo()
{
    if (!m_map) {
        return;
    }
    if (m_gizmoLine < 0) {
        m_gizmoLine = static_cast<int>(m_scene.lines.size());
        m_scene.lines.emplace_back();
    }
    // the handle being dragged stays bright, whatever the pointer passes over
    render::GizmoHandle bright = m_gizmoHover;
    if (m_gizmoDrag) {
        bright = m_gizmoDrag->handle;
    } else if (m_entityDrag) {
        bright = render::GizmoHandle::Centre;
    }
    const std::optional<render::Gizmo> gizmo = currentGizmo();
    m_scene.lines[static_cast<size_t>(m_gizmoLine)] = gizmo ? render::gizmoLines(*gizmo, bright) : render::LineBatch{};
}

void ViewportWidget::hoverGizmo(const QPointF& local)
{
    render::GizmoHandle handle = render::GizmoHandle::None;
    if (const std::optional<render::Gizmo> gizmo = currentGizmo()) {
        handle = render::pickGizmo(*gizmo, viewProjection(),
                                   glm::vec2(static_cast<float>(local.x()), static_cast<float>(local.y())), viewSize());
    }
    if (handle == m_gizmoHover) {
        return;
    }
    m_gizmoHover = handle;
    const map::Entity* entity = m_context.mapEntity();
    m_gizmoHoverEntity = entity != nullptr ? entity->id : 0;
    if (handle == render::GizmoHandle::None) {
        unsetCursor();
    } else {
        setCursor(Qt::PointingHandCursor);
    }
    update();
}

std::optional<QPointF> ViewportWidget::gizmoHandlePoint(render::GizmoHandle handle) const
{
    const std::optional<render::Gizmo> gizmo = currentGizmo();
    if (!gizmo) {
        return std::nullopt;
    }
    const std::optional<glm::vec2> pixel = render::gizmoHandlePixel(*gizmo, handle, viewProjection(), viewSize());
    if (!pixel) {
        return std::nullopt;
    }
    return QPointF(pixel->x, pixel->y);
}

bool ViewportWidget::beginGizmoDrag(const QPointF& local, Qt::KeyboardModifiers modifiers)
{
    const std::optional<render::Gizmo> gizmo = currentGizmo();
    const map::Entity* entity = m_context.mapEntity();
    if (!gizmo || entity == nullptr) {
        return false;
    }
    const glm::vec2 pixel(static_cast<float>(local.x()), static_cast<float>(local.y()));
    const render::GizmoHandle handle = render::pickGizmo(*gizmo, viewProjection(), pixel, viewSize());
    if (handle == render::GizmoHandle::None) {
        return false;
    }
    if (handle == render::GizmoHandle::Centre) {
        // the drag of the entity itself, over the ground or upright with Shift
        return beginEntityDrag(local, modifiers.testFlag(Qt::ShiftModifier));
    }
    const render::Ray ray = render::pixelRay(viewProjection(), pixel, viewSize());
    const glm::vec3 axis = gizmo->axis(render::gizmoAxisIndex(handle));
    GizmoDragState state;
    state.entity = entity->id;
    state.handle = handle;
    state.position = gizmo->position;
    state.shown = gizmo->position;
    state.rotation = shownRotationOf(*entity);
    state.shownRotation = state.rotation;
    state.pivot = gizmo->position;
    std::vector<GroupMember> group = selectionGroup(entity->id);
    for (const GroupMember& member : group) {
        state.structure = state.structure || member.structure;
    }
    if (render::isMoveHandle(handle)) {
        const std::optional<render::AxisMove> move = render::beginAxisMove(gizmo->position, axis, ray);
        if (!move) {
            return false;
        }
        state.move = *move;
    } else {
        const std::optional<render::RingTurn> turn = render::beginRingTurn(gizmo->position, axis, ray);
        if (!turn) {
            return false;
        }
        state.turn = *turn;
        // with Alt the group turns about the centre of the model of the
        // current entity, which then stays where it is: a turn in place
        if (modifiers.testFlag(Qt::AltModifier)) {
            if (const render::MapPick* pick = m_context.mapPick(); pick != nullptr && m_map) {
                const geometry::Obb box = render::mapPickBounds(*m_map, *pick);
                state.pivot = glm::vec3(box.center.x, box.center.y, box.center.z);
                state.inPlace = true;
            }
        }
    }
    m_gizmoDrag = state;
    m_group = std::move(group);
    update();
    return true;
}

void ViewportWidget::moveGizmoDrag(const QPointF& local, Qt::KeyboardModifiers modifiers)
{
    if (!m_gizmoDrag) {
        return;
    }
    GizmoDragState& state = *m_gizmoDrag;
    const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
    const bool shift = modifiers.testFlag(Qt::ShiftModifier);
    const render::Ray ray = render::pixelRay(
        viewProjection(), glm::vec2(static_cast<float>(local.x()), static_cast<float>(local.y())), viewSize());
    static const char* const kAxisNames[3] = {"x", "y", "z"};
    const int axisIndex = std::clamp(render::gizmoAxisIndex(state.handle), 0, 2);
    const QLatin1String axis(kAxisNames[axisIndex]);
    const QString group = m_group.size() > 1 ? QStringLiteral(", %1 entities").arg(m_group.size()) : QString();
    if (render::isMoveHandle(state.handle)) {
        const std::optional<glm::vec3> position = render::axisMovePosition(state.move, ray, ctrl);
        if (!position) {
            return; // the pointer left the plane: the entity stays where it was shown last
        }
        state.shown = *position;
        // an arrow along x or z carries the others over their own ground
        showGroupMoved(*position - state.position, axisIndex != 1, *position);
        emit gizmoDragged(QStringLiteral("Move %1 along %2%3%4")
                              .arg(glm::dot(*position - state.position, state.move.axis), 0, 'f', 3)
                              .arg(axis)
                              .arg(ctrl ? QStringLiteral(", whole units") : QString())
                              .arg(group));
        return;
    }
    const std::optional<float> raw = render::ringTurnAngle(state.turn, ray);
    if (!raw) {
        return;
    }
    state.angle = render::unwrapAngle(state.angle, *raw);
    const float step = render::rotationSnapDegrees(ctrl, shift, state.structure);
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
    emit gizmoDragged(QStringLiteral("Turn %1 deg about %2%3%4%5")
                          .arg(glm::degrees(angle), 0, 'f', 1)
                          .arg(axis)
                          .arg(step > 0.0f ? QStringLiteral(", snap %1").arg(step) : QString())
                          .arg(state.inPlace ? QStringLiteral(", in place") : QString())
                          .arg(group));
}

bool ViewportWidget::endGizmoDrag(bool commit)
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

bool ViewportWidget::turnSelectedEntityBy(int axis, float degrees)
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
    const glm::mat4 viewProj = viewProjection();
    const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(degrees) / 30.0f)));
    for (int k = 1; k <= steps; ++k) {
        const glm::quat round =
            glm::angleAxis(glm::radians(degrees * static_cast<float>(k) / static_cast<float>(steps)), turn.axis);
        const glm::vec3 pointer = turn.centre + round * (turn.grabPoint - turn.centre);
        const std::optional<glm::vec2> at = render::projectToPixel(viewProj, pointer, viewSize());
        if (!at) {
            endGizmoDrag(false);
            return false;
        }
        moveGizmoDrag(QPointF(at->x, at->y), modifiers);
    }
    return endGizmoDrag(true);
}

bool ViewportWidget::moveSelectedEntityAlong(int axis, float units)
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
        render::projectToPixel(viewProjection(), move.grab + move.axis * units, viewSize());
    if (!to) {
        endGizmoDrag(false);
        return false;
    }
    moveGizmoDrag(QPointF(to->x, to->y), modifiers);
    return endGizmoDrag(true);
}

bool ViewportWidget::dragSelectedEntityBy(float dx, float dz, bool vertical)
{
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const std::optional<glm::vec3> position = shownEntityPosition();
    if (!file || !position || m_entityDrag) {
        return false;
    }
    const glm::mat4 viewProj = viewProjection();
    const glm::vec2 size = viewSize();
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

bool ViewportWidget::nudgeSelectedEntity(const glm::vec3& delta)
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

bool ViewportWidget::nudgeKey(const QKeyEvent& event, bool down)
{
    const int key = event.key();
    if (key != Qt::Key_Left && key != Qt::Key_Right && key != Qt::Key_Up && key != Qt::Key_Down &&
        key != Qt::Key_PageUp && key != Qt::Key_PageDown) {
        return false;
    }
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (!down) {
        if (!m_nudge || m_nudge->held.erase(key) == 0) {
            return false;
        }
        if (!m_nudge->held.empty()) {
            return true;
        }
        // the last key of the chord let go: the presses are one request
        const NudgeState state = *m_nudge;
        m_nudge.reset();
        endGroupMove(state.delta != glm::vec3(0.0f));
        return true;
    }
    const map::Entity* entity = m_context.mapEntity();
    if (!file || entity == nullptr || m_entityDrag || m_gizmoDrag) {
        return false;
    }
    if (!m_nudge) {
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
    glm::vec3 axis(0.0f);
    switch (key) {
    case Qt::Key_Up: axis = render::nudgeAxis(render::NudgeKey::Up, m_camera.forward()); break;
    case Qt::Key_Down: axis = render::nudgeAxis(render::NudgeKey::Down, m_camera.forward()); break;
    case Qt::Key_Left: axis = render::nudgeAxis(render::NudgeKey::Left, m_camera.forward()); break;
    case Qt::Key_Right: axis = render::nudgeAxis(render::NudgeKey::Right, m_camera.forward()); break;
    case Qt::Key_PageUp: axis = glm::vec3(0.0f, 1.0f, 0.0f); break;
    case Qt::Key_PageDown: axis = glm::vec3(0.0f, -1.0f, 0.0f); break;
    default: break;
    }
    m_nudge->held.insert(key);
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

const std::vector<Mat4>& ViewportWidget::overlayWorlds() const
{
    // the player holds the rest pose too, but only once it has been given the
    // model; the record's own rest pose is always there
    const std::vector<Mat4>& posed = m_context.player().worlds();
    if (m_skeletonOverlay == SkeletonOverlay::Current && !posed.empty()) {
        return posed;
    }
    return m_model->worlds;
}

void ViewportWidget::showBoneName(const QPointF& local, const QPoint& global)
{
    const auto forget = [this]() {
        if (m_hoverBone >= 0) {
            QToolTip::hideText();
            m_hoverBone = -1;
        }
    };
    const geometry::Skeleton* skeleton = m_model ? m_model->skeleton() : nullptr;
    // the names follow the drawn overlay: a tip over bones nobody can see
    // would name joints the viewport is not showing
    if (skeleton == nullptr || m_skeletonOverlay == SkeletonOverlay::Off || width() <= 0 || height() <= 0) {
        forget();
        return;
    }
    // the joints are projected here rather than picked on the GPU: a line has
    // no silhouette to read an id out of, and a pose is a few hundred points
    const auto size = glm::vec2(static_cast<float>(width()), static_cast<float>(height()));
    const glm::mat4 viewProj = m_camera.projection(size.x / size.y) * m_camera.view();
    const int bone = render::nearestJoint(overlayWorlds(), viewProj,
                                          glm::vec2(static_cast<float>(local.x()), static_cast<float>(local.y())), size,
                                          kBoneHoverRadius);
    if (bone < 0 || static_cast<size_t>(bone) >= skeleton->bones.size()) {
        forget();
        return;
    }
    m_hoverBone = bone;
    QToolTip::showText(global, QString::fromStdString(skeleton->bones[static_cast<size_t>(bone)].name), this);
}

void ViewportWidget::syncFrameTimer()
{
    // the timer serves two clocks now: a playing clip and a held fly key,
    // either one enough to keep it running the way playback alone used to
    if (m_context.player().playing() || flying()) {
        if (!m_frameTimer->isActive()) {
            m_frameClock.start();
            m_frameTimer->start();
        }
        return;
    }
    m_frameTimer->stop();
    m_paintedFrames = 0;
    emit frameRateChanged(0.0);
}

void ViewportWidget::onFrameTick()
{
    const qint64 elapsedNs = m_frameClock.isValid() ? m_frameClock.nsecsElapsed() : 0;
    m_frameClock.restart();
    const u64 dtUs = std::min(static_cast<u64>(std::max<qint64>(elapsedNs, 0) / 1000), kMaxFrameStepUs);
    if (m_context.player().playing()) {
        m_context.advancePlayback(dtUs);
    }
    if (flying() && m_camera.mode() == render::Camera::Mode::Fly) {
        stepFly(dtUs);
    }
}

bool ViewportWidget::flying() const
{
    return m_flyInput.forward || m_flyInput.backward || m_flyInput.left || m_flyInput.right || m_flyInput.up ||
           m_flyInput.down;
}

bool ViewportWidget::setFlyKey(const QKeyEvent& event, bool down)
{
    const auto flagOf = [this](int key) -> bool* {
        switch (key) {
        case Qt::Key_W: return &m_flyInput.forward;
        case Qt::Key_S: return &m_flyInput.backward;
        case Qt::Key_A: return &m_flyInput.left;
        case Qt::Key_D: return &m_flyInput.right;
        // Q/E rather than Space/Ctrl: the down/up pair most editor fly cameras
        // settle on, which leaves Space and Ctrl free of a second meaning here
        case Qt::Key_E: return &m_flyInput.up;
        case Qt::Key_Q: return &m_flyInput.down;
        case Qt::Key_Shift: return &m_flyInput.boost;
        default: return nullptr;
        }
    };
    bool* flag = flagOf(event.key());
    if (flag == nullptr) {
        // a non-Latin layout hands Qt the letter the key types, not the one
        // printed on the cap, so W reads as some other codepoint; the cap of
        // the native virtual key is what a movement key means
        flag = flagOf(latinKeyForVirtualKey(event.nativeVirtualKey()));
    }
    if (flag == nullptr) {
        return false;
    }
    *flag = down;
    return true;
}

void ViewportWidget::stepFly(u64 dtUs)
{
    const float dtSeconds = static_cast<float>(dtUs) / 1'000'000.0f;
    const glm::vec3 delta = render::flyStep(m_flyInput, m_flySpeed, dtSeconds);
    if (delta == glm::vec3(0.0f)) {
        return;
    }
    m_camera.move(delta);
    glm::vec3 lo, hi;
    framingBounds(lo, hi);
    m_camera.setPosition(render::clampFlyPosition(m_camera.position(), lo, hi));
    update();
}

void ViewportWidget::syncParts(int selectedPart)
{
    if (!m_model) {
        return;
    }
    for (size_t i = 0; i < m_model->parts.size(); ++i) {
        const render::ModelPart& part = m_model->parts[i];
        if (part.item < 0 || part.item >= static_cast<int>(m_scene.items.size())) {
            continue;
        }
        render::DrawItem& item = m_scene.items[static_cast<size_t>(part.item)];
        item.visible = part.visible;
        item.selected = static_cast<int>(i) == selectedPart;
    }
    update();
}

void ViewportWidget::resizeGL(int, int)
{
    m_cutsceneOverlay->setGeometry(rect());
    m_boxOverlay->setGeometry(rect());
    update();
}

void ViewportWidget::paintGL()
{
    if (!m_renderer.ready()) {
        return;
    }
    const qreal dpr = devicePixelRatioF();
    const auto w = static_cast<u32>(width() * dpr);
    const auto h = static_cast<u32>(height() * dpr);
    if (m_uploadPending) {
        uploadContent();
        if (!std::exchange(m_keepView, false)) {
            applyDocumentCamera();
        }
    } else if (m_map && m_mapUploadLeft > 0) {
        continueMapUpload();
    }
    if (m_map && w > 0 && h > 0) {
        // the copies one frame can see, refilled only when the camera or the
        // filter moved since the buffers were last filled
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        const glm::mat4 viewProj = m_camera.projection(aspect) * m_camera.view();
        if (m_cullDirty || viewProj != m_culledViewProj) {
            const Result<render::MapCullCounts> culled = render::cullMapInstances(
                *m_map, m_scene, m_mapFilter, render::frustumOf(viewProj), m_camera.position());
            if (!culled) {
                log::error("viewport", "{}", culled.error().message);
            }
            m_culledViewProj = viewProj;
            m_cullDirty = false;
        }
    }
    // the handles keep their size on screen, so they follow every frame
    refreshGizmo();
    render::RenderTarget::bindDefault(defaultFramebufferObject());
    m_renderer.reloadChangedShaders(); // debug builds only; throttled internally
    const int msaa = m_renderer.settings().msaaSamples;
    if (msaa > 0) {
        // QOpenGLWidget's own framebuffer is not multisampled, so this goes
        // through an internal MSAA target and resolves into it instead
        m_renderer.renderResolved(m_scene, m_camera, w, h, msaa);
    } else {
        m_renderer.render(m_scene, m_camera, w, h);
    }
    const render::RenderStats& stats = m_renderer.stats();
    emit statsChanged(stats.drawCalls, stats.triangles, stats.culled);

    // wall time from paint to paint, whatever drives them: the fly timer, a
    // clip, or a mouse drag. A long gap means the viewport stood still.
    if (m_paintClock.isValid()) {
        const double ms = static_cast<double>(m_paintClock.nsecsElapsed()) / 1e6;
        if (ms < kFrameGapMs) {
            m_timingSumMs += ms;
            m_timingMaxMs = std::max(m_timingMaxMs, ms);
            ++m_timingFrames;
            if (m_timingSumMs >= kTimingWindowMs) {
                QString passes;
#ifndef NDEBUG
                const render::Renderer::PassTimes& gpu = m_renderer.passTimes();
                passes = QStringLiteral("GPU main %1, outline %2, lines %3 ms")
                             .arg(gpu.mainMs, 0, 'f', 2)
                             .arg(gpu.outlineMs, 0, 'f', 2)
                             .arg(gpu.linesMs, 0, 'f', 2);
#endif
                emit frameTimingChanged(m_timingSumMs / m_timingFrames, m_timingMaxMs, passes);
                m_timingSumMs = 0.0;
                m_timingMaxMs = 0.0;
                m_timingFrames = 0;
            }
        } else {
            m_timingSumMs = 0.0;
            m_timingMaxMs = 0.0;
            m_timingFrames = 0;
        }
    }
    m_paintClock.restart();

    if (!m_frameTimer->isActive()) {
        // a viewport that only repaints on a mouse move has no frame rate to
        // report; the panel shows a dash until a clip runs
        m_paintedFrames = 0;
        m_rateClock.invalidate();
        return;
    }
    ++m_paintedFrames;
    if (!m_rateClock.isValid()) {
        m_rateClock.start();
    } else if (const qint64 window = m_rateClock.elapsed(); window >= kRateWindowMs) {
        emit frameRateChanged(static_cast<double>(m_paintedFrames) * 1000.0 / static_cast<double>(window));
        m_paintedFrames = 0;
        m_rateClock.restart();
    }
}

void ViewportWidget::frameScene()
{
    frameCamera();
    update();
}

bool ViewportWidget::frameSelectedEntity()
{
    const render::MapPick* pick = m_context.mapPick();
    if (!m_map || pick == nullptr) {
        return false;
    }
    const geometry::Obb box = render::mapPickBounds(*m_map, *pick);
    const glm::vec3 centre(box.center.x, box.center.y, box.center.z);
    // a pebble framed alone would fill the picture: the frame takes in the
    // ground a few units around it as well
    constexpr float kMinimumReach = 6.0f;
    const float reach = std::max(glm::length(glm::vec3(box.halfSize.x, box.halfSize.y, box.halfSize.z)), kMinimumReach);
    m_camera.frame(centre - glm::vec3(reach), centre + glm::vec3(reach));
    m_cullDirty = true;
    update();
    return true;
}

void ViewportWidget::applyCameraPreset(render::Camera::Preset preset)
{
    glm::vec3 lo, hi;
    framingBounds(lo, hi);
    m_camera.framePreset(preset, lo, hi);
    update();
}

void ViewportWidget::framingBounds(glm::vec3& lo, glm::vec3& hi) const
{
    if (m_map) {
        lo = m_map->boundsMin;
        hi = m_map->boundsMax;
    } else if (m_model) {
        // the box of the drawn positions; Scene::bounds() only sees the line
        // batches, mesh vertices live on the GPU by then
        lo = m_model->boundsMin;
        hi = m_model->boundsMax;
    } else if (!m_scene.bounds(lo, hi)) {
        lo = glm::vec3(-1.0f, 0.0f, -1.0f);
        hi = glm::vec3(1.0f, 2.0f, 1.0f);
    }
}

void ViewportWidget::frameCamera()
{
    glm::vec3 lo, hi;
    framingBounds(lo, hi);
    m_camera.frame(lo, hi);
}

void ViewportWidget::setCameraMode(render::Camera::Mode mode)
{
    if (m_camera.mode() == mode) {
        return;
    }
    m_camera.setMode(mode);
    emit cameraModeChanged(mode);
}

void ViewportWidget::applyDocumentCamera()
{
    if (!m_map) {
        // a model resets to Orbit even if a map left the camera flying, and
        // frames on its box the way it always has
        setCameraMode(render::Camera::Mode::Orbit);
        frameCamera();
        return;
    }
    setCameraMode(render::Camera::Mode::Fly);
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    const glm::vec3 forward =
        file ? glm::vec3(file->cameraForward.x, file->cameraForward.y, file->cameraForward.z) : glm::vec3(0.0f);
    if (file && glm::length(forward) > 1e-4f) {
        // the shot the map maker chose, not a box-centred guess: this is the
        // whole point of 7.6, so it wins whenever the file carries one
        m_camera.setPosition(glm::vec3(file->cameraPosition.x, file->cameraPosition.y, file->cameraPosition.z));
        m_camera.setLookDirection(forward);
        return;
    }
    // no usable camera in the file (should not happen on a real map): fall
    // back to framing the box, still in Fly, from whatever direction the
    // camera already faces
    frameCamera();
}

void ViewportWidget::mousePressEvent(QMouseEvent* event)
{
    m_lastMouse = event->pos();
    m_pressMouse = event->pos();
    m_buttons = event->buttons();
    m_dragged = false;
    m_dragCancelled = false;
    setFocus();
    // the left button on a handle of the gizmo, or on the selected entity of
    // a map, takes it for a move, a turn or a drag instead of turning the camera
    if (event->button() == Qt::LeftButton && m_map && !m_nudge && !m_entityDrag && !m_gizmoDrag) {
        if (beginGizmoDrag(event->position(), event->modifiers())) {
            return;
        }
        const render::MapPick* pick = render::mapPickOf(*m_map, pickAt(event->position()));
        const std::vector<u32>& selection = m_context.mapSelection();
        if (pick != nullptr && std::find(selection.begin(), selection.end(), pick->entityId) != selection.end()) {
            // any selected entity takes the selection along
            beginEntityDrag(event->position(), event->modifiers().testFlag(Qt::ShiftModifier), pick->entityId);
        } else if (pick == nullptr && m_camera.mode() == render::Camera::Mode::Fly) {
            // over empty ground a drag draws a box; Fly turns the camera with
            // the right button, so the left one is free for it
            m_box = BoxState{event->position(), event->position(), event->modifiers().testFlag(Qt::ControlModifier)};
        }
    }
}

void ViewportWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (m_buttons == Qt::NoButton) {
        showBoneName(event->position(), event->globalPosition().toPoint());
        hoverGizmo(event->position());
        return;
    }
    const QPoint delta = event->pos() - m_lastMouse;
    m_lastMouse = event->pos();
    if (delta.manhattanLength() > 2) {
        m_dragged = true;
    }
    if (m_box) {
        m_box->end = event->position();
        if ((event->pos() - m_pressMouse).manhattanLength() > 2) {
            m_dragged = true;
            static_cast<SelectionBoxOverlay*>(m_boxOverlay)->present(QRectF(m_box->start, m_box->end));
        }
        return;
    }
    if (m_entityDrag || m_gizmoDrag || m_dragCancelled) {
        if ((event->pos() - m_pressMouse).manhattanLength() > 2) {
            m_dragged = true;
        }
        if (m_entityDrag && m_dragged) {
            moveEntityDrag(event->position(), event->modifiers());
        } else if (m_gizmoDrag && m_dragged) {
            moveGizmoDrag(event->position(), event->modifiers());
        }
        return;
    }
    const float sensitivity = 0.008f;
    if (m_camera.mode() == render::Camera::Mode::Fly) {
        // fly only rotates on the right button, and only while it stays down:
        // no cursor grab or recentring, so a look this frame is just the
        // delta since the last one, the same as orbit's drag below
        if (m_buttons & Qt::RightButton) {
            // the opposite sign of orbit's drag below: orbit's yaw/pitch are
            // the direction from the target to the camera, so dragging right
            // turns the box away from the cursor, while fly's are the look
            // direction itself, so dragging right has to turn toward it
            m_camera.look(static_cast<float>(delta.x()) * sensitivity, -static_cast<float>(delta.y()) * sensitivity);
        }
    } else if (m_buttons & Qt::LeftButton) {
        m_camera.orbit(-static_cast<float>(delta.x()) * sensitivity, static_cast<float>(delta.y()) * sensitivity);
    } else if (m_buttons & (Qt::MiddleButton | Qt::RightButton)) {
        const float panScale = 0.0015f;
        m_camera.pan(static_cast<float>(delta.x()) * panScale, static_cast<float>(delta.y()) * panScale);
    }
    update();
}

void ViewportWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_box) {
        const BoxState box = *m_box;
        m_box.reset();
        m_boxOverlay->hide();
        if (m_dragged) {
            // the entities whose position the box holds, added with Ctrl
            selectByBox(box.start, event->position(), box.add);
            m_buttons = Qt::NoButton;
            return;
        }
        // no drag: a click on the ground, which the pick below takes
    }
    if (event->button() == Qt::LeftButton && m_gizmoDrag) {
        // one request for the place or the turn the button let go at; a click
        // on a handle without a move asks nothing and picks nothing
        m_dragCancelled = false;
        endGizmoDrag(m_dragged);
        m_buttons = Qt::NoButton;
        return;
    }
    if (event->button() == Qt::LeftButton && (m_entityDrag || m_dragCancelled)) {
        const bool cancelled = std::exchange(m_dragCancelled, false);
        if (m_entityDrag && m_dragged) {
            endEntityDrag(true); // one request: the place the button let go at
            m_buttons = Qt::NoButton;
            return;
        }
        endEntityDrag(false); // a click on the selected entity, which picks it again below
        if (cancelled) {
            m_buttons = Qt::NoButton;
            return;
        }
    }
    if (!m_dragged && (event->pos() - m_pressMouse).manhattanLength() <= 2 && event->button() == Qt::RightButton &&
        m_map) {
        // a right click on an entity selects it and asks for its menu
        const unsigned id = pickAt(event->position());
        if (render::mapPickOf(*m_map, id) != nullptr) {
            // a right click on an entity of the selection keeps the selection
            const render::MapPick* pick = render::mapPickOf(*m_map, id);
            const std::vector<u32>& selection = m_context.mapSelection();
            if (std::find(selection.begin(), selection.end(), pick->entityId) != selection.end()) {
                m_context.selectMapEntities(selection, false, pick->entityId);
            } else {
                emit picked(id, Qt::NoModifier);
            }
            m_menuPlace.reset();
            const std::shared_ptr<const map::Map>& file = m_context.mapFile();
            if (const std::optional<glm::vec3> position = shownEntityPosition(); position && file) {
                const render::Ray ray = render::pixelRay(
                    viewProjection(),
                    glm::vec2(static_cast<float>(event->position().x()), static_cast<float>(event->position().y())),
                    viewSize());
                if (const std::optional<render::EntityDrag> place =
                        render::beginEntityDrag(file->terrain, *position, ray, m_camera.forward(), false)) {
                    m_menuPlace = place->grab;
                }
            }
            m_buttons = Qt::NoButton;
            emit entityMenuAsked(event->globalPosition().toPoint());
            return;
        }
    }
    if (!m_dragged && event->button() == Qt::LeftButton && m_renderer.ready()) {
        makeCurrent();
        const qreal dpr = devicePixelRatioF();
        const unsigned id = m_renderer.pick(
            m_scene, m_camera, static_cast<u32>(width() * dpr), static_cast<u32>(height() * dpr),
            static_cast<u32>(event->position().x() * dpr), static_cast<u32>(event->position().y() * dpr));
        doneCurrent();
        emit picked(id, event->modifiers());
    }
    m_buttons = Qt::NoButton;
}

void ViewportWidget::wheelEvent(QWheelEvent* event)
{
    const int notch = event->angleDelta().y();
    if (notch == 0) {
        return; // a horizontal-only wheel (trackpad) says nothing to either mode
    }
    if (m_camera.mode() == render::Camera::Mode::Fly) {
        // the wheel sets the base fly speed instead of dollying: WASD already
        // covers distance, so the wheel is free for a second axis of control
        m_flySpeed = render::flySpeedStep(m_flySpeed, notch > 0 ? 1 : -1);
        emit flySpeedChanged(m_flySpeed);
        return;
    }
    m_camera.dolly(notch > 0 ? 0.85f : 1.0f / 0.85f);
    update();
}

void ViewportWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape && (m_entityDrag || m_gizmoDrag || m_nudge || m_box)) {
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
        } else {
            m_box.reset();
            m_boxOverlay->hide();
            m_dragCancelled = true;
        }
        return;
    }
    if (event->key() == Qt::Key_Escape && m_map && !m_context.mapSelection().empty()) {
        m_context.selectMapEntity(0); // Esc with nothing under way clears the selection
        return;
    }
    if (nudgeKey(*event, true)) {
        return;
    }
    // auto-repeat would otherwise refire this same key over and over while it
    // is held, which is not a new press; the flag it would set is already set
    if (event->isAutoRepeat() || !setFlyKey(*event, true)) {
        QOpenGLWidget::keyPressEvent(event);
        return;
    }
    syncFrameTimer();
}

void ViewportWidget::keyReleaseEvent(QKeyEvent* event)
{
    if (!event->isAutoRepeat() && nudgeKey(*event, false)) {
        return;
    }
    if (event->isAutoRepeat() || !setFlyKey(*event, false)) {
        QOpenGLWidget::keyReleaseEvent(event);
        return;
    }
    syncFrameTimer();
    update(); // the gizmo the flight hid comes back
}

void ViewportWidget::focusOutEvent(QFocusEvent* event)
{
    // losing focus mid key-down never delivers the matching release (alt-tab,
    // a click into another dock); without this, that key would read as held
    // forever and the camera would drift off on its own
    m_flyInput = render::FlyInput{};
    syncFrameTimer();
    // a nudge whose keys were let go elsewhere ends with what it had
    if (m_nudge) {
        const NudgeState state = *m_nudge;
        m_nudge.reset();
        endGroupMove(state.delta != glm::vec3(0.0f));
    }
    QOpenGLWidget::focusOutEvent(event);
}

} // namespace th::app
