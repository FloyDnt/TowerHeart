#pragma once

#include <th/render/camera.hpp>
#include <th/render/model_scene.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>

#include <QElapsedTimer>
#include <QOpenGLWidget>
#include <QPoint>
#include <QPointF>

#include <memory>
#include <vector>

class QTimer;

namespace th::app {

class AppContext;

/// The 3D viewport: owns the OpenGL context, the renderer and the camera.
/// Scene content is supplied by the main window. It also owns the frame timer
/// of the playback: the clock lives in the context, the paint loop here.
class ViewportWidget : public QOpenGLWidget
{
    Q_OBJECT
public:
    explicit ViewportWidget(AppContext& context, QWidget* parent = nullptr);
    ~ViewportWidget() override;

    /// Wall time between two ticks of the frame timer is capped at this, so a
    /// window that was dragged or hidden resumes instead of jumping ahead.
    static constexpr u64 kMaxFrameStepUs = 100000;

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

    void frameScene();
    /// Points the camera at one of the axis presets, framing the same box
    /// frameScene() would.
    void applyCameraPreset(render::Camera::Preset preset);

signals:
    void picked(unsigned pickId);
    void rendererReady(const QString& gpu, const QString& version);
    void statsChanged(unsigned drawCalls, unsigned triangles);
    /// Frames per second the viewport actually paints, measured over the last
    /// window; zero once it stops repainting.
    void frameRateChanged(double fps);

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
    /// The box frameCamera() and applyCameraPreset() frame: the model, or the
    /// scene's line batches (a bare grid), or a default when both are empty.
    void framingBounds(glm::vec3& lo, glm::vec3& hi) const;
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
    /// The pose the overlay draws and the bone names are read off.
    [[nodiscard]] const std::vector<Mat4>& overlayWorlds() const;
    /// Names the joint under the cursor, or takes the tip down.
    void showBoneName(const QPointF& local, const QPoint& global);

    AppContext& m_context;
    render::Renderer m_renderer;
    std::shared_ptr<render::ModelScene> m_model;
    bool m_modelPending = false;
    render::Scene m_scene;
    render::Camera m_camera;
    QPoint m_lastMouse;
    Qt::MouseButtons m_buttons;
    bool m_dragged = false;
    QTimer* m_frameTimer = nullptr;
    QElapsedTimer m_frameClock;
    QElapsedTimer m_rateClock;
    unsigned m_paintedFrames = 0;
    SkeletonOverlay m_skeletonOverlay = SkeletonOverlay::Off;
    bool m_boundsOverlay = false;
    /// Place of the skeleton batch in Scene::lines, -1 while there is none;
    /// a playback frame rewrites that one entry.
    int m_skeletonLine = -1;
    /// Bone the tool tip is showing, -1 when none is.
    int m_hoverBone = -1;
};

} // namespace th::app
