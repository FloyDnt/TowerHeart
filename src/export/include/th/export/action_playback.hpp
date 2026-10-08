#pragma once

// Playback of a sound action, apart from any sound card: the rows the player
// lists, the event one play picks and the order and pauses of a play through
// all of them. The record says which sounds an action holds and carries
// NextDelay (field 40/21) and its spread (40/22); how the game picks among
// the sounds and when it waits is not in the files. The rules here are the
// viewer's: a variant is drawn evenly among the events whose sound is at
// hand, and a pause runs from the end of one sound to the start of the next,
// NextDelay plus an even draw within its spread, never below zero.

#include <th/core/types.hpp>
#include <th/effect/effect.hpp>
#include <th/export/action_exporter.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace th::exporter {

/// One event of an action the way the player lists it.
struct ActionEventRow
{
    size_t index = 0; // place in Action::events
    i32 id = -1;
    std::string name;
    std::string soundChunk;
    std::string soundName;
    ResolvedSound sound;
    std::optional<f32> volume;          // field 63, SFX Volume (hypothesis)
    std::optional<f32> volumeSpread;    // field 64
    std::optional<i32> frequency;       // field 61 in Hz; -1, the editor's "none", is left out
    std::optional<i32> frequencySpread; // field 62 in Hz, the spread of the pitch
    std::optional<f32> minDistance;     // field 65
    std::optional<f32> maxDistance;     // field 66
};

/// A row per event, in file order, each sound looked up the way resolveSound()
/// looks it up.
[[nodiscard]] std::vector<ActionEventRow> actionRows(const effect::Action& action, const ActionResolver& resolver);

/// Which rows have a sound to play: the mask the two plans take.
[[nodiscard]] std::vector<bool> playableRows(const std::vector<ActionEventRow>& rows);

/// A number in [0, 1). The player draws from the system; a test hands in a
/// fixed list.
using UnitRandom = std::function<f64()>;

struct ActionStep
{
    size_t event = 0; // index in Action::events
    f32 pause = 0.0f; // seconds of silence before the sound starts
};

/// Seconds between two sounds: NextDelay plus a draw within +-spread, at
/// least zero. A record without NextDelay waits for nothing; one without a
/// spread draws nothing.
[[nodiscard]] f32 actionPause(const effect::Action& action, const UnitRandom& random);

/// One event drawn evenly among those `playable` marks; nothing when none is.
/// An entry past the end of the mask counts as not playable.
[[nodiscard]] std::optional<ActionStep> pickVariant(const std::vector<bool>& playable, const UnitRandom& random);

/// Every playable event in file order: the first at once, every later one
/// after actionPause().
[[nodiscard]] std::vector<ActionStep> playAllSteps(const effect::Action& action, const std::vector<bool>& playable,
                                                   const UnitRandom& random);

} // namespace th::exporter
