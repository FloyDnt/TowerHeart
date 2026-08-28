#pragma once

#include <th/render/camera.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>

#include <QOpenGLWidget>
#include <QPoint>

#include <memory>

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

    /// Shows that model, releasing the GPU objects of the one before. Null
    /// empties the viewport. The upload waits for the first paint when the
    /// context is not up yet.
    void setModel(std::shared_ptr<render::ModelScene> model);
    [[nodiscard]] const std::shared_ptr<render::ModelScene>& model() const { return m_model; }

    /// Copies the visibility of the parts and the highlighted one onto the
    /// items the model was uploaded into.
    void syncParts(int selectedPart);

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
    /// Needs a current context: it drops the GPU objects of the model before
    /// and creates the ones of the model now.
    void uploadModel();
    void frameCamera();

    render::Renderer m_renderer;
    std::shared_ptr<render::ModelScene> m_model;
    bool m_modelPending = false;
    render::Scene m_scene;
    render::Camera m_camera;
    QPoint m_lastMouse;
    Qt::MouseButtons m_buttons;
    bool m_dragged = false;
};

} // namespace th::app
