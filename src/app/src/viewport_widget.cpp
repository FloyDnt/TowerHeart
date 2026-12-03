#include "viewport_widget.hpp"

#include "app_context.hpp"
#include "cutscene_overlay.hpp"
#include "key_layout.hpp"
#include "map_interaction.hpp"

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
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QSurface>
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

/// Wall time one paint spends uploading the models of a map; the rest wait
/// for the next paint. Half a display frame, so the interface keeps moving
/// while the largest maps come up over a dozen frames.
constexpr double kUploadBudgetMs = 8.0;

/// Adds the wall time of its scope to the upload a frame report counts, as
/// one slice.
class UploadClock
{
public:
    UploadClock(double& ms, unsigned& slices) : m_ms(ms), m_slices(slices) { m_clock.start(); }
    ~UploadClock()
    {
        m_ms += static_cast<double>(m_clock.nsecsElapsed()) / 1.0e6;
        ++m_slices;
    }
    UploadClock(const UploadClock&) = delete;
    UploadClock& operator=(const UploadClock&) = delete;

private:
    double& m_ms;
    unsigned& m_slices;
    QElapsedTimer m_clock;
};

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

/// The draw items of a document whose tab went out of sight as the viewport
/// uploaded them, with the upload of a map still on its way: held by the
/// keeper of the context and freed with the context of the viewport current,
/// whoever lets them go.
class ViewportWidget::ParkedScene final : public KeptVideo
{
public:
    explicit ParkedScene(ViewportWidget& owner) : m_owner(owner) {}
    ParkedScene(const ParkedScene&) = delete;
    ParkedScene& operator=(const ParkedScene&) = delete;

    ~ParkedScene() override
    {
        // the members would go after this body, past the context: here, and
        // the context that was current before is current again after
        QOpenGLContext* before = QOpenGLContext::currentContext();
        QSurface* surface = before != nullptr ? before->surface() : nullptr;
        const bool current = before == m_owner.context();
        if (!current) {
            m_owner.makeCurrent();
        }
        items.clear();
        uploader = render::MapObjectUploader{};
        if (!current) {
            m_owner.doneCurrent();
            if (before != nullptr && surface != nullptr) {
                before->makeCurrent(surface);
            }
        }
    }

    std::vector<render::DrawItem> items;
    render::MapObjectUploader uploader;
    size_t uploadLeft = 0;

private:
    ViewportWidget& m_owner;
};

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
    m_paintClock.start();

    m_cutsceneOverlay = new CutsceneOverlay(this);
    m_readingLabel = new QLabel(this);
    m_readingLabel->setAlignment(Qt::AlignCenter);
    m_readingLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_readingLabel->hide();
    MapInteraction::Host& host = *this;
    m_interaction = std::make_unique<MapInteraction>(m_context, host, *this);

    connect(&m_context, &AppContext::playbackTimeChanged, this, &ViewportWidget::applyPose);
    connect(&m_context, &AppContext::animationSelected, this, [this](int) { applyPose(); });
    connect(&m_context, &AppContext::playbackChanged, this, &ViewportWidget::syncFrameTimer);
    connect(&m_context, &AppContext::mapEntitySelected, this, [this](unsigned) {
        m_interaction->selectionChanged();
        refreshSelection();
        update();
    });
}

ViewportWidget::~ViewportWidget()
{
    m_frameTimer->stop();
    // the kept scenes hold objects of this context, which goes with the widget
    m_context.keptScenes().clear();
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
    parkContent(model.get());
    m_model = std::move(model);
    if (m_model) {
        m_map.reset();
    }
    showContent();
}

void ViewportWidget::setMap(std::shared_ptr<render::MapScene> map)
{
    parkContent(map.get());
    m_map = std::move(map);
    if (m_map) {
        m_model.reset();
    }
    // the groups belong to the file that was just opened, so the group
    // switches start over with every map and the panel fills them in again;
    // the family and stand-in switches belong to the user and stay
    m_mapFilter.groups.clear();
    // the cameras of another map: the view stands in none of them
    m_standing.leave();
    m_mapFilter.hiddenCamera = -1;
    m_keepView = false;
    // what was shown ahead of the file belongs to the map before
    m_interaction->forget();
    showContent();
}

void ViewportWidget::setCamera(const render::Camera& camera)
{
    const render::Camera::Mode before = m_camera.mode();
    m_camera = camera;
    // a document still to be uploaded would frame itself on the first paint
    m_keepView = m_keepView || m_uploadPending;
    if (m_camera.mode() != before) {
        emit cameraModeChanged(m_camera.mode());
    }
    update();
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
    m_interaction->forgetSentWhenIdle();
    showContent();
}

void ViewportWidget::replaceModel(std::shared_ptr<render::ModelScene> model)
{
    if (!model) {
        setModel(nullptr);
        return;
    }
    m_model = std::move(model);
    m_map.reset();
    // the same model read again: the camera stays where the user put it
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

void ViewportWidget::reportWholeFrame()
{
    m_report = FrameReport{true, 0.0, 0};
    update();
}

void ViewportWidget::showContent()
{
    m_report = FrameReport{true, 0.0, 0};
    m_uploadPending = true;
    m_cullDirty = true;
    // frame times of the document before say nothing about this one
    m_frameTimes.reset();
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
    const UploadClock timed(m_report.uploadMs, m_report.slices);
    m_uploadPending = false;
    // the GPU objects of the document before go here, unless the keeper took them
    m_scene.items.clear();
    // the map before may have set its environment; a model (or a map whose
    // preset did not resolve) gets the default lighting back, no sky and the
    // background the settings ask for
    m_scene.resetLook(m_backgroundWanted);
    rebuildOverlays();
    m_mapUploader.reset();
    m_mapUploadLeft = 0;
    m_mapUploadSlices = 0;
    if (restoreKept()) {
        return;
    }
    if (m_map) {
        uploadMap();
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

void ViewportWidget::uploadMap()
{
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
}

const void* ViewportWidget::shownScene() const
{
    if (m_map) {
        return m_map.get();
    }
    return m_model.get();
}

void ViewportWidget::parkContent(const void* next)
{
    const void* shown = shownScene();
    if (shown == nullptr || shown == next || !m_context.keptScenes().waitsForVideo(shown)) {
        return;
    }
    auto parked = std::make_unique<ParkedScene>(*this);
    const u64 bytes = render::videoBytesOf(m_scene);
    parked->items = std::exchange(m_scene.items, {});
    parked->uploader = std::exchange(m_mapUploader, render::MapObjectUploader{});
    parked->uploadLeft = std::exchange(m_mapUploadLeft, 0);
    m_context.keptScenes().keepVideo(shown, std::move(parked), bytes);
}

bool ViewportWidget::restoreKept()
{
    const std::unique_ptr<KeptVideo> kept = m_context.keptScenes().takeVideo(shownScene());
    auto* parked = dynamic_cast<ParkedScene*>(kept.get());
    if (parked == nullptr) {
        return false;
    }
    m_scene.items = std::move(parked->items);
    m_mapUploader = std::move(parked->uploader);
    m_mapUploadLeft = parked->uploadLeft;
    if (m_map) {
        render::applyEnvironmentLook(m_map->environment, *m_map, m_scene);
        applyMapFilter();
        if (m_mapUploadLeft > 0) {
            update();
        }
    } else {
        copyPose();
    }
    log::info("viewport", "{} draw items back on the card as they were left, {} models still to upload",
              m_scene.items.size(), m_mapUploadLeft);
    return true;
}

void ViewportWidget::continueMapUpload()
{
    const UploadClock timed(m_report.uploadMs, m_report.slices);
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
                    leaves.append(box);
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
                    volumes.append(lines);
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
            batch.append(frame);
        }
    }
    if (current != nullptr) {
        const render::LineBatch frame = render::makeObb(render::mapPickBounds(*m_map, *current), kSelectionColor);
        batch.append(frame);
        // and what the entity is linked with: its target or next waypoint,
        // whatever names it, and the other points of its spawn group
        if (const map::Entity* entity = m_context.mapEntity(); entity != nullptr) {
            if (const std::shared_ptr<const map::Map>& file = m_context.mapFile(); file) {
                const render::LineBatch linked = render::selectionLinks(*file, m_map->links, *entity, kSelectionColor);
                batch.append(linked);
                // and the arrows of the script calls that start or end on it
                const render::LineBatch called = render::selectionCalls(m_map->calls, *entity, kSelectionColor);
                batch.append(called);
                // and the rings of its environment zone, when it is one
                const render::LineBatch zoned = render::selectionZone(m_map->zones, entity->id, kSelectionColor);
                batch.append(zoned);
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
    // the camera the view stands in stays as it is: a pick of a panel moves no eye
    m_cutsceneCameras = cameraIds;
    refreshCutsceneCameras();
    update();
}

void ViewportWidget::hideCameraMarker(u32 cameraId)
{
    if (m_standing.camera() == cameraId) {
        return;
    }
    if (cameraId != 0) {
        m_standing.standIn(cameraId);
    } else {
        m_standing.leave();
    }
    applyStandingCamera();
}

void ViewportWidget::applyStandingCamera()
{
    const u32 hidden = cameraMarks(m_cutsceneCameras, m_standing.camera()).hiddenMarker;
    // the filter knows a marker by its place in the cameras of the file, the
    // number MapMarker::layer carries
    m_mapFilter.hiddenCamera = -1;
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    if (file && hidden != 0) {
        for (size_t i = 0; i < file->cameras.size(); ++i) {
            if (file->cameras[i].id == hidden) {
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
    const CameraMarks marks = cameraMarks(m_cutsceneCameras, m_standing.camera());
    m_scene.lines[static_cast<size_t>(m_cutsceneLine)] =
        file ? render::cutsceneCameraLines(*file, marks.frames, kSelectionColor) : render::LineBatch{};
}

void ViewportWidget::leaveCamera()
{
    if (m_standing.camera() != 0) {
        hideCameraMarker(0);
    }
}

void ViewportWidget::followStandingCamera()
{
    const u32 stood = m_standing.camera();
    if (stood == 0) {
        return;
    }
    bool inside = false;
    if (const std::shared_ptr<const map::Map>& file = m_context.mapFile()) {
        const float aspect = static_cast<float>(width()) / static_cast<float>(std::max(height(), 1));
        for (const map::MapCamera& camera : file->cameras) {
            if (camera.id == stood && camera.hasTransform) {
                const glm::mat4 mark = render::cameraMarkerTransform(camera.position, camera.forward, camera.up);
                inside = render::eyeInsideMark(m_camera.position(), mark, render::cameraMarkerBox(),
                                               m_camera.nearReach(aspect));
                break;
            }
        }
    }
    if (m_standing.eyeMoved(inside)) {
        applyStandingCamera();
    }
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
    m_interaction->forgetSentWhenIdle();
    refreshSelection();
    // the step that just landed may be one behind what the pointer shows
    m_interaction->showPreviewAgain();
    update();
}

std::optional<glm::vec3> ViewportWidget::shownEntityPosition() const
{
    return m_interaction->shownEntityPosition();
}

glm::vec3 ViewportWidget::shownPositionOf(const map::Entity& entity) const
{
    return m_interaction->shownPositionOf(entity);
}

Quat ViewportWidget::shownRotationOf(const map::Entity& entity) const
{
    return m_interaction->shownRotationOf(entity);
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

void ViewportWidget::entitiesPlaced(bool marker)
{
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

void ViewportWidget::showHandleCursor(bool onHandle)
{
    if (onHandle) {
        setCursor(Qt::PointingHandCursor);
    } else {
        unsetCursor();
    }
}

bool ViewportWidget::selectByBox(const QPointF& a, const QPointF& b, bool add)
{
    return m_interaction->selectByBox(a, b, add);
}

void ViewportWidget::setGizmoVisible(bool on)
{
    m_interaction->setGizmoVisible(on);
    update();
}

void ViewportWidget::setGizmoAtPosition(bool on)
{
    m_interaction->setGizmoAtPosition(on);
    update();
}

std::optional<glm::vec3> ViewportWidget::groundPointAt(const QPointF& local)
{
    return m_interaction->groundPointAt(local);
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
    m_scene.lines[static_cast<size_t>(m_gizmoLine)] = m_interaction->gizmoLines();
}

void ViewportWidget::hoverGizmo(const QPointF& local)
{
    m_interaction->hoverGizmo(local);
}

std::optional<QPointF> ViewportWidget::gizmoHandlePoint(render::GizmoHandle handle) const
{
    return m_interaction->gizmoHandlePoint(handle);
}

bool ViewportWidget::turnSelectedEntityBy(int axis, float degrees)
{
    return m_interaction->turnSelectedEntityBy(axis, degrees);
}

bool ViewportWidget::moveSelectedEntityAlong(int axis, float units)
{
    return m_interaction->moveSelectedEntityAlong(axis, units);
}

bool ViewportWidget::dragSelectedEntityBy(float dx, float dz, bool vertical)
{
    return m_interaction->dragSelectedEntityBy(dx, dz, vertical);
}

bool ViewportWidget::nudgeSelectedEntity(const glm::vec3& delta)
{
    return m_interaction->nudgeSelectedEntity(delta);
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

void ViewportWidget::showEvent(QShowEvent* event)
{
    QOpenGLWidget::showEvent(event);
    syncFrameTimer(); // a clip goes on from where its clock stood
}

void ViewportWidget::hideEvent(QHideEvent* event)
{
    m_frameTimer->stop();
    m_paintedFrames = 0;
    emit frameRateChanged(0.0); // no rate stays of a clock that stands, as syncFrameTimer() says it
    QOpenGLWidget::hideEvent(event);
}

void ViewportWidget::syncFrameTimer()
{
    // the timer serves two clocks now: a playing clip and a held fly key,
    // either one enough to keep it running the way playback alone used to;
    // out of sight neither goes on
    if ((m_context.player().playing() || flying()) && isVisible()) {
        if (!m_frameTimer->isActive()) {
            m_frameClock.start();
            m_frameTimer->start();
            ++m_timerRun;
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
    const glm::vec3 from = m_camera.position();
    m_camera.move(delta);
    glm::vec3 lo, hi;
    flightBounds(lo, hi);
    m_camera.setPosition(render::clampFlyStep(from, m_camera.position(), lo, hi));
    followStandingCamera();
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

void ViewportWidget::showReading(const QString& name)
{
    if (!name.isEmpty() && !m_readingShown) {
        // what was held down when the line came lets go of the document
        m_buttons = Qt::NoButton;
        m_flyInput = render::FlyInput{};
        m_interaction->endNudge();
        syncFrameTimer();
    }
    m_readingShown = !name.isEmpty();
    m_readingLabel->setText(QStringLiteral("Reading %1...").arg(name));
    m_readingLabel->setGeometry(rect());
    m_readingLabel->setVisible(m_readingShown);
    update();
}

void ViewportWidget::resizeGL(int, int)
{
    m_readingLabel->setGeometry(rect());
    m_cutsceneOverlay->setGeometry(rect());
    m_interaction->fitOverlay(rect());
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
    if (m_readingShown) {
        // the background alone: the document held is not the one of the tab
        render::Scene blank;
        blank.showGrid = false;
        blank.background = m_backgroundWanted;
        render::RenderTarget::bindDefault(defaultFramebufferObject());
        m_renderer.render(blank, m_camera, w, h);
        return;
    }
    cullForFrame(w, h);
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
    measurePaintTime();
    countPaintedFrame();
    if (m_report.armed && !m_uploadPending && m_mapUploadLeft == 0) {
        m_report.armed = false;
        emit wholeFrameDrawn(m_report.uploadMs, m_report.slices);
    }
}

void ViewportWidget::cullForFrame(u32 w, u32 h)
{
    if (!m_map || w == 0 || h == 0) {
        return;
    }
    const float aspect = static_cast<float>(w) / static_cast<float>(h);
    const glm::mat4 viewProj = m_camera.projection(aspect) * m_camera.view();
    if (m_cullDirty || viewProj != m_culledViewProj) {
        const Result<render::MapCullCounts> culled =
            render::cullMapInstances(*m_map, m_scene, m_mapFilter, render::frustumOf(viewProj), m_camera.position());
        if (!culled) {
            log::error("viewport", "{}", culled.error().message);
        }
        m_culledViewProj = viewProj;
        m_cullDirty = false;
    }
}

void ViewportWidget::measurePaintTime()
{
    // a frame only while the frame timer ran from the paint before to this
    // one, in one run: a flight, a clip or a cutscene that did not stop
    const bool animating = m_frameTimer->isActive();
    const bool through = animating && m_paintAnimating && m_paintRun == m_timerRun;
    m_paintAnimating = animating;
    m_paintRun = m_timerRun;
    const double nowMs = static_cast<double>(m_paintClock.nsecsElapsed()) / 1e6;
    const std::optional<FrameTimes::Window> window = m_frameTimes.paint(nowMs, through);
    if (!window) {
        return;
    }
    QString passes;
#ifndef NDEBUG
    const render::Renderer::PassTimes& gpu = m_renderer.passTimes();
    passes = QStringLiteral("GPU main %1, outline %2, lines %3 ms")
                 .arg(gpu.mainMs, 0, 'f', 2)
                 .arg(gpu.outlineMs, 0, 'f', 2)
                 .arg(gpu.linesMs, 0, 'f', 2);
#endif
    emit frameTimingChanged(window->meanMs, window->maxMs, passes);
}

void ViewportWidget::countPaintedFrame()
{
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
    leaveCamera();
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
    leaveCamera();
    m_camera.frame(centre - glm::vec3(reach), centre + glm::vec3(reach));
    m_cullDirty = true;
    update();
    return true;
}

void ViewportWidget::applyCameraPreset(render::Camera::Preset preset)
{
    leaveCamera();
    if (m_map) {
        m_camera.turnToPreset(preset, presetPivot());
    } else {
        glm::vec3 lo, hi;
        framingBounds(lo, hi);
        m_camera.framePreset(preset, lo, hi);
    }
    update();
}

void ViewportWidget::flightBounds(glm::vec3& lo, glm::vec3& hi) const
{
    if (!m_map) {
        framingBounds(lo, hi);
        return;
    }
    const render::PlacedBounds placed = render::placedBounds(*m_map);
    lo = placed.min;
    hi = placed.max;
}

glm::vec3 ViewportWidget::presetPivot()
{
    const std::optional<glm::vec3> selection = selectionMiddle();
    const std::optional<glm::vec3> hit = selection ? std::nullopt : middleRayHit();
    glm::vec3 lo, hi;
    flightBounds(lo, hi);
    return render::presetPivot(selection, hit, m_camera, (lo + hi) * 0.5f);
}

std::optional<glm::vec3> ViewportWidget::selectionMiddle() const
{
    if (!m_map) {
        return std::nullopt;
    }
    std::optional<std::pair<glm::vec3, glm::vec3>> span;
    for (const u32 id : m_context.mapSelection()) {
        const render::MapPick* pick = render::mapPickOf(*m_map, m_context.pickOfEntity(id));
        if (pick == nullptr) {
            continue;
        }
        const geometry::Obb box = render::mapPickBounds(*m_map, *pick);
        const glm::vec3 centre(box.center.x, box.center.y, box.center.z);
        span =
            span ? std::pair{glm::min(span->first, centre), glm::max(span->second, centre)} : std::pair{centre, centre};
    }
    if (!span) {
        return std::nullopt;
    }
    return (span->first + span->second) * 0.5f;
}

std::optional<glm::vec3> ViewportWidget::middleRayHit()
{
    if (!m_map) {
        return std::nullopt;
    }
    const QPointF middle(width() / 2.0, height() / 2.0);
    const render::Ray ray = render::pixelRay(
        viewProjection(), glm::vec2(static_cast<float>(middle.x()), static_cast<float>(middle.y())), viewSize());
    if (const render::MapPick* pick = render::mapPickOf(*m_map, pickAt(middle))) {
        const geometry::Obb box = render::mapPickBounds(*m_map, *pick);
        const float along = glm::dot(glm::vec3(box.center.x, box.center.y, box.center.z) - ray.origin, ray.direction);
        if (along > 0.0f) {
            return ray.origin + ray.direction * along;
        }
    }
    const std::shared_ptr<const map::Map>& file = m_context.mapFile();
    return file ? render::rayTerrain(file->terrain, ray) : std::nullopt;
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
    if (m_readingShown) {
        return; // nothing of the document held is to be picked
    }
    m_lastMouse = event->pos();
    m_pressMouse = event->pos();
    m_buttons = event->buttons();
    m_dragged = false;
    setFocus();
    m_interaction->press(event->position(), event->button(), event->modifiers());
}

void ViewportWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (m_readingShown) {
        return; // no hover, no drag over what is held under the line
    }
    if (m_buttons == Qt::NoButton) {
        showBoneName(event->position(), event->globalPosition().toPoint());
        m_interaction->hoverGizmo(event->position());
        return;
    }
    const QPoint delta = event->pos() - m_lastMouse;
    m_lastMouse = event->pos();
    if (delta.manhattanLength() > 2) {
        m_dragged = true;
    }
    // a box, a drag or a turn of the map takes the move instead of the camera
    const bool farFromPress = (event->pos() - m_pressMouse).manhattanLength() > 2;
    if (m_interaction->dragTo(event->position(), event->modifiers(), farFromPress, m_dragged)) {
        return;
    }
    const float sensitivity = 0.008f;
    if (m_camera.mode() == render::Camera::Mode::Fly) {
        // fly only rotates on the right button, and only while it stays down:
        // no cursor grab or recentring, so a look this frame is just the
        // delta since the last one, the same as orbit's drag below
        if (m_buttons & Qt::RightButton) {
            // the view turns the way the hand goes (right to the right, up
            // upwards) unless a setting inverts an axis; flyLookTurn() holds
            // the signs
            const glm::vec2 turn =
                render::flyLookTurn(glm::vec2(static_cast<float>(delta.x()), static_cast<float>(delta.y())),
                                    render::kFlyLookRadiansPerPixel, m_flyLookInvert);
            m_camera.look(turn.x, turn.y);
        }
    } else if (m_buttons & Qt::LeftButton) {
        m_camera.orbit(-static_cast<float>(delta.x()) * sensitivity, static_cast<float>(delta.y()) * sensitivity);
    } else if (m_buttons & (Qt::MiddleButton | Qt::RightButton)) {
        const float panScale = 0.0015f;
        m_camera.pan(static_cast<float>(delta.x()) * panScale, static_cast<float>(delta.y()) * panScale);
    }
    followStandingCamera();
    update();
}

void ViewportWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (m_readingShown) {
        m_buttons.setFlag(event->button(), false);
        return; // no pick and no menu of an entity under the line
    }
    // the button let go of, and no other: one held with it goes on
    if (event->button() == Qt::LeftButton && m_interaction->releaseLeft(event->position(), m_dragged)) {
        m_buttons.setFlag(event->button(), false);
        return;
    }
    if (!m_dragged && (event->pos() - m_pressMouse).manhattanLength() <= 2 && event->button() == Qt::RightButton &&
        m_map && askEntityMenu(*event)) {
        return;
    }
    if (!m_dragged && event->button() == Qt::LeftButton && m_renderer.ready()) {
        emit picked(pickAt(event->position()), event->modifiers());
    }
    m_buttons.setFlag(event->button(), false);
}

bool ViewportWidget::askEntityMenu(const QMouseEvent& event)
{
    // a right click on an entity selects it and asks for its menu
    const unsigned id = pickAt(event.position());
    const render::MapPick* pick = render::mapPickOf(*m_map, id);
    if (pick == nullptr) {
        return false;
    }
    // a right click on an entity of the selection keeps the selection
    const std::vector<u32>& selection = m_context.mapSelection();
    if (std::find(selection.begin(), selection.end(), pick->entityId) != selection.end()) {
        m_context.selectMapEntities(selection, false, pick->entityId);
    } else {
        emit picked(id, Qt::NoModifier);
    }
    m_interaction->takeMenuPlace(event.position());
    m_buttons.setFlag(event.button(), false);
    emit entityMenuAsked(event.globalPosition().toPoint());
    return true;
}

void ViewportWidget::wheelEvent(QWheelEvent* event)
{
    if (m_readingShown) {
        return;
    }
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
    followStandingCamera();
    update();
}

void ViewportWidget::keyPressEvent(QKeyEvent* event)
{
    if (m_readingShown) {
        QOpenGLWidget::keyPressEvent(event); // no nudge, no flight, no selection under the line
        return;
    }
    if (event->key() == Qt::Key_Escape && m_interaction->cancel()) {
        return;
    }
    if (event->key() == Qt::Key_Escape && m_map && !m_context.mapSelection().empty()) {
        m_context.selectMapEntity(0); // Esc with nothing under way clears the selection
        return;
    }
    if (m_interaction->nudgeKey(*event, true)) {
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
    if (m_readingShown) {
        QOpenGLWidget::keyReleaseEvent(event);
        return;
    }
    if (!event->isAutoRepeat() && m_interaction->nudgeKey(*event, false)) {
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
    m_interaction->endNudge();
    QOpenGLWidget::focusOutEvent(event);
}

} // namespace th::app
