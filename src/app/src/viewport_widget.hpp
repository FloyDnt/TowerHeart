#pragma once

#include <th/render/camera.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>

#include <QOpenGLWidget>
#include <QPoint>

namespace th::app {

/// The 3D viewport: owns the OpenGL context, the renderer and the camera.
/// Scene content is supplied by the main window.
class ViewportWidget : public QOpenGLWidget
{
    Q_OBJECT
public:
    explicit ViewportWidget(QWidget* parent = nullptr);
    ~ViewportWidget() override;

    [[nodiscard]] render::Scene& scene() { return m_scene; }
    [[nodiscard]] render::Camera& camera() { return m_camera; }
    [[nodiscard]] render::Renderer& renderer() { return m_renderer; }

    void frameScene();

signals:
    void picked(unsigned pickId);
    void rendererReady(const QString& gpu, const QString& version);
    void statsChanged(unsigned drawCalls, unsigned triangles);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    render::Renderer m_renderer;
    render::Scene m_scene;
    render::Camera m_camera;
    QPoint m_lastMouse;
    Qt::MouseButtons m_buttons;
    bool m_dragged = false;
};

} // namespace th::app
