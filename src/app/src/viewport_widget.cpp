#include "viewport_widget.hpp"

#include "app_context.hpp"

#include <th/core/log.hpp>

#include <QMouseEvent>
#include <QOpenGLContext>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>

namespace th::app {
namespace {

/// Frame timer interval: the clock is read from the wall, so this only sets
/// how often the pose is resampled, not how fast a clip runs.
constexpr int kFrameIntervalMs = 16;

/// How often the painted frame rate is reported.
constexpr qint64 kRateWindowMs = 500;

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
}

ViewportWidget::~ViewportWidget()
{
    m_frameTimer->stop();
    makeCurrent();
    m_scene.clear();
    m_model.reset();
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
    m_modelPending = true;
    if (!m_renderer.ready()) {
        update(); // the first paint has the context and does the upload
        return;
    }
    makeCurrent();
    uploadModel();
    frameCamera();
    doneCurrent();
    update();
}

void ViewportWidget::uploadModel()
{
    m_modelPending = false;
    m_scene.items.clear(); // the GPU objects of the model before go here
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
    if (m_modelPending) {
        uploadModel();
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
    emit statsChanged(m_renderer.stats().drawCalls, m_renderer.stats().triangles);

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

void ViewportWidget::frameCamera()
{
    glm::vec3 lo, hi;
    if (m_model) {
        // the box of the drawn positions; Scene::bounds() only sees the line
        // batches, mesh vertices live on the GPU by then
        m_camera.frame(m_model->boundsMin, m_model->boundsMax);
    } else if (m_scene.bounds(lo, hi)) {
        m_camera.frame(lo, hi);
    } else {
        m_camera.frame(glm::vec3(-1.0f, 0.0f, -1.0f), glm::vec3(1.0f, 2.0f, 1.0f));
    }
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
