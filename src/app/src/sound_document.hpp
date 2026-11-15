#pragma once

#include "document_state.hpp"

#include <th/core/types.hpp>
#include <th/export/action_playback.hpp>

#include <QWidget>

#include <optional>
#include <vector>

class QCheckBox;
class QLabel;
class QSlider;
class QSplitter;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace th::app {

class AppContext;
class SoundPlayer;
class WaveformView;

/// Document of a sound asset: the facts of the record on the right, the
/// waveform across the rest of the width with the loop region and the play
/// position on it, and the transport under it. Shares the centre of the
/// window with the other documents, one at a time.
///
/// A sound action opens the same document with its events listed above the
/// waveform: a row opens its sound in the player, "Play variant" plays one
/// event drawn at random and "Play all" every event in order with the pause
/// of the record between them (rules of the viewer, see action_playback.hpp).
class SoundDocument : public QWidget
{
    Q_OBJECT
public:
    explicit SoundDocument(AppContext& context, QWidget* parent = nullptr);
    ~SoundDocument() override;

    /// Applies transport settings from a comma separated list, the way the
    /// --sound switch spells them (readSoundSwitch()). An unknown entry is
    /// reported and left out.
    void applyPlayback(const QString& settings);
    /// The volume takes effect at once; the pause or the play, the loop and
    /// the seek land on the next sound opened, which is the one the switch or
    /// the tab was given for; a plan presses the button of that name once the
    /// next sound action is listed. The --sound switch and a tab that comes
    /// back both land here.
    void wantPlayback(const PlaybackState& state);
    /// Where the open sound is and whether it loops, paused.
    [[nodiscard]] PlaybackState playbackState() const;
    /// A sound action is listed above the player.
    [[nodiscard]] bool showsAction() const { return m_actionShown; }

    /// The two buttons of a listed action.
    void playVariant();
    void playAll();

signals:
    /// The player could not open the audio device; the window writes it to
    /// the status line.
    void message(const QString& text);

private:
    /// Where a play of the listed action is: the pause before a sound, the
    /// sound asked for and not yet started, or the sound running.
    enum class Plan
    {
        Idle,
        Pausing,
        Starting,
        Playing
    };

    void showSound();
    /// Lists the open action above the waveform and opens the sound of its
    /// first row that has one.
    void showAction();
    void hideAction();
    void fillEvents();
    /// The row whose sound is the open sound, or -1.
    [[nodiscard]] int rowOfOpenSound() const;
    /// Marks a row current without the signal that opens its sound.
    void markRow(int row);
    /// Opens the sound of a row of the listed action, and plays it when asked.
    void openRow(int row, bool play);
    void startPlan(std::vector<exporter::ActionStep> steps, const QString& what);
    void stopPlan();
    /// Waits out the pause of the current step, or ends the plan after the last.
    void nextStep();
    void showPlanState();
    void clear();
    /// What the document answers of the context: the sound and the action
    /// opened, closed or failed, and a clip asked to play by a double click.
    void connectContext();
    /// Fills the fact table from the open sound.
    void describe();
    void addRow(const QString& key, const QString& value);
    /// Moves the transport onto what wantPlayback() asked for and forgets
    /// the ask.
    void takeWantedPlayback();
    void refreshPosition();
    void refreshRange();
    /// Puts the volume on the player, the slider and the label. The value
    /// itself lives in AppSettings: the slider and the --sound switch write it
    /// through AppContext::applySettings(), and this follows settingsChanged().
    void showVolumePercent(int percent);
    /// Writes the volume into the settings, where it is remembered between
    /// runs and shared with the other document that plays sound.
    void storeVolumePercent(int percent);
    /// Position line under the waveform: where the clip is, out of how long.
    void showTime(u64 frame);

    AppContext& m_context;
    SoundPlayer* m_player = nullptr;
    WaveformView* m_waveform = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_placeholder = nullptr;
    QTreeWidget* m_info = nullptr;
    QToolButton* m_play = nullptr;
    QToolButton* m_stop = nullptr;
    QCheckBox* m_loop = nullptr;
    QSlider* m_position = nullptr;
    QSlider* m_volume = nullptr;
    QLabel* m_volumeValue = nullptr;
    QLabel* m_time = nullptr;
    QSplitter* m_split = nullptr;
    QWidget* m_actionPanel = nullptr;
    QLabel* m_actionTitle = nullptr;
    QLabel* m_actionValues = nullptr;
    QLabel* m_planState = nullptr;
    QToolButton* m_playVariant = nullptr;
    QToolButton* m_playAll = nullptr;
    QTreeWidget* m_events = nullptr;
    QTimer* m_pause = nullptr;
    bool m_actionShown = false;
    Plan m_plan = Plan::Idle;
    std::vector<exporter::ActionStep> m_steps;
    size_t m_step = 0;
    QString m_planName;
    /// "variant" or "all" from wantPlayback(), for the next action listed.
    QString m_wantedPlan;
    /// True while the slider is being moved from the position of the player,
    /// so its own signal does not seek back to where it already is.
    bool m_syncing = false;
    std::optional<bool> m_wantedPlay;
    std::optional<bool> m_wantedLoop;
    std::optional<double> m_wantedSeek;
};

} // namespace th::app
