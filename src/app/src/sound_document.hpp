#pragma once

#include <th/core/types.hpp>

#include <QWidget>

#include <optional>

class QCheckBox;
class QLabel;
class QSlider;
class QToolButton;
class QTreeWidget;

namespace th::app {

class AppContext;
class SoundPlayer;
class WaveformView;

/// Document of a sound asset: the facts of the record on the right, the
/// waveform across the rest of the width with the loop region and the play
/// position on it, and the transport under it. Shares the centre of the
/// window with the other documents, one at a time.
class SoundDocument : public QWidget
{
    Q_OBJECT
public:
    explicit SoundDocument(AppContext& context, QWidget* parent = nullptr);
    ~SoundDocument() override;

    /// Applies transport settings from a comma separated list, the way the
    /// --sound switch spells them: "play", "pause", "stop", "loop=on|off",
    /// "volume=0..100" and "seek=<seconds>". The volume takes effect at once,
    /// the rest lands on the next sound opened, which is the one the switch
    /// was given for. An unknown entry is reported and left out.
    void applyPlayback(const QString& settings);

signals:
    /// The player could not open the audio device; the window writes it to
    /// the status line.
    void message(const QString& text);

private:
    void showSound();
    void clear();
    /// Fills the fact table from the open sound.
    void describe();
    void addRow(const QString& key, const QString& value);
    /// Moves the transport onto what applyPlayback() asked for and forgets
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
    /// True while the slider is being moved from the position of the player,
    /// so its own signal does not seek back to where it already is.
    bool m_syncing = false;
    std::optional<bool> m_wantedPlay;
    std::optional<bool> m_wantedLoop;
    std::optional<double> m_wantedSeek;
};

} // namespace th::app
