#pragma once

#include "document_state.hpp"

#include <th/audio/audio.hpp>
#include <th/core/types.hpp>
#include <th/export/cutscene_clock.hpp>
#include <th/map/map.hpp>

#include <QColor>
#include <QElapsedTimer>
#include <QString>
#include <QWidget>

#include <memory>
#include <vector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QSlider;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;
class SoundPlayer;

/// One frame of a playing cutscene: where the eye of the viewport stands and
/// what lies over the picture. `shown` is false when the clock is stopped and
/// the overlay is to come down; `hasEye` is false before the first camera of a
/// track that names no camera of its own.
struct CutsceneFrame
{
    bool shown = false;
    bool hasEye = false;
    u32 cameraId = 0;
    Vec3 position;
    Vec3 forward;
    float cover = 0.0f;
    QColor coverColor;
    QString line;
};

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
///
/// Below the tree a transport plays one track of the picked body by the clock
/// of exporter::CutsceneClock: the eye follows the camera events, a line is a
/// subtitle and its voice file plays once, a fade covers the picture, a shake
/// moves the eye. The actors stand where the map puts them.
class CutscenePanel : public QWidget
{
    Q_OBJECT
public:
    explicit CutscenePanel(AppContext& context, QWidget* parent = nullptr);
    ~CutscenePanel() override;

    /// Rebuilds the tree from the open map.
    void refresh();

    /// Picks a body and, behind a '|', one of its events, the way the
    /// --document "cutscene:<map>|<body>|<event>" switch spells it: an event
    /// by the label the editor gave it, or "#N" for the Nth row of the
    /// timeline. Reports and ignores a name the map does not carry.
    void applySelection(const QString& bodyAndEvent);
    /// Picks a body, track and event of the open map by their places and
    /// shows the row of the pick in the tree, the way a click would; what
    /// --document "cutscene:..." picks and what a map tab that comes back
    /// picked when it was left.
    void pick(const CutscenePick& selection);

    /// Sets the clock of the picked track to `seconds` and shows that frame,
    /// paused: the --play switch of a cutscene document.
    void seekSeconds(double seconds);

signals:
    /// The clock moved, or stopped: the window stands the viewport where the
    /// frame says and lays its overlay.
    void frameChanged(const th::app::CutsceneFrame& frame);

private:
    void rebuild();
    /// A pick of a row follows the scene, a double click on a script event opens its script.
    void connectTree();
    void onRowSelected();
    /// A script event of the row opened in the script document, by the walk
    /// to its block.
    void openEventScript(const QTreeWidgetItem* row);
    void onTextOpened();
    void onCutsceneSelected();
    /// The row of `selection`, or null when the tree has none.
    [[nodiscard]] QTreeWidgetItem* rowOf(int body, int track, int event) const;

    /// Builds the clock of the picked track and decodes the voices of its
    /// lines; stops the transport.
    void loadClock();
    void dropClock();
    void play();
    void pause();
    void stop();
    void onTick();
    /// Moves the clock to `seconds` and shows that frame; `fire` sends the
    /// voices of the lines that started since the last frame.
    void setTime(float seconds, bool fire);
    void showMoment(const exporter::CutsceneMoment& moment);
    void markRow(const exporter::CutsceneCue* cue);
    void updateTransport();

    AppContext& m_context;
    QLabel* m_placeholder = nullptr;
    QWidget* m_body = nullptr;
    QLineEdit* m_search = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_counts = nullptr;
    /// rebuild() moves the current row, and every move would publish a pick
    /// the user never made.
    bool m_loading = false;

    QToolButton* m_play = nullptr;
    QToolButton* m_stop = nullptr;
    QSlider* m_slider = nullptr;
    QLabel* m_clockText = nullptr;
    QCheckBox* m_glide = nullptr;
    QLabel* m_track = nullptr;
    QLabel* m_marks = nullptr;
    QTimer* m_tick = nullptr;
    QElapsedTimer m_wall;
    SoundPlayer* m_sound = nullptr;

    /// The map the clock points into, held so a closing map cannot pull the
    /// events out from under it.
    std::shared_ptr<const map::Map> m_clockMap;
    int m_clockBody = -1;
    int m_clockTrack = -1;
    exporter::CutsceneClock m_clock;
    /// The decoded voice of each cue of the clock, null where none.
    std::vector<std::shared_ptr<const audio::AudioClip>> m_voices;
    float m_seconds = 0.0f;
    bool m_playing = false;
    /// The clock was moved since the last stop: the overlay is up.
    bool m_shown = false;
    /// The line whose voice is playing, so each line speaks once.
    const exporter::CutsceneCue* m_speaking = nullptr;
    /// The row marked as the current event of the clock, and its cue.
    QTreeWidgetItem* m_marked = nullptr;
    const exporter::CutsceneCue* m_markedCue = nullptr;
};

} // namespace th::app
