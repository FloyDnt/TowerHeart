#include "viewport_widget.hpp"

#include "app_context.hpp"
#include "cutscene_overlay.hpp"
#include "key_layout.hpp"

#include <th/core/log.hpp>
#include <th/map/map.hpp>
#include <th/render/map_calls.hpp>
#include <th/render/map_zones.hpp>

#include <QElapsedTimer>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QTimer>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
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

    connect(&m_context, &AppContext::playbackTimeChanged, this, &ViewportWidget::applyPose);
    connect(&m_context, &AppContext::animationSelected, this, [this](int) { applyPose(); });
    connect(&m_context, &AppContext::playbackChanged, this, &ViewportWidget::syncFrameTimer);
    connect(&m_context, &AppContext::mapEntitySelected, this, [this](unsigned) {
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
    if (const render::MapPick* pick = m_context.mapPick(); pick != nullptr) {
        batch = render::makeObb(render::mapPickBounds(*m_map, *pick), kSelectionColor);
        // a frame around a hut standing among other huts has to be readable
        // through them, the way the skeleton overlay is read through its mesh
        batch.depthTest = false;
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
    m_buttons = event->buttons();
    m_dragged = false;
    setFocus();
}

void ViewportWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (m_buttons == Qt::NoButton) {
        showBoneName(event->position(), event->globalPosition().toPoint());
        return;
    }
    const QPoint delta = event->pos() - m_lastMouse;
    m_lastMouse = event->pos();
    if (delta.manhattanLength() > 2) {
        m_dragged = true;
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
    if (!m_dragged && event->button() == Qt::LeftButton && m_renderer.ready()) {
        makeCurrent();
        const qreal dpr = devicePixelRatioF();
        const unsigned id = m_renderer.pick(
            m_scene, m_camera, static_cast<u32>(width() * dpr), static_cast<u32>(height() * dpr),
            static_cast<u32>(event->position().x() * dpr), static_cast<u32>(event->position().y() * dpr));
        doneCurrent();
        emit picked(id);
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
    if (event->isAutoRepeat() || !setFlyKey(*event, false)) {
        QOpenGLWidget::keyReleaseEvent(event);
        return;
    }
    syncFrameTimer();
}

void ViewportWidget::focusOutEvent(QFocusEvent* event)
{
    // losing focus mid key-down never delivers the matching release (alt-tab,
    // a click into another dock); without this, that key would read as held
    // forever and the camera would drift off on its own
    m_flyInput = render::FlyInput{};
    syncFrameTimer();
    QOpenGLWidget::focusOutEvent(event);
}

} // namespace th::app
