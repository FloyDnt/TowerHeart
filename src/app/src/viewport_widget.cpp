#include "viewport_widget.hpp"

#include <th/core/log.hpp>

#include <QMouseEvent>
#include <QOpenGLContext>
#include <QWheelEvent>

namespace th::app {

ViewportWidget::ViewportWidget(QWidget* parent) : QOpenGLWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
}

ViewportWidget::~ViewportWidget()
{
    makeCurrent();
    m_scene.clear();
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
}

void ViewportWidget::frameScene()
{
    glm::vec3 lo, hi;
    if (m_scene.bounds(lo, hi)) {
        m_camera.frame(lo, hi);
    } else {
        m_camera.frame(glm::vec3(-1.0f, 0.0f, -1.0f), glm::vec3(1.0f, 2.0f, 1.0f));
    }
    update();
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
