#pragma once

#include <th/core/types.hpp>

#include <QWidget>

#include <optional>

class QLabel;
class QSlider;
class QToolButton;
class QTreeWidget;

namespace th::app {

class AppContext;
class VideoPlayer;
class VideoView;

/// Document of a video asset: the picture in the middle with black bands where
/// the window and the film disagree, the facts of the file on the right, and
/// the transport under it. Shares the centre of the window with the other
/// documents, one at a time.
class VideoDocument : public QWidget
{
    Q_OBJECT
public:
    explicit VideoDocument(AppContext& context, QWidget* parent = nullptr);
    ~VideoDocument() override;

    /// Applies transport settings from a comma separated list, the way the
    /// --video switch spells them: "play", "pause", "stop", "seek=<seconds>",
    /// "volume=0..100" and "step=<pictures>". The volume takes effect at once
    /// and is the one setting the sound document keeps; the rest lands on the
    /// video the switch was given for. An unknown entry is reported and left
    /// out.
    void applyPlayback(const QString& settings);

signals:
    /// The player could not open the audio device, or the decoder gave up;
    /// the window writes it to the status line.
    void message(const QString& text);

private:
    void showVideo();
    void clear();
    void describe();
    void addRow(const QString& key, const QString& value);
    /// Moves the transport onto what applyPlayback() asked for and forgets
    /// the ask.
    void takeWantedPlayback();
    void refreshPosition();
    /// Puts the volume on the player, the slider and the label. The value
    /// itself lives in AppSettings: the slider and the --sound switch write it
    /// through AppContext::applySettings(), and this follows settingsChanged().
    void showVolumePercent(int percent);
    /// Writes the volume into the settings, where it is remembered between
    /// runs and shared with the other document that plays sound.
    void storeVolumePercent(int percent);
    /// Buttons and slider follow the transport: nothing is to be clicked
    /// while a seek walks the file.
    void refreshEnabled();

    AppContext& m_context;
    VideoPlayer* m_player = nullptr;
    VideoView* m_view = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_placeholder = nullptr;
    QTreeWidget* m_info = nullptr;
    QToolButton* m_play = nullptr;
    QToolButton* m_stop = nullptr;
    QToolButton* m_step = nullptr;
    QSlider* m_position = nullptr;
    QSlider* m_volume = nullptr;
    QLabel* m_volumeValue = nullptr;
    QLabel* m_time = nullptr;
    /// True while the slider is being moved from the position of the player,
    /// so its own signal does not seek back to where it already is.
    bool m_syncing = false;
    std::optional<bool> m_wantedPlay;
    std::optional<double> m_wantedSeek;
    int m_wantedSteps = 0;
};

} // namespace th::app
