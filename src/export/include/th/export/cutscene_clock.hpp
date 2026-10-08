#pragma once

// The clock of a cutscene track: what is on screen at a time and what fires
// between two times. The files carry when each event starts and, for fades and
// shakes, how long it lasts; a line lasts as long as the file that speaks it.
// Nothing here knows about a window, so the Cutscenes panel and the tests read
// the same answers.

#include <th/audio/audio.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/map/map.hpp>

#include <filesystem>
#include <functional>
#include <string_view>
#include <vector>

namespace th::exporter {

/// Seconds a line stays up when no voice file gives its length. A decision;
/// 451 of the 456 lines of the game have a voice file, so it holds for five.
inline constexpr f32 kCutsceneLineSeconds = 3.0f;

/// Seconds a shake lasts when its record carries no positive duration (45 of
/// the 81 shakes of the game: field 50/27 left out, zero or -1). A decision.
inline constexpr f32 kCutsceneShakeSeconds = 0.5f;

/// End points at or past this many seconds are the editor's "no end" (45
/// tracks of the game end at 90 000 s).
inline constexpr f32 kCutsceneNoEnd = 90000.0f;

/// One event of the track on the clock.
struct CutsceneCue
{
    const map::CutsceneEvent* event = nullptr;
    size_t index = 0;  // place on the track, the order of the file
    f32 start = 0.0f;  // field 20; an event without it starts at zero
    f32 length = 0.0f; // seconds it stays active: a line, a fade, a shake; zero for the rest
};

/// What the screen shows at one time of the track.
struct CutsceneMoment
{
    f32 time = 0.0f;
    /// The last camera event started at or before the time that names a
    /// camera the map carries; null before the first one.
    const CutsceneCue* camera = nullptr;
    /// The first camera event of the next later time, and how far the clock
    /// has run from `camera` to it, 0..1. Null after the last cut.
    const CutsceneCue* nextCamera = nullptr;
    f32 glide = 0.0f;
    /// The latest line that started at or before the time and has not ended.
    const CutsceneCue* line = nullptr;
    /// The latest fade started at or before the time, and how much of the
    /// picture it covers: 0 clear, 1 the colour of the fade alone.
    const CutsceneCue* fade = nullptr;
    f32 cover = 0.0f;
    u32 coverColor = 0; // 0xRRGGBB
    /// The latest shake still running, and how strong it is: 1 at its start,
    /// falling to 0 at its end.
    const CutsceneCue* shake = nullptr;
    f32 shakeStrength = 0.0f;
    /// The last event started at or before the time, whatever its class: the
    /// row a timeline marks as current.
    const CutsceneCue* current = nullptr;
};

class CutsceneClock
{
public:
    /// Seconds the voice of a line runs, zero or less when unknown.
    using LineLength = std::function<f32(const map::CutsceneEvent&)>;

    CutsceneClock() = default;
    /// The cues of one track. `map` drops camera events that name a camera it
    /// does not carry (the shot before them stays); null keeps them all.
    explicit CutsceneClock(const map::CutsceneTrack& track, const map::Map* map = nullptr,
                           const LineLength& lineLength = {});

    /// Seconds from zero to the end point of the track; for a track without
    /// one, or with the "no end" mark, the end of its last active event.
    [[nodiscard]] f32 length() const { return m_length; }
    [[nodiscard]] const std::vector<CutsceneCue>& cues() const { return m_cues; }

    [[nodiscard]] CutsceneMoment at(f32 time) const;

    /// Cues that start in [from, to), in file order. An event at the very end
    /// of the track fires once `to` reaches past the end.
    [[nodiscard]] std::vector<const CutsceneCue*> firedBetween(f32 from, f32 to) const;

private:
    std::vector<CutsceneCue> m_cues;
    std::vector<bool> m_cameraUsable;
    f32 m_length = 0.0f;
};

/// How far a shake moves the camera at a time of the clock, in world units:
/// a small wobble on every axis, fading with the strength of the moment.
/// Deterministic, so a frame at a time is the same frame on every run.
[[nodiscard]] Vec3 cutsceneShakeOffset(const CutsceneMoment& moment);

/// Where the eye of the viewport stands at a moment: the camera record of the
/// moment, moved by its shake. With `glide` the eye travels from that camera
/// to the one of the next camera event over the time between the two - a
/// hypothesis: 609 of the 1 132 pairs of camera events at different times on
/// the tracks of the game name the same camera twice, which reads as a hold
/// between keyframes rather than as a cut, and the pairs written at one time
/// stand 11.3 units apart at the median against 0 for the others.
struct CutsceneEye
{
    const map::MapCamera* camera = nullptr; // null when the moment has no camera
    const map::MapCamera* toward = nullptr; // the camera glided to, when gliding
    Vec3 position;
    Vec3 forward;
};

[[nodiscard]] CutsceneEye cutsceneEye(const map::Map& map, const CutsceneMoment& moment, bool glide);

/// The voice of a line decoded: the mp3 cutsceneVoiceFile() names for the
/// key. An error when the installation carries no such file or it does not
/// decode.
[[nodiscard]] Result<audio::AudioClip> cutsceneVoice(const std::filesystem::path& gameRoot, std::string_view key);

} // namespace th::exporter
