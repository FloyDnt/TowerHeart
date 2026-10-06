#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;

/// "Cutscenes": the bodies of item 120 of the open map as a tree of body ->
/// track -> event, each event with its time and what it points at. Picking a
/// row hands the pick to the context, and the rest of the window follows it
/// from there: the inspector shows the event, the viewport frames the cameras
/// of the body and stands in the camera of a camera event.
///
/// The panel holds no copy of the timeline: every row carries the place of
/// its body, track and event in the open map file, and the rows are filled
/// through the same resolver the cutscene command of the command line tool
/// prints, so the two never disagree.
class CutscenePanel : public QWidget
{
    Q_OBJECT
public:
    explicit CutscenePanel(AppContext& context, QWidget* parent = nullptr);

    /// Rebuilds the tree from the open map.
    void refresh();

    /// Picks a body and, behind a '|', one of its events, the way the
    /// --document "cutscene:<map>|<body>|<event>" switch spells it: an event
    /// by the label the editor gave it, or "#N" for the Nth row of the
    /// timeline. Reports and ignores a name the map does not carry.
    void applySelection(const QString& bodyAndEvent);

private:
    void rebuild();
    void onRowSelected();
    void onTextOpened();
    /// The row of `selection`, or null when the tree has none.
    [[nodiscard]] QTreeWidgetItem* rowOf(int body, int track, int event) const;

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QLineEdit* m_search = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_counts = nullptr;
    /// rebuild() moves the current row, and every move would publish a pick
    /// the user never made.
    bool m_loading = false;
};

} // namespace th::app
