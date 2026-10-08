#include <th/export/action_playback.hpp>

#include <algorithm>
#include <cmath>

namespace th::exporter {
namespace {

// event fields the player shows; the names are those of the editor's property
// table, matched by value (hypotheses)
constexpr u32 kFrequency = 61;
constexpr u32 kFrequencySpread = 62;
constexpr u32 kVolume = 63;
constexpr u32 kVolumeSpread = 64;
constexpr u32 kMinDistance = 65;
constexpr u32 kMaxDistance = 66;

const effect::Field* numberField(const effect::Event& event, u32 id)
{
    const effect::Field* field = event.field(id);
    return field != nullptr && field->kind == effect::Field::Kind::Number && field->size == 4 ? field : nullptr;
}

std::optional<f32> floatOf(const effect::Event& event, u32 id)
{
    const effect::Field* field = numberField(event, id);
    if (field == nullptr || !std::isfinite(field->asFloat)) {
        return std::nullopt;
    }
    return field->asFloat;
}

/// A draw in [0, 1) whatever the generator hands back.
f64 draw(const UnitRandom& random)
{
    const f64 value = random ? random() : 0.0;
    return std::isfinite(value) ? std::clamp(value, 0.0, std::nextafter(1.0, 0.0)) : 0.0;
}

} // namespace

std::vector<ActionEventRow> actionRows(const effect::Action& action, const ActionResolver& resolver)
{
    std::vector<ActionEventRow> rows;
    rows.reserve(action.events.size());
    for (size_t i = 0; i < action.events.size(); ++i) {
        const effect::Event& event = action.events[i];
        ActionEventRow row;
        row.index = i;
        row.id = event.id;
        row.name = event.name;
        row.soundChunk = event.soundChunk;
        row.soundName = event.soundName;
        row.sound = resolveSound(event.soundChunk, resolver);
        row.volume = floatOf(event, kVolume);
        row.volumeSpread = floatOf(event, kVolumeSpread);
        if (const effect::Field* frequency = numberField(event, kFrequency);
            frequency != nullptr && frequency->asInt >= 0) {
            row.frequency = frequency->asInt;
        }
        if (const effect::Field* spread = numberField(event, kFrequencySpread)) {
            row.frequencySpread = spread->asInt;
        }
        row.minDistance = floatOf(event, kMinDistance);
        row.maxDistance = floatOf(event, kMaxDistance);
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<bool> playableRows(const std::vector<ActionEventRow>& rows)
{
    std::vector<bool> out;
    out.reserve(rows.size());
    for (const ActionEventRow& row : rows) {
        out.push_back(row.sound.resolved);
    }
    return out;
}

f32 actionPause(const effect::Action& action, const UnitRandom& random)
{
    if (!action.nextDelay || !std::isfinite(*action.nextDelay)) {
        return 0.0f;
    }
    f64 pause = *action.nextDelay;
    if (action.nextDelaySpread && std::isfinite(*action.nextDelaySpread) && *action.nextDelaySpread != 0.0f) {
        pause += static_cast<f64>(*action.nextDelaySpread) * (2.0 * draw(random) - 1.0);
    }
    return static_cast<f32>(std::max(pause, 0.0));
}

std::optional<ActionStep> pickVariant(const std::vector<bool>& playable, const UnitRandom& random)
{
    std::vector<size_t> candidates;
    for (size_t i = 0; i < playable.size(); ++i) {
        if (playable[i]) {
            candidates.push_back(i);
        }
    }
    if (candidates.empty()) {
        return std::nullopt;
    }
    const auto pick = static_cast<size_t>(draw(random) * static_cast<f64>(candidates.size()));
    return ActionStep{candidates[std::min(pick, candidates.size() - 1)], 0.0f};
}

std::vector<ActionStep> playAllSteps(const effect::Action& action, const std::vector<bool>& playable,
                                     const UnitRandom& random)
{
    std::vector<ActionStep> steps;
    for (size_t i = 0; i < action.events.size(); ++i) {
        if (i >= playable.size() || !playable[i]) {
            continue;
        }
        steps.push_back({i, steps.empty() ? 0.0f : actionPause(action, random)});
    }
    return steps;
}

} // namespace th::exporter
