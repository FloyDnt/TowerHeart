#include "viewport_widget.hpp"

#include "app_context.hpp"

#include <th/core/log.hpp>

#include <QMouseEvent>
#include <QOpenGLContext>
#include <QTimer>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>

namespace th::app {
namespace {

/// Frame timer interval: the clock is read from the wall, so this only sets
/// how often the pose is resampled, not how fast a clip runs.
constexpr int kFrameIntervalMs = 16;

/// How often the painted frame rate is reported.
constexpr qint64 kRateWindowMs = 500;

/// Overlay colours. Warm bones read against the cool default background and
/// against the diffuse maps of the game, which are mostly earth and stone; the
/// box of the record stays green so the two never blend into one drawing.
const glm::vec4 kBoneColor(1.0f, 0.45f, 0.15f, 1.0f);
const glm::vec4 kJointColor(1.0f, 0.78f, 0.35f, 1.0f);
const glm::vec4 kBoundsColor(0.25f, 0.9f, 0.45f, 1.0f);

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

ViewportWidget::ViewportWidget(AppContext& context, QWidget* parent) : QOpenGLWidget(parent), m_context(context)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);

    m_frameTimer = new QTimer(this);
    m_frameTimer->setInterval(kFrameIntervalMs);
    connect(m_frameTimer, &QTimer::timeout, this, &ViewportWidget::onFrameTick);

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
    showContent();
}

void ViewportWidget::setMapFilter(const render::MapFilter& filter)
{
    m_mapFilter = filter;
    if (!m_map || !m_renderer.ready()) {
        return;
    }
    makeCurrent();
    applyMapFilter();
    doneCurrent();
    update();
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
    emit mapCountsChanged(counts->models, counts->markers, counts->batches);
}

void ViewportWidget::showContent()
{
    m_uploadPending = true;
    if (!m_renderer.ready()) {
        update(); // the first paint has the context and does the upload
        return;
    }
    makeCurrent();
    uploadContent();
    frameCamera();
    doneCurrent();
    update();
}

void ViewportWidget::uploadContent()
{
    m_uploadPending = false;
    m_scene.items.clear(); // the GPU objects of the document before go here
    rebuildOverlays();
    if (m_map) {
        if (Status status = render::uploadMapScene(*m_map, m_scene); !status) {
            log::error("viewport", "{}", status.error().message);
        }
        if (Status status = render::uploadMapObjects(m_map->objects, m_scene); !status) {
            log::error("viewport", "{}", status.error().message);
        }
        if (Status status = render::uploadMapMarkers(m_map->markers, m_scene); !status) {
            log::error("viewport", "{}", status.error().message);
        }
        // the marker batches come up empty and the model batches hold
        // everything, so the filter has to run before the first frame
        applyMapFilter();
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

void ViewportWidget::setGridVisible(bool on)
{
    m_gridWanted = on;
    m_scene.showGrid = on && !m_map;
    update();
}

void ViewportWidget::rebuildOverlays()
{
    m_scene.lines.clear();
    m_skeletonLine = -1;
    m_selectionLine = -1;
    // the landscape is the floor of a map, and a reference grid the size of a
    // model would sit inside it saying nothing
    m_scene.showGrid = !m_map && m_gridWanted;
    if (!m_model) {
        m_scene.gridSize = render::kGridCellsPerSide * render::gridStep(0.0f);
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
    }
    if (m_selectionLine < 0) {
        m_selectionLine = static_cast<int>(m_scene.lines.size());
        m_scene.lines.emplace_back();
    }
    // an empty batch draws nothing, which is what no selection looks like
    m_scene.lines[static_cast<size_t>(m_selectionLine)] = std::move(batch);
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
    if (m_context.player().playing()) {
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
    m_context.advancePlayback(dtUs);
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
        frameCamera();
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
    if (m_buttons & Qt::LeftButton) {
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
    const float steps = static_cast<float>(event->angleDelta().y()) / 120.0f;
    m_camera.dolly(steps > 0 ? 0.85f : 1.0f / 0.85f);
    update();
}

} // namespace th::app
