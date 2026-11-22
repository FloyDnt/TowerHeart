#pragma once

#include "document_state.hpp"
#include "window_edit.hpp"
#include "window_view.hpp"

#include <QIcon>
#include <QImage>
#include <QPointF>
#include <QString>
#include <QWidget>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;

/// The canvas of a window: the 1920 x 1080 design space scaled to fit, with
/// zoom (the wheel) and pan (a drag), on a grey ground (a black at half, the
/// ground of a menu, shows on it) or on a backdrop picture, a frame of the
/// game, with the controls drawn over it in file order. No
/// OpenGL: QPainter draws it. A click selects the control the view drew last
/// under the pointer. While the window takes edits, a drag of the selected
/// control moves it and a drag of one of its eight handles sizes it: the
/// rectangle follows the pointer, and the release asks the document for one
/// edit (controlMoved(), controlSized()).
class WindowCanvas : public QWidget
{
    Q_OBJECT
public:
    explicit WindowCanvas(QWidget* parent = nullptr);

    /// The window, the text each control shows and the family of each font
    /// the game names, by its stem in lower case.
    void setWindow(std::shared_ptr<const OpenWindow> window, std::vector<QString> texts,
                   std::map<std::string, QString> families);
    /// The same window read again after a step: the view and the selection stay.
    void replaceWindow(std::shared_ptr<const OpenWindow> window, std::vector<QString> texts);
    /// Whether a drag of the selected control moves or sizes it.
    void setEditable(bool editable) { m_editable = editable; }
    void setTexts(std::vector<QString> texts);
    void setHiddenShown(bool shown);
    /// A picture drawn behind the window over the whole design space; a null
    /// image for none.
    void setBackdrop(QImage backdrop);
    void setSelected(std::optional<size_t> index);
    void fit();
    void setView(float zoom, QPointF origin);
    [[nodiscard]] float zoom() const { return m_zoom; }
    [[nodiscard]] QPointF origin() const { return m_origin; }
    [[nodiscard]] bool fitted() const { return m_fitted; }

signals:
    /// A click on the canvas: the control under it, -1 for none.
    void controlClicked(int index);
    /// The selected control dragged by (dx, dy) design space pixels.
    void controlMoved(int index, int dx, int dy);
    /// One of its handles dragged: the rectangle it asks for in the design space.
    void controlSized(int index, int left, int top, int width, int height);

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
    void drawRuns(QPainter& painter, const ViewControl& view, const std::vector<TextRun>& runs, TextAlign align) const;
    void drawBox(QPainter& painter, const ViewControl& view) const;
    [[nodiscard]] QPointF toDesign(QPointF point) const;
    void drawSelection(QPainter& painter) const;
    /// The handle of the selected control under a point of the widget: 0 the
    /// top left corner, then clockwise to 7 the left edge; -1 for none.
    [[nodiscard]] int handleAt(QPointF point) const;
    [[nodiscard]] DesignRect draggedRect() const;
    void endDrag(QMouseEvent* event);

    enum class Drag
    {
        None,
        Pan,
        Move,
        Size
    };

    std::shared_ptr<const OpenWindow> m_window;
    std::map<std::string, QImage> m_images;
    QImage m_backdrop;
    std::vector<QString> m_texts;
    std::map<std::string, QString> m_families;
    std::optional<size_t> m_selected;
    bool m_hiddenShown = false;
    float m_zoom = 0.5f;
    QPointF m_origin;
    bool m_fitted = true;
    bool m_editable = false;
    Drag m_drag = Drag::None;
    int m_handle = -1;
    bool m_moved = false;
    QPointF m_pressAt;
    QPointF m_lastMouse;
};

/// The document of a window of the interface: the canvas, the tree of its
/// controls beside it, and the fields of the control selected by their schema
/// names with what each reference resolves to and its walk. The texts in the
/// language picked, set in the fonts of the game. An editor of the copy of a
/// window the game reads: a drag of a control or of a handle on the canvas, a
/// number typed in the field list (double click), a picture picked in the
/// pictures of the interface, a text key picked or typed; each one step of
/// the edit session of the pack (window_edit.hpp), after which the window is
/// read again from the bytes of the session.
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

    /// Whether the Edit menu holds a step to take back or to make again: the
    /// undo and redo steps of the switch are passed over without one.
    using HistoryCheck = std::function<bool()>;
    void setHistoryChecks(HistoryCheck canUndo, HistoryCheck canRedo);

signals:
    /// The steps undo, redo and save of the --window switch: the items of
    /// the menus.
    void undoRequested();
    void redoRequested();
    void saveRequested(const QString& folder);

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
    [[nodiscard]] StringLookup lookup() const;

    // the edits (window_editing.cpp)
    QWidget* buildPicturesTab();
    QWidget* buildKeysTab();
    void connectEdits();
    void rereadWindow();
    void moveControl(int index, int dx, int dy);
    void sizeControl(int index, const DesignRect& rect);
    /// Sends the edit to the session of the pack, or says why it is refused;
    /// true when it was sent.
    bool send(const Result<WindowEdit>& edit);
    void showNotes();
    void fieldChanged(QTreeWidgetItem* item, int column);
    void fieldActivated(QTreeWidgetItem* item, int column);
    void showPictureFields();
    void fillPictures();
    void setPicture();
    void takePictureOff();
    /// Lays the picture file behind the window, or says why it does not open.
    void setBackdrop(const QString& path);
    void pickBackdrop();
    void fillKeys();
    void setKey();
    void runSteps();
    /// Runs one step of the switch; true when it sent something to land.
    bool runStep(const WindowState::Step& step);
    /// The steps that edit the control selected: move, size, picture, field, key.
    bool runEditStep(const WindowState::Step& step);
    QWidget* buildSide();
    /// The canvas and the buttons of the edits take edits where the game reads
    /// this copy of the window, and say why not where it reads the other.
    void enableEdits();
    [[nodiscard]] QIcon thumbnail(const PictureChoice& choice);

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
    QPushButton* m_backdrop = nullptr;
    QPushButton* m_noBackdrop = nullptr;
    QString m_backdropPath;
    WindowCanvas* m_canvas = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_walk = nullptr;
    QTreeWidget* m_fields = nullptr;
    QTabWidget* m_sideTabs = nullptr;
    QLabel* m_editNote = nullptr;
    QComboBox* m_pictureField = nullptr;
    QLineEdit* m_pictureFilter = nullptr;
    QListWidget* m_pictures = nullptr;
    QPushButton* m_setPicture = nullptr;
    QPushButton* m_takeOff = nullptr;
    QLineEdit* m_key = nullptr;
    QListWidget* m_keys = nullptr;
    QPushButton* m_setKey = nullptr;
    std::map<std::string, QIcon> m_thumbs;  // "<pack>|<chunk>" -> the picture at 64 pixels
    std::vector<PictureChoice> m_choices;   // the pictures of the open window
    std::shared_ptr<const void> m_keysOf;   // the text data the key list was filled from
    std::vector<WindowState::Step> m_steps; // the edits of the switch still to run
    bool m_stepLanding = false;
    bool m_filling = false; // the field list is being filled: its changes are no edits
    HistoryCheck m_canUndo;
    HistoryCheck m_canRedo;
};

} // namespace th::app
