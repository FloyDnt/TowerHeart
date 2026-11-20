#pragma once

#include "document_state.hpp"
#include "window_view.hpp"

#include <QImage>
#include <QPointF>
#include <QString>
#include <QWidget>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;

/// The canvas of a window: the 1920 x 1080 design space scaled to fit, with
/// zoom (the wheel) and pan (a drag), the controls drawn in file order. No
/// OpenGL: QPainter draws it. A click selects the control the view drew last
/// under the pointer.
class WindowCanvas : public QWidget
{
    Q_OBJECT
public:
    explicit WindowCanvas(QWidget* parent = nullptr);

    /// The window, the text each control shows and the family of each font
    /// the game names, by its stem in lower case.
    void setWindow(std::shared_ptr<const OpenWindow> window, std::vector<QString> texts,
                   std::map<std::string, QString> families);
    void setTexts(std::vector<QString> texts);
    void setHiddenShown(bool shown);
    void setSelected(std::optional<size_t> index);
    void fit();
    void setView(float zoom, QPointF origin);
    [[nodiscard]] float zoom() const { return m_zoom; }
    [[nodiscard]] QPointF origin() const { return m_origin; }
    [[nodiscard]] bool fitted() const { return m_fitted; }

signals:
    /// A click on the canvas: the control under it, -1 for none.
    void controlClicked(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void drawControl(QPainter& painter, size_t index) const;
    void drawPictures(QPainter& painter, size_t index) const;
    void drawText(QPainter& painter, size_t index) const;
    void drawRuns(QPainter& painter, const ViewControl& view, const std::vector<TextRun>& runs, i32 alignment) const;
    void drawBox(QPainter& painter, const ViewControl& view) const;
    [[nodiscard]] QPointF toDesign(QPointF point) const;

    std::shared_ptr<const OpenWindow> m_window;
    std::map<std::string, QImage> m_images;
    std::vector<QString> m_texts;
    std::map<std::string, QString> m_families;
    std::optional<size_t> m_selected;
    bool m_hiddenShown = false;
    float m_zoom = 0.5f;
    QPointF m_origin;
    bool m_fitted = true;
    bool m_panning = false;
    bool m_moved = false;
    QPointF m_pressAt;
    QPointF m_lastMouse;
};

/// The document of a window of the interface: the canvas, the tree of its
/// controls beside it, and the fields of the control selected by their schema
/// names with what each reference resolves to and its walk. The texts in the
/// language picked, set in the fonts of the game. Nothing is edited from it.
class WindowDocument : public QWidget
{
    Q_OBJECT
public:
    explicit WindowDocument(AppContext& context, QWidget* parent = nullptr);

    /// What the next window shown takes: the --window switch, or a tab
    /// coming back.
    void wantView(const WindowState& state) { m_wanted = state; }
    void applySwitch(const QString& settings);
    [[nodiscard]] WindowState viewState() const;

private:
    void connectParts();
    void showWindow();
    void applyWanted();
    void buildTree();
    void select(std::optional<size_t> index);
    void showFields();
    void refreshTexts();
    [[nodiscard]] std::vector<QString> textsOf() const;
    [[nodiscard]] std::optional<size_t> controlNamed(const std::string& wanted) const;
    [[nodiscard]] std::map<std::string, QString> fontFamilies() const;

    AppContext& m_context;
    std::shared_ptr<const OpenWindow> m_window;
    std::optional<WindowState> m_wanted;
    std::optional<size_t> m_selected;
    std::vector<QTreeWidgetItem*> m_items;
    QLabel* m_title = nullptr;
    QLabel* m_notes = nullptr;
    QComboBox* m_language = nullptr;
    QCheckBox* m_hidden = nullptr;
    QPushButton* m_fit = nullptr;
    WindowCanvas* m_canvas = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_walk = nullptr;
    QTreeWidget* m_fields = nullptr;
};

} // namespace th::app
