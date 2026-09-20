#pragma once

// A cutscene body of a map with every reference of its events resolved: the
// camera of item 102, the line of the string tables and the file that speaks
// it, the record a chunk names, the Lua of a script event. The cutscene
// command of the command line tool prints these rows and the Cutscenes panel
// of the application shows the same ones, so the two never disagree about what
// an event points at. It sits beside map_report.hpp for the same reason and
// because this is the one library that has both the maps and the text.

#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/text/localisation.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace th::exporter {

/// Name of an event class as a timeline spells it: "camera", "dialogue",
/// "animation", and "class 98" for one no reader knows.
[[nodiscard]] std::string cutsceneClassName(u8 recordClass);

/// The map a timeline belongs to and what its keys are read against. The
/// tables may be absent (the keys are then shown as they are) and the
/// installation root may be empty (no voice file is then looked for).
struct CutsceneContext
{
    const map::Map* map = nullptr;
    const text::LocalizationIndex* strings = nullptr;
    std::filesystem::path gameRoot;
    text::Language language = text::Language::English;
};

/// What one event of a timeline points at. A field its class does not use
/// stays empty; a reference that names something the map or the tables do not
/// carry fills `unresolved` instead of going quiet.
struct CutsceneEventView
{
    const map::CutsceneEvent* event = nullptr;
    std::string kind;                       // cutsceneClassName()
    const map::MapCamera* camera = nullptr; // camera event: the record of item 102
    std::string textKey;                    // dialogue and face events
    std::string text;                       // the line in the chosen language
    std::string actor;                      // the actor of the event, or the ACTOR column of its line
    std::string voice;                      // "Language/ENGLISH/D1_MAIN/D1_MAIN@603@10.mp3"
    std::string unresolved;                 // "no table carries the key", "no camera"
    std::string detail;                     // the one line a row of the timeline shows
};

[[nodiscard]] CutsceneEventView viewCutsceneEvent(const CutsceneContext& context, const map::CutsceneEvent& event);

/// The head of a body: the numbers the list of bodies prints.
struct CutsceneBodyView
{
    const map::CutsceneBody* body = nullptr;
    size_t tracks = 0;
    size_t events = 0;
    f32 length = 0.0f;                      // the latest end point of its tracks
    size_t hooks = 0;                       // script hooks of field 40
    const map::MapCamera* camera = nullptr; // field 47, the camera of the scene
    std::string centre;                     // field 48, the entity the scene is centred on
    std::string unresolved;                 // set when field 47 names a camera the map does not carry
};

[[nodiscard]] CutsceneBodyView viewCutsceneBody(const CutsceneContext& context, const map::CutsceneBody& body);

/// Length of a track: the time of its end point, zero when it carries none.
/// Forty-five tracks of the game end at 90 000 seconds, which is the editor's
/// way of writing "no end".
[[nodiscard]] f32 cutsceneTrackLength(const map::CutsceneTrack& track);

/// The body of that name, ignoring case; null when the map carries none.
[[nodiscard]] const map::CutsceneBody* findCutsceneBody(const map::Map& map, std::string_view name);

/// The camera of item 102 with that id, or null.
[[nodiscard]] const map::MapCamera* findMapCamera(const map::Map& map, u32 id);

/// Seconds with two decimals, the way a timeline writes a time.
[[nodiscard]] std::string cutsceneSeconds(f32 value);

/// Time of an event as a timeline prints it: cutsceneSeconds(), or a dash for
/// the events that carry none (the first event of most scenes).
[[nodiscard]] std::string cutsceneEventTime(const map::CutsceneEvent& event);

/// The file that speaks a line, relative to the installation root: the name of
/// a dialogue file is the key of its row. Empty when the key is not of that
/// shape or no such file is there. The voices ship in English only, so the
/// chosen language does not enter the path.
[[nodiscard]] std::string cutsceneVoiceFile(const std::filesystem::path& gameRoot, std::string_view key);

} // namespace th::exporter
